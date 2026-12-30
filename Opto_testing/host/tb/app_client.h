#ifndef APP_CLIENT_H
#define APP_CLIENT_H

#include <stdint.h>
#include "app_protocol.h"
#include "register_api.h"

/* Small client-side library speaking app_protocol.h's wire format over
 * the broker's Unix socket -- what a real GUI would do. Used by the test
 * clients in this directory; not linked into the broker daemon. */

typedef enum {
    APP_CLIENT_OK = 0,
    APP_CLIENT_ERR_CONNECT,          /* couldn't connect to the broker's socket */
    APP_CLIENT_ERR_SEND,             /* write() to the socket failed */
    APP_CLIENT_ERR_RECV,             /* read()/EOF on the socket */
    APP_CLIENT_ERR_BAD_FRAME,        /* malformed reply (bad START/CRC/length) */
    APP_CLIENT_ERR_UNEXPECTED_REPLY, /* reply arrived but wasn't the expected opcode */
    APP_CLIENT_ERR_BOARD             /* broker replied APP_OP_ERROR -- see *out_app_err */
} AppClientStatus;

/* Connects to the broker's Unix domain socket. Returns a fd >= 0 on
 * success, -1 on failure. */
int app_client_connect(const char *socket_path);
void app_client_close(int fd);

/* Each sends one request and blocks for exactly one reply. On
 * APP_CLIENT_ERR_BOARD, *out_app_err holds the AppErrorCode
 * (app_protocol.h) the broker actually sent. */
AppClientStatus app_client_write_trigger_gen_config(int fd, const TriggerGenConfig *cfg, uint8_t *out_app_err);
AppClientStatus app_client_write_machine_info(int fd, const MachineInfo *info, uint8_t *out_app_err);
AppClientStatus app_client_reset_sequence(int fd, uint8_t *out_app_err);
AppClientStatus app_client_read_error_status(int fd, ErrorStatus *out, uint8_t *out_app_err);

/* Debug backdoor -- not something a real GUI client should ever call. */
AppClientStatus app_client_raw_write(int fd, uint32_t addr, uint32_t data, uint8_t *out_app_err);
AppClientStatus app_client_raw_read(int fd, uint32_t addr, uint32_t *out_data, uint8_t *out_app_err);

const char *app_client_status_str(AppClientStatus st);

/* Maps an AppErrorCode (app_protocol.h), as returned in *out_app_err on
 * APP_CLIENT_ERR_BOARD, to " (NAME)" -- ready to append directly after
 * app_client_status_str()'s output with a plain %s%s. */
const char *app_client_err_str(uint8_t app_err);

#endif
