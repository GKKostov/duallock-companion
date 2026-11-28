#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

/* Mandatory header order per specification: <windows.h> BEFORE <bluetoothapis.h> */
#include <windows.h>
#include <bluetoothapis.h>
#include <conio.h>
#include <stdio.h>
#include <string.h>

#include "sensors.h"
#include "flipper_bank.h"

typedef enum {
    MOCK_CARD_NONE = 0,
    MOCK_CARD_AUTHORIZED,
    MOCK_CARD_UNAUTHORIZED
} MockCardState;

static HarnessConfig    g_sensor_cfg;
static bool             g_mock_mode        = false;
static bool             g_dry_run          = false;
static HANDLE           g_serial_handle    = NULL;
static CRITICAL_SECTION g_serial_cs;
static bool             g_serial_cs_ready  = false;

/* Simulator state (--mock) */
static MockCardState    g_mock_card        = MOCK_CARD_NONE;
static bool             g_mock_bt          = false;
static bool             g_mock_usb_plugged = true;
static bool             g_mock_usb_session = true;

/* Virtual OS lock tracking for --dry-run and Windows 10/11 LockApp/WTS tracking */
static bool             g_dry_run_locked   = false;
static bool             g_os_was_locked    = false;
static ULONGLONG        g_lock_request_ms  = 0;
static volatile LONG    g_wts_locked       = 0;
static volatile LONG    g_wts_available    = 0;
static HANDLE           g_wts_thread       = NULL;

#ifndef WM_WTSSESSION_CHANGE
#define WM_WTSSESSION_CHANGE 0x02B1
#endif
#ifndef WTS_SESSION_LOCK
#define WTS_SESSION_LOCK     0x7
#endif
#ifndef WTS_SESSION_UNLOCK
#define WTS_SESSION_UNLOCK   0x8
#endif
#ifndef NOTIFY_FOR_THIS_SESSION
#define NOTIFY_FOR_THIS_SESSION 0
#endif

typedef BOOL (WINAPI *PFN_WTSRegisterSessionNotification)(HWND, DWORD);

