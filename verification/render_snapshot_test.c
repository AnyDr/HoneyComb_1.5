#include <assert.h>
#include <stdio.h>
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static int render, control, telemetry, safety, other, mutex, queue;
static TaskHandle_t task = &render;
static bool busy, locked;
static uint32_t render_notifications, control_notifications, safety_notifications;
static hc_render_state_t mailbox;
int64_t esp_timer_get_time(void) { return 100; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return task; }
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{
    assert(!locked);
    if (id == HC_TASK_RENDER) return &render;
    if (id == HC_TASK_CONTROL) return &control;
    if (id == HC_TASK_TELEMETRY) return &telemetry;
    if (id == HC_TASK_SAFETY) return &safety;
    return NULL;
}
BaseType_t xTaskNotifyIndexed(TaskHandle_t t, UBaseType_t index, uint32_t bits, eNotifyAction action)
{
    assert(!locked && index == HC_NOTIFY_INDEX && action == eSetBits);
    if (t == &render) render_notifications |= bits;
    else if (t == &control) control_notifications |= bits;
    else if (t == &safety) safety_notifications |= bits;
    else assert(false);
    return pdTRUE;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait)
{
    assert(sem == &mutex && !locked && wait == 0);
    if (busy) return pdFALSE;
    locked = true; return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem) { assert(sem == &mutex && locked); locked = false; return pdTRUE; }
