/*
 * Client B -- "status-poll" test client. Asks for status on a fixed
 * cadence and prints what comes back. The ack sequence itself (clear
 * stopOnError, pulse InspectReady/goldenReady, reset on syncError_Reg)
 * lives in the broker (register_api_run_ack_sequence()), not here -- this
 * is a pure poller.
 *
 * Meant to run at the same time as client_a_config (Client A), against a
 * real, running triggerboard_broker connected to real hardware.
 *
 * Optional fault injection: pass sysagg/agg1 values (hex) to write the
 * stimulus GPIOs through the broker's raw-write backdoor before starting
 * the poll loop. With no args, behavior is unchanged -- a pure poller.
 *
 * Optional fault-scenario cycling ("cycle"): steps through every
 * distinct fault bit one at a time (inject, read back via APP_OP_RAW_READ
 * to confirm the write stuck, poll so the broker's ack sequence actually
 * reacts, settle, clear), covering the whole fault -> syncError_Reg ->
 * ack-sequence -> reset flow for each, once, then falls into plain
 * polling. "cycle-forever" repeats that same sweep forever instead --
 * combined with client_a_config's InspectReady/goldenReady always held
 * at 1, running both continuously exercises every register-level
 * sequence (config write, MachineInfo write, ack pulses, fault ->
 * syncError_Reg -> reset) on a repeating loop, so an ILA trigger can be
 * armed at any time and will fire within a few seconds -- no manual
 * per-sequence setup needed.
 *
 * Usage: client_b_statuspoll [socket_path] [sysagg_hex | cycle | cycle-forever] [agg1_hex]
 * Examples:
 *   client_b_statuspoll                        -- pure poll, no injection
 *   client_b_statuspoll /tmp/x.sock 0x10       -- inject flap=1, then poll
 *   client_b_statuspoll /tmp/x.sock 0 0x100    -- inject tooClose=1, then poll
 *   client_b_statuspoll /tmp/x.sock cycle      -- cycle every fault scenario once, then poll
 *   client_b_statuspoll /tmp/x.sock cycle-forever -- repeat that sweep forever
 */
/* Needed before any system header -- glibc hides usleep()/useconds_t
 * under -std=c99 without this. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "app_client.h"

#define DEFAULT_SOCKET_PATH "/tmp/triggerboard_broker.sock"
#define POLL_INTERVAL_MS 500

/* Stimulus GPIOs -- test-only, not in register_map.cfg. */
#define STIM_SYSAGG_ADDR 0x41370000U /* bit0=sync_error, bit1=sync_error_ovp, bit4=flap */
#define STIM_AGG1_ADDR   0x41380000U /* bit8=tooClose */
#define ARM_DELAY_SEC 5U /* time to arm the ILA trigger before writing */

static void sleep_ms(int ms)
{
    usleep((useconds_t)ms * 1000);
}

/* Only called when the caller asked for injection (argc > 2). */
static void inject_fault(int fd, uint32_t sysagg_value, uint32_t agg1_value)
{
    AppClientStatus st;
    uint8_t app_err = 0;
    unsigned i;

    printf("Will write debug_stim_sysagg=0x%08X, debug_stim_agg1=0x%08X\n",
           sysagg_value, agg1_value);
    printf("Arm your ILA trigger now (e.g. probe31 bit4 falling edge for "
           "syncError_Reg, or probe0/probe1 for the reset burst).\n");
    for (i = ARM_DELAY_SEC; i > 0; i--) {
        printf("  writing stimulus in %u...\n", i);
        fflush(stdout);
        sleep(1);
    }

    st = app_client_raw_write(fd, STIM_SYSAGG_ADDR, sysagg_value, &app_err);
    printf("debug_stim_sysagg write: %s%s\n", app_client_status_str(st),
           (st == APP_CLIENT_ERR_BOARD) ? app_client_err_str(app_err) : "");

    st = app_client_raw_write(fd, STIM_AGG1_ADDR, agg1_value, &app_err);
    printf("debug_stim_agg1 write: %s%s\n", app_client_status_str(st),
           (st == APP_CLIENT_ERR_BOARD) ? app_client_err_str(app_err) : "");

    printf("Stimulus written -- the next status poll below will let "
           "firmware notice it and the ack sequence react for real.\n\n");
}

#define SCENARIO_SETTLE_SEC 3U /* pause between scenarios -- just enough
                                 * structure for a condition-triggered ILA
                                 * capture to register before the next one */

typedef struct {
    const char *name;
    uint32_t sysagg_value;
    uint32_t agg1_value;
} FaultScenario;

/* One entry per bit register_api_refresh_sync_error()'s OR condition
 * checks -- cycling through all of them one at a time exercises the
 * whole fault -> syncError_Reg -> ack-sequence -> reset flow for each. */
static const FaultScenario FAULT_SCENARIOS[] = {
    { "sync_error",     0x1U,  0x0U   },
    { "sync_error_ovp", 0x2U,  0x0U   },
    { "flap",           0x10U, 0x0U   },
    { "tooClose",       0x0U,  0x100U },
};
#define NUM_FAULT_SCENARIOS (sizeof(FAULT_SCENARIOS) / sizeof(FAULT_SCENARIOS[0]))

