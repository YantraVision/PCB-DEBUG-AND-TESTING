/* _POSIX_C_SOURCE/_DEFAULT_SOURCE must come before any system header --
 * needed for usleep() under -std=c99. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "register_api.h"
#include "protocol.h"
#include "log.h"
#include "debug_config.h"

#include <unistd.h>

#if APP_DEBUG_LOG
#define APP_LOG_DEBUG(...) app_log_line("[APP] " __VA_ARGS__)
#else
#define APP_LOG_DEBUG(...) do {} while (0)
#endif

BrokerStatus register_api_write_trigger_gen_config(Broker *b, const RegisterMap *map,
                                                    const TriggerGenConfig *cfg)
{
    uint32_t addr[CONFIG_WRITE_ENTRIES];
    uint32_t data[CONFIG_WRITE_ENTRIES];
    int n = 0;
    BrokerStatus st;

    /* Unconditional swRstn pulse around every reprogram: clear, bulk
     * write, set. Only a hard link failure aborts early -- anything else
     * still has a chance of succeeding on the next write. */
    st = broker_word_write(b, register_map_get(map, REGID_SW_RESET), 0);
    APP_LOG_DEBUG("trigger-gen config: clear swRstn: %s", broker_status_str(st));
    if (st == BROKER_ERR_LINK_DOWN) return st;

    /* Force a known-stopped state before reprogramming, matching the real
     * server: start=0, reset=0 here, then the bulk write below re-asserts
     * cfg->start/cfg->reset to their real target values as part of the
     * same transfer. Without this, the trigger-gen logic could keep
     * running while the other ~30 fields are individually overwritten
     * underneath it. */
    st = broker_word_write(b, register_map_get(map, REGID_START), 0);
    APP_LOG_DEBUG("trigger-gen config: force start=0: %s", broker_status_str(st));
    if (st == BROKER_ERR_LINK_DOWN) return st;

    st = broker_word_write(b, register_map_get(map, REGID_EXT_SOFT_RESET), 0);
    APP_LOG_DEBUG("trigger-gen config: force reset=0: %s", broker_status_str(st));
    if (st == BROKER_ERR_LINK_DOWN) return st;

#define PUT(regid, value) do { \
        addr[n] = register_map_get(map, (regid)); \
        data[n] = (uint32_t)(value); \
        n++; \
    } while (0)

    PUT(REGID_PROG_DEB_COUNT, cfg->progDebounceCount);
    PUT(REGID_PROG_DIR, cfg->progDirection);
    PUT(REGID_PROG_DIST_PROX2CAM1, cfg->progDistProx2CAM1);
    PUT(REGID_PROG_DIST_PROX2CAM2, cfg->progDistProx2CAM2);
    PUT(REGID_PROG_DIST_PROX2CAM3, cfg->progDistProx2CAM3);
    PUT(REGID_PROG_DIST_PROX2PROX_E2E, cfg->progDistProx2Prox);
    PUT(REGID_PROG_TOLERANCE_E2E, cfg->progTolerance);
    PUT(REGID_PROG_HT_CAM1, cfg->progHeightCAM1);
    PUT(REGID_PROG_HT_CAM2, cfg->progHeightCAM2);
    PUT(REGID_PROG_HT_CAM3, cfg->progHeightCAM3);
    PUT(REGID_PROG_WR_IGNORE_COUNT, cfg->wrIgnoreCount);
    PUT(REGID_PROG_WR_IGNORE_COUNT_CAM1, cfg->wrIgnoreCountCAM1);
    PUT(REGID_PROG_WR_IGNORE_COUNT_CAM2, cfg->wrIgnoreCountCAM2);
    PUT(REGID_PROG_WR_IGNORE_COUNT_CAM3, cfg->wrIgnoreCountCAM3);
    PUT(REGID_PROG_AVG_NUM, cfg->progPulseAvgNum);
    PUT(REGID_PROG_AMP, cfg->progAmplMode);               /* inert */
    PUT(REGID_PROG_FACTOR_CAM1, cfg->progAmplFactorCAM1); /* inert */
    PUT(REGID_PROG_FACTOR_CAM2, cfg->progAmplFactorCAM2); /* inert */
    PUT(REGID_PROG_FACTOR_CAM3, cfg->progAmplFactorCAM3); /* inert */
    PUT(REGID_PROG_DIST_PROX2EJECTOR, cfg->progDistProx2Ejector);
    PUT(REGID_PROG_GUARD_BAND, cfg->progGaurdBand);
    PUT(REGID_PROG_SENSOR_INPUT_INV, cfg->progSensorInvIO);
    PUT(REGID_PROG_DEFAULT_FLAP_POS, cfg->progDefaultFlapPos);
    PUT(REGID_PROG_CAPTURE_CONFIG, cfg->progCaptureConfig);
    PUT(REGID_PROG_PROX_COUNT, cfg->progIntGenProxCount);
    PUT(REGID_PROG_ENCODER_COUNT, cfg->progIntGenEncoderCount);
    PUT(REGID_PROG_GEN_CTRL, cfg->progIntGenDbgCtrlCount);
    PUT(REGID_EXT_SOFT_RESET, cfg->reset);
    PUT(REGID_START, cfg->start);
    PUT(REGID_FLAP_THRESHOLD_POS, cfg->progThresholdFlap_pos);
    PUT(REGID_FLAP_THRESHOLD_NEG, cfg->progThresholdFlap_neg);
    PUT(REGID_HYBRID_MODE_EN, cfg->internalModeEn);

    /* Hardcoded, matching the real server exactly -- these were never
     * fields in the real wire struct either, so no caller (GUI or test
     * client) can influence them. Written unconditionally, every call. */
    PUT(REGID_PROG_TOO_CLOSE, 290);          /* 40mm spacing check */
    PUT(REGID_PROG_EJECTION_TAIL_DELAY, 0);

