/*
 * Link-layer resilience testbench for phase3's current firmware.
 *
 * Phase1 built a dedicated test suite (phase1/host/tb/tb_main.c +
 * broker_test_hooks.c) proving the wire protocol survives real corruption:
 * bad CRC, a dropped byte, a corrupted SOF, an unrecognized TYPE byte, a
 * bad address mid bulk-write, and a duplicated write. Phase3's firmware
 * changed the exact code those tests exercise (protocol.c's receive_frame()
 * idle loop now runs idle_housekeeping_tick(); main.c gained a new
 * TYPE_RESET_SEQUENCE opcode and dispatch case) -- none of this has been
 * re-tested since. See phase3_session_context.md for the full writeup.
 *
 * Deliberately does NOT touch broker.c/ftdi_serial.c/protocol.c (unlike
 * phase1, which added a send-hook to broker.c for this). Instead, the
 * corruption tests build and send raw frames directly over FtdiSerial,
 * bypassing broker.c's transact() entirely -- the same technique phase1
 * already used for its own TYPE_ERROR and idempotency tests, since
 * broker.c's real API only ever builds valid, uncorrupted frames. The
 * other tests (bad address mid bulk-write, duplicate TYPE_RESET_SEQUENCE)
 * use the real, unmodified Broker API normally.
 *
 * Run this WITHOUT the broker daemon or client_a/client_b running -- opens
 * its own direct FTDI link, same constraint as tb_pulse_catcher.c.
 */
#include <stdio.h>
#include <string.h>
#include "broker.h"
#include "protocol.h"
#include "ftdi_serial.h"

#define DEFAULT_VID       0x0403
#define DEFAULT_PID       0x6010
#define DEFAULT_INTERFACE INTERFACE_B
#define DEFAULT_BAUD      115200

/* Two plain "prog_" config fields -- pure data storage, no ack/reset/fault
 * side effects when hit with a bare WORD_WRITE (only broker_config_write()'s
 * own swRstn wrap does that, and these tests never call it). Two distinct
 * addresses keep the corruption tests and the idempotency test from
 * interfering with each other. Confirmed against config/register_map.cfg. */
#define TEST_ADDR  0x43C00028U /* PROG_DEB_COUNT */
#define TEST_ADDR2 0x43C00030U /* PROG_DIST_PROX2CAM1 */

/* Genuinely unmapped: every real address phase3 uses sits in
 * 0x4120xxxx-0x4139xxxx or 0x43C00xxx-0x43C001E8 (checked against
 * firmware/trigger_regs.h directly) -- 0xDEADBEEF is nowhere near either
 * range, and was already proven to fault cleanly on this same hardware
 * family in phase1. */
#define BAD_ADDR 0xDEADBEEFU

#define REG_START           0x43C00018U
#define REG_EXT_SOFT_RESET  0x43C00010U

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; printf("  [PASS] %s\n", msg); } \
    else      { g_fail++; printf("  [FAIL] %s\n", msg); } \
} while (0)

/* ---- raw frame helpers -- bypass broker.c/transact() entirely ---- */

static int build_word_write_frame(uint8_t *frame, uint32_t addr, uint32_t data)
{
    int n = 0;
    uint16_t crc;
    frame[n++] = SOF_BYTE0;
    frame[n++] = SOF_BYTE1;
    frame[n++] = TYPE_WORD_WRITE;
    frame[n++] = (uint8_t)(addr >> 24); frame[n++] = (uint8_t)(addr >> 16);
    frame[n++] = (uint8_t)(addr >> 8);  frame[n++] = (uint8_t)(addr);
    frame[n++] = (uint8_t)(data >> 24); frame[n++] = (uint8_t)(data >> 16);
    frame[n++] = (uint8_t)(data >> 8);  frame[n++] = (uint8_t)(data);
    crc = crc16_ccitt(frame + 2, 9); /* TYPE + addr(4) + data(4) */
    frame[n++] = (uint8_t)(crc >> 8);
    frame[n++] = (uint8_t)(crc & 0xFF);
    frame[n++] = EOF_BYTE0;
    frame[n++] = EOF_BYTE1;
    return n; /* 15 */
}

