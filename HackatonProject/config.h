#ifndef HARNESS_CONFIG_H
#define HARNESS_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define DEFAULT_CONFIG_PATH          "config.ini"
#define DEFAULT_FLIPPER_COM_PORT     "\\\\.\\COM3"
#define DEFAULT_TARGET_PHONE_MAC     "AA:BB:CC:DD:EE:FF"
#define DEFAULT_AUTHORIZED_CARD_ID   "EMP-001"
#define DEFAULT_ALLOW_ANY_VALID_CARD 0
#define DEFAULT_POLL_INTERVAL_MS     500
#define DEFAULT_NFC_MAX_MISSES       2
#define DEFAULT_UNLOCK_GRACE_MS      5000
#define DEFAULT_RECONNECT_MS         2000
#define DEFAULT_AUDIT_LOG_PATH       "audit.log"

typedef struct {
    char     flipper_com_port[64];
    char     target_phone_mac[32];
    uint64_t target_phone_mac_ull;
    bool     target_phone_mac_valid;
    char     authorized_card_id[64];
    int      allow_any_valid_card;
    uint32_t poll_interval_ms;
    int      nfc_max_misses;
    uint32_t unlock_grace_ms;
    uint32_t reconnect_interval_ms;
    char     audit_log_path[260];
} HarnessConfig;

/* Loads settings from config_path (or built-in defaults if file is missing). */
void config_load(HarnessConfig* cfg, const char* config_path);

/* Parses "AA:BB:CC:DD:EE:FF" (or "AA-BB-CC-DD-EE-FF") into 48-bit BTH_ADDR integer. */
bool config_parse_bt_mac(const char* mac_str, uint64_t* out_ull);

/* Checks whether a non-empty card_id is authorized under current fail-closed policy. */
bool config_is_card_authorized(const HarnessConfig* cfg, const char* card_id);

#endif /* HARNESS_CONFIG_H */
