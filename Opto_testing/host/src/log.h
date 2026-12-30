#ifndef APP_LOG_H
#define APP_LOG_H

#include <stdio.h>

/* Simple offline, append-only plain-text event log. Not a live-queryable
 * service -- one shared log, not per-client. */

/* Opens (creating if needed, appending if it exists) the log file.
 * Returns 0 on success, -1 on failure. Call once at startup. */
int app_log_open(const char *path);

/* Appends one timestamped line (printf-style). Falls back to stderr if
 * the log file couldn't be opened. */
void app_log_line(const char *fmt, ...);

void app_log_close(void);

/* app_log_line() alone only writes to the file -- a terminal running the
 * broker sees nothing. These also print to the console (flushed
 * immediately, so it survives a Ctrl-C right after). Use for lifecycle
 * events (connect/disconnect/startup/shutdown) only -- per-request
 * traffic stays file-only via APP_DEBUG_LOG/LINK_DEBUG_LOG
 * (debug_config.h), or the console would flood. */
#define DUAL_LOG(...) do { \
        app_log_line(__VA_ARGS__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
        fflush(stdout); \
    } while (0)
#define DUAL_LOG_ERR(...) do { \
        app_log_line(__VA_ARGS__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
    } while (0)

#endif