static int build_reset_sequence_frame(uint8_t *frame)
{
    int n = 0;
    uint16_t crc;
    frame[n++] = SOF_BYTE0;
    frame[n++] = SOF_BYTE1;
    frame[n++] = TYPE_RESET_SEQUENCE;
    crc = crc16_ccitt(frame + 2, 1); /* TYPE only, no payload */
    frame[n++] = (uint8_t)(crc >> 8);
    frame[n++] = (uint8_t)(crc & 0xFF);
    frame[n++] = EOF_BYTE0;
    frame[n++] = EOF_BYTE1;
    return n; /* 7 */
}

/* Reads exactly n bytes with a per-byte timeout. 0 on the first miss -- a
 * genuine "nothing came back" signal, which the corruption tests below
 * rely on to prove firmware went silent rather than just being slow. */
static int read_exact(FtdiSerial *s, uint8_t *buf, int n, int timeout_ms)
{
    int i;
    for (i = 0; i < n; i++) {
        if (ftdi_serial_read_byte(s, &buf[i], timeout_ms) != 1) return 0;
    }
    return 1;
}

static int reply_is(const uint8_t *reply, int len, uint8_t expect_type)
{
    uint16_t crc_rx, crc_calc;
    if (len < 7) return 0;
    if (!(reply[0] == SOF_BYTE0 && reply[1] == SOF_BYTE1)) return 0;
    if (reply[2] != expect_type) return 0;
    if (!(reply[len - 2] == EOF_BYTE0 && reply[len - 1] == EOF_BYTE1)) return 0;
    crc_rx = (uint16_t)(((uint16_t)reply[len - 4] << 8) | reply[len - 3]);
    crc_calc = crc16_ccitt(reply + 2, len - 6);
    return crc_rx == crc_calc;
}

/* Reads one reply of EITHER shape (7-byte WRITE_ACK/SYNC_ACK, or 8-byte
 * ERROR) by reading the fixed SOF+TYPE header first and sizing the rest
 * from TYPE -- unlike a fixed-length read_exact(), this can't leave a
 * stray unread byte behind when a corruption test gets an ERROR reply
 * where an ACK was expected, which would otherwise misalign every read
 * after it. Returns total bytes read (7 or 8), or 0 on any failure. */
static int read_any_reply(FtdiSerial *s, uint8_t *buf, int timeout_ms)
{
    int rest;
    if (!read_exact(s, buf, 3, timeout_ms)) return 0; /* SOF0 SOF1 TYPE */
    if (!(buf[0] == SOF_BYTE0 && buf[1] == SOF_BYTE1)) return 0;
    rest = (buf[2] == TYPE_ERROR) ? 5 : 4; /* ERROR: err+CRC(2)+EOF(2); else: CRC(2)+EOF(2) */
    if (!read_exact(s, buf + 3, rest, timeout_ms)) return 0;
    return 3 + rest;
}

/* ---- tests ---- */

static void test_bad_crc_rejected(Broker *b)
{
    uint8_t frame[15], reply[8];
    uint32_t before = 0, after = 0;
    int n;
    BrokerStatus st;

    printf("Test: corrupted CRC is rejected, no register write happens\n");

    st = broker_word_read(b, TEST_ADDR, &before);
    CHECK(st == BROKER_OK, "read baseline value succeeds");

    n = build_word_write_frame(frame, TEST_ADDR, before + 1);
    frame[n - 3] ^= 0x01; /* flip CRC_lo's LSB -- guaranteed mismatch */

    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "corrupted frame sent");
    CHECK(read_exact(&b->serial, reply, 8, 300), "firmware replied (didn't hang)");
    CHECK(reply_is(reply, 8, TYPE_ERROR) && reply[3] == ERR_CRC_ERROR,
          "firmware replied ERROR(CRC_ERROR)");

    st = broker_word_read(b, TEST_ADDR, &after);
    CHECK(st == BROKER_OK && after == before, "register unchanged -- corrupted write did not land");
}

