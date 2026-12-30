#include "broker.h"
#include "log.h"
#include "debug_config.h"
#include <string.h>
#include <stdio.h>

#if LINK_DEBUG_LOG
#define LINK_LOG_DEBUG(...) app_log_line("[LINK] " __VA_ARGS__)
#else
#define LINK_LOG_DEBUG(...) do {} while (0)
#endif

#define REPLY_START_TIMEOUT_MS 300 /* wait for a reply to start at all */
#define BYTE_TIMEOUT_MS         100 /* gap allowed between bytes once it has */

typedef struct {
    uint8_t type;
    uint8_t payload[MAX_PAYLOAD_BYTES];
    int plen;
    uint8_t err_code; /* valid only if type == TYPE_ERROR */
} ReplyFrame;

static uint16_t payload_len_for_reply_type(uint8_t type)
{
    switch (type) {
        case TYPE_WRITE_ACK: return 0;
        case TYPE_READ_DATA: return 4;
        case TYPE_SYNC_ACK:  return 0;
        case TYPE_ERROR:     return 1;
        default:             return 0xFFFF; /* not a recognized reply TYPE */
    }
}

static void send_frame(Broker *b, uint8_t type, const uint8_t *payload, int plen)
{
    uint8_t buf[8 + MAX_PAYLOAD_BYTES];
    int n = 0;
    uint16_t crc;

    buf[n++] = SOF_BYTE0;
    buf[n++] = SOF_BYTE1;
    buf[n++] = type;
    if (plen > 0) {
        memcpy(buf + n, payload, (size_t)plen);
        n += plen;
    }

    /* CRC over TYPE+payload only, matching the firmware exactly. */
    crc = crc16_ccitt(buf + 2, 1 + plen);

    buf[n++] = (uint8_t)(crc >> 8);
    buf[n++] = (uint8_t)(crc & 0xFF);
    buf[n++] = EOF_BYTE0;
    buf[n++] = EOF_BYTE1;

    ftdi_serial_write(&b->serial, buf, n);
}

static BrokerStatus recv_frame(Broker *b, ReplyFrame *r)
{
    uint8_t b0, b1, type, crc_hi, crc_lo, e0, e1;
    uint16_t plen, crc_rx, crc_calc;
    int i, got;

    got = ftdi_serial_read_byte(&b->serial, &b0, REPLY_START_TIMEOUT_MS);
    if (got < 0) return BROKER_ERR_LINK_DOWN;
    if (got == 0) return BROKER_ERR_TIMEOUT;

    got = ftdi_serial_read_byte(&b->serial, &b1, BYTE_TIMEOUT_MS);
    if (got < 0) return BROKER_ERR_LINK_DOWN;
    if (got == 0) return BROKER_ERR_FRAME;

    if (!(b0 == SOF_BYTE0 && b1 == SOF_BYTE1)) return BROKER_ERR_FRAME;

    got = ftdi_serial_read_byte(&b->serial, &type, BYTE_TIMEOUT_MS);
    if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;

    plen = payload_len_for_reply_type(type);
    if (plen == 0xFFFF) return BROKER_ERR_FRAME;

    for (i = 0; i < (int)plen; i++) {
        got = ftdi_serial_read_byte(&b->serial, &r->payload[i], BYTE_TIMEOUT_MS);
        if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;
    }

    got = ftdi_serial_read_byte(&b->serial, &crc_hi, BYTE_TIMEOUT_MS);
    if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;
    got = ftdi_serial_read_byte(&b->serial, &crc_lo, BYTE_TIMEOUT_MS);
    if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;
    crc_rx = (uint16_t)(((uint16_t)crc_hi << 8) | crc_lo);

    got = ftdi_serial_read_byte(&b->serial, &e0, BYTE_TIMEOUT_MS);
    if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;
    got = ftdi_serial_read_byte(&b->serial, &e1, BYTE_TIMEOUT_MS);
    if (got <= 0) return got < 0 ? BROKER_ERR_LINK_DOWN : BROKER_ERR_FRAME;

    {
        uint8_t tmp[1 + MAX_PAYLOAD_BYTES];
        tmp[0] = type;
        if (plen > 0) memcpy(tmp + 1, r->payload, plen);
        crc_calc = crc16_ccitt(tmp, 1 + plen);
    }

    /* Same priority as the firmware: CRC checked before EOF placement. */
    if (crc_rx != crc_calc) return BROKER_ERR_CRC;
    if (e0 != EOF_BYTE0 || e1 != EOF_BYTE1) return BROKER_ERR_FRAME;

    r->type = type;
    r->plen = (int)plen;
    if (type == TYPE_ERROR) r->err_code = r->payload[0];

    return BROKER_OK;
}