/* Injects each scenario, then polls -- the poll is what actually makes
 * the broker notice the stimulus and run the ack sequence; the
 * stimulus alone does nothing until something asks for status. Clears
 * back to baseline after each so scenarios don't layer on each other. */
static void cycle_fault_scenarios(int fd)
{
    unsigned s;

    for (s = 0; s < NUM_FAULT_SCENARIOS; s++) {
        const FaultScenario *sc = &FAULT_SCENARIOS[s];
        ErrorStatus status;
        AppClientStatus st;
        uint8_t app_err = 0;

        printf("=== Scenario %u/%u: %s (sysagg=0x%08X agg1=0x%08X) ===\n",
               s + 1, (unsigned)NUM_FAULT_SCENARIOS, sc->name, sc->sysagg_value, sc->agg1_value);

        app_client_raw_write(fd, STIM_SYSAGG_ADDR, sc->sysagg_value, &app_err);
        app_client_raw_write(fd, STIM_AGG1_ADDR, sc->agg1_value, &app_err);

        /* Read back what was just written -- exercises APP_OP_RAW_READ for
         * real (not just a token call) and catches a write that silently
         * didn't stick. */
        {
            uint32_t sysagg_rb = 0, agg1_rb = 0;
            app_client_raw_read(fd, STIM_SYSAGG_ADDR, &sysagg_rb, &app_err);
            app_client_raw_read(fd, STIM_AGG1_ADDR, &agg1_rb, &app_err);
            printf("  readback: sysagg=0x%08X agg1=0x%08X %s\n", sysagg_rb, agg1_rb,
                   (sysagg_rb == sc->sysagg_value && agg1_rb == sc->agg1_value) ? "OK" : "MISMATCH");
        }

        st = app_client_read_error_status(fd, &status, &app_err);
        if (st == APP_CLIENT_OK) {
            printf("  poll: flap=%d syncError=%d syncErrorOvp=%d tooClose=%d errorAck=%d\n",
                   status.flap, status.syncError, status.syncErrorOvp, status.tooClose, status.errorAck);
        } else {
            printf("  poll failed: %s\n", app_client_status_str(st));
        }

        sleep(SCENARIO_SETTLE_SEC);

        app_client_raw_write(fd, STIM_SYSAGG_ADDR, 0, &app_err);
        app_client_raw_write(fd, STIM_AGG1_ADDR, 0, &app_err);
        sleep(1);
    }
    printf("=== All %u scenarios cycled -- falling into the normal poll loop ===\n\n",
           (unsigned)NUM_FAULT_SCENARIOS);
}

/* Repeats cycle_fault_scenarios() forever instead of falling into plain
 * polling after one sweep -- for continuous ILA verification, not a
 * different scenario set. Never returns. */
static void cycle_fault_scenarios_forever(int fd)
{
    for (;;) {
        cycle_fault_scenarios(fd);
    }
}

int main(int argc, char **argv)
{
    const char *socket_path = (argc > 1) ? argv[1] : DEFAULT_SOCKET_PATH;
    int fd;
    unsigned iteration = 0;

    fd = app_client_connect(socket_path);
    if (fd < 0) {
        fprintf(stderr, "client_b_statuspoll: cannot connect to %s\n", socket_path);
        return 1;
    }
    printf("client_b_statuspoll: connected to %s\n", socket_path);

    /* Fault injection is opt-in -- only runs if a second arg was passed. */
    if (argc > 2) {
        if (strcmp(argv[2], "cycle") == 0) {
            cycle_fault_scenarios(fd);
        } else if (strcmp(argv[2], "cycle-forever") == 0) {
            cycle_fault_scenarios_forever(fd); /* never returns */
        } else {
            uint32_t sysagg_value = (uint32_t)strtoul(argv[2], NULL, 0);
            uint32_t agg1_value = (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 0) : 0U;
            inject_fault(fd, sysagg_value, agg1_value);
        }
    }

    for (;;) {
        ErrorStatus status;
        AppClientStatus st;
        uint8_t app_err = 0;

        iteration++;
        st = app_client_read_error_status(fd, &status, &app_err);

        if (st != APP_CLIENT_OK) {
            printf("[B #%u] StatusRequest: %s%s\n", iteration, app_client_status_str(st),
                   (st == APP_CLIENT_ERR_BOARD) ? app_client_err_str(app_err) : "");
            sleep_ms(POLL_INTERVAL_MS);
            continue;
        }

        printf("[B #%u] status: feeder=%d transport=%d machine=%d flap=%d "
               "syncError=%d syncErrorOvp=%d tooClose=%d errorAck=%d eStop=%d "
               "speed=%d carton_space=%d\n",
               iteration, status.feeder, status.transport, status.machine, status.flap,
               status.syncError, status.syncErrorOvp, status.tooClose, status.errorAck,
               status.eStop, status.speed, status.carton_space);

        fflush(stdout);
        sleep_ms(POLL_INTERVAL_MS);
    }
}
