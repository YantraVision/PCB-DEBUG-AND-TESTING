/*
 * Silence-timeout safety-reset test. Verifies firmware's
 * idle_housekeeping.c actually zeroes MachineInfo's status word and all
 * 3 camera-light registers after REG_SILENCE_TIMEOUT_THRESHOLD seconds
 * of total UART silence (phase3_session_context.md section 29).
 *
 * IMPORTANT: run this alone against the broker. Any other client
 * (client_a_config, client_b_statuspoll, a real GUI) sending anything at
 * all resets firmware's silence timer -- there is no way to isolate
 * "this test's silence" from "the whole board's UART traffic," since the
 * timer lives in firmware, one link away from every client.
 *
 * Uses the raw-read debug backdoor to see MACHINE_STATUS_OUT/CAM1_LIGHT/
 * CAM2_LIGHT/CAM3_LIGHT directly -- ErrorStatus doesn't expose these
 * fields, only the ack-sequence's derived view of them.
 *
 * Usage: tb_silence_timeout [socket_path] [config_path]
 */
#include <stdio.h>
#include <unistd.h>
#include "app_client.h"
#include "register_map.h"

#define DEFAULT_SOCKET_PATH "/tmp/triggerboard_broker.sock"
#define DEFAULT_CONFIG_PATH "config/register_map.cfg"

/* Debug-only, no register_map.cfg entry -- rarely tuned, not worth a
 * named RegisterId (phase3_session_context.md section 29). */
#define REG_SILENCE_TIMEOUT_THRESHOLD_ADDR 0x41360000U
#define TIMEOUT_MARGIN_SEC 5U /* wall-clock slack on top of the real threshold */

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; printf("  [PASS] %s\n", msg); } \
    else      { g_fail++; printf("  [FAIL] %s\n", msg); } \
} while (0)

static int read_three(int fd, const RegisterMap *map, uint32_t *cam1, uint32_t *cam2, uint32_t *cam3)
{
    uint8_t app_err = 0;
    AppClientStatus st1 = app_client_raw_read(fd, register_map_get(map, REGID_CAM1_LIGHT), cam1, &app_err);
    AppClientStatus st2 = app_client_raw_read(fd, register_map_get(map, REGID_CAM2_LIGHT), cam2, &app_err);
    AppClientStatus st3 = app_client_raw_read(fd, register_map_get(map, REGID_CAM3_LIGHT), cam3, &app_err);
    return (st1 == APP_CLIENT_OK && st2 == APP_CLIENT_OK && st3 == APP_CLIENT_OK);
}

int main(int argc, char **argv)
{
    const char *socket_path = (argc > 1) ? argv[1] : DEFAULT_SOCKET_PATH;
    const char *config_path = (argc > 2) ? argv[2] : DEFAULT_CONFIG_PATH;
    RegisterMap map;
    int fd;
    MachineInfo info;
    AppClientStatus cst;
    uint8_t app_err = 0;
    uint32_t threshold_sec = 0;
    uint32_t status_out = 0, cam1 = 0, cam2 = 0, cam3 = 0;

    printf("=== Silence-timeout safety-reset test ===\n");
    printf("Run this alone -- any other client's traffic resets firmware's silence timer.\n\n");

    if (register_map_load(&map, config_path) != 0) {
        fprintf(stderr, "register_map_load failed for %s\n", config_path);
        return 1;
    }

    fd = app_client_connect(socket_path);
    if (fd < 0) {
        fprintf(stderr, "cannot connect to %s\n", socket_path);
        return 1;
    }

    /* Known non-zero baseline -- if this were already all-zero, a later
     * "it's zero" read wouldn't prove the reset actually fired. */
    info.watchdog = 1; info.stopOnError = 1; info.FeederOnOff = 1;
    info.slowSpeed = 1; info.syncErrorReg = 0; /* owned elsewhere, left alone */
    info.goldenReady = 1; info.InspectReady = 1;
    info.light1 = 1; info.light2 = 1;
    info.cam1Light = 0x11; info.cam2Light = 0x22; info.cam3Light = 0x33;
    cst = app_client_write_machine_info(fd, &info, &app_err);
    CHECK(cst == APP_CLIENT_OK, "baseline MachineInfo write succeeds");

    cst = app_client_raw_read(fd, register_map_get(&map, REGID_MACHINE_STATUS_OUT), &status_out, &app_err);
    CHECK(cst == APP_CLIENT_OK, "baseline MACHINE_STATUS_OUT read succeeds");
    CHECK(status_out != 0, "baseline MACHINE_STATUS_OUT is genuinely non-zero");

    CHECK(read_three(fd, &map, &cam1, &cam2, &cam3), "baseline cam-light reads succeed");
    CHECK(cam1 != 0 && cam2 != 0 && cam3 != 0, "baseline cam lights are genuinely non-zero");

    cst = app_client_raw_read(fd, REG_SILENCE_TIMEOUT_THRESHOLD_ADDR, &threshold_sec, &app_err);
    CHECK(cst == APP_CLIENT_OK, "silence-timeout threshold read succeeds");
    printf("  threshold = %u s -- sleeping %u s in total silence, sending nothing\n",
           threshold_sec, threshold_sec + TIMEOUT_MARGIN_SEC);

    /* The reads above are themselves activity -- the timer starts
     * counting down from here, the last thing this test sends before
     * going silent. */
    sleep(threshold_sec + TIMEOUT_MARGIN_SEC);

    cst = app_client_raw_read(fd, register_map_get(&map, REGID_MACHINE_STATUS_OUT), &status_out, &app_err);
    CHECK(cst == APP_CLIENT_OK, "post-timeout MACHINE_STATUS_OUT read succeeds");
    CHECK(status_out == 0, "MACHINE_STATUS_OUT was zeroed by the safety reset");

    CHECK(read_three(fd, &map, &cam1, &cam2, &cam3), "post-timeout cam-light reads succeed");
    CHECK(cam1 == 0 && cam2 == 0 && cam3 == 0, "all 3 cam-light registers were zeroed by the safety reset");

    printf("\n=== Results: %d passed, %d failed ===\n", g_pass, g_fail);

    app_client_close(fd);
    return (g_fail == 0) ? 0 : 1;
}
