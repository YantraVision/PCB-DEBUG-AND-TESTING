#include "app_server.h"
#include "app_protocol.h"
#include "register_api.h"
#include "protocol.h"
#include "log.h"

#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <sys/time.h>

#define MAX_CLIENTS 16 /* generous-but-bounded default, no hard requirement set */

typedef struct {
    int fd; /* -1 if this slot is unused */

    uint8_t rx_buf[APP_FRAME_HEADER_BYTES + APP_FRAME_MAX_PAYLOAD + APP_FRAME_CRC_BYTES];
    size_t rx_len;
    int has_pending;
    AppOpcode pending_opcode;
    uint8_t pending_payload[APP_FRAME_MAX_PAYLOAD];
    size_t pending_payload_len;

    /* Outgoing reply, queued rather than written to completion -- a
     * stuck/malicious client must never block this single-threaded loop.
     * tx_sent < tx_len means bytes are still queued; that client isn't
     * eligible for a new dispatch until it drains. */
    uint8_t tx_buf[APP_FRAME_HEADER_BYTES + APP_FRAME_MAX_PAYLOAD + APP_FRAME_CRC_BYTES];
    size_t tx_len;
    size_t tx_sent;
} ClientConn;

static ClientConn g_clients[MAX_CLIENTS];
static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void disconnect_client(ClientConn *cc, const char *reason)
{
    DUAL_LOG("client fd=%d disconnected (%s)", cc->fd, reason);
    close(cc->fd);
    cc->fd = -1;
    cc->rx_len = 0;
    cc->has_pending = 0;
    cc->tx_len = 0;
    cc->tx_sent = 0;
    /* No disconnect-triggered reset -- shelved for now. */
}

/* Returns 1 if a complete frame was parsed (removed from cc->rx_buf), 0
 * if more data is needed, -1 if a malformed frame was discarded (safe to
 * call again -- progress is still made). */
static int try_parse_frame(ClientConn *cc, AppOpcode *out_opcode,
                            uint8_t *out_payload, size_t *out_payload_len)
{
    uint16_t len;
    size_t total;
    uint16_t want_crc, got_crc;

    if (cc->rx_len < APP_FRAME_HEADER_BYTES) return 0;

    if (cc->rx_buf[0] != APP_FRAME_START) {
        size_t i;
        for (i = 1; i < cc->rx_len; i++) {
            if (cc->rx_buf[i] == APP_FRAME_START) break;
        }
        memmove(cc->rx_buf, cc->rx_buf + i, cc->rx_len - i);
        cc->rx_len -= i;
        return -1;
    }

    len = (uint16_t)(cc->rx_buf[2] | ((unsigned)cc->rx_buf[3] << 8));
    if (len > APP_FRAME_MAX_PAYLOAD) {
        memmove(cc->rx_buf, cc->rx_buf + 1, cc->rx_len - 1);
        cc->rx_len -= 1;
        return -1;
    }

    total = APP_FRAME_HEADER_BYTES + len + APP_FRAME_CRC_BYTES;
    if (cc->rx_len < total) return 0;

    /* CRC over OPCODE+LEN+payload -- everything except START. */
    want_crc = crc16_ccitt(cc->rx_buf + 1, (int)(1 + 2 + len));
    got_crc = (uint16_t)(cc->rx_buf[total - 2] | ((unsigned)cc->rx_buf[total - 1] << 8));

    if (want_crc != got_crc) {
        memmove(cc->rx_buf, cc->rx_buf + 1, cc->rx_len - 1);
        cc->rx_len -= 1;
        return -1;
    }

    *out_opcode = (AppOpcode)cc->rx_buf[1];
    *out_payload_len = len;
    if (len > 0) memcpy(out_payload, cc->rx_buf + APP_FRAME_HEADER_BYTES, len);

    memmove(cc->rx_buf, cc->rx_buf + total, cc->rx_len - total);
    cc->rx_len -= total;

    return 1;
}

/* Sends whatever is queued in cc->tx_buf. Non-blocking -- a partial
 * write or EAGAIN just leaves the remainder queued for next time.
 * Disconnects cc only on a real write error. */
