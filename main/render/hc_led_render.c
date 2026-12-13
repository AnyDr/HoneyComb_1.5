#include "hc_led_render.h"
#include "animation_engine.h"
#include "hc_led_transport.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hc_render_schedule.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "freertos/task.h"
#include "diagnostic_config.h"
#include "animation_config.h"
#if HC_ENABLE_FIRE_SIMULATION && !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
#define HC_RENDER_FULL_FRAME_ENABLED 1
#include "fire_simulation.h"
#include "hc_frozen_frames.h"
#else
#define HC_RENDER_FULL_FRAME_ENABLED 0
#endif
#if HC_DIAG_TEST_HEADLESS_RENDER
#include <inttypes.h>
#endif

static const char *const TAG = "HC_RENDER";
static hc_led_frame_t s_frame;
static TaskHandle_t s_owner;
static esp_timer_handle_t s_timer;
static bool s_timer_failed, s_operational, s_job_valid, s_mandatory_pending;
static bool s_snapshot_pending;
static hc_render_schedule_t s_schedule;
static hc_render_job_t s_job;
static uint64_t s_frame_id, s_effect_epoch, s_last_completion_us;
static bool s_last_completion_valid;
static hc_render_snapshot_t s_metrics;
typedef struct {
    bool valid;
    size_t slot;
    uint64_t id, due_us, submitted_us;
    hc_frame_metadata_t metadata;
    bool pose_valid;
    hc_animation_frame_snapshot_t pose;
} hc_render_slot_t;
static hc_render_slot_t s_ready_frame, s_inflight_frame;
#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
static uint64_t s_activation_revision, s_user_epoch, s_drain_revision;
static hc_animation_id_t s_activation_id;
static hc_animation_frame_snapshot_t s_confirmed_pose;
#endif
#if HC_RENDER_FULL_FRAME_ENABLED
static hc_frozen_frames_t s_frozen;
#endif

static bool is_owner(void)
{
    return s_owner != NULL && xTaskGetCurrentTaskHandle() == s_owner;
}

static void add(uint64_t *value, uint64_t delta)
{
    *value = delta > UINT64_MAX - *value ? UINT64_MAX : *value + delta;
}

static void timing(hc_render_timing_t *stat, uint64_t elapsed)
{
    /* Keep a coherent lifetime aggregate if either accumulator saturates. */
    if (stat->count == UINT64_MAX || elapsed > UINT64_MAX - stat->sum_us) return;
    if (!stat->count || elapsed < stat->min_us) stat->min_us = elapsed;
    if (elapsed > stat->max_us) stat->max_us = elapsed;
    ++stat->count;
    stat->sum_us += elapsed;
}

static uint64_t now_us(void) { return (uint64_t)esp_timer_get_time(); }

static void timer_wake(void *arg)
{
    /* ESP_TIMER_TASK context, wake hint only; no rendering or SPI here. */
    TaskHandle_t owner = arg;
    xTaskNotifyIndexed(owner, HC_NOTIFY_INDEX, HC_NOTIFY_RENDER_TIMER, eSetBits);
}

static void timer_fault(esp_err_t err)
{
    if (!s_timer_failed) {
        s_timer_failed = true;
        (void)hc_render_fault_publish(HC_RENDER_FAULT_TIMER, err);
        ESP_LOGE(TAG, "Render timer failed: %s; TX inhibited", esp_err_to_name(err));
    }
}


void hc_led_render_abort(void)
{
    if (s_timer != NULL) {
        const esp_err_t stop = esp_timer_stop(s_timer);
        if (stop != ESP_OK && stop != ESP_ERR_INVALID_STATE)
            ESP_LOGE(TAG, "Timer stop failed: %s", esp_err_to_name(stop));
        const esp_err_t deleted = esp_timer_delete(s_timer);
        if (deleted == ESP_OK) s_timer = NULL;
        else ESP_LOGE(TAG, "Timer delete failed: %s; reboot required", esp_err_to_name(deleted));
    }
    const esp_err_t err = hc_led_transport_abort();
    if (err != ESP_OK) ESP_LOGE(TAG, "Abort cleanup failed: %s; reboot required", esp_err_to_name(err));
}

esp_err_t hc_led_render_prepare(void)
{
    esp_err_t err = hc_animation_engine_init();
    if (err != ESP_OK) return err;
#if HC_RENDER_FULL_FRAME_ENABLED
    hc_frozen_frames_init(&s_frozen);
#endif
    err = hc_led_transport_init();
    if (err != ESP_OK) return err;
    err = hc_led_frame_clear(&s_frame);
    if (err != ESP_OK) goto failed;
    /* Hold every prepared slot until all are exercised, then release them.
     * This proves the configured buffer count without issuing a transaction.
     */
    size_t slots[HC_LED_DMA_BUFFER_COUNT];
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        err = hc_led_transport_prepare(&s_frame, 255U, &slots[i]);
        if (err != ESP_OK) goto failed;
    }
    for (size_t i = 0; i < HC_LED_DMA_BUFFER_COUNT; ++i) {
        err = hc_led_transport_discard(slots[i]);
        if (err != ESP_OK) goto failed;
    }
    s_owner = xTaskGetCurrentTaskHandle();
    const esp_timer_create_args_t timer_args = {
        .callback = timer_wake, .arg = s_owner, .dispatch_method = ESP_TIMER_TASK,
        .name = "HC_RenderWake",
    };
    err = esp_timer_create(&timer_args, &s_timer);
    if (err != ESP_OK) goto failed;
    ESP_LOGI(TAG, "Framebuffer=%zu B; %u RAM black frames prepared/discarded; all slots FREE; no TX",
             sizeof(s_frame), (unsigned)HC_LED_DMA_BUFFER_COUNT);
    return ESP_OK;
