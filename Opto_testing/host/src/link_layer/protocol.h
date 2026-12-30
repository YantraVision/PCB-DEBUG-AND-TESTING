#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

/* Wire framing -- mirrors firmware's protocol.h exactly. Both sides must
 * agree byte-for-byte. */
#define SOF_BYTE0 0xA5
#define SOF_BYTE1 0x5A
#define EOF_BYTE0 0xC3
#define EOF_BYTE1 0x3C

#define TYPE_CONFIG_WRITE 0x0F
#define TYPE_WORD_WRITE   0x33
#define TYPE_WORD_READ    0x55
#define TYPE_SYNC         0x66
#define TYPE_RESET_SEQUENCE 0x69 /* bare command, no payload, reply reuses TYPE_WRITE_ACK */
#define TYPE_WRITE_ACK    0x8F
#define TYPE_READ_DATA    0xB3
#define TYPE_SYNC_ACK     0xD5
#define TYPE_ERROR        0xE6

#define ERR_TYPE_ERROR    0x01
#define ERR_CRC_ERROR     0x02
#define ERR_FRAMING_ERROR 0x03  /* cause 1: SOF-mismatch -- the serious case, warrants immediate SYNC (trigger 3) */
#define ERR_EOF_ERROR     0x05  /* cause 2: CRC passed but EOF didn't land where expected -- a plain retry suffices */
#define ERR_AXI_ERROR     0x04

#define CONFIG_WRITE_ENTRIES 40
#define MAX_PAYLOAD_BYTES (CONFIG_WRITE_ENTRIES * 8)

/* CRC-16-CCITT (poly 0x1021, init 0xFFFF) over TYPE+payload -- must match
 * firmware's protocol.c crc16_update() exactly. */
uint16_t crc16_ccitt(const uint8_t *data, int len);

#endif
