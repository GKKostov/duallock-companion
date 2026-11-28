#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "audit.h"

static FILE*            g_audit_fp = NULL;
static CRITICAL_SECTION g_audit_cs;
static bool             g_audit_cs_ready = false;

static void format_timestamp(char* buf, size_t buf_size) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(buf, buf_size, "%04u-%02u-%02u %02u:%02u:%02u",
             (unsigned)(st.wYear % 10000U), (unsigned)(st.wMonth % 100U), (unsigned)(st.wDay % 100U),
             (unsigned)(st.wHour % 100U), (unsigned)(st.wMinute % 100U), (unsigned)(st.wSecond % 100U));
}

const char* audit_state_name(HarnessState state) {
    switch (state) {
        case STATE_GRACE_PERIOD: return "STATE_GRACE_PERIOD";
        case STATE_UNLOCKED:     return "STATE_UNLOCKED";
        case STATE_LOCKED:       return "STATE_LOCKED";
        default:                 return "STATE_UNKNOWN";
    }
}

bool audit_init(const char* log_path) {
    if (!g_audit_cs_ready) {
        InitializeCriticalSection(&g_audit_cs);
        g_audit_cs_ready = true;
    }

    EnterCriticalSection(&g_audit_cs);
    if (g_audit_fp != NULL) {
        fclose(g_audit_fp);
        g_audit_fp = NULL;
    }

    const char* path = (log_path && log_path[0] != '\0') ? log_path : "audit.log";
    g_audit_fp = fopen(path, "a");
    bool ok = (g_audit_fp != NULL);
    LeaveCriticalSection(&g_audit_cs);

    if (!ok) {
        printf("[WARN] Could not open audit log file '%s' for appending!\n", path);
    }
    return ok;
}

void audit_close(void) {
    if (!g_audit_cs_ready) return;

    EnterCriticalSection(&g_audit_cs);
    if (g_audit_fp != NULL) {
        fflush(g_audit_fp);
        fclose(g_audit_fp);
        g_audit_fp = NULL;
    }
    LeaveCriticalSection(&g_audit_cs);
}

void audit_log(HarnessState state, const char* event, const char* reason, const char* card_id) {
    if (!g_audit_cs_ready) return;

    char ts[32];
    format_timestamp(ts, sizeof(ts));

    const char* safe_event  = (event && event[0] != '\0')   ? event   : "-";
    const char* safe_reason = (reason && reason[0] != '\0') ? reason  : "-";
    const char* safe_card   = (card_id && card_id[0] != '\0') ? card_id : "-";

    EnterCriticalSection(&g_audit_cs);
    if (g_audit_fp != NULL) {
        fprintf(g_audit_fp, "%s | %s | %s | %s | %s\n",
                ts, audit_state_name(state), safe_event, safe_reason, safe_card);
        fflush(g_audit_fp);
    }
    LeaveCriticalSection(&g_audit_cs);
}

void audit_console_status(HarnessState state, const char* message) {
    char ts[32];
    format_timestamp(ts, sizeof(ts));
    printf("[%s] [%s] %s\n", ts, audit_state_name(state), message ? message : "");
    fflush(stdout);
}

void audit_alert_sound(bool security_incident) {
    if (security_incident) {
        /* Distinct double tone for unauthorized NFC card incident */
        if (!Beep(1350, 110)) {
            MessageBeep(MB_ICONHAND);
        } else {
            Beep(950, 160);
        }
    } else {
        if (!Beep(880, 130)) {
            MessageBeep(MB_ICONWARNING);
        }
    }
}