failed:
    ESP_LOGE(TAG, "RAM frame preparation failed: %s", esp_err_to_name(err));
    hc_led_render_abort();
    return err;
}

/* A held mandatory completion cannot be evicted by ordinary frame updates. */
static void record_completion(const hc_render_slot_t *frame, hc_frame_result_t result)
{
    const hc_render_completion_t completion = {.valid = true, .frame_id = frame->id,
        .timestamp_us = (int64_t)now_us(), .metadata = frame->metadata, .result = result};
    s_metrics.latest_completion = completion;
    if (frame->metadata.mandatory && s_mandatory_pending) {
        s_metrics.mandatory_completion = completion;
        s_mandatory_pending = false;
    }
}

static void drop_ready(void)
{
    if (!s_ready_frame.valid) return;
    (void)hc_led_transport_discard(s_ready_frame.slot);
    s_ready_frame.valid = false;
    add(&s_metrics.dropped, 1U);
}

static uint64_t next_id(void)
{
    if (s_frame_id == UINT64_MAX) {
        (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_ERR_INVALID_STATE);
        return 0;
    }
    return ++s_frame_id;
}

static void cancel_job(hc_frame_result_t result)
{
    if (s_mandatory_pending) {
        hc_render_slot_t endpoint = {.metadata = s_job.metadata};
        if (s_ready_frame.valid) endpoint = s_ready_frame;
        else if (s_inflight_frame.valid && s_inflight_frame.metadata.mandatory)
            endpoint = s_inflight_frame;
        else endpoint.id = next_id();
        if (endpoint.id != 0U) record_completion(&endpoint, result);
        else s_mandatory_pending = false;
    }
    drop_ready();
    s_job_valid = false;
    s_schedule.active = false;
}

