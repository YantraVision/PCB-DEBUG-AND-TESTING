#ifndef REGISTER_MAP_H
#define REGISTER_MAP_H

#include <stdint.h>

/* Runtime address map, loaded from a config file so an address change
 * doesn't need a rebuild. Every RegisterId here matches a register
 * documented in firmware/trigger_regs.h (the one copy -- no host-side
 * duplicate, to avoid the two silently drifting apart) -- that header
 * explains what each address means; this is just the runtime-loaded
 * value. See config/register_map.cfg for the current values. */
typedef enum {
    REGID_EXT_SOFT_RESET = 0,
    REGID_START,
    REGID_PROG_DIR,
    REGID_PROG_DEB_COUNT,
    REGID_PROG_DIST_PROX2CAM1,
    REGID_PROG_DIST_PROX2CAM2,
    REGID_PROG_DIST_PROX2CAM3,
    REGID_PROG_HT_CAM1,
    REGID_PROG_HT_CAM2,
    REGID_PROG_HT_CAM3,
    REGID_PROG_WR_IGNORE_COUNT,
    REGID_PROG_DEFAULT_FLAP_POS,
    REGID_PROG_AMP,               /* confirmed inert */
    REGID_PROG_DIST_PROX2EJECTOR,
    REGID_PROG_GUARD_BAND,
    REGID_PROG_CAPTURE_CONFIG,
    REGID_PROG_SENSOR_INPUT_INV,
    REGID_PROG_DIST_PROX2PROX_E2E,
    REGID_PROG_TOLERANCE_E2E,
    REGID_PROG_AVG_NUM,
    REGID_PROG_WR_IGNORE_COUNT_CAM1,
    REGID_PROG_WR_IGNORE_COUNT_CAM2,
    REGID_PROG_WR_IGNORE_COUNT_CAM3,
    REGID_PROG_FACTOR_CAM1,       /* confirmed inert */
    REGID_PROG_FACTOR_CAM2,       /* confirmed inert */
    REGID_PROG_FACTOR_CAM3,       /* confirmed inert */
    REGID_PROG_PROX_COUNT,
    REGID_PROG_ENCODER_COUNT,
    REGID_PROG_GEN_CTRL,
    REGID_SW_RESET,               /* swRstn -- see register_api.c's clear/write/set-and-hold wrap */
    REGID_FLAP_THRESHOLD_POS,
    REGID_FLAP_THRESHOLD_NEG,
    REGID_HYBRID_MODE_EN,
    REGID_PROG_TOO_CLOSE,           /* hardcoded to 290 in register_api.c, matching the real server -- not a TriggerGenConfig field */
    REGID_PROG_EJECTION_TAIL_DELAY, /* hardcoded to 0 in register_api.c, matching the real server */

    /* One shared register, bit-packed -- see register_api.c. */
    REGID_MACHINE_STATUS_OUT,
    REGID_CAM1_LIGHT,
    REGID_CAM2_LIGHT,
    REGID_CAM3_LIGHT,

    /* Also shared/bit-packed registers -- see register_api.c. */
    REGID_MACHINE_STATUS_AGGREGATE,
    REGID_SYSTEM_STATUS_AGGREGATE,
    REGID_ENCODER_CNT_PER_SEC,    /* speed, raw -- GUI scales */
    REGID_CARTON_GAP,             /* carton_space, raw -- GUI scales */
    REGID_STATUS_AGGREGATE1,

    REGID_COUNT
} RegisterId;

typedef struct {
    uint32_t addr[REGID_COUNT];
    int loaded[REGID_COUNT]; /* 1 once addr[i] has been set from the config file */
} RegisterMap;

/* Loads every RegisterId's address from a plain-text config file.
 * Returns 0 on success, -1 if the file is missing or a register wasn't
 * found in it (reasons printed to stderr). */
int register_map_load(RegisterMap *map, const char *path);

/* Returns the loaded address for id. Asserts if id was never loaded --
 * a missing register in the config file is a startup error, not
 * something to paper over silently. */
uint32_t register_map_get(const RegisterMap *map, RegisterId id);

#endif