static LRESULT CALLBACK wts_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_WTSSESSION_CHANGE) {
        if (wparam == WTS_SESSION_LOCK) {
            InterlockedExchange(&g_wts_locked, 1);
        } else if (wparam == WTS_SESSION_UNLOCK) {
            InterlockedExchange(&g_wts_locked, 0);
        }
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

static DWORD WINAPI wts_monitor_thread(LPVOID param) {
    (void)param;
    HMODULE hWts = LoadLibraryA("wtsapi32.dll");
    if (!hWts) return 0;

    PFN_WTSRegisterSessionNotification pfnReg = NULL;
    {
        FARPROC raw = GetProcAddress(hWts, "WTSRegisterSessionNotification");
        memcpy(&pfnReg, &raw, sizeof(pfnReg));
    }
    if (!pfnReg) {
        FreeLibrary(hWts);
        return 0;
    }

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = wts_wnd_proc;
    wc.hInstance     = GetModuleHandleA(NULL);
    wc.lpszClassName = "HarnessWtsSessionMonitor";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!hwnd) {
        FreeLibrary(hWts);
        return 0;
    }

    if (pfnReg(hwnd, NOTIFY_FOR_THIS_SESSION)) {
        InterlockedExchange(&g_wts_available, 1);
        MSG msg;
        while (GetMessageA(&msg, NULL, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    DestroyWindow(hwnd);
    FreeLibrary(hWts);
    return 0;
}

static bool is_foreground_lock_app(void) {
    HWND fg = GetForegroundWindow();
    if (fg == NULL) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0) {
        return false;
    }
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc == NULL) {
        return false;
    }
    char exe_path[MAX_PATH] = {0};
    DWORD sz = MAX_PATH;
    bool is_lock = false;
    if (QueryFullProcessImageNameA(hProc, 0, exe_path, &sz)) {
        const char* base = strrchr(exe_path, '\\');
        base = base ? (base + 1) : exe_path;
        if (_stricmp(base, "LockApp.exe") == 0 || _stricmp(base, "LogonUI.exe") == 0) {
            is_lock = true;
        }
    }
    CloseHandle(hProc);
    return is_lock;
}

static void format_bt_mac(const BLUETOOTH_ADDRESS* addr, char* out_buf, size_t out_size) {
    snprintf(out_buf, out_size, "%02X:%02X:%02X:%02X:%02X:%02X",
             (unsigned)addr->rgBytes[5], (unsigned)addr->rgBytes[4],
             (unsigned)addr->rgBytes[3], (unsigned)addr->rgBytes[2],
             (unsigned)addr->rgBytes[1], (unsigned)addr->rgBytes[0]);
}

static bool probe_real_os_locked(void) {
    SetLastError(0);
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    if (hDesk == NULL) {
        DWORD err = GetLastError();
        /* Only ERROR_ACCESS_DENIED indicates Winlogon / Secure Desktop;
           ignore transient ERROR_BUSY (170) so active sessions never false-lock */
        if (err == ERROR_ACCESS_DENIED) {
            return true;
        }
        return (InterlockedCompareExchange(&g_wts_locked, 0, 0) != 0) || is_foreground_lock_app();
    }

    char desk_name[64] = {0};
    DWORD needed = 0;
    bool is_winlogon = false;
    if (GetUserObjectInformationA(hDesk, UOI_NAME, desk_name, (DWORD)(sizeof(desk_name) - 1), &needed)) {
        if (_stricmp(desk_name, "Winlogon") == 0) {
            is_winlogon = true;
        }
    }

    /* Mandatory CloseDesktop to prevent handle leaks */
    CloseDesktop(hDesk);

    if (is_winlogon) {
        return true;
    }
    /* Windows 10/11 displays LockApp.exe on Default desktop before PIN prompt */
    if (InterlockedCompareExchange(&g_wts_locked, 0, 0) != 0 || is_foreground_lock_app()) {
        return true;
    }
    return false;
}

int sensor_list_bluetooth_devices(void) {
    BLUETOOTH_DEVICE_SEARCH_PARAMS search_params;
    BLUETOOTH_DEVICE_INFO device_info;

    memset(&search_params, 0, sizeof(search_params));
    search_params.dwSize               = sizeof(BLUETOOTH_DEVICE_SEARCH_PARAMS);
    search_params.fReturnAuthenticated = TRUE;
    search_params.fReturnRemembered    = TRUE;
    search_params.fReturnUnknown       = FALSE;
    search_params.fReturnConnected     = TRUE;
    search_params.fIssueInquiry        = FALSE;
    search_params.cTimeoutMultiplier   = 0;
    search_params.hRadio               = NULL;

    memset(&device_info, 0, sizeof(device_info));
    device_info.dwSize = sizeof(BLUETOOTH_DEVICE_INFO);

    printf("==========================================================================\n");
    printf(" Paired / Remembered Windows Bluetooth Devices (Cached, No Inquiry)\n");
    printf("==========================================================================\n");
    printf(" %-19s | %-11s | %-8s | %s\n", "MAC Address", "Connected", "Paired", "Device Name");
    printf("--------------------------------------------------------------------------\n");

    HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&search_params, &device_info);
    if (hFind == NULL) {
        DWORD err = GetLastError();
        if (err == ERROR_NO_MORE_ITEMS) {
            printf(" (No paired/remembered Bluetooth devices found or Bluetooth is disabled)\n");
        } else {
            printf(" (Bluetooth enumeration unavailable, Win32 error code: %lu)\n", (unsigned long)err);
        }
        printf("==========================================================================\n");
        return 0;
    }

    int count = 0;
    do {
        char mac_str[24];
        char name_utf8[512] = {0};

        format_bt_mac(&device_info.Address, mac_str, sizeof(mac_str));
        int conv = WideCharToMultiByte(CP_UTF8, 0, device_info.szName, -1,
                                       name_utf8, (int)sizeof(name_utf8) - 1, NULL, NULL);
        if (conv <= 0 || name_utf8[0] == '\0') {
            strncpy(name_utf8, "<Unnamed>", sizeof(name_utf8) - 1);
        }

        printf(" %-19s | %-11s | %-8s | %s\n",
               mac_str,
               device_info.fConnected ? "TRUE (YES)" : "FALSE (NO)",
               device_info.fAuthenticated ? "YES" : (device_info.fRemembered ? "REM" : "NO"),
               name_utf8);
        count++;

        memset(&device_info, 0, sizeof(device_info));
        device_info.dwSize = sizeof(BLUETOOTH_DEVICE_INFO);
    } while (BluetoothFindNextDevice(hFind, &device_info));

    BluetoothFindDeviceClose(hFind);

    printf("--------------------------------------------------------------------------\n");
    printf(" Total devices found: %d\n", count);
    printf("==========================================================================\n");
    return 0;
}

