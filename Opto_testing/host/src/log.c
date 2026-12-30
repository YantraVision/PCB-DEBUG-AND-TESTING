#include "log.h"
#include <stdio.h>
#include <stdarg.h>
#include <time.h>

static FILE *g_log_file = NULL;

int app_log_open(const char *path)
{
    g_log_file = fopen(path, "a");
    if (!g_log_file) {
        fprintf(stderr, "app_log_open: cannot open %s, logging to stderr instead\n", path);
        return -1;
    }
    setvbuf(g_log_file, NULL, _IOLBF, 0); /* line-buffered -- see entries promptly, not just on close */
    return 0;
}

void app_log_line(const char *fmt, ...)
{
    FILE *out = g_log_file ? g_log_file : stderr;
    time_t now = time(NULL);
    char tbuf[32];
    va_list ap;

    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(out, "[%s] ", tbuf);

    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);

    fprintf(out, "\n");
}

void app_log_close(void)
{
    if (g_log_file) {
        fclose(g_log_file);
        g_log_file = NULL;
    }
}