#if HC_DIAG_TEST_STATIC_DIRTY
static esp_err_t static_test_source(hc_led_frame_t *frame, uint64_t elapsed,
                                    const hc_frame_metadata_t *metadata)
{
    (void)elapsed;
    if (metadata->request_revision != 2U) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        const esp_err_t err = hc_led_frame_set_pixel(frame, i, 0x55U, 0xAAU, 0x0FU);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
#endif

#if HC_DIAG_TEST_HEADLESS_RENDER || HC_DIAG_TEST_DYNAMIC_30FPS
/* Same deterministic normalized GRB pattern in both synthetic benchmarks. */
static void fill_synthetic(hc_led_frame_t *frame, uint8_t phase)
{
    for (size_t i = 0; i < HC_LED_PIXEL_COUNT; ++i) {
        const uint8_t value = (uint8_t)(i + phase);
        const size_t offset = i * HC_LED_COLOR_BYTES_PER_PIXEL;
        frame->grb[offset] = value;
        frame->grb[offset + 1U] = (uint8_t)(value ^ 0x55U);
        frame->grb[offset + 2U] = (uint8_t)~value;
    }
}
#endif

#if HC_DIAG_TEST_DYNAMIC_30FPS
static esp_err_t dynamic_test_source(hc_led_frame_t *frame, uint64_t elapsed,
                                     const hc_frame_metadata_t *metadata)
{
    (void)elapsed;
    (void)metadata;
    /* Scheduler has taken the slot, including any skipped periods. */
    fill_synthetic(frame, (uint8_t)(s_schedule.next_slot - 1U));
    return ESP_OK;
}
#endif

esp_err_t hc_led_render_request(const hc_render_job_t *job)
{
    if (!job || (unsigned)job->metadata.kind > HC_FRAME_BLACK ||
        (unsigned)job->request_kind > HC_RENDER_REQUEST_BLACK ||
        job->request_kind == HC_RENDER_REQUEST_DRAIN ||
        (job->request_kind == HC_RENDER_REQUEST_NONE && !job->source &&
         job->metadata.kind != HC_FRAME_BLACK) ||
        (job->request_kind != HC_RENDER_REQUEST_NONE &&
         (job->source ||
          (job->request_kind == HC_RENDER_REQUEST_USER && job->metadata.kind != HC_FRAME_USER) ||
          ((job->request_kind == HC_RENDER_REQUEST_ON || job->request_kind == HC_RENDER_REQUEST_OFF) &&
           (job->metadata.kind != HC_FRAME_SYSTEM || job->metadata.mandatory ||
            !job->period_us || job->transition_started_us < 0)) ||
          (job->request_kind == HC_RENDER_REQUEST_BLACK &&
           (job->metadata.kind != HC_FRAME_BLACK || !job->metadata.mandatory)))) ||
        (job->metadata.mandatory && job->period_us != 0U) ||
        (job->period_us && job->period_us < HC_RENDER_30FPS_PERIOD_US)) return ESP_ERR_INVALID_ARG;
    if (HC_DIAG_TEST_HEADLESS_RENDER || !is_owner() || !s_operational ||
        !hc_tx_admission_allowed() || s_timer_failed ||
        s_mandatory_pending || s_metrics.mandatory_completion.valid) return ESP_ERR_INVALID_STATE;
#if HC_DIAG_TEST_BLACK_FRAME_TX || HC_DIAG_TEST_STATIC_DIRTY || HC_DIAG_TEST_DYNAMIC_30FPS
    if (job->request_kind != HC_RENDER_REQUEST_NONE) return ESP_ERR_INVALID_ARG;
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX
    /* No ordinary frame producer in this build; allow only the fixed endpoint. */
    if (job->metadata.kind != HC_FRAME_BLACK || !job->metadata.mandatory ||
        job->metadata.request_revision != 1U || job->metadata.settings_revision != 0U ||
        job->metadata.power_revision != 0U || job->period_us != 0U || job->source ||
        job->brightness != 255U || !job->restart_effect) return ESP_ERR_INVALID_ARG;
#elif HC_DIAG_TEST_STATIC_DIRTY
    const uint64_t rev = job->metadata.request_revision;
    if (rev < 1U || rev > HC_DIAG_STATIC_FRAMES || job->metadata.mandatory ||
        job->metadata.settings_revision != rev || job->metadata.power_revision != 0U ||
        job->period_us || job->brightness != 255U || !job->restart_effect ||
        job->metadata.kind != (rev == 2U ? HC_FRAME_SYSTEM : HC_FRAME_BLACK) ||
        job->source != (rev == 2U ? static_test_source : NULL)) return ESP_ERR_INVALID_ARG;
#elif HC_DIAG_TEST_DYNAMIC_30FPS
    if (job->metadata.kind != HC_FRAME_SYSTEM || job->metadata.mandatory ||
        job->metadata.request_revision != 1U || job->metadata.settings_revision != 0U ||
        job->metadata.power_revision != 0U || job->period_us != HC_RENDER_30FPS_PERIOD_US ||
        job->brightness != 128U || !job->restart_effect || job->source != dynamic_test_source)
        return ESP_ERR_INVALID_ARG;
#endif
    hc_emergency_state_t emergency;
    if (!hc_emergency_get(&emergency) || emergency.latched ||
        emergency.generation != job->metadata.emergency_generation) return ESP_ERR_INVALID_STATE;
    if (s_metrics.requested_valid && job->metadata.request_revision <= s_metrics.requested_revision)
        return ESP_ERR_INVALID_STATE;
    const uint64_t now = now_us();
    const bool replace_slot = s_ready_frame.valid && s_schedule.active && job->period_us &&
        s_job.period_us == job->period_us && !job->restart_effect && s_schedule.next_slot != 0U;
    if (!hc_render_schedule_set(&s_schedule, job->period_us, now, job->restart_effect))
        return ESP_ERR_INVALID_ARG;
    /* An unsent ordinary slot may be replaced by the latest revision. */
    if (replace_slot) --s_schedule.next_slot;
    drop_ready();
    if (!s_job_valid || job->restart_effect) s_effect_epoch = now;
    s_job = *job;
    s_job_valid = true;
    s_mandatory_pending = job->metadata.mandatory;
    s_metrics.requested_valid = true;
    s_metrics.requested_revision = job->metadata.request_revision;
    return ESP_OK;
}

static void collect_result(void)
{
    hc_led_tx_result_t result = {0};
    const esp_err_t err = hc_led_transport_service(&result);
    bool presentation_fault = false;
    if (result.returned) {
        add(&s_metrics.returned, 1U);
        if (!s_inflight_frame.valid || s_inflight_frame.slot != result.slot) {
            (void)hc_render_fault_publish(HC_RENDER_FAULT_DESCRIPTOR, ESP_ERR_INVALID_STATE);
        } else {
            const uint64_t now = now_us();
            if (result.successful) {
                add(&s_metrics.completed, 1U);
                s_metrics.completed_valid = true;
                s_metrics.completed_revision = s_inflight_frame.metadata.request_revision;
                timing(&s_metrics.tx_time, now - s_inflight_frame.submitted_us);
                if (s_last_completion_valid) timing(&s_metrics.frame_interval, now - s_last_completion_us);
                s_last_completion_us = now;
                s_last_completion_valid = true;
            }
            hc_emergency_state_t emergency;
            const bool authorized = hc_tx_admission_allowed() && hc_emergency_get(&emergency) &&
                !emergency.latched && emergency.generation == s_inflight_frame.metadata.emergency_generation;
#if HC_RENDER_FULL_FRAME_ENABLED
            if (result.successful && authorized && s_inflight_frame.pose_valid &&
                s_inflight_frame.metadata.kind == HC_FRAME_USER &&
                s_inflight_frame.pose.full_frame_snapshot &&
                !hc_frozen_frames_confirm(&s_frozen, s_inflight_frame.id)) {
                presentation_fault = true;
                (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_ERR_INVALID_STATE);
            }
#endif
            record_completion(&s_inflight_frame, !result.successful || presentation_fault ? HC_FRAME_FAILED :
                authorized ? HC_FRAME_COMPLETED : HC_FRAME_INTERRUPTED);
#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
            if (result.successful && authorized && !presentation_fault && s_inflight_frame.pose_valid &&
                s_inflight_frame.metadata.kind == HC_FRAME_USER) {
                s_confirmed_pose = s_inflight_frame.pose;
                s_metrics.confirmed_user = s_metrics.latest_completion;
            }
#endif
        }
        s_inflight_frame.valid = false;
    }
    if (err != ESP_OK || presentation_fault) cancel_job(HC_FRAME_FAILED);
}

#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
/* Interpret only value-copy mailbox requests. A drain stops the scheduler,
 * drops unsent READY, and retains in-flight DMA until its matching result. */
static void production_service(void)
{
    if (s_mandatory_pending || s_metrics.mandatory_completion.valid) return;
    hc_render_state_t request;
    if (hc_snapshots_peek_render(&request) && request.valid &&
        request.request_kind != HC_RENDER_REQUEST_NONE &&
        request.request_revision > s_metrics.requested_revision) {
        hc_emergency_state_t e;
        if (!hc_emergency_get(&e) || e.latched ||
            request.emergency_generation != e.generation) return;
        const uint64_t now = now_us();
        if (request.timestamp_us < 0 || (uint64_t)request.timestamp_us > now)
            goto fault;
        if (request.request_kind == HC_RENDER_REQUEST_DRAIN) {
            drop_ready();
            s_job_valid = false;
            s_schedule.active = false;
            s_drain_revision = request.request_revision;
            s_metrics.requested_valid = true;
            s_metrics.requested_revision = request.request_revision;
        } else {
            const bool user = request.request_kind == HC_RENDER_REQUEST_USER;
            const bool black = request.request_kind == HC_RENDER_REQUEST_BLACK;
            const bool visual = request.request_kind == HC_RENDER_REQUEST_ON ||
                                request.request_kind == HC_RENDER_REQUEST_OFF;
            if (!user && !black && !visual) goto fault;
            hc_render_job_t j = {
                .metadata = {.request_revision = request.request_revision,
                    .settings_revision = request.settings_revision,
                    .power_revision = request.power_revision,
                    .emergency_generation = request.emergency_generation,
                    .kind = user ? HC_FRAME_USER : black ? HC_FRAME_BLACK : HC_FRAME_SYSTEM,
                    .mandatory = request.mandatory,
                    .animation_id = request.animation_id, .parameter = request.parameter,
                    .brightness = request.brightness},
                .brightness = request.brightness,
                .request_kind = request.request_kind,
                .transition_started_us = request.timestamp_us,
                .restart_effect = true,
                .period_us = visual ? HC_RENDER_30FPS_PERIOD_US : 0U,
            };
            if (user) {
                const hc_animation_descriptor_t *d;
                if (!request.activation_revision ||
                    hc_animation_registry_find(request.animation_id, &d) != ESP_OK)
                    goto fault;
                j.period_us = request.mandatory ? 0U : d->frame_interval_us;
                j.restart_effect = request.activation_revision != s_activation_revision;
                if (!j.restart_effect && s_activation_id != request.animation_id) goto fault;
                if (j.restart_effect) {
                    if (hc_animation_engine_activate(request.animation_id, request.parameter) != ESP_OK)
                        goto fault;
                    s_user_epoch = now;
                    s_activation_revision = request.activation_revision;
                    s_activation_id = request.animation_id;
                }
            } else if (request.request_kind == HC_RENDER_REQUEST_OFF &&
                (!s_metrics.confirmed_user.valid ||
                 s_metrics.confirmed_user.metadata.emergency_generation != e.generation ||
                 !s_drain_revision || s_metrics.drained_request_revision != s_drain_revision)) {
                goto fault;
            }
            if (hc_led_render_request(&j) != ESP_OK) {
                /* A concurrent trip is cancellation, not a new Render fault. */
                if (!hc_tx_admission_allowed()) return;
                goto fault;
            }
            s_drain_revision = 0;
        }
    }
    if (s_drain_revision && s_metrics.drained_request_revision != s_drain_revision) {
        hc_led_transport_info_t info;
        if (hc_led_transport_get_info(&info) && info.ready && !info.faulted &&
            info.free_count == HC_LED_DMA_BUFFER_COUNT && !info.outstanding_count &&
            !info.ready_count && !info.quarantine_count)
            s_metrics.drained_request_revision = s_drain_revision;
    }
    return;
fault:
    (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_ERR_INVALID_STATE);
    cancel_job(HC_FRAME_FAILED);
}
#endif

static void prepare_due(void)
{
    const uint64_t now = now_us();
    if (!s_job_valid) return;
    hc_led_transport_info_t info;
    if (!hc_led_transport_get_info(&info)) return;
    const uint64_t next = hc_render_schedule_next(&s_schedule);
    uint64_t eligible = now;
    if (s_job.period_us && next > now && info.outstanding_count && info.free_count &&
        !s_ready_frame.valid && next - now <= HC_RENDER_PREPARE_LEAD_US)
        eligible = next; /* prepare at most one future slot, only in double mode */
    if (next > eligible) return;
    /* A static/mandatory request waits for ownership instead of disappearing. */
    if (!s_job.period_us && !info.free_count && !s_ready_frame.valid) return;
    uint64_t due, skipped;
    if (!hc_render_schedule_take(&s_schedule, eligible, &due, &skipped)) return;
    add(&s_metrics.missed, skipped);
    drop_ready();
    if (!info.free_count && !info.ready_count) { add(&s_metrics.missed, 1U); return; }
    const uint64_t id = next_id();
    if (!id) { cancel_job(HC_FRAME_FAILED); return; }
    const uint64_t start = now_us();
    uint8_t brightness = s_job.brightness;
    hc_animation_frame_snapshot_t pose = {0};
    bool pose_valid = false;
    esp_err_t generated;
#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
    if (s_job.request_kind == HC_RENDER_REQUEST_USER) {
        generated = start < s_user_epoch || start > INT64_MAX ? ESP_ERR_INVALID_STATE :
            hc_animation_engine_render(&s_frame, s_job.metadata.parameter,
                (int64_t)(start - s_user_epoch), brightness, &pose);
        pose_valid = generated == ESP_OK;
    } else if (s_job.request_kind == HC_RENDER_REQUEST_ON || s_job.request_kind == HC_RENDER_REQUEST_OFF) {
        hc_system_transition_frame_t transition;
        const bool on = s_job.request_kind == HC_RENDER_REQUEST_ON;
        const int64_t origin = s_job.transition_started_us;
        generated = start > INT64_MAX || origin < 0 || start < (uint64_t)origin ?
            ESP_ERR_INVALID_STATE : hc_animation_engine_transition_at(on,
                (int64_t)start - origin, brightness, on ? 0 : s_confirmed_pose.brightness, &transition);
        if (generated == ESP_OK) {
            const hc_led_frame_t *source_frame = NULL;
#if HC_RENDER_FULL_FRAME_ENABLED
            if (!on && transition.stage == HC_SYSTEM_TRANSITION_BLEND &&
                s_confirmed_pose.full_frame_snapshot) {
                source_frame = hc_frozen_frames_get(&s_frozen, s_metrics.confirmed_user.frame_id);
                if (!source_frame) generated = ESP_ERR_INVALID_STATE;
            }
#endif
            if (generated == ESP_OK)
                generated = hc_animation_engine_render_transition_with_frame(&s_frame, &transition,
                    on ? NULL : &s_confirmed_pose, source_frame, &brightness);
        }
    } else
#endif
    generated = s_job.metadata.kind == HC_FRAME_BLACK ? hc_led_frame_clear(&s_frame) :
        s_job.source(&s_frame, start - s_effect_epoch, &s_job.metadata);
#if HC_RENDER_FULL_FRAME_ENABLED
    if (generated == ESP_OK && pose_valid && pose.full_frame_snapshot)
        hc_frozen_frames_stage(&s_frozen, &s_frame, id);
#else
    if (generated == ESP_OK && pose_valid && pose.full_frame_snapshot)
        generated = ESP_ERR_INVALID_STATE;
#endif
    const uint64_t encoded_start = now_us();
    timing(&s_metrics.render_time, encoded_start - start);
    if (generated != ESP_OK) {
        (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, generated);
        cancel_job(HC_FRAME_FAILED);
        return;
    }
    size_t slot;
    const esp_err_t err = hc_led_transport_prepare(&s_frame, brightness, &slot);
    timing(&s_metrics.encode_time, now_us() - encoded_start);
    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_FOUND && s_job.period_us) { add(&s_metrics.missed, 1U); return; }
        hc_render_fault_t fault;
        if (!hc_render_fault_get(&fault) || fault.count == 0U)
            (void)hc_render_fault_publish(HC_RENDER_FAULT_ENCODE, err);
        cancel_job(HC_FRAME_FAILED);
        return;
    }
    s_ready_frame = (hc_render_slot_t){.valid = true, .slot = slot, .id = id,
        .due_us = due, .metadata = s_job.metadata, .pose_valid = pose_valid, .pose = pose};
    add(&s_metrics.prepared, 1U);
    s_metrics.prepared_valid = true;
    s_metrics.prepared_revision = s_job.metadata.request_revision;
    /* A computation that crosses the next slot is stale, never sent in a burst. */
    if (s_job.period_us && hc_render_schedule_next(&s_schedule) <= now_us()) {
        drop_ready();
        uint64_t late_due, late_missed;
        if (hc_render_schedule_take(&s_schedule, now_us(), &late_due, &late_missed)) {
            add(&s_metrics.missed, late_missed);
            add(&s_metrics.missed, 1U);
        }
    }
}

