#ifndef HC_SNAPSHOTS_H
#define HC_SNAPSHOTS_H

#include <stdbool.h>

#include "hc_types.h"

bool hc_snapshots_init(void);

bool hc_snapshots_publish_control(const hc_control_state_t *snapshot);
bool hc_snapshots_get_control(hc_control_state_t *copy);

bool hc_snapshots_publish_render(const hc_render_state_t *snapshot);
bool hc_snapshots_get_render(hc_render_state_t *copy);
bool hc_snapshots_peek_render(hc_render_state_t *copy);
/* Distinct from the Control-owned mailbox; bounded, copy-only access. */
bool hc_snapshots_publish_render_metrics(const hc_render_snapshot_t *snapshot);
bool hc_snapshots_get_render_metrics(hc_render_snapshot_t *copy);
bool hc_snapshots_ack_render_completion(uint64_t frame_id);
bool hc_snapshots_get_render_ack(uint64_t *frame_id);

/* Telemetry owner only; bounded copy, retry publication on contention. */
bool hc_snapshots_publish_telemetry(const hc_telemetry_snapshot_t *snapshot);
bool hc_snapshots_get_telemetry(hc_telemetry_snapshot_t *copy);
/* One bounded copy for the Telemetry owner; neither source is synthesized. */
bool hc_snapshots_get_telemetry_inputs(hc_control_state_t *control, hc_safety_snapshot_t *safety);

bool hc_snapshots_publish_safety(const hc_safety_snapshot_t *snapshot);
bool hc_snapshots_get_safety(hc_safety_snapshot_t *copy);

bool hc_snapshots_publish_system(const hc_system_snapshot_t *snapshot);
bool hc_snapshots_get_system(hc_system_snapshot_t *copy);
/* Network diagnostics: never wait for the Monitor/foundation snapshot. */
bool hc_snapshots_try_get_system(hc_system_snapshot_t *copy);

#endif