#undef PUT

    /* Frame is a fixed 40 entries; we only have 34 entries to write (32
     * struct fields + 2 hardcoded above) -- pad by repeating the last
     * entry (a harmless no-op re-write). */
    while (n < CONFIG_WRITE_ENTRIES) {
        addr[n] = addr[n - 1];
        data[n] = data[n - 1];
        n++;
    }

    st = broker_config_write(b, addr, data);
    APP_LOG_DEBUG("trigger-gen config: bulk write (%d entries): %s", CONFIG_WRITE_ENTRIES,
                  broker_status_str(st));
    if (st == BROKER_ERR_LINK_DOWN) return st;

    {
        BrokerStatus set_st = broker_word_write(b, register_map_get(map, REGID_SW_RESET), 1);
        (void)set_st; /* only read inside APP_LOG_DEBUG, a no-op when APP_DEBUG_LOG is 0 */
        APP_LOG_DEBUG("trigger-gen config: set swRstn: %s", broker_status_str(set_st));
    }

    /* No settling-time hold here -- this broker is single-threaded, so
     * blocking would stall every client, not just this one. Caller must
     * not send another config write within 500ms; client_a_config.c's
     * 3s cadence already guarantees that. */

    return st;
}

BrokerStatus register_api_write_machine_info(Broker *b, const RegisterMap *map,
                                              const MachineInfo *info)
{
    uint32_t status_reg;
    BrokerStatus st;

    /* Read-modify-write: bit 4 (syncError_Reg) is maintained authoritatively
     * by register_api_refresh_sync_error() (below), not by this call --
     * read the live value and preserve it instead of overwriting it with
     * info->syncErrorReg, which can be stale (e.g. client_a_config.c
     * always sends 0). Without this, any MachineInfo write could blank a
     * real, currently-active sync error until the next STATUS_REQUEST
     * poll refreshes it. */
    st = broker_word_read(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), &status_reg);
    if (st != BROKER_OK) return st;

    status_reg &= (1U << 4); /* keep only bit 4; the 8 bits below are fully owned by this call */
    status_reg |= (info->watchdog     & 1U) << 0;
    status_reg |= (info->stopOnError  & 1U) << 1;
    status_reg |= (info->FeederOnOff  & 1U) << 2;
    status_reg |= (info->slowSpeed    & 1U) << 3;
    status_reg |= (info->goldenReady  & 1U) << 5;
    status_reg |= (info->InspectReady & 1U) << 6;
    status_reg |= (info->light1       & 1U) << 7;
    status_reg |= (info->light2       & 1U) << 8;

    st = broker_word_write(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), status_reg);
    if (st != BROKER_OK) return st;

    st = broker_word_write(b, register_map_get(map, REGID_CAM1_LIGHT), info->cam1Light);
    if (st != BROKER_OK) return st;

    st = broker_word_write(b, register_map_get(map, REGID_CAM2_LIGHT), info->cam2Light);
    if (st != BROKER_OK) return st;

    return broker_word_write(b, register_map_get(map, REGID_CAM3_LIGHT), info->cam3Light);
}