static void try_flush_tx(ClientConn *cc)
{
    while (cc->tx_sent < cc->tx_len) {
        ssize_t n = write(cc->fd, cc->tx_buf + cc->tx_sent, cc->tx_len - cc->tx_sent);
        if (n > 0) {
            cc->tx_sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            return; /* try again once select() says writable */
        }
        disconnect_client(cc, n < 0 ? strerror(errno) : "write returned 0");
        return;
    }
}

/* Builds one frame and sends it immediately if possible; any remainder
 * stays queued for try_flush_tx() to finish later. */
static void queue_frame(ClientConn *cc, AppOpcode opcode, const void *payload, size_t payload_len)
{
    uint16_t crc;
    size_t total;

    if (cc->tx_sent < cc->tx_len) {
        /* Should not happen -- defensive log, not a crash. */
        app_log_line("fd=%d: queue_frame called with a reply still draining, dropping it", cc->fd);
        return;
    }

    cc->tx_buf[0] = (uint8_t)APP_FRAME_START;
    cc->tx_buf[1] = (uint8_t)opcode;
    cc->tx_buf[2] = (uint8_t)(payload_len & 0xFFU);
    cc->tx_buf[3] = (uint8_t)((payload_len >> 8) & 0xFFU);
    if (payload_len > 0) memcpy(cc->tx_buf + APP_FRAME_HEADER_BYTES, payload, payload_len);

    crc = crc16_ccitt(cc->tx_buf + 1, (int)(1 + 2 + payload_len));
    total = APP_FRAME_HEADER_BYTES + payload_len;
    cc->tx_buf[total]     = (uint8_t)(crc & 0xFFU);
    cc->tx_buf[total + 1] = (uint8_t)((crc >> 8) & 0xFFU);
    total += APP_FRAME_CRC_BYTES;

    cc->tx_len = total;
    cc->tx_sent = 0;

    try_flush_tx(cc);
}

static void reply_write_result(ClientConn *cc, BrokerStatus st, AppOpcode which)
{
    if (st == BROKER_OK) {
        queue_frame(cc, APP_OP_WRITE_ACK, NULL, 0);
    } else {
        uint8_t err = (st == BROKER_ERR_LINK_DOWN) ? APP_ERR_LINK_DOWN : APP_ERR_BOARD_REJECTED;
        app_log_line("write (opcode 0x%02x) failed: %s", which, broker_status_str(st));
        queue_frame(cc, APP_OP_ERROR, &err, 1);
    }
}