void sensor_print_mock_menu(void) {
    const char* mock_card_label = (g_sensor_cfg.authorized_card_id[0] != '\0')
                                  ? g_sensor_cfg.authorized_card_id
                                  : "(empty AUTHORIZED_CARD_ID)";
    printf("\n");
    printf("+----------------------------------------------------------------------+\n");
    printf("|                    MOCK HARDWARE SIMULATOR (--mock)                  |\n");
    printf("+----------------------------------------------------------------------+\n");
    printf("|  [1] Place / Remove authorized NFC card (%-26s) |\n", mock_card_label);
    printf("|  [2] Place unauthorized NFC card (UNREGISTERED_TAG)                  |\n");
    printf("|  [3] Connect / Disconnect Bluetooth phone (%-24s) |\n", g_sensor_cfg.target_phone_mac);
    printf("|  [4] Unplug / Plug Flipper Zero USB cable                            |\n");
    if (g_dry_run) {
        printf("|  [U] Simulate Windows session unlock (when in STATE_LOCKED)          |\n");
    }
    printf("|  [Q] Quit cleanly                                                    |\n");
    printf("+----------------------------------------------------------------------+\n\n");
    fflush(stdout);
}

bool sensor_init(const HarnessConfig* cfg, bool mock_mode, bool dry_run) {
    if (!g_serial_cs_ready) {
        InitializeCriticalSection(&g_serial_cs);
        g_serial_cs_ready = true;
    }
    if (g_wts_thread == NULL) {
        g_wts_thread = CreateThread(NULL, 0, wts_monitor_thread, NULL, 0, NULL);
        Sleep(20); /* Allow WTS message window to register before loop starts */
    }

    if (cfg) {
        g_sensor_cfg = *cfg;
    }
    g_mock_mode        = mock_mode;
    g_dry_run          = dry_run;
    g_dry_run_locked   = false;
    g_os_was_locked    = probe_real_os_locked();
    g_lock_request_ms  = 0;

    if (g_mock_mode) {
        g_mock_card        = MOCK_CARD_NONE;
        g_mock_bt          = false;
        g_mock_usb_plugged = true;
        g_mock_usb_session = true;
        sensor_print_mock_menu();
        printf("[MOCK] Initial state: USB=CONNECTED | NFC=NONE | BT=DISCONNECTED\n");
        fflush(stdout);
        return true;
    }

    return sensor_try_reconnect_usb();
}

void sensor_shutdown(void) {
    if (!g_serial_cs_ready) return;

    EnterCriticalSection(&g_serial_cs);
    if (!g_mock_mode && g_serial_handle != NULL && g_serial_handle != INVALID_HANDLE_VALUE) {
        closeSerialPort(g_serial_handle);
        g_serial_handle = NULL;
    }
    LeaveCriticalSection(&g_serial_cs);
}