static void test_dropped_byte_self_heals(Broker *b)
{
    uint8_t frame[15], reply[8];
    uint32_t val = 0x12345678U, readback;
    int n, attempt, healed = 0, replied = 0;
    BrokerStatus st;

    printf("Test: dropped byte -- firmware self-heals via host retry (no FPGA reception timeout exists, by design)\n");

    n = build_word_write_frame(frame, TEST_ADDR, val);
    memmove(frame + 3, frame + 4, (size_t)(n - 4)); /* drop one byte from the middle */
    n--;
    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "byte-dropped frame sent");

    /* No FPGA reception timeout exists by design (SESSION_CONTEXT.md Part 2)
     * -- the stall only self-heals once the host retries. Resend the full,
     * valid frame up to 3 times (matching broker.c's own retry budget)
     * until one lands cleanly, rather than assuming an exact retry count.
     * An intermediate "swallowed" attempt can legitimately get an 8-byte
     * ERROR reply back (not silence) -- read_any_reply() sizes the read
     * from the actual TYPE byte so a mismatched reply never leaves a
     * stray byte behind to misalign the next attempt. */
    n = build_word_write_frame(frame, TEST_ADDR, val);
    for (attempt = 1; attempt <= 3 && !healed; attempt++) {
        int len;
        if (ftdi_serial_write(&b->serial, frame, n) < 0) break;
        len = read_any_reply(&b->serial, reply, 400);
        if (len > 0) {
            replied = 1;
            if (reply_is(reply, len, TYPE_WRITE_ACK)) healed = 1;
        }
    }
    CHECK(healed, "self-healed within the retry budget");
    if (!healed) {
        printf("  (diagnostic: %s a reply during the retry loop, just never a matching WRITE_ACK)\n",
               replied ? "got" : "never got");
    }

    st = broker_word_read(b, TEST_ADDR, &readback);
    CHECK(st == BROKER_OK && readback == val, "value landed correctly after resync");
}

static void test_corrupted_sof_triggers_framing_error(Broker *b)
{
    uint8_t frame[15], reply[8];
    uint32_t val = 0xAAAA5555U, readback;
    int n;
    BrokerStatus st;

    printf("Test: corrupted SOF -- firmware fires FRAMING_ERROR once, then resyncs\n");

    n = build_word_write_frame(frame, TEST_ADDR, val);
    frame[0] ^= 0x01; /* corrupt first SOF byte -- guaranteed mismatch */

    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "SOF-corrupted frame sent");
    CHECK(read_exact(&b->serial, reply, 8, 300), "firmware replied");
    CHECK(reply_is(reply, 8, TYPE_ERROR) && reply[3] == ERR_FRAMING_ERROR,
          "firmware replied ERROR(FRAMING_ERROR)");

    /* Confirm resync: firmware should be idle again, not still confused. */
    st = broker_word_write(b, TEST_ADDR, val);
    CHECK(st == BROKER_OK, "next clean write succeeds -- firmware resynced correctly");

    st = broker_word_read(b, TEST_ADDR, &readback);
    CHECK(st == BROKER_OK && readback == val, "value landed correctly");
}

static void test_unknown_type_rejected(Broker *b)
{
    uint8_t frame[3], reply[8];

    printf("Test: unrecognized TYPE byte is rejected outright\n");

    frame[0] = SOF_BYTE0;
    frame[1] = SOF_BYTE1;
    frame[2] = 0xAA; /* not one of the valid TYPE codes */

    CHECK(ftdi_serial_write(&b->serial, frame, 3) >= 0, "bad-TYPE frame sent");
    CHECK(read_exact(&b->serial, reply, 8, 300), "firmware replied");
    CHECK(reply_is(reply, 8, TYPE_ERROR) && reply[3] == ERR_TYPE_ERROR,
          "firmware replied ERROR(TYPE_ERROR)");
}