static void submit_ready(void)
{
    if (!s_ready_frame.valid || hc_led_transport_has_outstanding()) return;
    const uint64_t now = now_us();
    if (now < s_ready_frame.due_us) return;
#if HC_RENDER_FULL_FRAME_ENABLED
    const bool full = s_ready_frame.pose_valid && s_ready_frame.pose.full_frame_snapshot;
    if (full && !hc_frozen_frames_ready_matches(&s_frozen, s_ready_frame.id)) {
        (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_ERR_INVALID_STATE);
        cancel_job(HC_FRAME_FAILED);
        return;
    }
#endif
    timing(&s_metrics.jitter, now - s_ready_frame.due_us);
    const esp_err_t err = hc_led_transport_submit(s_ready_frame.slot);
    if (err == ESP_OK) {
#if HC_RENDER_FULL_FRAME_ENABLED
        if (full) hc_frozen_frames_submit(&s_frozen);
#endif
        s_inflight_frame = s_ready_frame;
        s_inflight_frame.submitted_us = now_us();
        s_ready_frame.valid = false;
        add(&s_metrics.submitted, 1U);
        s_metrics.submitted_valid = true;
        s_metrics.submitted_revision = s_inflight_frame.metadata.request_revision;
        s_metrics.max_outstanding = 1U;
    } else {
        /* Admission cancellation is not a transport fault. Preserve metadata
         * for a descriptor of uncertain ownership until its return. */
        if (hc_led_transport_has_outstanding()) {
#if HC_RENDER_FULL_FRAME_ENABLED
            if (full) hc_frozen_frames_submit(&s_frozen);
#endif
            s_inflight_frame = s_ready_frame;
            s_ready_frame.valid = false;
        }
        hc_render_fault_t fault;
        const bool failed = hc_render_fault_get(&fault) && fault.count != 0U;
        cancel_job(failed ? HC_FRAME_FAILED : HC_FRAME_INTERRUPTED);
    }
}

