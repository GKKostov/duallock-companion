#ifndef HARNESS_SENSORS_H
#define HARNESS_SENSORS_H

#include <stdbool.h>
#include <stddef.h>
#include "config.h"

typedef enum {
    NFC_READ_NO_CARD = 0,        /* "" - No NFC tag currently detected */
    NFC_READ_CARD_OK,            /* Decrypted card_id read into buffer */
    NFC_READ_UNREGISTERED_TAG,   /* Physical tag without valid encrypted NDEF ("UNREGISTERED_TAG") */
    NFC_READ_USB_DISCONNECTED    /* Serial handle closed / USB cable unplugged */
} NfcReadStatus;

typedef enum {
    INPUT_ACTION_NONE = 0,
    INPUT_ACTION_STATE_CHANGED,  /* Mock sensor toggled; run state check immediately */
    INPUT_ACTION_UNLOCK_SESSION, /* Simulated session unlock ([U] in --dry-run) */
    INPUT_ACTION_QUIT            /* [Q] pressed */
} InputAction;

/* Lists all paired/remembered/connected Bluetooth devices and their MAC + fConnected status. */
int sensor_list_bluetooth_devices(void);

/* Initializes real hardware (Flipper Serial + Win32 BT) or --mock simulator. */
bool sensor_init(const HarnessConfig* cfg, bool mock_mode, bool dry_run);

/* Releases hardware handles (COM port) safely. */
void sensor_shutdown(void);

/* USB / Serial connection management for Flipper Zero (or mock USB cable). */
bool sensor_is_usb_connected(void);
bool sensor_check_usb_health(void);
void sensor_notify_usb_lost(void);
bool sensor_try_reconnect_usb(void);

/* Reads NFC card through abstraction layer (Flipper Zero CLI or mock state). */
NfcReadStatus sensor_read_nfc(char* out_card_id, size_t out_size);

/* Checks cached Bluetooth connection status for TARGET_PHONE_MAC (< 1 ms, no inquiry). */
bool sensor_is_bt_connected(void);

/* Checks if Windows workstation session is locked (Winlogon / Secure Desktop). */
bool sensor_is_session_locked(void);

/* Locks workstation (or sets simulated lock in --dry-run mode). */
void sensor_lock_workstation(void);
void sensor_mark_dry_run_unlocked(void);

/* Non-blocking keyboard poll (_kbhit / _getch) for --mock and --dry-run controls. */
InputAction sensor_poll_input(void);

/* Prints interactive simulator controls banner in --mock mode. */
void sensor_print_mock_menu(void);

#endif /* HARNESS_SENSORS_H */
