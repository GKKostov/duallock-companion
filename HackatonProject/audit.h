#ifndef HARNESS_AUDIT_H
#define HARNESS_AUDIT_H

#include <stdbool.h>

typedef enum {
    STATE_GRACE_PERIOD = 0,
    STATE_UNLOCKED,
    STATE_LOCKED
} HarnessState;

const char* audit_state_name(HarnessState state);

bool audit_init(const char* log_path);
void audit_close(void);

/* Writes: YYYY-MM-DD HH:MM:SS | STATE | EVENT | REASON | CARD_ID and flushes immediately. */
void audit_log(HarnessState state, const char* event, const char* reason, const char* card_id);

/* Prints timestamped console status line without spamming unchanged polls. */
void audit_console_status(HarnessState state, const char* message);

/* Emits brief system audio alert on lock or unauthorized card incident. */
void audit_alert_sound(bool security_incident);

#endif /* HARNESS_AUDIT_H */