static void publish_metrics(void)
{
    hc_led_transport_info_t info;
    if (!hc_led_transport_get_info(&info)) return;
    uint64_t ack;
    if (s_metrics.mandatory_completion.valid && hc_snapshots_get_render_ack(&ack) &&
        ack == s_metrics.mandatory_completion.frame_id) s_metrics.mandatory_completion.valid = false;
    hc_render_fault_t fault = {0};
    (void)hc_render_fault_get(&fault);
    s_metrics.valid = true;
    s_metrics.timestamp_us = (int64_t)now_us();
    s_metrics.tx_permission = hc_tx_admission_allowed();
    s_metrics.transport_status = info.faulted || fault.count ? HC_SUBSYSTEM_FAILED :
        info.ready ? HC_SUBSYSTEM_READY : HC_SUBSYSTEM_NOT_INITIALIZED;
    s_metrics.scheduling_active = s_job_valid && (s_schedule.active || s_ready_frame.valid || s_inflight_frame.valid);
    s_metrics.period_us = s_metrics.scheduling_active ? s_job.period_us : 0U;
    s_metrics.requested_hz = HC_LED_SPI_CLOCK_HZ;
    s_metrics.driver_khz = info.driver_khz;
    s_metrics.max_transfer_bytes = info.max_transfer_bytes;
    s_metrics.frame_bytes = HC_LED_DMA_BUFFER_BYTES;
    s_metrics.reset_us = info.driver_khz ? (uint32_t)(HC_LED_RESET_PADDING_BYTES * 8000U / info.driver_khz) : 0U;
    s_metrics.framebuffer_bytes = sizeof(s_frame);
#if HC_RENDER_FULL_FRAME_ENABLED
    hc_fire_simulation_stats_t fire;
    hc_fire_simulation_get_stats(&fire);
    s_metrics.frozen_frame_bytes = sizeof(s_frozen.frames);
    s_metrics.fire_stats_valid = true;
    s_metrics.fire_steps = fire.steps;
    s_metrics.fire_dropped_steps = fire.dropped_steps;
    s_metrics.fire_catchup_hits = fire.catchup_limit_hits;
#endif
    s_metrics.lut_bytes = 1024U;
    s_metrics.dma_storage_bytes = HC_LED_DMA_STORAGE_BYTES;
    s_metrics.buffer_count = HC_LED_DMA_BUFFER_COUNT;
    s_metrics.free_count = info.free_count;
    s_metrics.ready_count = info.ready_count;
    s_metrics.outstanding_count = info.outstanding_count;
    s_metrics.quarantine_count = info.quarantine_count;
    if (info.outstanding_count) s_metrics.max_outstanding = 1U;
    s_metrics.encode_errors = info.encode_errors;
    s_metrics.tx_errors = info.tx_errors;
    s_metrics.timeouts = info.timeouts;
    s_metrics.fault_count = fault.count;
    s_metrics.first_fault = (uint32_t)fault.first_reason;
    s_metrics.last_fault = (uint32_t)fault.last_reason;
    s_metrics.first_error = fault.first_error;
    s_metrics.last_error = fault.last_error;
    s_metrics.first_fault_us = fault.first_timestamp_us;
    s_metrics.last_fault_us = fault.last_timestamp_us;
    s_snapshot_pending = !hc_snapshots_publish_render_metrics(&s_metrics);
}

