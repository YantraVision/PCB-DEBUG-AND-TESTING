#include "app_client.h"
#include "protocol.h" /* crc16_ccitt() -- reused, not reimplemented */

#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

int app_client_connect(const char *socket_path)
{
    int fd;
    struct sockaddr_un addr;

    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void app_client_close(int fd)
{
    if (fd >= 0) close(fd);
}

static int write_exact(int fd, const uint8_t *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

static int read_exact(int fd, uint8_t *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n > 0) { got += (size_t)n; continue; }
        if (n == 0) return -1; /* peer closed -- broker gone */
        if (n < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

/* Builds and sends one request frame -- mirrors app_server.c's
 * queue_frame(), request direction. */
static AppClientStatus send_request(int fd, AppOpcode opcode, const void *payload, size_t payload_len)
{
    uint8_t buf[APP_FRAME_HEADER_BYTES + APP_FRAME_MAX_PAYLOAD + APP_FRAME_CRC_BYTES];
    uint16_t crc;
    size_t total;

    buf[0] = (uint8_t)APP_FRAME_START;
    buf[1] = (uint8_t)opcode;
    buf[2] = (uint8_t)(payload_len & 0xFFU);
    buf[3] = (uint8_t)((payload_len >> 8) & 0xFFU);
    if (payload_len > 0) memcpy(buf + APP_FRAME_HEADER_BYTES, payload, payload_len);

    /* CRC over OPCODE+LEN+payload, excluding START. */
    crc = crc16_ccitt(buf + 1, (int)(1 + 2 + payload_len));
    total = APP_FRAME_HEADER_BYTES + payload_len;
    buf[total]     = (uint8_t)(crc & 0xFFU);
    buf[total + 1] = (uint8_t)((crc >> 8) & 0xFFU);
    total += APP_FRAME_CRC_BYTES;

    if (write_exact(fd, buf, total) != 0) return APP_CLIENT_ERR_SEND;
    return APP_CLIENT_OK;
}

/* Blocks for exactly one reply frame, validates it, and returns the
 * opcode + payload to the caller. */
static AppClientStatus recv_reply(int fd, AppOpcode *out_opcode, uint8_t *out_payload, size_t *inout_payload_len)
{
    uint8_t header[APP_FRAME_HEADER_BYTES];
    uint8_t payload[APP_FRAME_MAX_PAYLOAD];
    uint8_t crc_buf[APP_FRAME_CRC_BYTES];
    uint16_t len, want_crc, got_crc;

    if (read_exact(fd, header, sizeof(header)) != 0) return APP_CLIENT_ERR_RECV;
    if (header[0] != (uint8_t)APP_FRAME_START) return APP_CLIENT_ERR_BAD_FRAME;

    len = (uint16_t)(header[2] | ((uint16_t)header[3] << 8));
    if (len > APP_FRAME_MAX_PAYLOAD) return APP_CLIENT_ERR_BAD_FRAME;

    if (len > 0 && read_exact(fd, payload, len) != 0) return APP_CLIENT_ERR_RECV;
    if (read_exact(fd, crc_buf, sizeof(crc_buf)) != 0) return APP_CLIENT_ERR_RECV;

    got_crc = (uint16_t)(crc_buf[0] | ((uint16_t)crc_buf[1] << 8));
    {
        /* crc16_ccitt() needs one contiguous buffer -- header and payload
         * aren't, so fold them together first. */
        uint8_t tmp[3 + APP_FRAME_MAX_PAYLOAD];
        memcpy(tmp, header + 1, 3);
        memcpy(tmp + 3, payload, len);
        want_crc = crc16_ccitt(tmp, (int)(3 + len));
    }
    if (want_crc != got_crc) return APP_CLIENT_ERR_BAD_FRAME;

    *out_opcode = (AppOpcode)header[1];
    if (*inout_payload_len < len) return APP_CLIENT_ERR_BAD_FRAME; /* caller's buffer too small */
    if (len > 0) memcpy(out_payload, payload, len);
    *inout_payload_len = len;

    return APP_CLIENT_OK;
}

/* Shared request/reply cycle for all public calls below -- treats an
 * APP_OP_ERROR reply as APP_CLIENT_ERR_BOARD rather than a mismatch. */
static AppClientStatus do_request(int fd, AppOpcode req_opcode, const void *payload, size_t payload_len,
                                   AppOpcode expected_reply, void *out_payload, size_t *inout_payload_len,
                                   uint8_t *out_app_err)
{
    AppClientStatus st;
    AppOpcode reply_opcode;
    uint8_t reply_payload[APP_FRAME_MAX_PAYLOAD];
    size_t reply_len = sizeof(reply_payload);

    st = send_request(fd, req_opcode, payload, payload_len);
    if (st != APP_CLIENT_OK) return st;

    st = recv_reply(fd, &reply_opcode, reply_payload, &reply_len);
    if (st != APP_CLIENT_OK) return st;

    if (reply_opcode == APP_OP_ERROR) {
        if (out_app_err && reply_len >= 1) *out_app_err = reply_payload[0];
        return APP_CLIENT_ERR_BOARD;
    }
    if (reply_opcode != expected_reply) return APP_CLIENT_ERR_UNEXPECTED_REPLY;

    if (out_payload && inout_payload_len) {
        if (*inout_payload_len < reply_len) return APP_CLIENT_ERR_BAD_FRAME;
        memcpy(out_payload, reply_payload, reply_len);
        *inout_payload_len = reply_len;
    }
    return APP_CLIENT_OK;
}

AppClientStatus app_client_write_trigger_gen_config(int fd, const TriggerGenConfig *cfg, uint8_t *out_app_err)
{
    return do_request(fd, APP_OP_TRIGGER_GEN_CONFIG, cfg, sizeof(*cfg),
                       APP_OP_WRITE_ACK, NULL, NULL, out_app_err);
}

AppClientStatus app_client_write_machine_info(int fd, const MachineInfo *info, uint8_t *out_app_err)
{
    return do_request(fd, APP_OP_MACHINE_INFO, info, sizeof(*info),
                       APP_OP_WRITE_ACK, NULL, NULL, out_app_err);
}

AppClientStatus app_client_reset_sequence(int fd, uint8_t *out_app_err)
{
    return do_request(fd, APP_OP_RESET_SEQUENCE, NULL, 0,
                       APP_OP_WRITE_ACK, NULL, NULL, out_app_err);
}

AppClientStatus app_client_read_error_status(int fd, ErrorStatus *out, uint8_t *out_app_err)
{
    size_t len = sizeof(*out);
    return do_request(fd, APP_OP_STATUS_REQUEST, NULL, 0,
                       APP_OP_STATUS_REPLY, out, &len, out_app_err);
}

AppClientStatus app_client_raw_write(int fd, uint32_t addr, uint32_t data, uint8_t *out_app_err)
{
    RawWrite rw;
    rw.addr = addr;
    rw.data = data;
    return do_request(fd, APP_OP_RAW_WRITE, &rw, sizeof(rw),
                       APP_OP_WRITE_ACK, NULL, NULL, out_app_err);
}

AppClientStatus app_client_raw_read(int fd, uint32_t addr, uint32_t *out_data, uint8_t *out_app_err)
{
    RawRead rr;
    RawReadReply reply;
    size_t len = sizeof(reply);
    AppClientStatus st;
    rr.addr = addr;
    st = do_request(fd, APP_OP_RAW_READ, &rr, sizeof(rr),
                     APP_OP_RAW_READ_REPLY, &reply, &len, out_app_err);
    if (st == APP_CLIENT_OK) *out_data = reply.data;
    return st;
}

const char *app_client_status_str(AppClientStatus st)
{
    switch (st) {
        case APP_CLIENT_OK:                  return "OK";
        case APP_CLIENT_ERR_CONNECT:         return "CONNECT_FAILED";
        case APP_CLIENT_ERR_SEND:            return "SEND_FAILED";
        case APP_CLIENT_ERR_RECV:            return "RECV_FAILED (broker gone?)";
        case APP_CLIENT_ERR_BAD_FRAME:       return "BAD_FRAME";
        case APP_CLIENT_ERR_UNEXPECTED_REPLY:return "UNEXPECTED_REPLY";
        case APP_CLIENT_ERR_BOARD:           return "BOARD_ERROR (see AppErrorCode)";
        default:                              return "UNKNOWN";
    }
}

const char *app_client_err_str(uint8_t app_err)
{
    /* Leading space + parens baked in -- every call site appends this
     * directly after app_client_status_str()'s output with plain %s%s,
     * e.g. "BOARD_ERROR (see AppErrorCode) (LINK_DOWN)". */
    switch (app_err) {
        case APP_ERR_LINK_DOWN:      return " (LINK_DOWN)";
        case APP_ERR_BOARD_REJECTED: return " (BOARD_REJECTED)";
        case APP_ERR_BAD_FRAME:      return " (BAD_FRAME)";
        default:                     return " (?)";
    }
}