static void dispatch_and_reply(ClientConn *cc, Broker *broker, const RegisterMap *map)
{
    switch (cc->pending_opcode) {
    case APP_OP_TRIGGER_GEN_CONFIG: {
        TriggerGenConfig cfg;
        if (cc->pending_payload_len != sizeof(cfg)) {
            uint8_t err = APP_ERR_BAD_FRAME;
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        } else {
            memcpy(&cfg, cc->pending_payload, sizeof(cfg));
            reply_write_result(cc,
                                register_api_write_trigger_gen_config(broker, map, &cfg),
                                cc->pending_opcode);
        }
        break;
    }
    case APP_OP_MACHINE_INFO: {
        MachineInfo info;
        if (cc->pending_payload_len != sizeof(info)) {
            uint8_t err = APP_ERR_BAD_FRAME;
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        } else {
            memcpy(&info, cc->pending_payload, sizeof(info));
            reply_write_result(cc,
                                register_api_write_machine_info(broker, map, &info),
                                cc->pending_opcode);
        }
        break;
    }
    case APP_OP_RESET_SEQUENCE: {
        if (cc->pending_payload_len != 0) {
            uint8_t err = APP_ERR_BAD_FRAME;
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        } else {
            reply_write_result(cc, broker_reset_sequence(broker), cc->pending_opcode);
        }
        break;
    }
    /* Debug backdoor -- writes/reads any address directly, bypassing
     * register_api.c (see app_protocol.h). */
    case APP_OP_RAW_WRITE: {
        RawWrite rw;
        if (cc->pending_payload_len != sizeof(rw)) {
            uint8_t err = APP_ERR_BAD_FRAME;
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        } else {
            memcpy(&rw, cc->pending_payload, sizeof(rw));
            reply_write_result(cc, broker_word_write(broker, rw.addr, rw.data), cc->pending_opcode);
        }
        break;
    }
    case APP_OP_RAW_READ: {
        RawRead rr;
        if (cc->pending_payload_len != sizeof(rr)) {
            uint8_t err = APP_ERR_BAD_FRAME;
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        } else {
            RawReadReply reply;
            BrokerStatus st;
            memcpy(&rr, cc->pending_payload, sizeof(rr));
            st = broker_word_read(broker, rr.addr, &reply.data);
            if (st == BROKER_OK) {
                queue_frame(cc, APP_OP_RAW_READ_REPLY, &reply, sizeof(reply));
            } else {
                uint8_t err = (st == BROKER_ERR_LINK_DOWN) ? APP_ERR_LINK_DOWN : APP_ERR_BOARD_REJECTED;
                app_log_line("raw read (addr=0x%08x) failed: %s", rr.addr, broker_status_str(st));
                queue_frame(cc, APP_OP_ERROR, &err, 1);
            }
        }
        break;
    }
    case APP_OP_STATUS_REQUEST: {
        ErrorStatus status;
        /* Refresh syncError_Reg before reading status, so the ack
         * sequence below reacts to this poll's value, not last poll's. */
        BrokerStatus st = register_api_refresh_sync_error(broker, map);
        if (st == BROKER_OK) st = register_api_read_error_status(broker, map, &status);
        if (st == BROKER_OK) {
            /* No-op unless errorAck == 1. Can block up to ~300ms when it
             * fires -- accepted tradeoff, see register_api.c. */
            register_api_run_ack_sequence(broker, map, &status);
            queue_frame(cc, APP_OP_STATUS_REPLY, &status, sizeof(status));
        } else {
            uint8_t err = (st == BROKER_ERR_LINK_DOWN) ? APP_ERR_LINK_DOWN : APP_ERR_BOARD_REJECTED;
            app_log_line("status request failed: %s", broker_status_str(st));
            queue_frame(cc, APP_OP_ERROR, &err, 1);
        }
        break;
    }
    default: {
        uint8_t err = APP_ERR_BAD_FRAME;
        app_log_line("unknown opcode 0x%02x from fd=%d", cc->pending_opcode, cc->fd);
        queue_frame(cc, APP_OP_ERROR, &err, 1);
        break;
    }
    }

    cc->has_pending = 0;
}

