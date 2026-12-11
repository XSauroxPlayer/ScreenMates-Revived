#include "common.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

int g_log_level = 1;
static FILE *g_log;
static CRITICAL_SECTION g_lock;
static DWORD g_start;

void log_open(void)
{
    char v[16], path[MAX_PATH];
    if (GetEnvironmentVariableA("SMATE_LOG_LEVEL", v, sizeof v)) g_log_level = atoi(v);
    else g_log_level = setting_int("Debug", "LogLevel", 1);
    if (g_log_level <= 0) return;
    InitializeCriticalSection(&g_lock);
    game_path(path, "screenmates_log.txt");
    /* the mate started again by itself (guard.c) adds to the first one's log */
    BOOL again = GetEnvironmentVariableA("SMATE_RESTARTED", v, sizeof v) > 0;
    g_log = fopen(path, again ? "a" : "w");
    g_start = GetTickCount();
    if (g_log && again) fprintf(g_log, "---- started again by itself\n");
}

void log_line(const char *f, ...)
{
    if (!g_log) return;
    DWORD err = GetLastError();
    EnterCriticalSection(&g_lock);
    fprintf(g_log, "%7lu ", GetTickCount() - g_start);
    va_list ap;
    va_start(ap, f);
    vfprintf(g_log, f, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_lock);
    SetLastError(err);
}