#if LINK_DEBUG_LOG
/* Only called from inside LINK_LOG_DEBUG(...), so only compiled in when
 * that's enabled -- otherwise unused (-Wunused-function). */
static const char *type_name(uint8_t type)
{
    switch (type) {
        case TYPE_WORD_WRITE:     return "WORD_WRITE";
        case TYPE_WORD_READ:      return "WORD_READ";
        case TYPE_CONFIG_WRITE:   return "CONFIG_WRITE";
        case TYPE_RESET_SEQUENCE: return "RESET_SEQUENCE";
        case TYPE_SYNC:           return "SYNC";
        default:                  return "UNKNOWN";
    }
}
#endif

static BrokerStatus do_sync(Broker *b)
{
    ReplyFrame r;
    BrokerStatus st;
    int attempt;

    for (attempt = 0; attempt < 3; attempt++) {
        ftdi_serial_purge(&b->serial);
        send_frame(b, TYPE_SYNC, NULL, 0);
        st = recv_frame(b, &r);
        if (st == BROKER_OK && r.type == TYPE_SYNC_ACK) {
            b->sync_count++;
            LINK_LOG_DEBUG("SYNC succeeded (attempt %d/3, sync_count=%u)", attempt + 1, b->sync_count);
            return BROKER_OK;
        }
        /* An unplugged/dead USB device isn't retry-worthy -- surface it
         * immediately instead of burning the remaining attempts. */
        if (st == BROKER_ERR_LINK_DOWN) {
            LINK_LOG_DEBUG("SYNC attempt %d/3: LINK_DOWN, giving up immediately", attempt + 1);
            return BROKER_ERR_LINK_DOWN;
        }
        LINK_LOG_DEBUG("SYNC attempt %d/3 failed: %s", attempt + 1, broker_status_str(st));
    }
    LINK_LOG_DEBUG("SYNC exhausted all 3 attempts -> TIMEOUT");
    return BROKER_ERR_TIMEOUT;
}

/* Closes and reopens the FTDI device with the same params broker_open()
 * was originally called with, then re-runs SYNC ("whenever the FTDI
 * device is opened or reopened", per the original design) -- the
 * mid-session recovery path for a LINK_DOWN, not just a startup step. */
static BrokerStatus attempt_reconnect(Broker *b)
{
    ftdi_serial_close(&b->serial);
    if (ftdi_serial_open(&b->serial, b->vid, b->pid, b->interface, b->baud) < 0) {
        return BROKER_ERR_LINK_DOWN; /* device still not present */
    }
    return do_sync(b);
}

/* Core request/reply cycle with retries:
 *   - checksum failures (ours, firmware's CRC/EOF errors) -> one 3-attempt bucket
 *   - timeouts -> a separate 3-attempt budget
 *   - SOF-mismatch -> immediate SYNC (uncounted), then retry, capped so a
 *     dead link can't loop forever
 *   - TYPE_ERROR/AXI_ERROR -> flagged immediately, never retried
 *   - budget exhausted -> SYNC once, one fresh attempt, then fail for real */
static BrokerStatus transact_impl(Broker *b, uint8_t req_type, const uint8_t *payload, int plen,
                                   uint8_t expected_reply_type, ReplyFrame *out)
{
    int checksum_budget = 3;
    int timeout_budget = 3;
    int sof_sync_budget = 3; /* defensive cap, not tied to a retry bucket above */
    int synced_after_exhaustion = 0;

    for (;;) {
        BrokerStatus st;
        int is_timeout_class = 0;
        int is_checksum_class = 0;

        /* Purge before every attempt -- without this, a late (not lost)
         * reply could be misread as the retry's own answer later. */
        ftdi_serial_purge(&b->serial);
        send_frame(b, req_type, payload, plen);
        st = recv_frame(b, out);

        if (st == BROKER_OK) {
            if (out->type == expected_reply_type) return BROKER_OK;

            if (out->type == TYPE_ERROR) {
                switch (out->err_code) {
                    case ERR_CRC_ERROR: /* fall through -- shares the checksum bucket */
                    case ERR_EOF_ERROR:
                        is_checksum_class = 1;
                        break;
                    case ERR_FRAMING_ERROR: {
                        /* Immediate SYNC, uncounted against normal budgets. */
                        BrokerStatus sync_st;
                        if (--sof_sync_budget <= 0) return BROKER_ERR_FRAMING_ERROR;
                        sync_st = do_sync(b);
                        if (sync_st == BROKER_ERR_LINK_DOWN) return BROKER_ERR_LINK_DOWN;
                        continue;
                    }
                    case ERR_TYPE_ERROR: return BROKER_ERR_TYPE_ERROR;
                    case ERR_AXI_ERROR:  return BROKER_ERR_AXI_ERROR;
                    default:             return BROKER_ERR_TYPE_MISMATCH;
                }
            } else {
                return BROKER_ERR_TYPE_MISMATCH;
            }
        } else if (st == BROKER_ERR_LINK_DOWN) {
            return BROKER_ERR_LINK_DOWN;
        } else if (st == BROKER_ERR_TIMEOUT) {
            is_timeout_class = 1;
        } else {
            /* CRC or bad SOF/EOF on the reply -- both share the checksum bucket. */
            is_checksum_class = 1;
        }

        if (is_timeout_class) {
            b->timeout_retries++;
            LINK_LOG_DEBUG("%s: timeout retry (budget %d left, total timeout_retries=%u)",
                            type_name(req_type), timeout_budget - 1, b->timeout_retries);
            if (--timeout_budget > 0) continue;
        } else if (is_checksum_class) {
            b->checksum_retries++;
            LINK_LOG_DEBUG("%s: checksum-class retry (budget %d left, total checksum_retries=%u)",
                            type_name(req_type), checksum_budget - 1, b->checksum_retries);
            if (--checksum_budget > 0) continue;
        }

        if (!synced_after_exhaustion) {
            BrokerStatus sync_st;
            synced_after_exhaustion = 1;
            LINK_LOG_DEBUG("%s: retry budget exhausted, triggering SYNC (trigger 2)", type_name(req_type));
            sync_st = do_sync(b);
            if (sync_st == BROKER_OK) {
                checksum_budget = 3;
                timeout_budget = 3;
                continue;
            }
            if (sync_st == BROKER_ERR_LINK_DOWN) return BROKER_ERR_LINK_DOWN;
        }
        return is_timeout_class ? BROKER_ERR_TIMEOUT : BROKER_ERR_CRC;
    }
}

