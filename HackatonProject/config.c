#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "config.h"

static void trim_string(char* str) {
    if (!str) return;

    /* Strip inline comments preceded by whitespace (; or #) */
    for (size_t i = 1; str[i] != '\0'; i++) {
        if ((str[i] == ';' || str[i] == '#') &&
            (str[i - 1] == ' ' || str[i - 1] == '\t')) {
            str[i] = '\0';
            break;
        }
    }

    /* Trim leading whitespace */
    char* start = str;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != str) {
        memmove(str, start, strlen(start) + 1);
    }

    /* Trim trailing whitespace */
    size_t len = strlen(str);
    while (len > 0 && isspace((unsigned char)str[len - 1])) {
        str[--len] = '\0';
    }
}

static void normalize_com_port(char* port_buf, size_t buf_size) {
    if (!port_buf || buf_size < 6 || port_buf[0] == '\0') return;
    if (strncmp(port_buf, "\\\\.\\", 4) != 0) {
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "\\\\.\\%s", port_buf);
        size_t len = strlen(tmp);
        if (len >= buf_size) {
            len = buf_size - 1;
        }
        memcpy(port_buf, tmp, len);
        port_buf[len] = '\0';
    }
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool config_parse_bt_mac(const char* mac_str, uint64_t* out_ull) {
    if (!mac_str || !out_ull) return false;
    if (strlen(mac_str) != 17) return false;

    char sep = mac_str[2];
    if (sep != ':' && sep != '-') return false;

    uint64_t result = 0;
    for (int i = 0; i < 6; i++) {
        int pos = i * 3;
        if (i > 0 && mac_str[pos - 1] != sep) return false;
        int hi = hex_nibble(mac_str[pos]);
        int lo = hex_nibble(mac_str[pos + 1]);
        if (hi < 0 || lo < 0) return false;
        uint8_t byte_val = (uint8_t)((hi << 4) | lo);
        result = (result << 8) | (uint64_t)byte_val;
    }

    if (result == 0) return false; /* Reject 00:00:00:00:00:00 */
    *out_ull = result;
    return true;
}

