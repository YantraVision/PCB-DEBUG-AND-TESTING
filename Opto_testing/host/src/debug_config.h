#ifndef DEBUG_CONFIG_H
#define DEBUG_CONFIG_H

/* Two independent debug-logging switches. Flip 0 to 1 and rebuild to
 * turn one on. Both write to the same log file, tagged [APP]/[LINK].
 *
 * APP_DEBUG_LOG  -- register_api.c: what operation happened and why.
 * LINK_DEBUG_LOG -- broker.c: raw wire traffic (request/address/data/
 *                   result) plus retry/SYNC events. */
#define APP_DEBUG_LOG  0
#define LINK_DEBUG_LOG 0

#endif