BrokerStatus register_api_read_error_status(Broker *b, const RegisterMap *map,
                                             ErrorStatus *out)
{
    uint32_t machine_agg, system_agg, encoder_cnt, carton_gap, status_agg1;
    BrokerStatus st;

    st = broker_word_read(b, register_map_get(map, REGID_MACHINE_STATUS_AGGREGATE), &machine_agg);
    if (st != BROKER_OK) return st;

    st = broker_word_read(b, register_map_get(map, REGID_SYSTEM_STATUS_AGGREGATE), &system_agg);
    if (st != BROKER_OK) return st;

    st = broker_word_read(b, register_map_get(map, REGID_ENCODER_CNT_PER_SEC), &encoder_cnt);
    if (st != BROKER_OK) return st;

    st = broker_word_read(b, register_map_get(map, REGID_CARTON_GAP), &carton_gap);
    if (st != BROKER_OK) return st;

    st = broker_word_read(b, register_map_get(map, REGID_STATUS_AGGREGATE1), &status_agg1);
    if (st != BROKER_OK) return st;

    /* machine_agg bits: machine=9, transport=10, feeder=11, doubleCarton=12, errorAck=13, eStop=14 */
    out->machine      = (int)((machine_agg >> 9)  & 1U);
    out->transport    = (int)((machine_agg >> 10) & 1U);
    out->feeder       = (int)((machine_agg >> 11) & 1U);
    out->doubleCarton = (int)((machine_agg >> 12) & 1U);
    out->errorAck     = (int)((machine_agg >> 13) & 1U);
    out->eStop        = (int)((machine_agg >> 14) & 1U);

    /* system_agg bits: syncError=0, syncErrorOvp=1, flap=4 */
    out->syncError    = (int)((system_agg >> 0) & 1U);
    out->syncErrorOvp = (int)((system_agg >> 1) & 1U);
    out->flap         = (int)((system_agg >> 4) & 1U);

    out->E2E = 0; /* not wired -- matches historical behavior */

    /* Raw values -- GUI applies scaling itself. */
    out->speed        = (int)encoder_cnt;
    out->carton_space = (int)carton_gap;

    out->tooClose = (int)((status_agg1 >> 8) & 1U);

    out->ack = 1; /* protocol-level "processed OK" flag, not a real register */

    return BROKER_OK;
}

#define MSTAT_BIT_STOP_ON_ERROR 1U
#define MSTAT_BIT_SYNC_ERROR_REG 4U
#define MSTAT_BIT_GOLDEN_READY 5U
#define MSTAT_BIT_INSPECT_READY 6U
#define PULSE_GAP_US 100000U /* 100ms */

/* Moved here from firmware's idle_housekeeping.c on request -- same OR
 * of the 4 raw fault bits, same read-modify-write of bit 4, just over
 * UART instead of a direct register access. Only runs once per
 * APP_OP_STATUS_REQUEST now, not continuously -- matches the real
 * ethernetClient's own request-driven, ~500ms-floor cadence. */
BrokerStatus register_api_refresh_sync_error(Broker *b, const RegisterMap *map)
{
    uint32_t system_agg, status_agg1, status_reg;
    int sync_error, sync_error_ovp, flap, too_close, should_set;
    BrokerStatus st;

    st = broker_word_read(b, register_map_get(map, REGID_SYSTEM_STATUS_AGGREGATE), &system_agg);
    if (st != BROKER_OK) return st;

    st = broker_word_read(b, register_map_get(map, REGID_STATUS_AGGREGATE1), &status_agg1);
    if (st != BROKER_OK) return st;

    sync_error     = (int)((system_agg  >> 0) & 1U);
    sync_error_ovp = (int)((system_agg  >> 1) & 1U);
    flap           = (int)((system_agg  >> 4) & 1U);
    too_close      = (int)((status_agg1 >> 8) & 1U);
    should_set = sync_error || sync_error_ovp || flap || too_close;

    st = broker_word_read(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), &status_reg);
    if (st != BROKER_OK) return st;

    if (should_set) status_reg |= (1U << MSTAT_BIT_SYNC_ERROR_REG);
    else            status_reg &= ~(1U << MSTAT_BIT_SYNC_ERROR_REG);

    return broker_word_write(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), status_reg);
}