QueueHandle_t xQueueCreate(UBaseType_t count, UBaseType_t size)
{
    assert(count == 1 && size == sizeof(mailbox)); return &queue;
}
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *v)
{
    assert(q == &queue && !locked); mailbox = *(const hc_render_state_t *)v; return pdPASS;
}
BaseType_t xQueuePeek(QueueHandle_t q, void *v, TickType_t wait)
{
    assert(q == &queue && !locked && !wait); *(hc_render_state_t *)v = mailbox; return pdPASS;
}
int main(void)
{
    hc_render_snapshot_t s = {.valid = true, .timestamp_us = 100}, copy = {0};
    assert(!hc_snapshots_publish_render_metrics(&s));
    assert(hc_snapshots_init());
    static hc_system_snapshot_t system_copy;
    assert(hc_snapshots_try_get_system(&system_copy));
    busy=true;
    assert(!hc_snapshots_try_get_system(&system_copy));
    busy=false;
    hc_control_state_t c = {.valid = true, .revision = 1, .settings_valid = true,
        .desired_brightness = 38, .desired_animation_id = 1, .desired_parameter = 4000};
    assert(!hc_snapshots_publish_control(&c));
    task = &control;
    busy = true;
    assert(!hc_snapshots_publish_control(&c) && !hc_snapshots_get_control(&c));
    busy = false;
    assert(hc_snapshots_publish_control(&c));
    task = &other;
    hc_control_state_t c_read = {0};
    assert(hc_snapshots_get_control(&c_read) && c_read.desired_brightness == 38 &&
           c_read.desired_parameter == 4000 && c_read.revision == 1);
    task = &render;
    assert(hc_snapshots_get_render_metrics(&copy) && !copy.valid);
    assert(hc_snapshots_publish_render_metrics(&s));
    assert(hc_snapshots_get_render_metrics(&copy) && copy.valid && copy.timestamp_us == 100);
    s.mandatory_completion = (hc_render_completion_t){.valid = true, .frame_id = 1,
        .metadata = {.mandatory = true, .kind = HC_FRAME_BLACK}, .result = HC_FRAME_COMPLETED};
    s.latest_completion = s.mandatory_completion;
    assert(hc_snapshots_publish_render_metrics(&s) && (control_notifications & HC_NOTIFY_CONTROL_RENDER_COMPLETION));
    s.mandatory_completion.valid = false;
    assert(!hc_snapshots_publish_render_metrics(&s));
    s.mandatory_completion = s.latest_completion;
    s.mandatory_completion.result = HC_FRAME_FAILED; /* must not mutate retained outcome */
    s.latest_completion = (hc_render_completion_t){.valid = true, .frame_id = 2};
    assert(hc_snapshots_publish_render_metrics(&s));
    assert(hc_snapshots_get_render_metrics(&copy) && copy.mandatory_completion.valid && copy.mandatory_completion.result == HC_FRAME_COMPLETED && copy.latest_completion.frame_id == 2);
    busy = true;
    assert(!hc_snapshots_get_render_metrics(&copy));
    assert(!hc_snapshots_publish_render_metrics(&s));
    busy = false;
    assert(!hc_snapshots_ack_render_completion(1)); /* wrong owner */
    task = &other;
    assert(!hc_snapshots_publish_render_metrics(&s));
    assert(!hc_snapshots_ack_render_completion(1));
    task = &control;
    assert(!hc_snapshots_ack_render_completion(2));
    busy = true; assert(!hc_snapshots_ack_render_completion(1)); busy = false;
    assert(hc_snapshots_ack_render_completion(1) && (render_notifications & HC_NOTIFY_RENDER_ACK));
    hc_render_state_t state = {.valid = true, .tx_permission = true, .revision = 7};
    assert(hc_snapshots_publish_render(&state));
    assert(hc_snapshots_peek_render(&state) && state.revision == 7 && !state.tx_permission);
    state = (hc_render_state_t){.valid = true, .request_kind = HC_RENDER_REQUEST_USER,
        .request_revision = 1, .settings_revision = 1, .power_revision = 1,
        .activation_revision = 1, .animation_id = 1, .mandatory = true};
    task = &render;
    assert(!hc_snapshots_publish_render(&state));
    task = &control;
    assert(hc_snapshots_publish_render(&state));
    assert(hc_snapshots_peek_render(&state) && state.request_revision == 1 &&
           state.request_kind == HC_RENDER_REQUEST_USER && !state.tx_permission);
    assert(hc_snapshots_get_render_metrics(&copy) && copy.mandatory_completion.frame_id == 1 && copy.latest_completion.frame_id == 2);
    task = &render;
    uint64_t ack = 0;
    assert(hc_snapshots_get_render_ack(&ack) && ack == 1);
    s.mandatory_completion.valid = false;
    assert(hc_snapshots_publish_render_metrics(&s));
    assert(hc_snapshots_get_render_metrics(&copy) && !copy.mandatory_completion.valid);
    hc_telemetry_snapshot_t sensor = {.revision = 1,
        .current.latest_attempt = {.available = true, .valid = true, .current_ua = -15200},
        .temperature.latest_attempt = {.available = true, .valid = false, .sequence = 2,
            .sensor_status = HC_DS18B20_CRC},
        .temperature.last_success = {.available = true, .valid = true, .sequence = 1,
            .temperature_q4 = -162}}, read = {0};
    hc_control_state_t control_input;
    hc_safety_snapshot_t safety_input;
    assert(!hc_snapshots_publish_telemetry(&sensor)); /* Render cannot publish Telemetry. */
    assert(!hc_snapshots_get_telemetry_inputs(&control_input, &safety_input));
    task = &telemetry;
    busy = true;
    assert(!hc_snapshots_publish_telemetry(&sensor) && !hc_snapshots_get_telemetry(&read));
    assert(!hc_snapshots_get_telemetry_inputs(&control_input, &safety_input) && !safety_notifications);
    busy = false;
    assert(hc_snapshots_get_telemetry_inputs(&control_input, &safety_input));
    assert(!control_input.measurement_context.valid && !safety_input.acquisition_request_valid);
    assert(hc_snapshots_publish_telemetry(&sensor) && safety_notifications == HC_NOTIFY_SAFETY_TELEMETRY);
    safety_notifications = 0;
    assert(hc_snapshots_publish_telemetry(&sensor) && !safety_notifications);
    task = &other;
    safety_input.acquisition_request_valid = true;
    safety_input.current_accelerated = true;
    assert(!hc_snapshots_publish_safety(&safety_input));
    task = &safety;
    busy = true;
    assert(!hc_snapshots_publish_safety(&safety_input));
    assert(!hc_snapshots_get_safety(&safety_input));
    busy = false;
    assert(hc_snapshots_publish_safety(&safety_input));
    task = &telemetry;
    hc_safety_snapshot_t safety_copy = {0};
    assert(hc_snapshots_get_telemetry_inputs(&control_input, &safety_copy));
    assert(safety_copy.acquisition_request_valid && safety_copy.current_accelerated);
    task = &other;
    assert(hc_snapshots_get_telemetry(&read) && read.revision == 1 &&
           read.current.latest_attempt.current_ua == -15200 &&
           read.temperature.latest_attempt.sequence == 2 && !read.temperature.latest_attempt.valid &&
           read.temperature.latest_attempt.sensor_status == HC_DS18B20_CRC &&
           read.temperature.last_success.valid && read.temperature.last_success.temperature_q4 == -162);
    printf("PASS: actual snapshot mutex, owner, held completion/ack and mailbox separation; native sizeof Render=%zu System=%zu B\n", sizeof(hc_render_snapshot_t), sizeof(hc_system_snapshot_t));
    return 0;
}