#if HC_DIAG_TEST_HEADLESS_RENDER
/* This benchmark owns no new task, buffer or timer. The ordinary frame-job
 * path is disabled in this build. The existing cadence, encoder and slot
 * ownership are exercised without ever calling submission or granting TX. */
enum { HC_HEADLESS_SECONDS = 10, HC_HEADLESS_FRAMES = HC_HEADLESS_SECONDS * 30 };
static hc_render_schedule_t s_headless_schedule;
static bool s_headless_done;

static void headless_finish(const char *result)
{
    s_headless_schedule.active = false;
    s_headless_done = true;
    ESP_LOGI(TAG, "HEADLESS %s RAM prepared=%" PRIu64 "/%u missed=%" PRIu64
             " generateMax=%" PRIu64 "us encodeMax=%" PRIu64 "us submitted=%" PRIu64
             " completed=%" PRIu64 "; no TX expected",
             result, s_metrics.prepared, (unsigned)HC_HEADLESS_FRAMES, s_metrics.missed,
             s_metrics.render_time.max_us, s_metrics.encode_time.max_us,
             s_metrics.submitted, s_metrics.completed);
}

static void headless_service(void)
{
    /* Even an unexpected positive permission cannot enter the submission path. */
    if (hc_tx_admission_allowed()) {
        (void)hc_render_fault_publish(HC_RENDER_FAULT_ADMISSION, ESP_ERR_INVALID_STATE);
        if (!s_headless_done) headless_finish("ABORT_PERMISSION");
        return;
    }
    if (s_headless_done) return;
    hc_emergency_state_t emergency;
    hc_render_fault_t fault;
    if (s_timer_failed || !hc_emergency_get(&emergency) || emergency.latched ||
        !hc_render_fault_get(&fault) || fault.count) {
        headless_finish("ABORT_INHIBITED");
        return;
    }
    hc_led_transport_info_t info;
    if (!hc_led_transport_get_info(&info) || !info.ready || info.faulted ||
        info.free_count != HC_LED_DMA_BUFFER_COUNT || info.outstanding_count || info.quarantine_count) {
        (void)hc_render_fault_publish(HC_RENDER_FAULT_ADMISSION, ESP_ERR_INVALID_STATE);
        headless_finish("ABORT_OWNERSHIP");
        return;
    }
    const uint64_t now = now_us();
    if (!s_headless_schedule.active) {
        if (now > INT64_MAX - HC_HEADLESS_SECONDS * UINT64_C(1000000) ||
            !hc_render_schedule_set(&s_headless_schedule, HC_RENDER_30FPS_PERIOD_US, now, true)) {
            headless_finish("ABORT_CLOCK");
            return;
        }
        ESP_LOGI(TAG, "HEADLESS START: %u slots at 30 FPS, brightness=128, RAM only, TX locked",
                 (unsigned)HC_HEADLESS_FRAMES);
    }
    const uint64_t end = s_headless_schedule.epoch_us + HC_HEADLESS_SECONDS * UINT64_C(1000000);
    /* Re-read after the start log: elapsed time includes scheduling and logging. */
    const uint64_t actual = now_us();
    if (actual >= end) {
        add(&s_metrics.missed, HC_HEADLESS_FRAMES - s_headless_schedule.next_slot);
        headless_finish(s_metrics.prepared == HC_HEADLESS_FRAMES && !s_metrics.missed ?
                        "COMPLETE" : "INCOMPLETE");
        return;
    }
    uint64_t due, skipped;
    if (!hc_render_schedule_take(&s_headless_schedule, actual, &due, &skipped)) return;
    add(&s_metrics.missed, skipped);
    /* Deterministic changing normalized GRB, full frame, fixed brightness.
     * Synthetic work, not an actual animation or measured optical output. */
    const uint64_t start = now_us();
    const uint8_t phase = (uint8_t)(s_headless_schedule.next_slot - 1U);
    fill_synthetic(&s_frame, phase);
    const uint64_t encoded_start = now_us();
    timing(&s_metrics.render_time, encoded_start - start);
    size_t slot;
    esp_err_t err = hc_led_transport_prepare(&s_frame, 128U, &slot);
    timing(&s_metrics.encode_time, now_us() - encoded_start);
    if (err == ESP_OK) err = hc_led_transport_discard(slot);
    if (err != ESP_OK) {
        if (!hc_render_fault_get(&fault) || !fault.count)
            (void)hc_render_fault_publish(HC_RENDER_FAULT_ENCODE, err);
        headless_finish("ABORT_FRAME");
        return;
    }
    /* A deliberate RAM-only discard is neither a dropped TX frame nor a
     * confirmed presentation. Keep request/submission/completion invalid. */
    add(&s_metrics.prepared, 1U);
}
#endif