bool sensor_is_usb_connected(void) {
    if (g_mock_mode) {
        return g_mock_usb_session;
    }
    if (!g_serial_cs_ready) return false;

    EnterCriticalSection(&g_serial_cs);
    bool connected = (g_serial_handle != NULL && g_serial_handle != INVALID_HANDLE_VALUE);
    LeaveCriticalSection(&g_serial_cs);
    return connected;
}

static bool verify_serial_handle_alive_locked(void) {
    if (g_serial_handle == NULL || g_serial_handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD comm_errors = 0;
    COMSTAT comm_stat;
    DCB dcb;
    memset(&comm_stat, 0, sizeof(comm_stat));
    memset(&dcb, 0, sizeof(dcb));
    dcb.DCBlength = sizeof(DCB);

    if (!ClearCommError(g_serial_handle, &comm_errors, &comm_stat) ||
        !GetCommState(g_serial_handle, &dcb)) {
        closeSerialPort(g_serial_handle);
        g_serial_handle = NULL;
        return false;
    }
    return true;
}

bool sensor_check_usb_health(void) {
    if (g_mock_mode) {
        if (!g_mock_usb_plugged && g_mock_usb_session) {
            g_mock_usb_session = false;
            return false;
        }
        return g_mock_usb_session;
    }

    if (!g_serial_cs_ready) return false;
    EnterCriticalSection(&g_serial_cs);
    bool alive = verify_serial_handle_alive_locked();
    LeaveCriticalSection(&g_serial_cs);
    return alive;
}

void sensor_notify_usb_lost(void) {
    if (g_mock_mode) {
        g_mock_usb_session = false;
        return;
    }
    if (!g_serial_cs_ready) return;

    EnterCriticalSection(&g_serial_cs);
    if (g_serial_handle != NULL && g_serial_handle != INVALID_HANDLE_VALUE) {
        closeSerialPort(g_serial_handle);
        g_serial_handle = NULL;
    }
    LeaveCriticalSection(&g_serial_cs);
}

bool sensor_try_reconnect_usb(void) {
    if (g_mock_mode) {
        if (g_mock_usb_plugged) {
            g_mock_usb_session = true;
            return true;
        }
        return false;
    }

    if (!g_serial_cs_ready) return false;

    EnterCriticalSection(&g_serial_cs);
    if (g_serial_handle != NULL && g_serial_handle != INVALID_HANDLE_VALUE) {
        closeSerialPort(g_serial_handle);
        g_serial_handle = NULL;
    }

    HANDLE h = openSerialPort(g_sensor_cfg.flipper_com_port);
    if (h != NULL && h != INVALID_HANDLE_VALUE) {
        if (flipper_init()) {
            g_serial_handle = h;
            LeaveCriticalSection(&g_serial_cs);
            return true;
        }
        closeSerialPort(h);
    }
    LeaveCriticalSection(&g_serial_cs);
    return false;
}

NfcReadStatus sensor_read_nfc(char* out_card_id, size_t out_size) {
    if (out_card_id && out_size > 0) {
        out_card_id[0] = '\0';
    }

    if (g_mock_mode) {
        if (!g_mock_usb_plugged || !g_mock_usb_session) {
            g_mock_usb_session = false;
            return NFC_READ_USB_DISCONNECTED;
        }
        switch (g_mock_card) {
            case MOCK_CARD_NONE:
                return NFC_READ_NO_CARD;
            case MOCK_CARD_UNAUTHORIZED:
                if (out_card_id && out_size > 0) {
                    strncpy(out_card_id, "UNREGISTERED_TAG", out_size - 1);
                    out_card_id[out_size - 1] = '\0';
                }
                return NFC_READ_UNREGISTERED_TAG;
            case MOCK_CARD_AUTHORIZED: {
                const char* sim_id = (g_sensor_cfg.authorized_card_id[0] != '\0')
                                     ? g_sensor_cfg.authorized_card_id
                                     : DEFAULT_AUTHORIZED_CARD_ID;
                if (out_card_id && out_size > 0) {
                    strncpy(out_card_id, sim_id, out_size - 1);
                    out_card_id[out_size - 1] = '\0';
                }
                return NFC_READ_CARD_OK;
            }
            default:
                return NFC_READ_NO_CARD;
        }
    }

    if (!g_serial_cs_ready) return NFC_READ_USB_DISCONNECTED;

    EnterCriticalSection(&g_serial_cs);
    if (!verify_serial_handle_alive_locked()) {
        LeaveCriticalSection(&g_serial_cs);
        return NFC_READ_USB_DISCONNECTED;
    }

    const char* raw_card = flipper_read_card();
    if (raw_card != NULL && strcmp(raw_card, "UNREGISTERED_TAG") == 0) {
        /* When a valid card is being placed onto the Flipper antenna, usb_nfc ndef can
           momentarily fail while usb_nfc info sees the UID. Re-read once after 80 ms to
           confirm before declaring UNREGISTERED_TAG (still 0 poll-cycle tolerance). */
        Sleep(80);
        if (verify_serial_handle_alive_locked()) {
            raw_card = flipper_read_card();
        }
    }

    /* Re-verify COM port immediately after UART exchange to catch surprise USB removal */
    if (!verify_serial_handle_alive_locked()) {
        LeaveCriticalSection(&g_serial_cs);
        return NFC_READ_USB_DISCONNECTED;
    }

    char local_copy[128] = {0};
    if (raw_card != NULL) {
        strncpy(local_copy, raw_card, sizeof(local_copy) - 1);
    }
    LeaveCriticalSection(&g_serial_cs);

    if (local_copy[0] == '\0') {
        return NFC_READ_NO_CARD;
    }
    if (strcmp(local_copy, "UNREGISTERED_TAG") == 0) {
        if (out_card_id && out_size > 0) {
            strncpy(out_card_id, "UNREGISTERED_TAG", out_size - 1);
            out_card_id[out_size - 1] = '\0';
        }
        return NFC_READ_UNREGISTERED_TAG;
    }

    if (out_card_id && out_size > 0) {
        strncpy(out_card_id, local_copy, out_size - 1);
        out_card_id[out_size - 1] = '\0';
    }
    return NFC_READ_CARD_OK;
}

bool sensor_is_bt_connected(void) {
    /* Fail-closed if TARGET_PHONE_MAC is not configured (syntactically invalid) */
    if (!g_sensor_cfg.target_phone_mac_valid) {
        return false;
    }

    if (g_mock_mode) {
        return g_mock_bt;
    }

    /*
     * BLE GATT bridge (ble_bridge.py) writes one of these strings to ble_status.txt:
     *   "CONNECTED\n"    — phone is in range and responding to PINGs
     *   "DISCONNECTED\n" — phone absent, grace expired, or bridge not running
     *
     * Fail-closed: if the file is missing or unreadable, treat as DISCONNECTED.
     */
    FILE* f = fopen("ble_status.txt", "r");
    if (!f) {
        return false;
    }
    char buf[32] = {0};
    bool connected = false;
    if (fgets(buf, (int)sizeof(buf), f) != NULL) {
        connected = (strncmp(buf, "CONNECTED", 9) == 0);
    }
    fclose(f);
    return connected;
}

bool sensor_is_session_locked(void) {
    bool real_locked = probe_real_os_locked();

    if (g_dry_run) {
        /* If user actually locked and then unlocked real Windows, clear dry-run lock too */
        if (g_os_was_locked && !real_locked) {
            g_dry_run_locked = false;
        }
        g_os_was_locked = real_locked;
        return g_dry_run_locked || real_locked;
    }

    if (real_locked) {
        return true;
    }
    /* Hold locked state briefly while Windows transitions into LockApp / Winlogon */
    if (g_lock_request_ms != 0 && (GetTickCount64() - g_lock_request_ms) < 2000ULL) {
        return true;
    }
    return false;
}

void sensor_lock_workstation(void) {
    if (g_dry_run) {
        g_dry_run_locked = true;
        printf("[DRY-RUN] LockWorkStation() triggered (press [U] to simulate session unlock)\n");
        fflush(stdout);
        return;
    }

    g_lock_request_ms = GetTickCount64();
    if (LockWorkStation()) {
        if (InterlockedCompareExchange(&g_wts_available, 0, 0) != 0) {
            /* Keep session marked locked until kernel WTS_SESSION_UNLOCK arrives */
            InterlockedExchange(&g_wts_locked, 1);
        }
    } else {
        DWORD err = GetLastError();
        printf("[ERROR] LockWorkStation() failed (Win32 error: %lu)!\n", (unsigned long)err);
        fflush(stdout);
    }
}

void sensor_mark_dry_run_unlocked(void) {
    g_dry_run_locked = false;
}

InputAction sensor_poll_input(void) {
    if (!g_mock_mode && !g_dry_run) {
        return INPUT_ACTION_NONE;
    }

    InputAction action = INPUT_ACTION_NONE;
    while (_kbhit()) {
        int ch = _getch();
        if (ch == 0 || ch == 0xE0) {
            /* Consume extended function/arrow key second byte */
            (void)_getch();
            continue;
        }

        if (ch == 'q' || ch == 'Q') {
            if (g_mock_mode) {
                printf("[MOCK] [Q] Quit requested.\n");
                fflush(stdout);
                return INPUT_ACTION_QUIT;
            }
        } else if ((ch == 'u' || ch == 'U') && g_dry_run) {
            if (g_dry_run_locked) {
                g_dry_run_locked = false;
                printf("[DRY-RUN] [U] Simulated Windows session unlock.\n");
                fflush(stdout);
                action = INPUT_ACTION_UNLOCK_SESSION;
            }
        } else if (g_mock_mode) {
            switch (ch) {
                case '1':
                    if (g_mock_card == MOCK_CARD_AUTHORIZED) {
                        g_mock_card = MOCK_CARD_NONE;
                        printf("[MOCK] [1] Authorized NFC card REMOVED.\n");
                    } else {
                        g_mock_card = MOCK_CARD_AUTHORIZED;
                        printf("[MOCK] [1] Authorized NFC card PLACED (%s).\n",
                               g_sensor_cfg.authorized_card_id[0] != '\0'
                                   ? g_sensor_cfg.authorized_card_id
                                   : DEFAULT_AUTHORIZED_CARD_ID);
                    }
                    fflush(stdout);
                    action = INPUT_ACTION_STATE_CHANGED;
                    break;

                case '2':
                    g_mock_card = MOCK_CARD_UNAUTHORIZED;
                    printf("[MOCK] [2] Unauthorized NFC card PLACED (UNREGISTERED_TAG).\n");
                    fflush(stdout);
                    action = INPUT_ACTION_STATE_CHANGED;
                    break;

                case '3':
                    g_mock_bt = !g_mock_bt;
                    printf("[MOCK] [3] Bluetooth phone (%s): %s.\n",
                           g_sensor_cfg.target_phone_mac,
                           g_mock_bt ? "CONNECTED" : "DISCONNECTED");
                    fflush(stdout);
                    action = INPUT_ACTION_STATE_CHANGED;
                    break;

                case '4':
                    g_mock_usb_plugged = !g_mock_usb_plugged;
                    if (!g_mock_usb_plugged) {
                        printf("[MOCK] [4] Flipper Zero USB cable UNPLUGGED.\n");
                    } else {
                        printf("[MOCK] [4] Flipper Zero USB cable PLUGGED IN (awaiting auto-reconnect).\n");
                    }
                    fflush(stdout);
                    action = INPUT_ACTION_STATE_CHANGED;
                    break;

                default:
                    break;
            }
        }
    }
    return action;
}
