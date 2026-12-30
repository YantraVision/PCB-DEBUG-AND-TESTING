#ifndef BROKER_H
#define BROKER_H

#include <stdint.h>
#include "protocol.h"
#include "ftdi_serial.h"

typedef enum {
    BROKER_OK = 0,
    BROKER_ERR_TIMEOUT,        /* host-detected: no reply at all */
    BROKER_ERR_CRC,            /* host-detected CRC failure, or firmware's ERR_CRC_ERROR -- shared retry bucket */
    BROKER_ERR_FRAME,          /* host-detected: SOF/EOF mismatch on a reply */
    BROKER_ERR_TYPE_MISMATCH,  /* reply TYPE didn't match what this request expected */
    BROKER_ERR_LINK_DOWN,      /* FTDI/USB reports the device gone */
    BROKER_ERR_TYPE_ERROR,     /* firmware rejected our TYPE outright -- never retried */
    BROKER_ERR_FRAMING_ERROR,  /* firmware reported SOF-mismatch -- triggers SYNC + retry, terminal only if that keeps failing */
    BROKER_ERR_AXI_ERROR       /* firmware's bus-fault handler caught a bad address -- never retried */
} BrokerStatus;

typedef struct {
    FtdiSerial serial;
    int vid, pid, baud;         /* saved from broker_open() -- needed to
                                  * reopen the device after a LINK_DOWN */
    enum ftdi_interface interface;
    unsigned checksum_retries; /* protocol-health counters */
    unsigned timeout_retries;
    unsigned sync_count;
} Broker;

/* Opens the FTDI device and runs the startup SYNC handshake internally --
 * SYNC is never a client-facing call. baud must match what's flashed on
 * the board (115200 at the fixed 50MHz clock). */
BrokerStatus broker_open(Broker *b, int vid, int pid, enum ftdi_interface interface, int baud);
void broker_close(Broker *b);

BrokerStatus broker_config_write(Broker *b, const uint32_t addr[CONFIG_WRITE_ENTRIES],
                                             const uint32_t data[CONFIG_WRITE_ENTRIES]);
BrokerStatus broker_word_write(Broker *b, uint32_t addr, uint32_t data);
BrokerStatus broker_word_read(Broker *b, uint32_t addr, uint32_t *out_data);

/* Bare command -- triggers firmware's atomic start=0/reset=0/reset=1/
 * start=1 sequence. */
BrokerStatus broker_reset_sequence(Broker *b);

const char *broker_status_str(BrokerStatus st);

#endif