void config_load(HarnessConfig* cfg, const char* config_path) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));

    const char* effective_path = (config_path && config_path[0] != '\0')
                                 ? config_path
                                 : DEFAULT_CONFIG_PATH;

    /* Resolve full path so Win32 GetPrivateProfile* does not search C:\Windows */
    char full_path[MAX_PATH] = {0};
    DWORD path_len = GetFullPathNameA(effective_path, MAX_PATH, full_path, NULL);
    const char* ini_path = (path_len > 0 && path_len < MAX_PATH) ? full_path : effective_path;

    DWORD attrs = GetFileAttributesA(ini_path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        printf("[WARN] Config file '%s' not found. Using built-in defaults.\n", effective_path);
    } else {
        printf("[INFO] Loaded configuration from '%s'.\n", ini_path);
    }

    GetPrivateProfileStringA(
        "SecurityHarness", "FLIPPER_COM_PORT", DEFAULT_FLIPPER_COM_PORT,
        cfg->flipper_com_port, (DWORD)sizeof(cfg->flipper_com_port), ini_path);
    trim_string(cfg->flipper_com_port);
    if (cfg->flipper_com_port[0] == '\0') {
        strncpy(cfg->flipper_com_port, DEFAULT_FLIPPER_COM_PORT, sizeof(cfg->flipper_com_port) - 1);
    }
    normalize_com_port(cfg->flipper_com_port, sizeof(cfg->flipper_com_port));

    GetPrivateProfileStringA(
        "SecurityHarness", "TARGET_PHONE_MAC", DEFAULT_TARGET_PHONE_MAC,
        cfg->target_phone_mac, (DWORD)sizeof(cfg->target_phone_mac), ini_path);
    trim_string(cfg->target_phone_mac);

    /* Note: Do NOT substitute fallback when key exists as empty string "" in INI! */
    GetPrivateProfileStringA(
        "SecurityHarness", "AUTHORIZED_CARD_ID",
        (attrs == INVALID_FILE_ATTRIBUTES) ? DEFAULT_AUTHORIZED_CARD_ID : "",
        cfg->authorized_card_id, (DWORD)sizeof(cfg->authorized_card_id), ini_path);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        /* Distinguish missing key vs explicitly empty key AUTHORIZED_CARD_ID= */
        char sentinel_buf[64] = {0};
        const char* sentinel = "__MISSING_KEY_SENTINEL__";
        GetPrivateProfileStringA(
            "SecurityHarness", "AUTHORIZED_CARD_ID", sentinel,
            sentinel_buf, (DWORD)sizeof(sentinel_buf), ini_path);
        if (strcmp(sentinel_buf, sentinel) == 0) {
            strncpy(cfg->authorized_card_id, DEFAULT_AUTHORIZED_CARD_ID, sizeof(cfg->authorized_card_id) - 1);
        }
    }
    trim_string(cfg->authorized_card_id);

    cfg->allow_any_valid_card = (int)GetPrivateProfileIntA(
        "SecurityHarness", "ALLOW_ANY_VALID_CARD", DEFAULT_ALLOW_ANY_VALID_CARD, ini_path);

    int poll_ms = (int)GetPrivateProfileIntA(
        "SecurityHarness", "POLL_INTERVAL_MS", DEFAULT_POLL_INTERVAL_MS, ini_path);
    cfg->poll_interval_ms = (poll_ms >= 50) ? (uint32_t)poll_ms : DEFAULT_POLL_INTERVAL_MS;

    int max_misses = (int)GetPrivateProfileIntA(
        "SecurityHarness", "NFC_MAX_MISSES", DEFAULT_NFC_MAX_MISSES, ini_path);
    cfg->nfc_max_misses = (max_misses >= 1) ? max_misses : DEFAULT_NFC_MAX_MISSES;

    int grace_ms = (int)GetPrivateProfileIntA(
        "SecurityHarness", "UNLOCK_GRACE_MS", DEFAULT_UNLOCK_GRACE_MS, ini_path);
    cfg->unlock_grace_ms = (grace_ms >= 500) ? (uint32_t)grace_ms : DEFAULT_UNLOCK_GRACE_MS;

    int reconnect_ms = (int)GetPrivateProfileIntA(
        "SecurityHarness", "RECONNECT_INTERVAL_MS", DEFAULT_RECONNECT_MS, ini_path);
    cfg->reconnect_interval_ms = (reconnect_ms >= 250) ? (uint32_t)reconnect_ms : DEFAULT_RECONNECT_MS;

    GetPrivateProfileStringA(
        "SecurityHarness", "AUDIT_LOG_PATH", DEFAULT_AUDIT_LOG_PATH,
        cfg->audit_log_path, (DWORD)sizeof(cfg->audit_log_path), ini_path);
    trim_string(cfg->audit_log_path);
    if (cfg->audit_log_path[0] == '\0') {
        strncpy(cfg->audit_log_path, DEFAULT_AUDIT_LOG_PATH, sizeof(cfg->audit_log_path) - 1);
    }

    cfg->target_phone_mac_valid = config_parse_bt_mac(
        cfg->target_phone_mac, &cfg->target_phone_mac_ull);

    if (!cfg->target_phone_mac_valid) {
        printf("[WARN] Misconfiguration: Invalid TARGET_PHONE_MAC '%s' (expected AA:BB:CC:DD:EE:FF). "
               "Bluetooth check will fail-closed!\n", cfg->target_phone_mac);
    }

    if (cfg->allow_any_valid_card == 0 && cfg->authorized_card_id[0] == '\0') {
        printf("[WARN] Misconfiguration: ALLOW_ANY_VALID_CARD=0 with empty AUTHORIZED_CARD_ID! "
               "All NFC cards will be rejected (fail-closed).\n");
    }
}

bool config_is_card_authorized(const HarnessConfig* cfg, const char* card_id) {
    if (!cfg || !card_id || card_id[0] == '\0') return false;
    if (strcmp(card_id, "UNREGISTERED_TAG") == 0) return false;

    if (cfg->allow_any_valid_card != 0) {
        return true;
    }

    /* Fail-closed when ALLOW_ANY_VALID_CARD == 0 */
    if (cfg->authorized_card_id[0] == '\0') {
        return false;
    }
    return strcmp(card_id, cfg->authorized_card_id) == 0;
}
