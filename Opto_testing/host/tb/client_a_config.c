/*
 * Client A -- "config/control" test client. Sends TriggerGenConfig and
 * MachineInfo writes occasionally, not a tight poll loop. Meant to run
 * at the same time as client_b_statuspoll (Client B), against a real,
 * running triggerboard_broker connected to real hardware.
 *
 * Usage: client_a_config [socket_path]
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "app_client.h"

#define DEFAULT_SOCKET_PATH "/tmp/triggerboard_broker.sock"
#define REFRESH_INTERVAL_SEC 3 /* occasional, not continuous -- deliberately
                                 * different cadence from Client B's ~500ms poll */

/* Plain "normal running" values, not probe/stress patterns --
 * reset=0/start=1 means running, not held in reset. */
static void fill_baseline_trigger_gen_config(TriggerGenConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->progDebounceCount     = 100;
    cfg->progDirection         = 0;
    cfg->progDistProx2CAM1     = 500;
    cfg->progDistProx2CAM2     = 600;
    cfg->progDistProx2CAM3     = 700;
    cfg->progDistProx2Prox     = 200;
    cfg->progTolerance         = 50;
    cfg->progHeightCAM1        = 300;
    cfg->progHeightCAM2        = 300;
    cfg->progHeightCAM3        = 300;
    cfg->wrIgnoreCount         = 5;
    cfg->wrIgnoreCountCAM1     = 5;
    cfg->wrIgnoreCountCAM2     = 5;
    cfg->wrIgnoreCountCAM3     = 5;
    cfg->progPulseAvgNum       = 4;
    cfg->progAmplMode          = 0; /* confirmed inert, section 3.1 */
    cfg->progAmplFactorCAM1    = 0; /* confirmed inert */
    cfg->progAmplFactorCAM2    = 0;
    cfg->progAmplFactorCAM3    = 0;
    cfg->progDistProx2Ejector  = 400;
    cfg->progGaurdBand         = 20;
    cfg->progSensorInvIO       = 0;
    cfg->progDefaultFlapPos    = 0;
    cfg->progCaptureConfig     = 0;
    cfg->progIntGenProxCount   = 0;
    cfg->progIntGenEncoderCount= 0;
    cfg->progIntGenDbgCtrlCount= 0;
    cfg->reset                 = 0; /* not resetting */
    cfg->start                 = 1; /* running */
    cfg->progThresholdFlap_pos = 100;
    cfg->progThresholdFlap_neg = 100;
    cfg->internalModeEn        = 0;
}

/* watchdog/FeederOnOff/slowSpeed/light1/light2 are this client's fields.
 * syncErrorReg/stopOnError are left at 0 -- Client B's/the ack sequence's
 * concern, not this client's. goldenReady/InspectReady are held at 1
 * (operator has both modes on) so every Client B poll's ack sequence
 * finds them already set and re-pulses them for real, continuously --
 * no manual setup needed to watch that flow on a scope. */
static void fill_baseline_machine_info(MachineInfo *info)
{
    memset(info, 0, sizeof(*info));
    info->watchdog     = 1;
    info->stopOnError  = 0;
    info->FeederOnOff  = 1;
    info->slowSpeed    = 0;
    info->syncErrorReg = 0;
    info->goldenReady  = 1;
    info->InspectReady = 1;
    info->light1       = 0;
    info->light2       = 0;
    info->cam1Light    = 0;
    info->cam2Light    = 0;
    info->cam3Light    = 0;
}

int main(int argc, char **argv)
{
    const char *socket_path = (argc > 1) ? argv[1] : DEFAULT_SOCKET_PATH;
    int fd;
    unsigned iteration = 0;

    fd = app_client_connect(socket_path);
    if (fd < 0) {
        fprintf(stderr, "client_a_config: cannot connect to %s\n", socket_path);
        return 1;
    }
    printf("client_a_config: connected to %s\n", socket_path);

    for (;;) {
        TriggerGenConfig cfg;
        MachineInfo info;
        AppClientStatus st;
        uint8_t app_err = 0;

        iteration++;
        fill_baseline_trigger_gen_config(&cfg);
        st = app_client_write_trigger_gen_config(fd, &cfg, &app_err);
        printf("[A #%u] TriggerGenConfig write: %s%s\n", iteration,
               app_client_status_str(st),
               (st == APP_CLIENT_ERR_BOARD) ? app_client_err_str(app_err) : "");

        fill_baseline_machine_info(&info);
        st = app_client_write_machine_info(fd, &info, &app_err);
        printf("[A #%u] MachineInfo write: %s%s\n", iteration,
               app_client_status_str(st),
               (st == APP_CLIENT_ERR_BOARD) ? app_client_err_str(app_err) : "");

        fflush(stdout);
        sleep(REFRESH_INTERVAL_SEC);
    }
}