static void test_axi_error_mid_bulk_write(Broker *b)
{
    uint32_t addr[CONFIG_WRITE_ENTRIES], data[CONFIG_WRITE_ENTRIES];
    uint32_t readback;
    BrokerStatus st;
    int i;

    printf("Test: bad address mid bulk-write -- AXI_ERROR, earlier entries still land\n");

    /* Same safe field repeated 40x -- the bad entry (index 20) is the only
     * one that matters; readback after just confirms entries before it
     * (0..19) actually landed, ending at data[19]. */
    for (i = 0; i < CONFIG_WRITE_ENTRIES; i++) {
        addr[i] = TEST_ADDR;
        data[i] = (uint32_t)(0x1000 + i);
    }
    addr[20] = BAD_ADDR;

    st = broker_config_write(b, addr, data);
    CHECK(st == BROKER_ERR_AXI_ERROR, "config_write reports AXI_ERROR for the bad entry");

    st = broker_word_read(b, TEST_ADDR, &readback);
    CHECK(st == BROKER_OK && readback == data[19], "entries before the fault landed correctly");

    st = broker_word_write(b, TEST_ADDR, 0);
    CHECK(st == BROKER_OK, "board still fully functional after a mid-bulk-write AXI_ERROR");
}

static void test_idempotent_word_write(Broker *b)
{
    uint8_t frame[15], ack[7];
    uint32_t val = 0x0BADC0DEU, readback;
    int n;
    BrokerStatus st;

    printf("Test: same WORD_WRITE sent twice (simulating a lost ack) -- no double-effect\n");

    n = build_word_write_frame(frame, TEST_ADDR2, val);

    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "1st send OK");
    CHECK(read_exact(&b->serial, ack, 7, 300), "1st ack arrived (read, not inspected)");

    /* Resend unconditionally regardless of what the first ack said --
     * simulates "the ack was lost, host resent." This design has no dedup,
     * so it's a genuine double execution, not a simulated one. */
    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "2nd send (duplicate) OK");
    CHECK(read_exact(&b->serial, ack, 7, 300) && reply_is(ack, 7, TYPE_WRITE_ACK),
          "2nd send acked normally");

    st = broker_word_read(b, TEST_ADDR2, &readback);
    CHECK(st == BROKER_OK && readback == val, "final value correct after 2 executions");
}

static void test_idempotent_reset_sequence(Broker *b)
{
    uint8_t frame[7], ack[7];
    uint32_t start_val = 0, reset_val = 0;
    int n;
    BrokerStatus st;

    printf("Test: TYPE_RESET_SEQUENCE sent twice in a row -- new opcode in phase3, never checked before\n");

    n = build_reset_sequence_frame(frame);

    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "1st reset-sequence send OK");
    CHECK(read_exact(&b->serial, ack, 7, 300), "1st ack arrived (read, not inspected)");

    CHECK(ftdi_serial_write(&b->serial, frame, n) >= 0, "2nd reset-sequence send (duplicate) OK");
    CHECK(read_exact(&b->serial, ack, 7, 300) && reply_is(ack, 7, TYPE_WRITE_ACK),
          "2nd send acked normally");

    st = broker_word_read(b, REG_START, &start_val);
    CHECK(st == BROKER_OK && start_val == 1, "START ends at 1 after 2 executions");

    st = broker_word_read(b, REG_EXT_SOFT_RESET, &reset_val);
    CHECK(st == BROKER_OK && reset_val == 1, "EXT_SOFT_RESET ends at 1 after 2 executions");
}

int main(void)
{
    Broker b;
    BrokerStatus st;

    printf("=== Link-layer resilience testbench (phase3 firmware) ===\n");
    printf("Run this WITHOUT the broker daemon or client_a/client_b running --\n");
    printf("opens its own direct FTDI link, same as tb_pulse_catcher.\n\n");

    st = broker_open(&b, DEFAULT_VID, DEFAULT_PID, DEFAULT_INTERFACE, DEFAULT_BAUD);
    if (st != BROKER_OK) {
        fprintf(stderr, "broker_open failed: %s -- is the board flashed and connected?\n",
                broker_status_str(st));
        return 1;
    }
    printf("broker_open OK (startup SYNC succeeded)\n\n");

    test_bad_crc_rejected(&b);
    test_dropped_byte_self_heals(&b);
    test_corrupted_sof_triggers_framing_error(&b);
    test_unknown_type_rejected(&b);
    test_axi_error_mid_bulk_write(&b);
    test_idempotent_word_write(&b);
    test_idempotent_reset_sequence(&b);

    printf("\n=== Results: %d passed, %d failed ===\n", g_pass, g_fail);

    broker_close(&b);
    return (g_fail == 0) ? 0 : 1;
}
