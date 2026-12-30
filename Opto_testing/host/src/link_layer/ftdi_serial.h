#ifndef FTDI_SERIAL_H
#define FTDI_SERIAL_H

#include <stdint.h>
#include <ftdi.h>

typedef struct {
    struct ftdi_context *ctx;
} FtdiSerial;

/* Default vid/pid (0x0403/0x6010, INTERFACE_B) match an FT2232H's UART
 * channel -- check `lsusb` if your board differs. */
int ftdi_serial_open(FtdiSerial *s, int vid, int pid, enum ftdi_interface interface, int baud);
void ftdi_serial_close(FtdiSerial *s);

/* Purges the FTDI's own RX/TX USB buffers -- host-side half of SYNC. */
void ftdi_serial_purge(FtdiSerial *s);

int ftdi_serial_write(FtdiSerial *s, const uint8_t *buf, int len);

/* Reads exactly one byte, waiting up to timeout_ms. Returns 1 on success,
 * 0 on timeout, -1 on a hard USB/link error (maps to BROKER_ERR_LINK_DOWN). */
int ftdi_serial_read_byte(FtdiSerial *s, uint8_t *out, int timeout_ms);

#endif
