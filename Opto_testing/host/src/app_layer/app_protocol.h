#ifndef APP_PROTOCOL_H
#define APP_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include "register_api.h"

/* Client <-> broker wire protocol, over a Unix domain socket. Separate
 * from protocol.h (broker <-> firmware) -- unrelated, never reaches
 * firmware.
 *
 * Frame: [START(1B)][OPCODE(1B)][LEN(2B)][payload][CRC16(2B)]
 * LEN = payload length only, little-endian. CRC16 = crc16_ccitt() over
 * OPCODE+LEN+payload (excludes START). Payload struct is picked by
 * OPCODE; no-payload requests have LEN=0. */

#define APP_FRAME_START 0xAAU

typedef enum {
    APP_OP_TRIGGER_GEN_CONFIG = 0x01, /* request: TriggerGenConfig */
    APP_OP_MACHINE_INFO       = 0x02, /* request: MachineInfo */
    APP_OP_RESET_SEQUENCE     = 0x03, /* request: no payload */
    APP_OP_RAW_WRITE          = 0x04, /* request: RawWrite -- debug backdoor */
    APP_OP_RAW_READ           = 0x05, /* request: RawRead -- debug backdoor */
    APP_OP_STATUS_REQUEST     = 0x07, /* request: no payload */
    APP_OP_WRITE_ACK          = 0x81, /* reply: no payload, success */
    APP_OP_STATUS_REPLY       = 0x87, /* reply: ErrorStatus */
    APP_OP_RAW_READ_REPLY     = 0x88, /* reply: RawReadReply */
    APP_OP_ERROR              = 0xC1  /* reply: 1-byte AppErrorCode */
} AppOpcode;

/* Debug backdoor: read/write one raw address through the broker. No
 * access control beyond having a socket connection -- a real GUI should
 * never call this. */
typedef struct {
    uint32_t addr;
    uint32_t data;
} RawWrite;

typedef struct {
    uint32_t addr;
} RawRead;

typedef struct {
    uint32_t data;
} RawReadReply;

typedef enum {
    APP_ERR_LINK_DOWN      = 1, /* broker's link to the board is down */
    APP_ERR_BOARD_REJECTED = 2, /* any other non-OK BrokerStatus */
    APP_ERR_BAD_FRAME      = 3  /* malformed frame (bad CRC/opcode/length) */
} AppErrorCode;

#define APP_FRAME_HEADER_BYTES 4U /* START + OPCODE + LEN(2B) */
#define APP_FRAME_CRC_BYTES    2U

#define APP_MAX_(a, b) ((a) > (b) ? (a) : (b))
#define APP_FRAME_MAX_PAYLOAD \
    APP_MAX_(sizeof(TriggerGenConfig), \
    APP_MAX_(sizeof(MachineInfo), \
    APP_MAX_(sizeof(ErrorStatus), \
    APP_MAX_(sizeof(RawWrite), \
    APP_MAX_(sizeof(RawRead), sizeof(RawReadReply))))))

#endif
