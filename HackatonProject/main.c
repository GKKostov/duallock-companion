#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#ifdef _MSC_VER
#pragma comment(lib, "bthprops.lib")
#pragma comment(lib, "user32.lib")
#endif

#include "config.h"
#include "audit.h"
#include "sensors.h"

static volatile LONG    g_stop_requested   = 0;
static volatile LONG    g_current_state    = (LONG)STATE_GRACE_PERIOD;
static CRITICAL_SECTION g_shutdown_cs;
static bool             g_shutdown_cs_init = false;
static bool             g_shutdown_done    = false;

static void keep_awake_enable(void) {
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
}

static void keep_awake_clear(void) {
    SetThreadExecutionState(ES_CONTINUOUS);
}

static void perform_safe_shutdown(const char* reason) {
    if (!g_shutdown_cs_init) return;

    EnterCriticalSection(&g_shutdown_cs);
    if (!g_shutdown_done) {
        g_shutdown_done = true;
        HarnessState st = (HarnessState)InterlockedCompareExchange(&g_current_state, 0, 0);

        /* 1. Clear Keep-Awake flag unconditionally */
        keep_awake_clear();

        /* 2. Close COM port cleanly */
        sensor_shutdown();

        /* 3. Write SHUTDOWN entry to audit log and close file */
        audit_log(st, "SHUTDOWN", reason ? reason : "USER_EXIT", "-");
        audit_console_status(st, "Safe shutdown completed (Keep-Awake cleared, COM port closed).");
        audit_close();
    }
    LeaveCriticalSection(&g_shutdown_cs);
}

static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
            InterlockedExchange(&g_stop_requested, 1);
            return TRUE;

        case CTRL_CLOSE_EVENT:
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            InterlockedExchange(&g_stop_requested, 1);
            /* Windows terminates the process shortly after CTRL_CLOSE_EVENT returns */
            perform_safe_shutdown("CONSOLE_CLOSE");
            return TRUE;

        default:
            return FALSE;
    }
}

static void set_state(HarnessState new_state) {
    InterlockedExchange(&g_current_state, (LONG)new_state);
}

static void trigger_lock(
    HarnessState* state,
    const char*   reason,
    const char*   card_id,
    bool          security_incident,
    int*          nfc_misses,
    ULONGLONG*    last_reconnect_ms)
{
    /* Clear Keep-Awake before locking */
    keep_awake_clear();

    set_state(STATE_LOCKED);
    *state = STATE_LOCKED;
    if (nfc_misses) *nfc_misses = 0;
    if (last_reconnect_ms) *last_reconnect_ms = GetTickCount64();

    char msg[256];
    snprintf(msg, sizeof(msg), "Workstation LOCKED | Reason: %s | Card: %s",
             reason, (card_id && card_id[0] != '\0') ? card_id : "-");
    audit_console_status(STATE_LOCKED, msg);
    audit_log(STATE_LOCKED, "LOCK", reason, card_id);

    audit_alert_sound(security_incident);
    sensor_lock_workstation();
}

static void print_usage(const char* prog) {
    printf("Usage: %s [options]\n\n", prog);
    printf("Options:\n");
    printf("  --list-bt          List paired/remembered Bluetooth devices (Name, MAC, fConnected) and exit\n");
    printf("  --dry-run          Run full State Machine & audit logging without calling LockWorkStation()\n");
    printf("  --mock             Interactive keyboard simulator without Flipper Zero or Bluetooth phone\n");
    printf("  --config <path>    Path to INI configuration file (default: %s)\n", DEFAULT_CONFIG_PATH);
    printf("  --help, -h         Show this help message\n");
}

