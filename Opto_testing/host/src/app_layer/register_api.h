#ifndef REGISTER_API_H
#define REGISTER_API_H

#include <stdint.h>
#include "broker.h"
#include "register_map.h"

/* App-layer translation: named fields in, (addr, data) calls to the link
 * layer out. The link layer never sees a field name, only addresses. */

/* Bulk config write ("40-word config write"). LABEL-only fields
 * (tOffAndTon/tOn/cartonOrLabel/fifoLogic) and sw_rst (confirmed inert --
 * never read by the real server) are dropped. swRstn's real hardware
 * pulse is NOT this field -- see register_api_write_trigger_gen_config(). */
typedef struct {
    uint32_t progDebounceCount;
    uint32_t progDirection;
    uint32_t progDistProx2CAM1;
    uint32_t progDistProx2CAM2;
    uint32_t progDistProx2CAM3;
    uint32_t progDistProx2Prox;
    uint32_t progTolerance;
    uint32_t progHeightCAM1;
    uint32_t progHeightCAM2;
    uint32_t progHeightCAM3;
    uint32_t wrIgnoreCount;
    uint32_t wrIgnoreCountCAM1;
    uint32_t wrIgnoreCountCAM2;
    uint32_t wrIgnoreCountCAM3;
    uint32_t progPulseAvgNum;
    uint32_t progAmplMode;          /* inert, kept for wire compatibility */
    uint32_t progAmplFactorCAM1;    /* inert */
    uint32_t progAmplFactorCAM2;    /* inert */
    uint32_t progAmplFactorCAM3;    /* inert */
    uint32_t progDistProx2Ejector;
    uint32_t progGaurdBand;
    uint32_t progSensorInvIO;
    uint32_t progDefaultFlapPos;
    uint32_t progCaptureConfig;
    uint32_t progIntGenProxCount;
    uint32_t progIntGenEncoderCount;
    uint32_t progIntGenDbgCtrlCount;
    uint32_t reset;
    uint32_t start;
    uint32_t progThresholdFlap_pos;
    uint32_t progThresholdFlap_neg;
    uint32_t internalModeEn;
} TriggerGenConfig;

/* watchdog..light2 are bit-packed into one register by
 * register_api_write_machine_info() -- callers just pass plain 0/1.
 * syncErrorReg is IGNORED by that call -- bit 4 is owned by
 * register_api_refresh_sync_error() (called once per APP_OP_STATUS_REQUEST,
 * see below) and preserved via read-modify-write, never taken from this
 * struct. Field kept only for wire-struct/caller compatibility;
 * tb_pulse_catcher.c's syncError_Reg test still relies on the old
 * behavior and needs updating (not yet done) before it will pass again. */
typedef struct {
    uint32_t watchdog;
    uint32_t stopOnError;
    uint32_t FeederOnOff;
    uint32_t slowSpeed;
    uint32_t syncErrorReg;
    uint32_t goldenReady;
    uint32_t InspectReady;
    uint32_t light1;
    uint32_t light2;
    uint32_t cam1Light;
    uint32_t cam2Light;
    uint32_t cam3Light;
} MachineInfo;

/* speed/carton_space are raw -- the GUI applies scaling itself. E2E is
 * always 0 (not wired). ack is always 1 -- a protocol "processed OK"
 * flag, not a real register. */
typedef struct {
    int feeder;
    int transport;
    int machine;
    int E2E;
    int flap;
    int syncError;
    int syncErrorOvp;
    int speed;
    int doubleCarton;
    int errorAck;
    int eStop;
    int ack;
    int tooClose;
    int carton_space;
} ErrorStatus;

/* Wraps the bulk write with the real swRstn pulse: clear before, set
 * after -- unconditional, not gated by any field in *cfg. Doesn't block
 * for settling time (this broker is single-threaded -- that would stall
 * every client, not just this one); caller must not write again within
 * ~500ms, which client_a_config.c's 3s cadence already guarantees.
 * Return value is the bulk write's own status; swRstn doesn't affect it. */
BrokerStatus register_api_write_trigger_gen_config(Broker *b, const RegisterMap *map,
                                                    const TriggerGenConfig *cfg);
BrokerStatus register_api_write_machine_info(Broker *b, const RegisterMap *map,
                                              const MachineInfo *info);
BrokerStatus register_api_read_error_status(Broker *b, const RegisterMap *map,
                                             ErrorStatus *out);

/* Recomputes syncError_Reg (MACHINE_STATUS_OUT bit 4) from live
 * flap/syncError/syncErrorOvp/tooClose signals -- moved here from
 * firmware (idle_housekeeping.c) on request. Call once per
 * APP_OP_STATUS_REQUEST, before register_api_read_error_status(), so the
 * ack sequence below reacts to a fresh value, not last poll's. Only
 * refreshes on a client poll, not continuously -- matches the real
 * ethernetClient's own ~500ms-floor, request-driven cadence, not a
 * regression from it. */
BrokerStatus register_api_refresh_sync_error(Broker *b, const RegisterMap *map);

/* Runs the real ack sequence (clear stopOnError, pulse InspectReady/
 * goldenReady, reset on syncError_Reg). Call with a freshly-read
 * ErrorStatus -- level-gated on errorAck==1, checked fresh every call, no
 * edge memory. No-op otherwise. Can block ~300ms when it fires (a few
 * word writes plus two 100ms pulses) -- accepted tradeoff. Not const:
 * when the reset fires, flap/syncError/syncErrorOvp are soft-cleared in
 * *status before the caller sends it back, matching the real server's
 * optimistic "already cleared" GUI feedback. */
void register_api_run_ack_sequence(Broker *b, const RegisterMap *map, ErrorStatus *status);

#endif