/* Thin logging wrapper -- one summary log line per call, regardless of
 * which of transact_impl()'s return points fired. Also the mid-session
 * LINK_DOWN recovery point: on a dead link, try reconnecting once and
 * give the original request one fresh attempt before really failing --
 * every caller (broker_word_write/read/config_write/reset_sequence) goes
 * through here, so this covers all of them without touching any of them. */
static BrokerStatus transact(Broker *b, uint8_t req_type, const uint8_t *payload, int plen,
                              uint8_t expected_reply_type, ReplyFrame *out)
{
    BrokerStatus st;

    /* A previous request's failed reconnect already left the device
     * closed (b->serial.ctx is NULL) -- try again now, before touching
     * the wire at all, rather than let transact_impl() burn its whole
     * retry budget on a link we already know is down. */
    if (!b->serial.ctx) {
        LINK_LOG_DEBUG("%s: link already down, reconnecting before trying", type_name(req_type));
        if (attempt_reconnect(b) != BROKER_OK) {
            return BROKER_ERR_LINK_DOWN;
        }
    }

    st = transact_impl(b, req_type, payload, plen, expected_reply_type, out);

    if (st == BROKER_ERR_LINK_DOWN) {
        LINK_LOG_DEBUG("%s: LINK_DOWN, attempting reconnect", type_name(req_type));
        if (attempt_reconnect(b) == BROKER_OK) {
            LINK_LOG_DEBUG("%s: reconnect succeeded, retrying original request", type_name(req_type));
            st = transact_impl(b, req_type, payload, plen, expected_reply_type, out);
        }
    }

#if LINK_DEBUG_LOG
    if (req_type == TYPE_WORD_WRITE && plen >= 8) {
        uint32_t addr = ((uint32_t)payload[0] << 24) | ((uint32_t)payload[1] << 16) |
                        ((uint32_t)payload[2] << 8)  |  (uint32_t)payload[3];
        uint32_t data = ((uint32_t)payload[4] << 24) | ((uint32_t)payload[5] << 16) |
                        ((uint32_t)payload[6] << 8)  |  (uint32_t)payload[7];
        LINK_LOG_DEBUG("%s addr=0x%08X data=0x%08X -> %s", type_name(req_type), addr, data, broker_status_str(st));
    } else if (req_type == TYPE_WORD_READ && plen >= 4) {
        uint32_t addr = ((uint32_t)payload[0] << 24) | ((uint32_t)payload[1] << 16) |
                        ((uint32_t)payload[2] << 8)  |  (uint32_t)payload[3];
        if (st == BROKER_OK) {
            uint32_t data = ((uint32_t)out->payload[0] << 24) | ((uint32_t)out->payload[1] << 16) |
                            ((uint32_t)out->payload[2] << 8)  |  (uint32_t)out->payload[3];
            LINK_LOG_DEBUG("%s addr=0x%08X -> %s data=0x%08X", type_name(req_type), addr, broker_status_str(st), data);
        } else {
            LINK_LOG_DEBUG("%s addr=0x%08X -> %s", type_name(req_type), addr, broker_status_str(st));
        }
    } else if (req_type == TYPE_CONFIG_WRITE) {
        LINK_LOG_DEBUG("%s (%d entries) -> %s", type_name(req_type), CONFIG_WRITE_ENTRIES, broker_status_str(st));
    } else {
        LINK_LOG_DEBUG("%s -> %s", type_name(req_type), broker_status_str(st));
    }
#endif

    return st;
}

