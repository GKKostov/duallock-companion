#ifndef FLIPPER_BANK_H
#define FLIPPER_BANK_H

#ifdef __cplusplus
extern "C" {
#endif

#include <windows.h>

#define BUILDING_BANK_CORE_DLL // Ensure it exports from DLL
#ifdef BUILDING_BANK_CORE_DLL
#define BANK_CORE_API __declspec(dllexport)
#else
#define BANK_CORE_API __declspec(dllimport)
#endif

// --- Data Structures ---
#pragma pack(push, 1)
typedef struct {
    char card_id[64];        // Unique hardware token/ID read from Flipper Zero
    char holder_name[128];   // Account owner name
    double balance;          // Account balance in standard currency
    int is_active;           // Boolean flag (1 = Active, 0 = Suspended)
    int is_admin;            // Boolean flag (1 = Admin, 0 = Client)
} Account;
#pragma pack(pop)

#include <stdbool.h>

// --- Bank Core Functions (SQLite Database) ---
BANK_CORE_API int bank_init(const char* db_path);
BANK_CORE_API int bank_read(const char* card_id, Account* out_account);
BANK_CORE_API int bank_check_person(const char* card_id);
BANK_CORE_API int bank_sqlite_add(Account* acc);
BANK_CORE_API int bank_transaction(const char* from_card_id, const char* to_card_id, double amount);
BANK_CORE_API int bank_create_person(const char* card_id, const char* name, double balance);
BANK_CORE_API int bank_toggle_active(const char* card_id, int is_active);
BANK_CORE_API int bank_set_admin(const char* card_id, int is_admin);
BANK_CORE_API int bank_get_next_card_id(char* out_card_id, int max_len);
BANK_CORE_API int bank_update_balance(const char* card_id, double new_balance);
BANK_CORE_API int bank_get_all_accounts(Account* out_accounts, int max_count, int* out_count);
BANK_CORE_API int bank_delete_account(const char* card_id);
BANK_CORE_API int bank_add_money(const char* card_id, double amount);
BANK_CORE_API int bank_create_person_json(const char* card_id, const char* name, double balance, char* out_json, int max_len);
BANK_CORE_API int bank_read_json(const char* card_id, char* out_json, int max_len);
BANK_CORE_API int bank_get_all_accounts_json(char* out_json, int max_len);
BANK_CORE_API int bank_clear_database(void);

BANK_CORE_API int bank_close(void);

// --- Flipper Serial UART Functions ---
BANK_CORE_API HANDLE openSerialPort(const char* portName);
BANK_CORE_API const char* sendCommand(HANDLE hSerial, const char* command);
BANK_CORE_API bool flipper_init(void);
BANK_CORE_API void flipper_ping(void);
BANK_CORE_API const char* flipper_dump(void);
BANK_CORE_API const char* flipper_info(void);
BANK_CORE_API const char* flipper_read(void);
BANK_CORE_API const char* flipper_read_card(void);
BANK_CORE_API const char* flipper_write(const char* data);
BANK_CORE_API void closeSerialPort(HANDLE hSerial);

// --- AES Cryptography Functions ---
BANK_CORE_API int aes_encrypt(const char* input, char* output, const char* key);
BANK_CORE_API int aes_decrypt(const char* input, char* output, const char* key);

#ifdef __cplusplus
}
#endif

#endif // FLIPPER_BANK_H
