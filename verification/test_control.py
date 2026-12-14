"""M05.B native Control policy and actual command FIFO module with SDK mocks.

Run: python -B verification/test_control.py --cc gcc
No production power, animation registry, physical output or network is simulated.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include "hc_commands.h"
#include "hc_control_policy.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_event_diagnostics.h"
#include "freertos/queue.h"
#include "resource_config.h"

static int control_token, producer_token, queue_token, lock_depth;
static TaskHandle_t owner = &producer_token;
static hc_command_t fifo[HC_COMMAND_FIFO_LENGTH];
static unsigned head, count, notifications;
static int64_t now = 1000000;
static bool ready = true, copy_busy, trip_on_send, trip_on_copy;
static hc_emergency_state_t emergency;
static hc_control_state_t state;
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
static unsigned event_count;
static hc_event_diag_t last_event;
bool hc_event_diag_push(const hc_event_diag_t *event)
{
    assert(!lock_depth && event && (event->kind == HC_EVENT_ADMISSION || event->kind == HC_EVENT_COMPLETION));
    ++event_count; last_event = *event; return true;
}
#endif

int64_t esp_timer_get_time(void) { assert(!lock_depth); return now; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return owner; }
TaskHandle_t hc_tasks_get_control_handle(void) { return ready ? &control_token : NULL; }
bool hc_tasks_mandatory_progress_ready(void) { return ready; }
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{ assert(!lock_depth && id == HC_TASK_CONTROL); return &control_token; }
bool hc_emergency_get(hc_emergency_state_t *e)
{ assert(!lock_depth); *e = emergency; return true; }
hc_command_result_t hc_network_command_admission(hc_command_t *c)
{
    assert(!lock_depth);
    if (!c || owner!=&producer_token || c->source!=HC_COMMAND_SOURCE_ESPNOW ||
        !c->identifier || !hc_command_valid(c)) return HC_COMMAND_RESULT_INVALID_ARGUMENT;
    if (c->admission_epoch!=emergency.admission_epoch ||
        c->emergency_generation!=emergency.generation ||
        (emergency.latched && c->operation!=HC_COMMAND_OP_POWER_OFF))
        return HC_COMMAND_RESULT_SAFETY_BLOCKED;
    c->timestamp_us=now;
    return HC_COMMAND_RESULT_ACCEPTED;
}
bool hc_snapshots_get_control(hc_control_state_t *s)
{
    assert(!lock_depth);
    if (copy_busy) return false;
    if (trip_on_copy) {
        emergency.latched=true; ++emergency.generation; ++emergency.admission_epoch;
        emergency.timestamp_us=now; trip_on_copy=false;
    }
    *s=state; return true;
}
void mock_enter(portMUX_TYPE *lock) { assert(!*lock && !lock_depth); *lock = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *lock) { assert(*lock && lock_depth == 1); *lock = 0; --lock_depth; }
QueueHandle_t xQueueCreate(UBaseType_t n, UBaseType_t size)
{ assert(n == HC_COMMAND_FIFO_LENGTH && size == sizeof(hc_command_t)); return &queue_token; }
BaseType_t xQueueSend(QueueHandle_t q, const void *value, TickType_t wait)
{
    assert(q == &queue_token && !lock_depth && !wait);
    if (count == HC_COMMAND_FIFO_LENGTH) return pdFALSE;
    if (trip_on_send) { emergency.latched = true; ++emergency.generation; ++emergency.admission_epoch; emergency.timestamp_us = now; trip_on_send = false; }
    fifo[(head + count) % HC_COMMAND_FIFO_LENGTH] = *(const hc_command_t *)value;
    ++count; return pdPASS;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *value, TickType_t wait)
{
    assert(q == &queue_token && !lock_depth && !wait);
    if (!count) return pdFALSE;
    *(hc_command_t *)value = fifo[head];
    head = (head + 1U) % HC_COMMAND_FIFO_LENGTH; --count; return pdPASS;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{ assert(q == &queue_token && !lock_depth); return count; }
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action)
{
    assert(task == &control_token && !lock_depth && index == HC_NOTIFY_INDEX &&
           bits == HC_NOTIFY_CONTROL_COMMAND && action == eSetBits);
    ++notifications; return pdTRUE;
}

static uint8_t reference_step(uint8_t raw, int steps)
{
    while (steps > 0) {
        for (unsigned n = 0; n <= 34; ++n) {
            unsigned v = (15U * n + 1U) / 2U;
            if (v > raw) { raw = (uint8_t)v; break; }
        }
        --steps;
    }
    while (steps < 0) {
        for (int n = 34; n >= 0; --n) {
            unsigned v = (15U * (unsigned)n + 1U) / 2U;
            if (v < raw) { raw = (uint8_t)v; break; }
        }
        ++steps;
    }
    return raw;
}
static void brightness(void)
{
    for (unsigned r = 0; r <= 255; ++r) {
        for (int s = -40; s <= 40; ++s) {
            assert(hc_brightness_step((uint8_t)r, s) == reference_step((uint8_t)r, s));
            int v = (int)r + s;
            assert(hc_brightness_adjust((uint8_t)r, s) == (v < 0 ? 0 : v > 255 ? 255 : v));
        }
        assert(hc_brightness_step((uint8_t)r, INT32_MIN) == 0);
        assert(hc_brightness_step((uint8_t)r, INT32_MAX) == 255);
        assert(hc_brightness_adjust((uint8_t)r, INT32_MIN) == 0);
        assert(hc_brightness_adjust((uint8_t)r, INT32_MAX) == 255);
    }
    assert(hc_brightness_step(38, 1) == 45 && hc_brightness_step(38, 2) == 53);
    assert(hc_brightness_step(38, -1) == 30);
}
static hc_command_t command(hc_command_operation_t op)
{
    return (hc_command_t){.source = HC_COMMAND_SOURCE_EC11, .operation = op,
        .origin = HC_COMMAND_ORIGIN_MANUAL, .timestamp_us = now};
}
static hc_command_result_t disposition(hc_command_t *c, hc_power_context_state_t power)
{ return hc_control_disposition(c, now, power, true, emergency.latched, emergency.generation, emergency.admission_epoch); }
static void policy(void)
{
    for (unsigned op = 1; op <= 14; ++op) {
        hc_command_t c = command((hc_command_operation_t)op);
        if (op == HC_COMMAND_OP_SELECT_ANIMATION) c.args.animation_id = 1;
        if (op == HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER || op == HC_COMMAND_OP_SET_ANIMATION_PARAMETER) {
            c.args.parameter.animation_id = 1; c.args.parameter.parameter_id = 2;
        }
        if (op == HC_COMMAND_OP_OTA_START) {
            assert(!hc_command_valid(&c));
            c.source = HC_COMMAND_SOURCE_VC02; assert(!hc_command_valid(&c));
            c.source = HC_COMMAND_SOURCE_ESPNOW; c.device_id = 1; c.session_id = 2;
        }
        assert(hc_command_valid(&c));
        hc_command_result_t expected = op == HC_COMMAND_OP_POWER_ON || op == HC_COMMAND_OP_POWER_TOGGLE ?
            HC_COMMAND_RESULT_ACCEPTED : op == HC_COMMAND_OP_POWER_OFF ? HC_COMMAND_RESULT_NO_CHANGE :
            op == HC_COMMAND_OP_OTA_START ? HC_COMMAND_RESULT_UNSUPPORTED : HC_COMMAND_RESULT_INVALID_STATE;
        assert(disposition(&c, HC_CONTEXT_STANDBY) == expected);
    }
    hc_command_t c = command(HC_COMMAND_OP_SET_BRIGHTNESS);
    for (int v = -1; v <= 256; ++v) {
        c.args.raw = v; assert(hc_command_valid(&c) == (v >= 0 && v <= 255));
    }
    c = command(HC_COMMAND_OP_POWER_TOGGLE); c.source = HC_COMMAND_SOURCE_VC02;
    assert(!hc_command_valid(&c));
    c.source = HC_COMMAND_SOURCE_ESPNOW; c.device_id = 1; c.session_id = 2;
    assert(!hc_command_valid(&c));
    c.operation = HC_COMMAND_OP_POWER_ON; assert(hc_command_valid(&c));
    c.session_id = 0; assert(!hc_command_valid(&c));
    c = command(HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT);
    c.args.limit = (hc_command_limit_t)2; assert(!hc_command_valid(&c));
    c = command(HC_COMMAND_OP_POWER_OFF);
    assert(disposition(&c, HC_CONTEXT_BOOT) == HC_COMMAND_RESULT_NOT_READY);
    assert(disposition(&c, HC_CONTEXT_STARTING) == HC_COMMAND_RESULT_BUSY);
    assert(disposition(&c, HC_CONTEXT_STOPPING) == HC_COMMAND_RESULT_NO_CHANGE);
    assert(disposition(&c, HC_CONTEXT_FAULT) == HC_COMMAND_RESULT_FAULT_BLOCKED);
    assert(disposition(&c, HC_CONTEXT_ACTIVE) == HC_COMMAND_RESULT_ACCEPTED); /* Dispatch, not completion. */
    c.operation = HC_COMMAND_OP_POWER_ON;
    assert(disposition(&c, HC_CONTEXT_STARTING) == HC_COMMAND_RESULT_NO_CHANGE);
    assert(disposition(&c, HC_CONTEXT_STOPPING) == HC_COMMAND_RESULT_BUSY);
    c = command(HC_COMMAND_OP_POWER_OFF);
    c.timestamp_us = now - HC_COMMAND_TTL_US + 1;
    assert(disposition(&c, HC_CONTEXT_STANDBY) == HC_COMMAND_RESULT_NO_CHANGE);
    --c.timestamp_us;
    assert(disposition(&c, HC_CONTEXT_STANDBY) == HC_COMMAND_RESULT_EXPIRED);
    c.timestamp_us = now + 1;
    assert(disposition(&c, HC_CONTEXT_STANDBY) == HC_COMMAND_RESULT_FAILED);
    c = command(HC_COMMAND_OP_NONE); assert(!hc_command_valid(&c));
}
static void queue_test(void)
{
    hc_command_t c = command(HC_COMMAND_OP_POWER_OFF), read;
    hc_command_stats_t stats;
    state = hc_control_initial_state(now, true);
    assert(state.desired_brightness == 38 && state.desired_animation_id == 1 &&
           state.desired_parameter == 4000 && state.measurement_context.valid &&
           state.measurement_context.power_state == HC_CONTEXT_STANDBY &&
           !state.measurement_context.presentation_valid && state.control_status == HC_SUBSYSTEM_DEGRADED);
    assert(hc_commands_init());
    ready = false; assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_NOT_READY); ready = true;
    copy_busy = true; assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_BUSY); copy_busy = false;
    state.settings_valid = false; assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_NOT_READY); state.settings_valid = true;
    /* Network timestamp is never trusted; expected epoch must match. */
    c.source = HC_COMMAND_SOURCE_ESPNOW; c.device_id = 1; c.session_id = 2;
    c.timestamp_us = -1; c.emergency_generation = 0;
    for (unsigned i = 0; i < HC_COMMAND_FIFO_LENGTH; ++i) {
        c.identifier = i+1;
        assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_ACCEPTED);
    }
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_BUSY && notifications == HC_COMMAND_FIFO_LENGTH);
    assert(!hc_commands_receive(&read));
    assert(!hc_commands_record_completion(&c, HC_COMMAND_RESULT_NO_CHANGE));
    owner = &control_token;
    for (unsigned i = 0; i < HC_COMMAND_FIFO_LENGTH; ++i) {
        assert(hc_commands_receive(&read) && read.identifier == i+1 &&
               read.timestamp_us == now && read.emergency_generation == 0);
        assert(hc_commands_record_completion(&read, disposition(&read, HC_CONTEXT_STANDBY)));
    }
    assert(!hc_commands_receive(&read));
    assert(!hc_commands_record_completion(&c, HC_COMMAND_RESULT_ACCEPTED));
    assert(hc_commands_get_stats(&stats) && stats.accepted == HC_COMMAND_FIFO_LENGTH &&
           stats.occupancy == 0 && stats.approximate_high_water == HC_COMMAND_FIFO_LENGTH &&
           stats.completions[HC_COMMAND_RESULT_NO_CHANGE] == HC_COMMAND_FIFO_LENGTH &&
           stats.admission_rejected[HC_COMMAND_RESULT_NOT_READY] == 2 &&
           stats.rejection_busy == 2);
    owner = &producer_token; c = command(HC_COMMAND_OP_POWER_ON); trip_on_send = true;
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_ACCEPTED);
    assert(emergency.latched && emergency.generation == 1);
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.emergency_generation = 1; c.admission_epoch = 1; /* A held gesture cannot become new at receipt. */
    ++now;
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.operation = HC_COMMAND_OP_POWER_OFF;
    c.timestamp_us = ++now; c.emergency_generation = 1; c.admission_epoch = 1;
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_ACCEPTED);
    owner = &control_token;
    assert(hc_commands_receive(&read) && read.emergency_generation == 0 &&
           disposition(&read, HC_CONTEXT_STANDBY) == HC_COMMAND_RESULT_SAFETY_BLOCKED);
    assert(hc_commands_record_completion(&read, HC_COMMAND_RESULT_SAFETY_BLOCKED));
    assert(hc_commands_receive(&read) && read.emergency_generation == 1 &&
           disposition(&read, HC_CONTEXT_STANDBY) == HC_COMMAND_RESULT_NO_CHANGE);
    assert(hc_commands_record_completion(&read, HC_COMMAND_RESULT_NO_CHANGE));
    assert(hc_commands_get_stats(&stats) && stats.last_completion.result == HC_COMMAND_RESULT_NO_CHANGE &&
           stats.completed_safety_blocked == 1 && stats.admission_rejected[HC_COMMAND_RESULT_SAFETY_BLOCKED] == 2);
    owner = &producer_token;
    c = command(HC_COMMAND_OP_POWER_ON); c.source = HC_COMMAND_SOURCE_VC02;
    c.emergency_generation = 1; c.admission_epoch = 1;
    assert(hc_commands_submit(&c) == HC_COMMAND_RESULT_ACCEPTED);
    owner = &control_token;
    assert(hc_commands_receive(&read) && read.source == HC_COMMAND_SOURCE_VC02 &&
        hc_command_manual_recovery(&read) && read.emergency_generation == 1);
}
static void network_queue_tests(void)
{
    owner=&producer_token;
    emergency=(hc_emergency_state_t){0};
    hc_command_t c=command(HC_COMMAND_OP_POWER_ON), read;
    c.source=HC_COMMAND_SOURCE_ESPNOW; c.device_id=1; c.session_id=2; c.identifier=1;
    c.origin=HC_COMMAND_ORIGIN_MANUAL;
    assert(!hc_command_manual_recovery(&c));
    c.admission_epoch=1;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED && !count);
    c.admission_epoch=0; c.emergency_generation=1;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED && !count);
    c.emergency_generation=0;
    owner=&control_token;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_INVALID_ARGUMENT && !count);
    owner=&producer_token;
    c.identifier=0;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_INVALID_ARGUMENT && !count);
    c.identifier=1; trip_on_copy=true;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED && !count);
    c.emergency_generation=emergency.generation; c.admission_epoch=emergency.admission_epoch;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED && !count);
    c.origin=HC_COMMAND_ORIGIN_AUTOMATION;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED && !count);
    c.operation=HC_COMMAND_OP_POWER_OFF;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_ACCEPTED && count==1);
    owner=&control_token;
    assert(hc_commands_receive(&read) && read.emergency_generation==1 && read.admission_epoch==1 &&
        disposition(&read,HC_CONTEXT_EMERGENCY)==HC_COMMAND_RESULT_NO_CHANGE);
    /* Clear simulated latch, retain generation and advance epoch. A trip
     * after authority validation but during FIFO send cannot restamp it. */
    emergency.latched=false; ++emergency.admission_epoch;
    owner=&producer_token; c.operation=HC_COMMAND_OP_POWER_ON; c.admission_epoch=2;
    trip_on_send=true;
    assert(hc_commands_submit(&c)==HC_COMMAND_RESULT_ACCEPTED && count==1);
    owner=&control_token;
    assert(hc_commands_receive(&read) && read.emergency_generation==1 && read.admission_epoch==2 &&
        disposition(&read,HC_CONTEXT_STANDBY)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
}
int main(void)
{
    brightness(); policy(); queue_test();
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    assert(event_count && last_event.kind == HC_EVENT_ADMISSION &&
           last_event.data.command.source == HC_COMMAND_SOURCE_VC02 &&
           last_event.data.command.operation == HC_COMMAND_OP_POWER_ON &&
           last_event.data.command.result == HC_COMMAND_RESULT_ACCEPTED);
#endif
    network_queue_tests();
    puts("PASS: Control policy, 256 raw values x 81 steps, extreme arithmetic, typed validation, TTL, FIFO, ownership and emergency generation; network epoch/races and ordinary ON recovery exclusion");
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
        source = fixture / "control_test.c"
        source.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "control_test.exe"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core"):
            command.extend(["-I", str(path)])
        for enabled in (0, 1):
            subprocess.run(command + [f"-DHC_DIAG_ENCODER_COMMANDS_ENABLED={enabled}",
                           str(main_dir / "core/hc_commands.c"), str(source),
                           "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
