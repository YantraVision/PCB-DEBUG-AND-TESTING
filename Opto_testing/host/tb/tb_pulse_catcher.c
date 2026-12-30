/*
 * Automated testbench for the sticky pulse-catcher (project_1/rtl/
 * pulse_catcher.v), run against real hardware. Turns a transient pulse
 * (the ack sequence's 100ms InspectReady/goldenReady pulses, swRstn's
 * clear/set) into a sticky bit a plain register read can check --
 * real PASS/FAIL assertions instead of a human reading an ILA waveform.
 *
 * debug_pulse_catcher is test-only wiring, no register_map.cfg entry --
 * its addresses are plain constants here.
 *
 * Usage: tb_pulse_catcher [register_map.cfg path]
 */
#include <stdio.h>
#include "broker.h"
#include "register_map.h"
#include "register_api.h"

#define DEFAULT_VID         0x0403
#define DEFAULT_PID         0x6010
#define DEFAULT_INTERFACE   INTERFACE_B
#define DEFAULT_BAUD        115200
#define DEFAULT_CONFIG_PATH "config/register_map.cfg"

/* debug_pulse_catcher: ch1 = seen_zero readback, ch2 = clear (write 0xFF
 * then 0x00 to arm -- level-sensitive, see pulse_catcher.v). */
#define PULSE_CATCHER_BASE       0x41390000U
#define PULSE_CATCHER_SEEN_ZERO  (PULSE_CATCHER_BASE + 0x0U)
#define PULSE_CATCHER_CLEAR      (PULSE_CATCHER_BASE + 0x8U)

/* Bit assignments -- must match add_pulse_catcher.tcl's wiring. */
#define PC_BIT_INSPECT_READY  0U
#define PC_BIT_GOLDEN_READY   1U
#define PC_BIT_STOP_ON_ERROR  2U
#define PC_BIT_SYNC_ERROR_REG 3U
#define PC_BIT_SW_RESET       4U

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; printf("  [PASS] %s\n", msg); } \
    else      { g_fail++; printf("  [FAIL] %s\n", msg); } \
} while (0)

static BrokerStatus pulse_catcher_arm(Broker *b)
{
    BrokerStatus st = broker_word_write(b, PULSE_CATCHER_CLEAR, 0xFFU);
    if (st != BROKER_OK) return st;
    return broker_word_write(b, PULSE_CATCHER_CLEAR, 0x00U);
}

static BrokerStatus pulse_catcher_read(Broker *b, uint32_t *out)
{
    return broker_word_read(b, PULSE_CATCHER_SEEN_ZERO, out);
}

/* Every pulse-carrying field starts at its real idle value of 1, so
 * toggling to 0 is a genuine dip, not a no-op. */
static MachineInfo baseline_machine_info(void)
{
    MachineInfo info;
    info.watchdog = 0;
    info.stopOnError = 1;
    info.FeederOnOff = 0;
    info.slowSpeed = 0;
    info.syncErrorReg = 1;
    info.goldenReady = 1;
    info.InspectReady = 1;
    info.light1 = 0;
    info.light2 = 0;
    info.cam1Light = 0;
    info.cam2Light = 0;
    info.cam3Light = 0;
    return info;
}

static void test_inspect_ready_pulse(Broker *b, const RegisterMap *map)
{
    MachineInfo info = baseline_machine_info();
    BrokerStatus st;
    uint32_t seen = 0;

    printf("Test: InspectReady pulse (1 -> 0 -> 1) is caught\n");

    st = pulse_catcher_arm(b);
    CHECK(st == BROKER_OK, "pulse catcher armed");

    info.InspectReady = 0;
    st = register_api_write_machine_info(b, map, &info);
    CHECK(st == BROKER_OK, "write with InspectReady=0 succeeds");

    info.InspectReady = 1;
    st = register_api_write_machine_info(b, map, &info);
    CHECK(st == BROKER_OK, "write with InspectReady=1 succeeds");

    st = pulse_catcher_read(b, &seen);
    CHECK(st == BROKER_OK, "seen_zero read succeeds");
    CHECK((seen & (1U << PC_BIT_INSPECT_READY)) != 0, "InspectReady's dip to 0 was caught");
}

static void test_golden_ready_pulse(Broker *b, const RegisterMap *map)
{
    MachineInfo info = baseline_machine_info();
    BrokerStatus st;
    uint32_t seen = 0;

    printf("Test: goldenReady pulse (1 -> 0 -> 1) is caught\n");

    st = pulse_catcher_arm(b);
    CHECK(st == BROKER_OK, "pulse catcher armed");

    info.goldenReady = 0;
    st = register_api_write_machine_info(b, map, &info);
    CHECK(st == BROKER_OK, "write with goldenReady=0 succeeds");

    info.goldenReady = 1;
    st = register_api_write_machine_info(b, map, &info);
    CHECK(st == BROKER_OK, "write with goldenReady=1 succeeds");

    st = pulse_catcher_read(b, &seen);
    CHECK(st == BROKER_OK, "seen_zero read succeeds");
    CHECK((seen & (1U << PC_BIT_GOLDEN_READY)) != 0, "goldenReady's dip to 0 was caught");
}

static void test_stop_on_error_clear(Broker *b, const RegisterMap *map)
{
    MachineInfo info = baseline_machine_info();
    BrokerStatus st;
    uint32_t seen = 0;

    printf("Test: stopOnError clear (1 -> 0, real system never restores it) is caught\n");

    st = pulse_catcher_arm(b);
    CHECK(st == BROKER_OK, "pulse catcher armed");

    info.stopOnError = 0;
    st = register_api_write_machine_info(b, map, &info);
    CHECK(st == BROKER_OK, "write with stopOnError=0 succeeds");

    st = pulse_catcher_read(b, &seen);
    CHECK(st == BROKER_OK, "seen_zero read succeeds");
    CHECK((seen & (1U << PC_BIT_STOP_ON_ERROR)) != 0, "stopOnError's clear to 0 was caught");
}

