"""M05.A native tests of actual Safety, emergency latch and snapshot IPC.

Run: python -B verification/test_safety.py --cc gcc
Synthetic native measurements only; no physical GPIO/TX or target qualification.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include "hc_safety.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static int tokens[HC_TASK_COUNT], mutex, queue;
bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target)
{ assert(observer == HC_TASK_SAFETY); (void)target; return false; }
bool hc_tasks_mandatory_progress_ready(void) { return true; }
static TaskHandle_t owner;
static bool busy, locked;
static unsigned control_notifications, render_notifications;
static int lock_depth;
static int64_t now = 1000000;
static hc_render_state_t mailbox;
static hc_telemetry_snapshot_t input;
static hc_safety_snapshot_t output;

int64_t esp_timer_get_time(void) { assert(!lock_depth); return now; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return owner; }
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{ assert(!lock_depth && !locked); return &tokens[id]; }
bool hc_tasks_mark_safety_status(hc_subsystem_status_t status)
{
    assert(owner == &tokens[HC_TASK_SAFETY] && !locked && !lock_depth);
    assert(status == HC_SUBSYSTEM_READY || status == HC_SUBSYSTEM_DEGRADED ||
           status == HC_SUBSYSTEM_FAILED);
    return true;
}
void mock_enter(portMUX_TYPE *lock) { assert(!*lock && !lock_depth && !locked); *lock = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *lock) { assert(*lock && lock_depth == 1); *lock = 0; --lock_depth; }
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action)
{
    assert(!locked && !lock_depth && index == HC_NOTIFY_INDEX && action == eSetBits);
    if (task == &tokens[HC_TASK_CONTROL] && (bits & HC_NOTIFY_CONTROL_EMERGENCY)) ++control_notifications;
    if (task == &tokens[HC_TASK_RENDER] && (bits & HC_NOTIFY_RENDER_REVOKE)) ++render_notifications;
    return pdTRUE;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait)
{
    assert(sem == &mutex && !locked && !lock_depth && wait == 0);
    if (busy) return pdFALSE;
    locked = true; return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{ assert(sem == &mutex && locked); locked = false; return pdTRUE; }
QueueHandle_t xQueueCreate(UBaseType_t count, UBaseType_t size)
{ assert(count == 1 && size == sizeof(mailbox)); return &queue; }
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *value)
{ assert(q == &queue); mailbox = *(const hc_render_state_t *)value; return pdPASS; }
BaseType_t xQueuePeek(QueueHandle_t q, void *value, TickType_t wait)
{ assert(q == &queue && wait == 0); *(hc_render_state_t *)value = mailbox; return pdPASS; }

static void current(uint64_t seq, int64_t time, int64_t value, bool valid)
{
    hc_current_channel_t *c = &input.current;
    c->latest_attempt = (hc_current_measurement_t){
        .available = true, .valid = valid, .calibration_available = true,
        .sequence = seq, .started_us = time - 300000, .completed_us = time,
        .current_ua = value, .valid_samples = valid ? 16 : 15,
        .failed_samples = valid ? 0 : 1, .error = valid ? 0 : -1,
        .extrapolated = value > 4758000
    };
    if (valid) c->last_success = c->latest_attempt;
}
static void temperature(uint64_t seq, int64_t time, int16_t value, bool valid)
{
    hc_temperature_channel_t *t = &input.temperature;
    t->latest_attempt = (hc_temperature_measurement_t){
        .available = true, .valid = valid, .sampled_valid = valid,
        .sequence = seq, .started_us = time - 200000, .sampled_us = time,
        .completed_us = time + 1000000, .temperature_q4 = value,
        .sensor_status = valid ? HC_DS18B20_OK : HC_DS18B20_CRC,
        .error = valid ? 0 : -1
    };
    if (valid) t->last_success = t->latest_attempt;
}
static void service(int64_t time, bool publish)
{
    now = time;
    if (publish) {
        owner = &tokens[HC_TASK_TELEMETRY];
        input.timestamp_us = now; ++input.revision;
        assert(hc_snapshots_publish_telemetry(&input));
    }
    owner = &tokens[HC_TASK_SAFETY];
    hc_safety_service();
    if (!busy) assert(hc_snapshots_get_safety(&output));
}
static bool latched(void)
{
    hc_emergency_state_t e;
    assert(hc_emergency_get(&e));
    return e.latched;
}
static void current_step(uint64_t seq, int64_t time, int64_t value, bool valid)
{ current(seq, time, value, valid); service(time, true); }

int main(int argc, char **argv)
{
    assert(argc == 2);
    owner = &tokens[HC_TASK_SAFETY];
    assert(hc_emergency_init() && hc_snapshots_init());
    input.release_us = 1000;
    input.current.enabled = input.current.initialized = input.current.calibration_available = true;
    input.temperature.enabled = input.temperature.initialized = true;
    const int scenario = argv[1][0] - '0';
    if (scenario == 0) {
        temperature(1, 1000000, 960, true);
        current_step(1, 2000000, 12999999, true);
        assert(!output.current.warning && output.temperature.warning);
        current_step(2, 2100000, 13000000, true);
        assert(output.current.warning && output.current_accelerated && output.temperature_accelerated);
        current_step(3, 2200000, 12000001, true);
        assert(output.current.warning);
        temperature(2, 1300000, 801, true);
        current_step(4, 2300000, 12000000, true);
        assert(!output.current.warning && output.temperature.warning);
        temperature(3, 1400000, 800, true);
        current_step(5, 2400000, -250000, true);
        assert(!output.temperature.warning && !output.temperature_accelerated && !latched());
        current_step(6, 2500000, 14999999, true);
        assert(output.current.warning && !output.current.pending);
        current_step(7, 2600000, 15000000, true);
        assert(output.current.pending && output.current.confirming_samples == 1);
    } else if (scenario == 1) {
        current_step(1, 1000000, 15000000, true);
        current_step(2, 2000000, 15000000, true);
        current_step(3, 3000000, 15000000, true);
        current_step(4, 4000000, 15000000, true);
        current_step(5, 5999000, 15000000, true);
        assert(output.current.confirmation_us == 4999000 && !latched());
        service(6000000, false);
        assert(!latched() && output.current.confirming_samples == 5);
        current_step(6, 6000000, 15000000, true);
        assert(latched() && output.current.confirmed && output.trip.current_valid);
        assert(output.reason == HC_EMERGENCY_OVERCURRENT && output.trip.current_ua == 15000000);
        assert(control_notifications == 1 && render_notifications == 1);
        current_step(7, 7000000, 12000000, true);
        assert(latched() && output.trip.current_ua == 15000000 && !output.current.warning);
        for (unsigned i = 0; i <= 5; ++i) {
            temperature(i + 1U, 7000000 + (int64_t)i * 1000000, 1120, true);
            service(8000000 + (int64_t)i * 1000000, true);
        }
        assert(output.reason == HC_EMERGENCY_OVERCURRENT && output.temperature.confirmed);
        assert(output.cause_flags == ((1U << HC_EMERGENCY_OVERCURRENT) | (1U << HC_EMERGENCY_OVERTEMPERATURE)));
        assert(control_notifications == 1 && render_notifications == 1);
        assert(output.trip.current_ua == 15000000);
    } else if (scenario == 2) {
        current_step(1, 1000000, 15000000, true);
        current_step(2, 3000000, 15000000, true);
        assert(output.current.confirming_samples == 2);
        current_step(3, 5001000, 15000000, true);
        assert(output.current.confirming_samples == 1);
        current_step(5, 6000000, 15000000, true);
        assert(output.current.confirming_samples == 1);
        current_step(6, 7000000, 15000000, false);
        assert(!output.current.pending && output.current.condition == HC_PROTECTION_UNAVAILABLE);
        current_step(7, 8000000, 15000000, true);
        assert(output.current.confirming_samples == 1);
        current(8, 7999000, 15000000, true); service(8100000, true);
        assert(!output.current.pending && !output.current.qualified && !latched());
        temperature(1, 8200000, 1120, true); service(9200000, true);
        temperature(2, 11200000, 1120, true); service(12200000, true);
        assert(output.temperature.confirming_samples == 2 && !latched());
        temperature(3, 14201000, 1120, true); service(15201000, true);
        assert(output.temperature.confirming_samples == 1 && !latched());
    } else if (scenario == 3) {
        current_step(1, 1000000, 15000000, true);
        busy = true;
        service(3001000, false);
        assert(!latched());
        owner = &tokens[HC_TASK_RENDER];
        assert(hc_render_fault_publish(HC_RENDER_FAULT_TIMEOUT, -1));
        service(3011000, false);
        assert(latched() && control_notifications == 1 && render_notifications == 1);
        busy = false; service(3021000, false);
        assert(output.reason == HC_EMERGENCY_RENDER_FAULT && !output.current.pending);
        assert(output.input_read_errors == 2 && output.publication_errors == 2);
        owner = &tokens[HC_TASK_CONTROL];
        assert(!hc_emergency_publish(HC_EMERGENCY_OVERCURRENT));
        assert(!hc_snapshots_publish_safety(&output));
    } else if (scenario == 4) {
        current_step(1, 1000000, 0, true);
        service(6000000, false);
        assert(!output.current.quality.fresh && output.current.quality.usable &&
               output.current.condition == HC_PROTECTION_NORMAL);
        service(8000000, false);
        assert(output.current.quality.overdue && output.current.condition == HC_PROTECTION_UNAVAILABLE);
        assert(!latched());
        current_step(2, 8100000, 15000000, true);
        service(10100000, false);
        assert(output.current.pending);
        service(10100001, false);
        assert(!output.current.pending && !latched());
        current(3, 12000000, 15000000, true); service(11000000, true);
        assert(!output.current.qualified && !latched());
    } else if (scenario == 5) {
        for (unsigned i = 0; i <= 5; ++i) {
            const int64_t time = 2000000 + (int64_t)i * 1000000;
            current(i + 1U, time, 15000000, true);
            temperature(i + 1U, time - 1000000, 1120, true);
            service(time, true);
        }
        assert(latched() && output.current.confirmed && output.temperature.confirmed);
        assert(output.cause_flags == ((1U << HC_EMERGENCY_OVERCURRENT) | (1U << HC_EMERGENCY_OVERTEMPERATURE)));
        assert(control_notifications == 1 && render_notifications == 1);
        assert(output.trip.current_valid && output.trip.temperature_valid);
    } else if (scenario == 6) {
        owner = &tokens[HC_TASK_CONTROL];
        busy = true;
        assert(hc_power_fault_publish(HC_POWER_FAULT_GATE, -1));
        service(1010000, false);
        assert(latched() && control_notifications == 1 && render_notifications == 2);
        busy = false;
        service(1020000, false);
        assert(output.reason == HC_EMERGENCY_POWER_FAULT && !output.shutdown.valid);
        const hc_shutdown_record_t shutdown = {.valid = true, .complete = true,
            .generation = 1, .faults = HC_POWER_FAULT_GATE, .gate_attempted = true,
            .accepted_us = 1010000, .started_us = 1011000, .gate_command_us = 1021000,
            .completed_us = 1021000, .gate_error = -1};
        owner = &tokens[HC_TASK_CONTROL];
        assert(hc_shutdown_record_publish(&shutdown));
        service(1030000, false);
        assert(output.shutdown.valid && output.shutdown.generation == output.emergency_generation &&
               output.shutdown.complete && output.shutdown.gate_error == -1);
        assert(output.trip.accepted_us == 1010000 && output.reason == HC_EMERGENCY_POWER_FAULT);
    } else assert(false);
    printf("PASS Safety scenario %d\n", scenario);
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        for path, content in HEADERS.items():
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        source = fixture / "safety_test.c"
        source.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "safety_test.exe"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "telemetry"):
            command.extend(["-I", str(path)])
        subprocess.run(command + [str(main_dir / "core/hc_safety.c"),
                       str(main_dir / "core/hc_emergency.c"),
                       str(main_dir / "core/hc_snapshots.c"), str(source),
                       "-o", str(binary)], check=True)
        for scenario in range(7):
            subprocess.run([str(binary), str(scenario)], check=True)


if __name__ == "__main__":
    main()