static BrokerStatus log_write(Broker *b, const RegisterMap *map, uint32_t reg, const char *why)
{
    BrokerStatus st = broker_word_write(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), reg);
    (void)why; /* only read inside APP_LOG_DEBUG, a no-op when APP_DEBUG_LOG is 0 */
    APP_LOG_DEBUG("ack sequence: %s: %s", why, broker_status_str(st));
    return st;
}

/* Level-gated on errorAck (checked fresh every call, no "already
 * handled" memory) -- no-op unless errorAck==1. The reset branch is
 * gated on syncError_Reg's own live value, not a recomputed condition,
 * since register_api_refresh_sync_error() already ran earlier in this
 * same APP_OP_STATUS_REQUEST (see app_server.c) and made sure it's
 * current. Can block ~300ms when it fires (accepted tradeoff for now).
 * status is not const: when the reset fires, flap/syncError/syncErrorOvp
 * are soft-cleared in it before the reply goes out, matching the real
 * server's own optimistic "already cleared" GUI feedback -- no register
 * write involved, just overriding what was already read this cycle. */
void register_api_run_ack_sequence(Broker *b, const RegisterMap *map, ErrorStatus *status)
{
    uint32_t reg;
    BrokerStatus st;
    int inspect_ready, golden_ready, sync_error_reg;

    if (status->errorAck != 1) return;

    st = broker_word_read(b, register_map_get(map, REGID_MACHINE_STATUS_OUT), &reg);
    if (st != BROKER_OK) {
        APP_LOG_DEBUG("ack sequence: read REG_MACHINE_STATUS_OUT failed: %s", broker_status_str(st));
        return;
    }
    inspect_ready  = (int)((reg >> MSTAT_BIT_INSPECT_READY)  & 1U);
    golden_ready   = (int)((reg >> MSTAT_BIT_GOLDEN_READY)   & 1U);
    sync_error_reg = (int)((reg >> MSTAT_BIT_SYNC_ERROR_REG) & 1U);

    /* Only a hard link failure aborts the rest of the sequence -- any
     * other write failure isn't reason enough to give up. */
    reg &= ~(1U << MSTAT_BIT_STOP_ON_ERROR);
    if (log_write(b, map, reg, "clear stopOnError") == BROKER_ERR_LINK_DOWN) return;

    if (inspect_ready == 1) {
        reg &= ~(1U << MSTAT_BIT_INSPECT_READY);
        if (log_write(b, map, reg, "InspectReady pulse: off") == BROKER_ERR_LINK_DOWN) return;
        usleep(PULSE_GAP_US);
        reg |= (1U << MSTAT_BIT_INSPECT_READY);
        if (log_write(b, map, reg, "InspectReady pulse: on") == BROKER_ERR_LINK_DOWN) return;
    }

    if (golden_ready == 1) {
        reg &= ~(1U << MSTAT_BIT_GOLDEN_READY);
        if (log_write(b, map, reg, "goldenReady pulse: off") == BROKER_ERR_LINK_DOWN) return;
        usleep(PULSE_GAP_US);
        reg |= (1U << MSTAT_BIT_GOLDEN_READY);
        if (log_write(b, map, reg, "goldenReady pulse: on") == BROKER_ERR_LINK_DOWN) return;
    }

    if (sync_error_reg == 1) {
        reg &= ~(1U << MSTAT_BIT_SYNC_ERROR_REG);
        if (log_write(b, map, reg, "clear syncError_Reg") == BROKER_ERR_LINK_DOWN) return;

        st = broker_reset_sequence(b);
        APP_LOG_DEBUG("ack sequence: reset sequence: %s", broker_status_str(st));
        /* The next STATUS_REQUEST's register_api_refresh_sync_error()
         * call will re-set this bit if the underlying fault is still
         * true -- expected, not a bug. Note the latency changed: this
         * used to happen within firmware's next main-loop tick
         * (microseconds); now it waits for the next client poll (~500ms
         * with client_b_statuspoll's cadence) -- accepted, see section 27. */

        /* Soft clear, matching the real server exactly: report these as
         * already cleared in this same reply, even though the reset above
         * may not have physically taken effect yet. */
        status->flap = 0;
        status->syncError = 0;
        status->syncErrorOvp = 0;
    }
}
