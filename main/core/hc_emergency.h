#ifndef HC_EMERGENCY_H
#define HC_EMERGENCY_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_types.h"
#include "diagnostic_config.h"

typedef struct {
    bool latched;
    uint32_t generation;
    uint64_t admission_epoch;
    int64_t timestamp_us;
    hc_emergency_reason_t reason;
    uint32_t cause_flags;
    uint32_t cause_occurrences[HC_EMERGENCY_REASON_COUNT];
    /* Retained incident identity, not a recovery permission. Saturating. */
    uint64_t incident_revision;
    int64_t clear_timestamp_us;
    bool clear_time_valid;
} hc_emergency_state_t;

bool hc_emergency_init(void);
/* Sole publisher: HC_Safety (task context). First cause remains latched.
 * Return true means latch stored, not that physical shutdown occurred. */
bool hc_emergency_publish(hc_emergency_reason_t reason);
bool hc_emergency_get(hc_emergency_state_t *copy);
/* Communication owner only, after authenticated service checks. Validate
 * the supplied expected epoch/generation at the authority lock and stamp
 * local receipt time. No queue operation or output grant under this lock.
 * Qualified network Recovery additionally checks incident revision and expiry. */
hc_command_result_t hc_network_command_admission(hc_command_t *command);
/* Read-only authority and effective TX permission at the same admission-lock
 * linearization point. No I/O, grant, reservation or recovery operation. */
bool hc_emergency_get_authority(hc_emergency_state_t *copy, bool *tx_permission);

/* The admission reservation, permission, latch and fault inhibit share one lock.
 * Control grants only through the selected profile. Render reserves/releases one
 * outstanding operation. None of these calls performs I/O.
 */
#if HC_DIAG_TEST_BLACK_FRAME_TX
/* Control only, once after RELEASE in the isolated diagnostic build.
 * Returns the absolute monotonic expiry; cannot regrant after revoke. */
bool hc_tx_admission_grant_black_test(int64_t *deadline_us);
#endif
#if HC_DIAG_TEST_STATIC_DIRTY
bool hc_tx_admission_grant_static_test(int64_t *deadline_us);
/* Read-only grant epoch and Render-owned terminal success, under admission lock. */
bool hc_tx_admission_static_status(int64_t *deadline_us, bool *done);
bool hc_tx_admission_static_done(void); /* Render only */
#endif
#if HC_DIAG_TEST_DYNAMIC_30FPS
/* Control only, once after RELEASE; fixed 60 s admission window. */
bool hc_tx_admission_grant_dynamic_test(int64_t *deadline_us);
#endif
#if !HC_DIAG_ACTIVE_PROFILE
/* Control-only, independent of the mailbox. Both checks are linearized with
 * emergency publication. No GPIO or driver call is made under this lock. */
bool hc_tx_admission_start_check(uint32_t generation, uint64_t epoch);
bool hc_tx_admission_grant(uint32_t generation, uint64_t epoch);
#endif
bool hc_tx_admission_revoke(void);
bool hc_tx_admission_allowed(void);
bool hc_tx_admission_reserve(void);
bool hc_tx_admission_release(void);

typedef enum {
    HC_RENDER_FAULT_NONE = 0,
    HC_RENDER_FAULT_ENCODE,
    HC_RENDER_FAULT_SUBMISSION,
    HC_RENDER_FAULT_RESULT,
    HC_RENDER_FAULT_DESCRIPTOR,
    HC_RENDER_FAULT_TIMEOUT,
    HC_RENDER_FAULT_ADMISSION,
    HC_RENDER_FAULT_TIMER,
    HC_RENDER_FAULT_SOURCE
} hc_render_fault_reason_t;

typedef struct {
    hc_render_fault_reason_t first_reason, last_reason;
    int32_t first_error, last_error;
    int64_t first_timestamp_us, last_timestamp_us;
    uint32_t count;
} hc_render_fault_t;

/* Render writes; Safety consumes. Store/inhibit before notification; no mutex. */
bool hc_render_fault_publish(hc_render_fault_reason_t reason, int32_t error);
bool hc_render_fault_get(hc_render_fault_t *copy);

/* Control owns retained power faults and shutdown results. Both use the same
 * short admission lock, not the snapshot mutex. Safety owns latch publication. */
typedef struct {
    uint32_t flags, count;
    int32_t first_error;
    int64_t first_timestamp_us;
} hc_power_fault_t;
bool hc_power_fault_publish(uint32_t flags, int32_t error);
bool hc_power_fault_get(hc_power_fault_t *copy);
bool hc_shutdown_record_publish(const hc_shutdown_record_t *record);
bool hc_shutdown_record_get(hc_shutdown_record_t *copy);
/* Last generation-bound incident shutdown, independent of later ordinary OFF.
 * Read-only; zero valid flag means no matching shutdown yet. */
bool hc_incident_shutdown_get(hc_shutdown_record_t *copy);

/* One bounded command-bound authorization; only Safety commits latch clear.
 * Control posts/cancels, Safety resolves. New causes invalidate under the
 * admission lock, including repeated causes within the same generation. */
typedef enum {
    HC_RECOVERY_NONE = 0, HC_RECOVERY_PENDING, HC_RECOVERY_DENIED,
    HC_RECOVERY_PROVISIONAL, HC_RECOVERY_CANCELLED,
    HC_RECOVERY_COMMIT_REQUESTED, HC_RECOVERY_COMMITTED, HC_RECOVERY_CONSUMED
} hc_recovery_status_t;
typedef struct {
    hc_command_t command;
    hc_recovery_status_t status;
    uint32_t blockers;
    uint32_t requests, denied, provisional, cancelled, committed, consumed;
} hc_recovery_record_t;
bool hc_recovery_request(const hc_command_t *command);
bool hc_recovery_get(hc_recovery_record_t *copy);
bool hc_recovery_resolve(const hc_command_t *command, uint32_t blockers);
bool hc_recovery_cancel(const hc_command_t *command);
/* Control requests final commit only after rechecking inactive/quiescent
 * guards. Safety re-evaluates and clears the latch in resolve(). Control
 * consumes that exact one-time commit before starting; no TX grant here. */
#if !HC_DIAG_ACTIVE_PROFILE
bool hc_recovery_request_commit(const hc_command_t *command);
bool hc_recovery_take_commit(const hc_command_t *command, uint64_t *new_epoch);
#endif


#endif