BrokerStatus broker_open(Broker *b, int vid, int pid, enum ftdi_interface interface, int baud)
{
    memset(b, 0, sizeof(*b));
    b->vid = vid;
    b->pid = pid;
    b->interface = interface;
    b->baud = baud;
    if (ftdi_serial_open(&b->serial, vid, pid, interface, baud) < 0) {
        return BROKER_ERR_LINK_DOWN;
    }
    /* SYNC's startup trigger runs automatically inside open() -- not a
     * separate call a client ever makes. */
    return do_sync(b);
}

void broker_close(Broker *b)
{
    ftdi_serial_close(&b->serial);
}

BrokerStatus broker_word_write(Broker *b, uint32_t addr, uint32_t data)
{
    uint8_t payload[8];
    ReplyFrame r;

    payload[0] = (uint8_t)(addr >> 24); payload[1] = (uint8_t)(addr >> 16);
    payload[2] = (uint8_t)(addr >> 8);  payload[3] = (uint8_t)(addr);
    payload[4] = (uint8_t)(data >> 24); payload[5] = (uint8_t)(data >> 16);
    payload[6] = (uint8_t)(data >> 8);  payload[7] = (uint8_t)(data);

    return transact(b, TYPE_WORD_WRITE, payload, 8, TYPE_WRITE_ACK, &r);
}

BrokerStatus broker_word_read(Broker *b, uint32_t addr, uint32_t *out_data)
{
    uint8_t payload[4];
    ReplyFrame r;
    BrokerStatus st;

    payload[0] = (uint8_t)(addr >> 24); payload[1] = (uint8_t)(addr >> 16);
    payload[2] = (uint8_t)(addr >> 8);  payload[3] = (uint8_t)(addr);

    st = transact(b, TYPE_WORD_READ, payload, 4, TYPE_READ_DATA, &r);
    if (st == BROKER_OK) {
        *out_data = ((uint32_t)r.payload[0] << 24) | ((uint32_t)r.payload[1] << 16) |
                    ((uint32_t)r.payload[2] << 8)  |  (uint32_t)r.payload[3];
    }
    return st;
}

BrokerStatus broker_reset_sequence(Broker *b)
{
    ReplyFrame r;
    return transact(b, TYPE_RESET_SEQUENCE, NULL, 0, TYPE_WRITE_ACK, &r);
}

BrokerStatus broker_config_write(Broker *b, const uint32_t addr[CONFIG_WRITE_ENTRIES],
                                             const uint32_t data[CONFIG_WRITE_ENTRIES])
{
    uint8_t payload[CONFIG_WRITE_ENTRIES * 8];
    ReplyFrame r;
    int i;

    for (i = 0; i < CONFIG_WRITE_ENTRIES; i++) {
        int o = i * 8;
        payload[o+0] = (uint8_t)(addr[i] >> 24); payload[o+1] = (uint8_t)(addr[i] >> 16);
        payload[o+2] = (uint8_t)(addr[i] >> 8);  payload[o+3] = (uint8_t)(addr[i]);
        payload[o+4] = (uint8_t)(data[i] >> 24); payload[o+5] = (uint8_t)(data[i] >> 16);
        payload[o+6] = (uint8_t)(data[i] >> 8);  payload[o+7] = (uint8_t)(data[i]);
    }

    return transact(b, TYPE_CONFIG_WRITE, payload, CONFIG_WRITE_ENTRIES * 8, TYPE_WRITE_ACK, &r);
}

const char *broker_status_str(BrokerStatus st)
{
    switch (st) {
        case BROKER_OK:                return "OK";
        case BROKER_ERR_TIMEOUT:       return "TIMEOUT";
        case BROKER_ERR_CRC:           return "CRC";
        case BROKER_ERR_FRAME:         return "FRAME";
        case BROKER_ERR_TYPE_MISMATCH: return "TYPE_MISMATCH";
        case BROKER_ERR_LINK_DOWN:     return "LINK_DOWN";
        case BROKER_ERR_TYPE_ERROR:    return "TYPE_ERROR (firmware rejected TYPE)";
        case BROKER_ERR_FRAMING_ERROR: return "FRAMING_ERROR (firmware)";
        case BROKER_ERR_AXI_ERROR:     return "AXI_ERROR (bad address)";
        default:                       return "UNKNOWN";
    }
}