#if HC_DIAG_TEST_BLACK_FRAME_TX
static bool s_black_started;

static void black_test_start(void)
{
    if (s_black_started || !hc_tx_admission_allowed()) return;
    s_black_started = true;
    hc_emergency_state_t emergency;
    if (!hc_emergency_get(&emergency) || emergency.latched) return;
    const hc_render_job_t job = {.metadata = {.request_revision = 1U,
        .emergency_generation = emergency.generation, .kind = HC_FRAME_BLACK,
        .mandatory = true}, .brightness = 255U, .restart_effect = true};
    const esp_err_t err = hc_led_render_request(&job);
    if (err != ESP_OK && hc_tx_admission_allowed())
        (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, err);
}
#endif

#if HC_DIAG_TEST_STATIC_DIRTY
static unsigned s_static_step;

/* Check the preceding revision actually completed, with no periodic or extra
 * generation. No held mandatory record can mask the duplicate-revision check. */
static bool static_test_idle(unsigned expected)
{
    hc_led_transport_info_t info;
    return hc_led_transport_get_info(&info) && info.ready && !info.faulted &&
        info.free_count == HC_LED_DMA_BUFFER_COUNT && !info.ready_count &&
        !info.outstanding_count && !info.quarantine_count && !info.encode_errors &&
        !info.tx_errors && !info.timeouts && !s_ready_frame.valid && !s_inflight_frame.valid &&
        !s_schedule.active && !s_mandatory_pending && !s_metrics.mandatory_completion.valid &&
        s_metrics.prepared == expected && s_metrics.submitted == expected &&
        s_metrics.completed == expected && s_metrics.returned == expected &&
        !s_metrics.missed && !s_metrics.dropped && (!expected ||
        (s_metrics.latest_completion.valid && s_metrics.latest_completion.result == HC_FRAME_COMPLETED &&
         s_metrics.latest_completion.metadata.request_revision == expected));
}

static void static_test_service(void)
{
    int64_t deadline;
    bool done;
    if (s_static_step > 6U || !hc_tx_admission_allowed() ||
        !hc_tx_admission_static_status(&deadline, &done) || done) return;
    const uint64_t epoch = (uint64_t)(deadline - HC_DIAG_STATIC_WINDOW_US);
    const uint64_t now = now_us();
    const uint64_t due = epoch + s_static_step * HC_DIAG_STATIC_STEP_US;
    if (now < due) return;
    /* Do not compress missed diagnostic phases into a burst. */
    if (now >= due + HC_DIAG_STATIC_STEP_US || !static_test_idle((s_static_step + 1U) / 2U))
        goto failed;
    if (s_static_step == 6U) {
        if (!hc_tx_admission_static_done()) goto failed;
        ++s_static_step;
        return;
    }
    hc_emergency_state_t emergency;
    if (!hc_emergency_get(&emergency) || emergency.latched) goto failed;
    const uint64_t rev = s_static_step / 2U + 1U;
    const hc_render_job_t job = {.metadata = {.request_revision = rev, .settings_revision = rev,
        .emergency_generation = emergency.generation, .kind = rev == 2U ? HC_FRAME_SYSTEM : HC_FRAME_BLACK},
        .brightness = 255U, .restart_effect = true, .source = rev == 2U ? static_test_source : NULL};
    const esp_err_t result = hc_led_render_request(&job);
    if (s_static_step % 2U) {
        if (result != ESP_ERR_INVALID_STATE || !hc_tx_admission_allowed() || s_timer_failed ||
            !s_metrics.requested_valid || s_metrics.requested_revision != rev || !static_test_idle((unsigned)rev))
            goto failed;
        ESP_LOGI(TAG, "STATIC DIRTY duplicate revision %u rejected; no TX", (unsigned)rev);
    } else if (result != ESP_OK) goto failed;
    ++s_static_step;
    return;
failed:
    if (hc_tx_admission_allowed()) (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, ESP_ERR_INVALID_STATE);
    s_static_step = 7U;
}
#endif

