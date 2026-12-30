/* Must come before any system header -- under -std=c99, glibc hides
 * clock_gettime()/CLOCK_MONOTONIC/usleep() without a feature-test macro.
 * Both defines used since _POSIX_C_SOURCE alone left usleep ambiguous
 * across glibc versions. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "ftdi_serial.h"
#include <stdio.h>
#include <unistd.h>
#include <time.h>

int ftdi_serial_open(FtdiSerial *s, int vid, int pid, enum ftdi_interface interface, int baud)
{
    s->ctx = ftdi_new();
    if (!s->ctx) {
        fprintf(stderr, "ftdi_new failed\n");
        return -1;
    }

    if (ftdi_set_interface(s->ctx, interface) < 0) {
        fprintf(stderr, "ftdi_set_interface failed: %s\n", ftdi_get_error_string(s->ctx));
        ftdi_free(s->ctx);
        s->ctx = NULL;
        return -1;
    }

    if (ftdi_usb_open(s->ctx, vid, pid) < 0) {
        fprintf(stderr, "ftdi_usb_open failed: %s\n", ftdi_get_error_string(s->ctx));
        ftdi_free(s->ctx);
        s->ctx = NULL;
        return -1;
    }

    /* libftdi programs the FTDI chip's baud divisor directly over USB, so
     * 115200 works natively -- no termios/custom-baud tricks needed. Clock
     * stays at 50MHz permanently; register logic is cycle-counted against it. */
    if (ftdi_set_baudrate(s->ctx, baud) < 0) {
        fprintf(stderr, "ftdi_set_baudrate failed: %s\n", ftdi_get_error_string(s->ctx));
        ftdi_usb_close(s->ctx);
        ftdi_free(s->ctx);
        s->ctx = NULL;
        return -1;
    }

    /* ftdi_usb_purge_buffers() is deprecated, but the documented
     * replacement (ftdi_tcioflush()) is missing from the linked .so on
     * this machine -- using the deprecated call since it's the one that
     * actually links. Warning is harmless here. */
    ftdi_usb_purge_buffers(s->ctx);
    return 0;
}

void ftdi_serial_close(FtdiSerial *s)
{
    if (!s->ctx) return;
    ftdi_usb_close(s->ctx);
    ftdi_free(s->ctx);
    s->ctx = NULL;
}

void ftdi_serial_purge(FtdiSerial *s)
{
    if (!s->ctx) return; /* link is down and not yet reconnected -- nothing to purge */
    ftdi_usb_purge_buffers(s->ctx);
}

int ftdi_serial_write(FtdiSerial *s, const uint8_t *buf, int len)
{
    int n;
    if (!s->ctx) return -1; /* link is down and not yet reconnected */
    n = ftdi_write_data(s->ctx, (unsigned char *)buf, len);
    return (n < 0) ? -1 : n;
}

static long elapsed_ms(const struct timespec *start)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - start->tv_sec) * 1000L + (now.tv_nsec - start->tv_nsec) / 1000000L;
}

int ftdi_serial_read_byte(FtdiSerial *s, uint8_t *out, int timeout_ms)
{
    struct timespec start;

    if (!s->ctx) return -1; /* link is down and not yet reconnected */

    clock_gettime(CLOCK_MONOTONIC, &start);

    for (;;) {
        int n = ftdi_read_data(s->ctx, out, 1);
        if (n < 0) return -1;
        if (n == 1) return 1;
        if (elapsed_ms(&start) >= timeout_ms) return 0;
        usleep(500); /* 0.5ms poll interval -- avoids busy-spinning the USB link */
    }
}
