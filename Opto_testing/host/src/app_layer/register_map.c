#include "register_map.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Name used in the config file for each RegisterId -- must match
 * config/register_map.cfg's left-hand column exactly. */
static const char *const REGISTER_NAMES[REGID_COUNT] = {
    [REGID_EXT_SOFT_RESET]            = "EXT_SOFT_RESET",
    [REGID_START]                     = "START",
    [REGID_PROG_DIR]                  = "PROG_DIR",
    [REGID_PROG_DEB_COUNT]            = "PROG_DEB_COUNT",
    [REGID_PROG_DIST_PROX2CAM1]       = "PROG_DIST_PROX2CAM1",
    [REGID_PROG_DIST_PROX2CAM2]       = "PROG_DIST_PROX2CAM2",
    [REGID_PROG_DIST_PROX2CAM3]       = "PROG_DIST_PROX2CAM3",
    [REGID_PROG_HT_CAM1]              = "PROG_HT_CAM1",
    [REGID_PROG_HT_CAM2]              = "PROG_HT_CAM2",
    [REGID_PROG_HT_CAM3]              = "PROG_HT_CAM3",
    [REGID_PROG_WR_IGNORE_COUNT]      = "PROG_WR_IGNORE_COUNT",
    [REGID_PROG_DEFAULT_FLAP_POS]     = "PROG_DEFAULT_FLAP_POS",
    [REGID_PROG_AMP]                  = "PROG_AMP",
    [REGID_PROG_DIST_PROX2EJECTOR]    = "PROG_DIST_PROX2EJECTOR",
    [REGID_PROG_GUARD_BAND]           = "PROG_GUARD_BAND",
    [REGID_PROG_CAPTURE_CONFIG]       = "PROG_CAPTURE_CONFIG",
    [REGID_PROG_SENSOR_INPUT_INV]     = "PROG_SENSOR_INPUT_INV",
    [REGID_PROG_DIST_PROX2PROX_E2E]   = "PROG_DIST_PROX2PROX_E2E",
    [REGID_PROG_TOLERANCE_E2E]        = "PROG_TOLERANCE_E2E",
    [REGID_PROG_AVG_NUM]              = "PROG_AVG_NUM",
    [REGID_PROG_WR_IGNORE_COUNT_CAM1] = "PROG_WR_IGNORE_COUNT_CAM1",
    [REGID_PROG_WR_IGNORE_COUNT_CAM2] = "PROG_WR_IGNORE_COUNT_CAM2",
    [REGID_PROG_WR_IGNORE_COUNT_CAM3] = "PROG_WR_IGNORE_COUNT_CAM3",
    [REGID_PROG_FACTOR_CAM1]          = "PROG_FACTOR_CAM1",
    [REGID_PROG_FACTOR_CAM2]          = "PROG_FACTOR_CAM2",
    [REGID_PROG_FACTOR_CAM3]          = "PROG_FACTOR_CAM3",
    [REGID_PROG_PROX_COUNT]           = "PROG_PROX_COUNT",
    [REGID_PROG_ENCODER_COUNT]        = "PROG_ENCODER_COUNT",
    [REGID_PROG_GEN_CTRL]             = "PROG_GEN_CTRL",
    [REGID_SW_RESET]                  = "SW_RESET",
    [REGID_FLAP_THRESHOLD_POS]        = "FLAP_THRESHOLD_POS",
    [REGID_FLAP_THRESHOLD_NEG]        = "FLAP_THRESHOLD_NEG",
    [REGID_HYBRID_MODE_EN]            = "HYBRID_MODE_EN",
    [REGID_PROG_TOO_CLOSE]            = "PROG_TOO_CLOSE",
    [REGID_PROG_EJECTION_TAIL_DELAY]  = "PROG_EJECTION_TAIL_DELAY",
    [REGID_MACHINE_STATUS_OUT]        = "MACHINE_STATUS_OUT",
    [REGID_CAM1_LIGHT]                = "CAM1_LIGHT",
    [REGID_CAM2_LIGHT]                = "CAM2_LIGHT",
    [REGID_CAM3_LIGHT]                = "CAM3_LIGHT",
    [REGID_MACHINE_STATUS_AGGREGATE]  = "MACHINE_STATUS_AGGREGATE",
    [REGID_SYSTEM_STATUS_AGGREGATE]   = "SYSTEM_STATUS_AGGREGATE",
    [REGID_ENCODER_CNT_PER_SEC]       = "ENCODER_CNT_PER_SEC",
    [REGID_CARTON_GAP]                = "CARTON_GAP",
    [REGID_STATUS_AGGREGATE1]         = "STATUS_AGGREGATE1",
};

static int name_to_id(const char *name, RegisterId *out_id)
{
    int i;
    for (i = 0; i < REGID_COUNT; i++) {
        if (REGISTER_NAMES[i] && strcmp(REGISTER_NAMES[i], name) == 0) {
            *out_id = (RegisterId)i;
            return 1;
        }
    }
    return 0;
}

int register_map_load(RegisterMap *map, const char *path)
{
    FILE *f;
    char line[256];
    int line_no = 0;
    int missing;
    int i;

    memset(map, 0, sizeof(*map));

    f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "register_map_load: cannot open %s\n", path);
        return -1;
    }

    while (fgets(line, sizeof(line), f)) {
        char name[128];
        char addr_str[64];
        RegisterId id;
        char *p = line;

        line_no++;

        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;

        if (sscanf(line, "%127s %63s", name, addr_str) != 2) {
            fprintf(stderr, "register_map_load: %s:%d: malformed line, skipping\n",
                    path, line_no);
            continue;
        }

        if (!name_to_id(name, &id)) {
            fprintf(stderr, "register_map_load: %s:%d: unknown register name '%s', skipping\n",
                    path, line_no, name);
            continue;
        }

        map->addr[id] = (uint32_t)strtoul(addr_str, NULL, 0);
        map->loaded[id] = 1;
    }

    fclose(f);

    missing = 0;
    for (i = 0; i < REGID_COUNT; i++) {
        if (!map->loaded[i]) {
            fprintf(stderr, "register_map_load: %s: missing required register '%s'\n",
                    path, REGISTER_NAMES[i]);
            missing = 1;
        }
    }
    if (missing) return -1;

    return 0;
}

uint32_t register_map_get(const RegisterMap *map, RegisterId id)
{
    assert(id >= 0 && id < REGID_COUNT);
    assert(map->loaded[id]);
    return map->addr[id];
}