#if HC_DIAG_TEST_DYNAMIC_30FPS
static bool s_dynamic_started;

static void dynamic_test_start(void)
{
    if (s_dynamic_started || !hc_tx_admission_allowed()) return;
    s_dynamic_started = true;
    hc_emergency_state_t emergency;
    if (!hc_emergency_get(&emergency) || emergency.latched) return;
    const hc_render_job_t job = {.metadata = {.request_revision = 1U,
        .emergency_generation = emergency.generation, .kind = HC_FRAME_SYSTEM},
        .period_us = HC_RENDER_30FPS_PERIOD_US, .brightness = 128U,
        .restart_effect = true, .source = dynamic_test_source};
    const esp_err_t err = hc_led_render_request(&job);
    if (err != ESP_OK && hc_tx_admission_allowed())
        (void)hc_render_fault_publish(HC_RENDER_FAULT_SOURCE, err);
}
#endif

bool hc_led_render_service(void)
{
    if (!is_owner() || !s_timer) return false;
    s_operational = true; /* called only after RELEASE */
    collect_result();
#if HC_DIAG_TEST_BLACK_FRAME_TX
    black_test_start();
#elif HC_DIAG_TEST_STATIC_DIRTY
    static_test_service();
#elif HC_DIAG_TEST_DYNAMIC_30FPS
    dynamic_test_start();
#endif
    if (HC_DIAG_TEST_HEADLESS_RENDER || !hc_tx_admission_allowed()) {
        hc_render_fault_t fault;
        const bool failed = hc_render_fault_get(&fault) && fault.count != 0U;
        cancel_job(failed ? HC_FRAME_FAILED : HC_FRAME_INTERRUPTED);
        hc_led_transport_observe_permission();
#if HC_DIAG_TEST_HEADLESS_RENDER
        headless_service();
#endif
    } else {
#if !HC_DIAG_TEST_HEADLESS_RENDER && !HC_DIAG_TEST_BLACK_FRAME_TX && !HC_DIAG_TEST_STATIC_DIRTY && !HC_DIAG_TEST_DYNAMIC_30FPS
        production_service();
#endif
        /* A source/descriptor fault or trip during request handling closes
         * admission before the next preparation/submission. */
        if (hc_tx_admission_allowed()) {
            prepare_due();
            submit_ready();
        }
    }
    publish_metrics();
    return hc_led_transport_has_outstanding();
}

bool hc_led_render_arm_wake(void)
{
    if (!is_owner() || !s_timer || s_timer_failed) return false;
    const uint64_t now = now_us();
    uint64_t deadline = now + (s_snapshot_pending ? 10000U : HC_RENDER_PROGRESS_CHECK_US);
    hc_led_transport_info_t info;
    if (hc_led_transport_get_info(&info)) {
        if (info.deadline_us > 0 && (uint64_t)info.deadline_us < deadline) deadline = (uint64_t)info.deadline_us;
        uint64_t due = hc_render_schedule_next(&s_schedule);
        if (due != UINT64_MAX && s_job.period_us && info.outstanding_count && info.free_count && !s_ready_frame.valid)
            due = due > HC_RENDER_PREPARE_LEAD_US ? due - HC_RENDER_PREPARE_LEAD_US : 0U;
        /* Static pending while DMA owns every slot waits for completion. */
        if (s_job_valid && (s_job.period_us || info.free_count || info.ready_count) && due < deadline)
            deadline = due;
        if (s_ready_frame.valid && !info.outstanding_count && s_ready_frame.due_us < deadline)
            deadline = s_ready_frame.due_us;
    }
#if HC_DIAG_TEST_HEADLESS_RENDER
    const uint64_t test_due = hc_render_schedule_next(&s_headless_schedule);
    if (test_due < deadline) deadline = test_due;
#endif
#if HC_DIAG_TEST_STATIC_DIRTY
    int64_t test_deadline;
    bool test_done;
    if (s_static_step <= 6U && hc_tx_admission_allowed() &&
        hc_tx_admission_static_status(&test_deadline, &test_done) && !test_done) {
        const uint64_t test_due = (uint64_t)(test_deadline - HC_DIAG_STATIC_WINDOW_US) +
            s_static_step * HC_DIAG_STATIC_STEP_US;
        if (test_due < deadline) deadline = test_due;
    }
#endif
    esp_err_t err = esp_timer_stop(s_timer);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { timer_fault(err); return false; }
    const uint64_t after = now_us();
    err = esp_timer_start_once(s_timer, deadline > after ? deadline - after : 1U);
    if (err != ESP_OK) { timer_fault(err); return false; }
    return true;
}
