#ifndef HC_EMERGENCY_H
#define HC_EMERGENCY_H

#include <stdbool.h>
#include <stdint.h>

#include "hc_types.h"
#include "diagnostic_config.h"

typedef struct {
    bool latched;
    uint32_t generation;
    int64_t timestamp_us;
    hc_emergency_reason_t reason;
    uint32_t cause_flags;
    uint32_t cause_occurrences[HC_EMERGENCY_REASON_COUNT];
} hc_emergency_state_t;

bool hc_emergency_init(void);
/* Sole publisher: HC_Safety (task context). First cause remains latched.
 * Return true means latch stored, not that physical shutdown occurred. */
bool hc_emergency_publish(hc_emergency_reason_t reason);
bool hc_emergency_get(hc_emergency_state_t *copy);

/* The admission reservation, permission, latch and fault inhibit share one lock.
 * Normal foundation has no grant API. Render reserves/releases one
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

/* One bounded command-bound authorization; no latch clear or ON commit in M05.D.
 * Control posts/cancels, Safety resolves. New causes invalidate under the
 * admission lock, including repeated causes within the same generation. */
typedef enum {
    HC_RECOVERY_NONE = 0, HC_RECOVERY_PENDING, HC_RECOVERY_DENIED,
    HC_RECOVERY_PROVISIONAL, HC_RECOVERY_CANCELLED
} hc_recovery_status_t;
typedef struct {
    hc_command_t command;
    hc_recovery_status_t status;
    uint32_t blockers;
    uint32_t requests, denied, provisional, cancelled;
} hc_recovery_record_t;
bool hc_recovery_request(const hc_command_t *command);
bool hc_recovery_get(hc_recovery_record_t *copy);
bool hc_recovery_resolve(const hc_command_t *command, uint32_t blockers);
bool hc_recovery_cancel(const hc_command_t *command);


#endif