int app_server_run(const char *socket_path, Broker *broker, const RegisterMap *map)
{
    int listen_fd;
    struct sockaddr_un addr;
    int i;
    int rr_next = 0; /* round-robin: which client slot to try first next */

    for (i = 0; i < MAX_CLIENTS; i++) g_clients[i].fd = -1;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    signal(SIGPIPE, SIG_IGN); /* a client dropping mid-write must not kill the broker */

    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        app_log_line("socket() failed: %s", strerror(errno));
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    unlink(socket_path); /* remove a stale socket file left by a previous run */

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        app_log_line("bind(%s) failed: %s", socket_path, strerror(errno));
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, 8) < 0) {
        app_log_line("listen() failed: %s", strerror(errno));
        close(listen_fd);
        return -1;
    }

    DUAL_LOG("broker app-layer server listening on %s", socket_path);

    while (!g_stop) {
        fd_set readfds, writefds;
        int maxfd = listen_fd;
        struct timeval tv;

        FD_ZERO(&readfds);
        FD_ZERO(&writefds);
        FD_SET(listen_fd, &readfds);

        for (i = 0; i < MAX_CLIENTS; i++) {
            if (g_clients[i].fd < 0) continue;
            FD_SET(g_clients[i].fd, &readfds);
            /* Only watch for writability while something's queued to send. */
            if (g_clients[i].tx_sent < g_clients[i].tx_len) {
                FD_SET(g_clients[i].fd, &writefds);
            }
            if (g_clients[i].fd > maxfd) maxfd = g_clients[i].fd;
        }

        tv.tv_sec = 1; /* wake periodically so g_stop is noticed promptly even with no I/O */
        tv.tv_usec = 0;

        if (select(maxfd + 1, &readfds, &writefds, NULL, &tv) < 0) {
            if (errno == EINTR) continue;
            app_log_line("select() failed: %s", strerror(errno));
            break;
        }

        if (FD_ISSET(listen_fd, &readfds)) {
            int new_fd = accept(listen_fd, NULL, NULL);
            if (new_fd < 0) {
                app_log_line("accept() failed: %s", strerror(errno));
            } else if (set_nonblocking(new_fd) < 0) {
                app_log_line("fcntl(O_NONBLOCK) failed on new client: %s", strerror(errno));
                close(new_fd);
            } else {
                int slot = -1;
                for (i = 0; i < MAX_CLIENTS; i++) {
                    if (g_clients[i].fd < 0) { slot = i; break; }
                }
                if (slot < 0) {
                    app_log_line("client rejected: MAX_CLIENTS (%d) already connected", MAX_CLIENTS);
                    close(new_fd);
                } else {
                    g_clients[slot].fd = new_fd;
                    g_clients[slot].rx_len = 0;
                    g_clients[slot].has_pending = 0;
                    g_clients[slot].tx_len = 0;
                    g_clients[slot].tx_sent = 0;
                    DUAL_LOG("client connected, fd=%d, slot=%d", new_fd, slot);
                }
            }
        }

        /* Finish any reply that didn't fit in one write() earlier. */
        for (i = 0; i < MAX_CLIENTS; i++) {
            ClientConn *cc = &g_clients[i];
            if (cc->fd >= 0 && FD_ISSET(cc->fd, &writefds)) {
                try_flush_tx(cc);
            }
        }

        for (i = 0; i < MAX_CLIENTS; i++) {
            ClientConn *cc = &g_clients[i];
            ssize_t n;

            if (cc->fd < 0 || !FD_ISSET(cc->fd, &readfds)) continue;

            n = recv(cc->fd, cc->rx_buf + cc->rx_len, sizeof(cc->rx_buf) - cc->rx_len, 0);
            if (n == 0) {
                disconnect_client(cc, "closed by peer");
                continue;
            }
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
                disconnect_client(cc, strerror(errno));
                continue;
            }
            cc->rx_len += (size_t)n;

            /* A client that pipelines requests without waiting for
             * replies only gets the newest one serviced -- v1 default. */
            for (;;) {
                AppOpcode op;
                uint8_t payload[APP_FRAME_MAX_PAYLOAD];
                size_t payload_len;
                int rc = try_parse_frame(cc, &op, payload, &payload_len);

                if (rc == 0) break;
                if (rc < 0) {
                    app_log_line("fd=%d: malformed frame, resyncing", cc->fd);
                    continue;
                }

                cc->pending_opcode = op;
                cc->pending_payload_len = payload_len;
                memcpy(cc->pending_payload, payload, payload_len);
                cc->has_pending = 1;
            }
        }

        /* Round-robin: service at most one pending request per iteration,
         * starting from rr_next, so no client can hog attention. A
         * client is only eligible once its previous reply has drained. */
        for (i = 0; i < MAX_CLIENTS; i++) {
            int idx = (rr_next + i) % MAX_CLIENTS;
            ClientConn *cc = &g_clients[idx];
            if (cc->fd >= 0 && cc->has_pending && cc->tx_sent == cc->tx_len) {
                dispatch_and_reply(cc, broker, map);
                rr_next = (idx + 1) % MAX_CLIENTS;
                break;
            }
        }
    }

    DUAL_LOG("broker app-layer server shutting down");
    for (i = 0; i < MAX_CLIENTS; i++) {
        if (g_clients[i].fd >= 0) close(g_clients[i].fd);
    }
    close(listen_fd);
    unlink(socket_path);

    return 0;
}