/* Must match register_api.c's own MSTAT_BIT_SYNC_ERROR_REG -- that
 * constant is private to register_api.c, so it's re-stated here rather
 * than exposed just for this one test. */
#define TB_BIT_SYNC_ERROR_REG 4U

static void test_sync_error_reg_clear(Broker *b, const RegisterMap *map)
{
    uint32_t reg = 0, seen = 0;
    BrokerStatus st;

    printf("Test: syncError_Reg clear (1 -> 0) is caught\n");

    /* register_api_write_machine_info() no longer takes this bit from its
     * caller -- it's owned by register_api_refresh_sync_error() and
     * preserved via read-modify-write. Drive it directly here instead,
     * the same way that function does. */
    st = broker_word_read(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), &reg);
    CHECK(st == BROKER_OK, "read MACHINE_STATUS_OUT succeeds");

    reg |= (1U << TB_BIT_SYNC_ERROR_REG);
    st = broker_word_write(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), reg);
    CHECK(st == BROKER_OK, "force syncError_Reg=1 (baseline) succeeds");

    st = pulse_catcher_arm(b);
    CHECK(st == BROKER_OK, "pulse catcher armed");

    reg &= ~(1U << TB_BIT_SYNC_ERROR_REG);
    st = broker_word_write(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), reg);
    CHECK(st == BROKER_OK, "write with syncError_Reg=0 succeeds");

    st = pulse_catcher_read(b, &seen);
    CHECK(st == BROKER_OK, "seen_zero read succeeds");
    CHECK((seen & (1U << PC_BIT_SYNC_ERROR_REG)) != 0, "syncError_Reg's clear to 0 was caught");
}

static void test_swrstn_pulse(Broker *b, const RegisterMap *map)
{
    TriggerGenConfig cfg;
    BrokerStatus st;
    uint32_t seen = 0;

    printf("Test: swRstn clear/set (1 -> 0 -> 1, via register_api_write_trigger_gen_config) is caught\n");

    /* Values don't matter here -- only swRstn's own bracket does. */
    cfg.progDebounceCount = 0;
    cfg.progDirection = 0;
    cfg.progDistProx2CAM1 = 0;
    cfg.progDistProx2CAM2 = 0;
    cfg.progDistProx2CAM3 = 0;
    cfg.progDistProx2Prox = 0;
    cfg.progTolerance = 0;
    cfg.progHeightCAM1 = 0;
    cfg.progHeightCAM2 = 0;
    cfg.progHeightCAM3 = 0;
    cfg.wrIgnoreCount = 0;
    cfg.wrIgnoreCountCAM1 = 0;
    cfg.wrIgnoreCountCAM2 = 0;
    cfg.wrIgnoreCountCAM3 = 0;
    cfg.progPulseAvgNum = 0;
    cfg.progAmplMode = 0;
    cfg.progAmplFactorCAM1 = 0;
    cfg.progAmplFactorCAM2 = 0;
    cfg.progAmplFactorCAM3 = 0;
    cfg.progDistProx2Ejector = 0;
    cfg.progGaurdBand = 0;
    cfg.progSensorInvIO = 0;
    cfg.progDefaultFlapPos = 0;
    cfg.progCaptureConfig = 0;
    cfg.progIntGenProxCount = 0;
    cfg.progIntGenEncoderCount = 0;
    cfg.progIntGenDbgCtrlCount = 0;
    cfg.reset = 0;
    cfg.start = 0;
    cfg.progThresholdFlap_pos = 0;
    cfg.progThresholdFlap_neg = 0;
    cfg.internalModeEn = 0;

    st = pulse_catcher_arm(b);
    CHECK(st == BROKER_OK, "pulse catcher armed");

    st = register_api_write_trigger_gen_config(b, map, &cfg);
    CHECK(st == BROKER_OK, "trigger_gen_config write (with its swRstn wrap) succeeds");

    st = pulse_catcher_read(b, &seen);
    CHECK(st == BROKER_OK, "seen_zero read succeeds");
    CHECK((seen & (1U << PC_BIT_SW_RESET)) != 0, "swRstn's clear to 0 was caught");
}

int main(int argc, char **argv)
{
    const char *config_path = (argc > 1) ? argv[1] : DEFAULT_CONFIG_PATH;
    Broker b;
    RegisterMap map;
    BrokerStatus st;

    printf("=== Pulse catcher testbench (phase3_session_context.md section 19) ===\n");

    if (register_map_load(&map, config_path) != 0) {
        fprintf(stderr, "register_map_load failed for %s\n", config_path);
        return 1;
    }

    st = broker_open(&b, DEFAULT_VID, DEFAULT_PID, DEFAULT_INTERFACE, DEFAULT_BAUD);
    if (st != BROKER_OK) {
        fprintf(stderr, "broker_open failed: %s -- is the board flashed and connected?\n",
                broker_status_str(st));
        return 1;
    }
    printf("broker_open OK (startup SYNC succeeded)\n\n");

    test_inspect_ready_pulse(&b, &map);
    test_golden_ready_pulse(&b, &map);
    test_stop_on_error_clear(&b, &map);
    test_sync_error_reg_clear(&b, &map);
    test_swrstn_pulse(&b, &map);

    printf("\n=== Results: %d passed, %d failed ===\n", g_pass, g_fail);

    broker_close(&b);
    return (g_fail == 0) ? 0 : 1;
}