int main(int argc, char* argv[]) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    bool        opt_list_bt   = false;
    bool        opt_dry_run   = false;
    bool        opt_mock      = false;
    const char* opt_cfg_path  = DEFAULT_CONFIG_PATH;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list-bt") == 0) {
            opt_list_bt = true;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            opt_dry_run = true;
        } else if (strcmp(argv[i], "--mock") == 0) {
            opt_mock = true;
        } else if (strcmp(argv[i], "--config") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "[ERROR] Missing file path after --config.\n");
                print_usage(argv[0]);
                return 1;
            }
            opt_cfg_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "[ERROR] Unknown argument: '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (opt_list_bt) {
        return sensor_list_bluetooth_devices();
    }

    InitializeCriticalSection(&g_shutdown_cs);
    g_shutdown_cs_init = true;
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    printf("==========================================================================\n");
    printf(" Flipper Zero Dual-Presence Security Harness (NFC + Bluetooth)\n");
    printf(" Mode: %s%s\n",
           opt_mock ? "MOCK SIMULATOR" : "HARDWARE",
           opt_dry_run ? " [DRY-RUN]" : "");
    printf("==========================================================================\n");

    HarnessConfig cfg;
    config_load(&cfg, opt_cfg_path);
    audit_init(cfg.audit_log_path);

    printf("[INFO] Policy: COM=%s | BT_MAC=%s | CARD=%s (allow_any=%d) | Poll=%lums | Grace=%lums | MaxMisses=%d\n",
           cfg.flipper_com_port,
           cfg.target_phone_mac,
           cfg.authorized_card_id[0] ? cfg.authorized_card_id : "<EMPTY>",
           cfg.allow_any_valid_card,
           (unsigned long)cfg.poll_interval_ms,
           (unsigned long)cfg.unlock_grace_ms,
           cfg.nfc_max_misses);

    HarnessState state = STATE_GRACE_PERIOD;
    set_state(state);

    audit_log(state, "STARTUP", opt_mock ? (opt_dry_run ? "MOCK_DRY_RUN" : "MOCK") : (opt_dry_run ? "HW_DRY_RUN" : "HARDWARE"), "-");

    bool usb_ready_at_start = sensor_init(&cfg, opt_mock, opt_dry_run);
    bool usb_was_active     = usb_ready_at_start;
    if (!opt_mock) {
        if (usb_ready_at_start) {
            printf("[INFO] Flipper Zero connected on %s (PONG verified).\n", cfg.flipper_com_port);
        } else {
            printf("[WARN] Flipper Zero not ready on %s at startup; will retry every %lu ms.\n",
                   cfg.flipper_com_port, (unsigned long)cfg.reconnect_interval_ms);
        }
    }

    ULONGLONG grace_start_ms    = GetTickCount64();
    ULONGLONG last_reconnect_ms = GetTickCount64();
    int       nfc_miss_count    = 0;
    int       last_logged_miss  = 0;
    char      active_card_id[64] = {0};

    {
        char grace_msg[128];
        snprintf(grace_msg, sizeof(grace_msg),
                 "Entered grace period (%lu ms) - waiting for valid NFC card + Bluetooth phone...",
                 (unsigned long)cfg.unlock_grace_ms);
        audit_console_status(STATE_GRACE_PERIOD, grace_msg);
    }

    /* Main hardware-agnostic Dual-Presence State Machine loop */
    while (InterlockedCompareExchange(&g_stop_requested, 0, 0) == 0) {
        ULONGLONG poll_begin_ms = GetTickCount64();

        InputAction pre_input = sensor_poll_input();
        if (pre_input == INPUT_ACTION_QUIT) {
            break;
        }

        if (state == STATE_GRACE_PERIOD) {
            /* If session was locked externally during grace period, move to STATE_LOCKED */
            if (!opt_dry_run && sensor_is_session_locked()) {
                keep_awake_clear();
                state = STATE_LOCKED;
                set_state(state);
                audit_console_status(STATE_LOCKED, "OS session already locked; monitoring for unlock.");
                audit_log(STATE_LOCKED, "STATE_CHANGE", "OS_SESSION_LOCKED", "-");
            } else {
                /* Attempt periodic USB reconnect if reader was not connected at grace entry */
                if (!sensor_is_usb_connected()) {
                    ULONGLONG now_ms = GetTickCount64();
                    if ((now_ms - last_reconnect_ms) >= (ULONGLONG)cfg.reconnect_interval_ms) {
                        last_reconnect_ms = now_ms;
                        if (sensor_try_reconnect_usb()) {
                            usb_was_active = true;
                            audit_console_status(state, "Flipper Zero USB serial reconnected.");
                            audit_log(state, "RECONNECT", "USB_RECONNECTED", "-");
                        }
                    }
                }

                bool bt_pre  = sensor_is_bt_connected();
                bool bt_now  = bt_pre;
                char card_buf[64] = {0};
                bool nfc_ok       = false;
                bool locked_now   = false;

                if (sensor_is_usb_connected()) {
                    NfcReadStatus nfc_st = sensor_read_nfc(card_buf, sizeof(card_buf));
                    bool bt_post = sensor_is_bt_connected();
                    bt_now = bt_pre && bt_post;

                    if (nfc_st == NFC_READ_USB_DISCONNECTED) {
                        sensor_notify_usb_lost();
                        if (usb_was_active) {
                            usb_was_active = false;
                            trigger_lock(&state, "USB_DISCONNECTED", "-", false,
                                         &nfc_miss_count, &last_reconnect_ms);
                            locked_now = true;
                        }
                    } else if (nfc_st == NFC_READ_UNREGISTERED_TAG) {
                        trigger_lock(&state, "UNAUTHORIZED_CARD", "UNREGISTERED_TAG", true,
                                     &nfc_miss_count, &last_reconnect_ms);
                        locked_now = true;
                    } else if (nfc_st == NFC_READ_CARD_OK) {
                        if (!config_is_card_authorized(&cfg, card_buf)) {
                            trigger_lock(&state, "UNAUTHORIZED_CARD", card_buf, true,
                                         &nfc_miss_count, &last_reconnect_ms);
                            locked_now = true;
                        } else {
                            nfc_ok = true;
                            if (bt_now) {
                                /* Both Dual-Presence factors verified -> enter STATE_UNLOCKED */
                                strncpy(active_card_id, card_buf, sizeof(active_card_id) - 1);
                                active_card_id[sizeof(active_card_id) - 1] = '\0';
                                nfc_miss_count   = 0;
                                last_logged_miss = 0;
                                usb_was_active   = true;

                                keep_awake_enable();
                                state = STATE_UNLOCKED;
                                set_state(state);

                                char ok_msg[160];
                                snprintf(ok_msg, sizeof(ok_msg),
                                         "Dual-Presence verified (Card: %s, BT: %s). Session UNLOCKED & Keep-Awake ON.",
                                         active_card_id, cfg.target_phone_mac);
                                audit_console_status(STATE_UNLOCKED, ok_msg);
                                audit_log(STATE_UNLOCKED, "STATE_CHANGE", "DUAL_PRESENCE_OK", active_card_id);
                            }
                        }
                    }
                }

                /* Check UNLOCK_GRACE_MS timeout if still in STATE_GRACE_PERIOD */
                if (!locked_now && state == STATE_GRACE_PERIOD) {
                    ULONGLONG elapsed_ms = GetTickCount64() - grace_start_ms;
                    if (elapsed_ms >= (ULONGLONG)cfg.unlock_grace_ms) {
                        char diag_msg[192];
                        snprintf(diag_msg, sizeof(diag_msg),
                                 "Grace period expired: USB=%s | NFC=%s | BT(%s)=%s",
                                 sensor_is_usb_connected() ? "OK" : "DISCONNECTED",
                                 nfc_ok ? card_buf : "MISSING",
                                 cfg.target_phone_mac,
                                 bt_now ? "CONNECTED" : "DISCONNECTED");
                        audit_console_status(STATE_GRACE_PERIOD, diag_msg);
                        trigger_lock(&state, "GRACE_TIMEOUT", nfc_ok ? card_buf : "-", false,
                                     &nfc_miss_count, &last_reconnect_ms);
                    }
                }
            }
        } else if (state == STATE_UNLOCKED) {
            /* Maintain Keep-Awake continuously while in STATE_UNLOCKED */
            keep_awake_enable();

            /* If user manually locked Windows (Win+L), sync cleanly to STATE_LOCKED */
            if (!opt_dry_run && sensor_is_session_locked()) {
                keep_awake_clear();
                state          = STATE_LOCKED;
                nfc_miss_count = 0;
                set_state(state);
                audit_console_status(STATE_LOCKED, "Manual Windows lock detected; Keep-Awake cleared.");
                audit_log(STATE_LOCKED, "STATE_CHANGE", "MANUAL_OS_LOCK", active_card_id);
            } else {
                /* 1. Check Bluetooth BEFORE blocking Serial/NFC read (0-cycle tolerance) */
                if (!sensor_is_bt_connected()) {
                    trigger_lock(&state, "BT_LOST", active_card_id, false,
                                 &nfc_miss_count, &last_reconnect_ms);
                } else {
                    /* 2. Read NFC card through sensor abstraction layer */
                    char card_buf[64] = {0};
                    NfcReadStatus nfc_st = sensor_read_nfc(card_buf, sizeof(card_buf));

                    /* 3. Check Bluetooth IMMEDIATELY AFTER NFC read (0-cycle tolerance) */
                    if (!sensor_is_bt_connected()) {
                        trigger_lock(&state, "BT_LOST", active_card_id, false,
                                     &nfc_miss_count, &last_reconnect_ms);
                    } else if (nfc_st == NFC_READ_USB_DISCONNECTED) {
                        /* Fail-closed on USB cable removal / COM port failure */
                        sensor_notify_usb_lost();
                        usb_was_active = false;
                        trigger_lock(&state, "USB_DISCONNECTED", active_card_id, false,
                                     &nfc_miss_count, &last_reconnect_ms);
                    } else if (nfc_st == NFC_READ_UNREGISTERED_TAG) {
                        /* 0-cycle tolerance security incident */
                        trigger_lock(&state, "UNAUTHORIZED_CARD", "UNREGISTERED_TAG", true,
                                     &nfc_miss_count, &last_reconnect_ms);
                    } else if (nfc_st == NFC_READ_CARD_OK) {
                        if (!config_is_card_authorized(&cfg, card_buf)) {
                            /* Foreign card_id -> 0-cycle tolerance security incident */
                            trigger_lock(&state, "UNAUTHORIZED_CARD", card_buf, true,
                                         &nfc_miss_count, &last_reconnect_ms);
                        } else {
                            /* Authorized card still present */
                            strncpy(active_card_id, card_buf, sizeof(active_card_id) - 1);
                            active_card_id[sizeof(active_card_id) - 1] = '\0';
                            nfc_miss_count   = 0;
                            last_logged_miss = 0;
                        }
                    } else if (nfc_st == NFC_READ_NO_CARD) {
                        /* Debounce transient RF misses up to NFC_MAX_MISSES */
                        nfc_miss_count++;
                        if (nfc_miss_count >= cfg.nfc_max_misses) {
                            trigger_lock(&state, "NFC_REMOVED", active_card_id, false,
                                         &nfc_miss_count, &last_reconnect_ms);
                            active_card_id[0] = '\0';
                        } else if (nfc_miss_count != last_logged_miss) {
                            last_logged_miss = nfc_miss_count;
                            char miss_msg[128];
                            snprintf(miss_msg, sizeof(miss_msg),
                                     "NFC read miss %d/%d (RF debounce active)...",
                                     nfc_miss_count, cfg.nfc_max_misses);
                            audit_console_status(STATE_UNLOCKED, miss_msg);
                        }
                    }
                }
            }
        } else if (state == STATE_LOCKED) {
            /* Do NOT call LockWorkStation() again while locked. Monitor USB & OS session. */
            if (sensor_is_usb_connected()) {
                if (!sensor_check_usb_health()) {
                    usb_was_active = false;
                    last_reconnect_ms = GetTickCount64();
                    audit_console_status(STATE_LOCKED, "Flipper Zero USB connection lost while locked; will auto-reconnect.");
                    audit_log(STATE_LOCKED, "USB_LOST", "USB_DISCONNECTED", "-");
                }
            } else {
                ULONGLONG now_ms = GetTickCount64();
                if ((now_ms - last_reconnect_ms) >= (ULONGLONG)cfg.reconnect_interval_ms) {
                    last_reconnect_ms = now_ms;
                    if (sensor_try_reconnect_usb()) {
                        usb_was_active = true;
                        audit_console_status(STATE_LOCKED, "Flipper Zero USB serial reconnected.");
                        audit_log(STATE_LOCKED, "RECONNECT", "USB_RECONNECTED", "-");
                    }
                }
            }

            /* Detect transition from locked Windows session -> unlocked session */
            if (!sensor_is_session_locked()) {
                grace_start_ms   = GetTickCount64();
                nfc_miss_count   = 0;
                last_logged_miss = 0;
                active_card_id[0] = '\0';
                usb_was_active   = sensor_is_usb_connected();

                state = STATE_GRACE_PERIOD;
                set_state(state);

                char unlock_msg[160];
                snprintf(unlock_msg, sizeof(unlock_msg),
                         "Windows session unlocked -> entering grace period (%lu ms).",
                         (unsigned long)cfg.unlock_grace_ms);
                audit_console_status(STATE_GRACE_PERIOD, unlock_msg);
                audit_log(STATE_GRACE_PERIOD, "STATE_CHANGE", "SESSION_UNLOCKED", "-");
                continue;
            }
        }

        /* Responsive slice sleep up to POLL_INTERVAL_MS */
        while (InterlockedCompareExchange(&g_stop_requested, 0, 0) == 0) {
            ULONGLONG spent_ms = GetTickCount64() - poll_begin_ms;
            if (spent_ms >= (ULONGLONG)cfg.poll_interval_ms) {
                break;
            }
            ULONGLONG rem_ms = (ULONGLONG)cfg.poll_interval_ms - spent_ms;
            DWORD slice_ms = (rem_ms > 25ULL) ? 25U : (DWORD)rem_ms;
            Sleep(slice_ms);

            InputAction act = sensor_poll_input();
            if (act == INPUT_ACTION_QUIT) {
                InterlockedExchange(&g_stop_requested, 1);
                break;
            }
            if (act == INPUT_ACTION_STATE_CHANGED || act == INPUT_ACTION_UNLOCK_SESSION) {
                /* React immediately to interactive simulator event */
                break;
            }
        }
    }

    perform_safe_shutdown("USER_EXIT");
    DeleteCriticalSection(&g_shutdown_cs);
    return 0;
}
