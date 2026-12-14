"""M05.D native tests of actual task registry, retained recovery IPC and V1.0 policy.
Run: python -B verification/test_recovery_progress.py --cc gcc
SDK, clock and task owners are fixtures. No target WDT reset or GPIO is simulated.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "hc_tasks.h"
#include "hc_event_diagnostics.h"
#include "hc_emergency.h"
#include "hc_control_policy.h"
#include "hc_recovery_policy.h"
#include "esp_task_wdt.h"

static int tokens[HC_TASK_COUNT], lock_depth;
static hc_task_id_t owner = HC_TASK_CONTROL;
static int64_t now = 1000000;
static bool registered[HC_TASK_COUNT], fail_add, fail_feed;
static unsigned feeds, adds;

int64_t esp_timer_get_time(void) { assert(!lock_depth); return now; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &tokens[owner]; }
void mock_enter(portMUX_TYPE *lock) { assert(!*lock && !lock_depth); *lock = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *lock) { assert(*lock && lock_depth == 1); *lock = 0; --lock_depth; }
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action)
{ assert(task && !lock_depth && index == HC_NOTIFY_INDEX && bits && action == eSetBits); return pdTRUE; }
esp_err_t esp_task_wdt_add(TaskHandle_t task)
{
    assert(!task && !lock_depth && !registered[owner]);
    ++adds;
    if (fail_add) return ESP_FAIL;
    registered[owner] = true; return ESP_OK;
}
esp_err_t esp_task_wdt_status(TaskHandle_t task)
{ assert(!task && !lock_depth); return registered[owner] ? ESP_OK : ESP_ERR_NOT_FOUND; }
esp_err_t esp_task_wdt_reset(void)
{
    assert(!lock_depth && registered[owner]);
    ++feeds; return fail_feed ? ESP_FAIL : ESP_OK;
}
static void release(hc_task_id_t id)
{
    owner = id;
    assert(hc_tasks_mark_created(id, &tokens[id]) && hc_tasks_mark_entry_started(id));
    assert(hc_tasks_mark_prepared(id) && hc_tasks_mark_operational(id));
}
static void progress_tests(int scenario)
{
    assert(hc_tasks_init());
    release(HC_TASK_SAFETY);
    assert(hc_tasks_progress_start(owner));
    assert(!hc_tasks_progress_failed(owner, HC_TASK_CONTROL)); /* startup grace */
    assert(!hc_tasks_mandatory_progress_ready());
    const hc_task_id_t ids[] = {HC_TASK_SAFETY, HC_TASK_CONTROL, HC_TASK_TELEMETRY, HC_TASK_RENDER};
    for (unsigned i = 0; i < 4; ++i) {
        owner = ids[i]; if (i) release(owner);
        if (scenario == 1 && owner == HC_TASK_RENDER) fail_add = true;
        const bool ok = hc_tasks_progress_start(owner);
        assert(ok != fail_add);
        if (ok) assert(hc_tasks_progress_complete(owner));
    }
    owner = HC_TASK_SAFETY;
    assert(!hc_tasks_progress_complete(HC_TASK_CONTROL));
    assert(!hc_tasks_progress_start(HC_TASK_RENDER));
    if (scenario == 1) {
        assert(hc_tasks_progress_failed(owner, HC_TASK_RENDER));
        assert(!hc_tasks_mandatory_progress_ready());
        return;
    }
    assert(adds == 4 && feeds == 4 && hc_tasks_mandatory_progress_ready());
    assert(hc_tasks_mark_optional_status(HC_TASK_MONITOR, HC_SUBSYSTEM_DISABLED));
    assert(!hc_tasks_progress_failed(owner, HC_TASK_MONITOR));
    if (scenario == 2) {
        owner = HC_TASK_TELEMETRY;
        fail_feed = true;
        assert(!hc_tasks_progress_complete(owner));
        owner = HC_TASK_SAFETY;
        assert(hc_tasks_progress_failed(owner, HC_TASK_TELEMETRY));
        assert(!hc_tasks_mandatory_progress_ready());
        return;
    }
    now += 99999;
    owner = HC_TASK_CONTROL;
    assert(!hc_tasks_progress_failed(owner, HC_TASK_SAFETY));
    ++now;
    assert(hc_tasks_progress_failed(owner, HC_TASK_SAFETY));
    owner = HC_TASK_SAFETY;
    assert(hc_tasks_progress_complete(owner));
    hc_task_registry_entry_t e;
    assert(hc_tasks_get_entry(owner, &e) && e.progress.late_intervals == 1);
    owner = HC_TASK_CONTROL;
    assert(hc_tasks_progress_failed(owner, HC_TASK_SAFETY)); /* late interval retained */
    assert(!hc_tasks_mandatory_progress_ready());
}

static void network_authority_tests(void)
{
    assert(hc_tasks_init() && hc_emergency_init());
    release(HC_TASK_CONTROL); release(HC_TASK_SAFETY);
    release(HC_TASK_COMMUNICATION);
    hc_command_t c={.source=HC_COMMAND_SOURCE_ESPNOW,.device_id=1,.session_id=2,
        .identifier=1,.origin=HC_COMMAND_ORIGIN_MANUAL,.operation=HC_COMMAND_OP_POWER_ON,
        .timestamp_us=-1};
    assert(!hc_command_manual_recovery(&c));
    owner=HC_TASK_CONTROL;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_INVALID_ARGUMENT);
    owner=HC_TASK_COMMUNICATION;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_ACCEPTED && c.timestamp_us==now);
    c.admission_epoch=1;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.admission_epoch=0; c.emergency_generation=1;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.emergency_generation=0; c.identifier=0;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_INVALID_ARGUMENT);
    c.identifier=1; owner=HC_TASK_SAFETY;
    assert(hc_emergency_publish(HC_EMERGENCY_OVERCURRENT));
    owner=HC_TASK_COMMUNICATION; ++now;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.emergency_generation=1; c.admission_epoch=1;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.origin=HC_COMMAND_ORIGIN_AUTOMATION;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    c.origin=HC_COMMAND_ORIGIN_MANUAL; c.timestamp_us=now;
    owner=HC_TASK_CONTROL;
    assert(!hc_recovery_request(&c));
    owner=HC_TASK_COMMUNICATION; c.operation=HC_COMMAND_OP_POWER_OFF;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_ACCEPTED &&
        c.timestamp_us==now && c.admission_epoch==1 && c.emergency_generation==1);
    c.admission_epoch=0;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    assert(!hc_tx_admission_allowed());
    /* A qualified network ON still needs the exact live incident at both
     * admission and Safety commit; permit lifetime is checked before FIFO. */
    c.operation=HC_COMMAND_OP_POWER_ON; c.admission_epoch=1;
    hc_emergency_state_t e;
    assert(hc_emergency_get(&e));
    c.recovery_incident_revision=e.incident_revision;
    c.recovery_permit_deadline_us=(uint64_t)now;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_EXPIRED);
    c.recovery_permit_deadline_us=(uint64_t)now+5000000;
    assert(hc_command_manual_recovery(&c));
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_ACCEPTED);
    owner=HC_TASK_SAFETY; ++now;
    assert(hc_emergency_publish(HC_EMERGENCY_OVERCURRENT));
    owner=HC_TASK_CONTROL;
    assert(!hc_recovery_request(&c)); /* same-generation cause after FIFO */
    owner=HC_TASK_COMMUNICATION;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_SAFETY_BLOCKED);
    assert(hc_emergency_get(&e));
    c.recovery_incident_revision=e.incident_revision; ++c.identifier; ++now;
    assert(hc_network_command_admission(&c)==HC_COMMAND_RESULT_ACCEPTED);
    owner=HC_TASK_CONTROL; assert(hc_recovery_request(&c));
    owner=HC_TASK_SAFETY; assert(hc_recovery_resolve(&c,0));
    owner=HC_TASK_CONTROL;
#if !HC_DIAG_ACTIVE_PROFILE
    assert(hc_recovery_request_commit(&c));
#endif
    owner=HC_TASK_SAFETY; ++now;
    assert(hc_emergency_publish(HC_EMERGENCY_OVERCURRENT));
    assert(!hc_recovery_resolve(&c,0));
    assert(hc_emergency_get(&e) && e.latched && !hc_tx_admission_allowed());
}

static void recovery_ipc_tests(void)
{
    assert(hc_tasks_init() && hc_emergency_init());
    release(HC_TASK_SAFETY); release(HC_TASK_CONTROL); release(HC_TASK_RENDER);
    owner = HC_TASK_SAFETY;
    assert(hc_emergency_publish(HC_EMERGENCY_OVERCURRENT));
    hc_emergency_state_t e;
    assert(hc_emergency_get(&e) && e.latched && e.generation == 1);
    bool authority_tx=true;
    assert(hc_emergency_get_authority(&e,&authority_tx) && e.latched && !authority_tx);
    assert(e.incident_revision==1 && !e.clear_time_valid);
    hc_shutdown_record_t shutdown={.valid=true,.generation=1,.accepted_us=e.timestamp_us,
        .started_us=now,.complete=true,.already_inactive=true,.completed_us=now};
    hc_shutdown_record_t retained;
    owner=HC_TASK_CONTROL;
    assert(hc_shutdown_record_publish(&shutdown) && hc_shutdown_record_publish(&shutdown));
    assert(hc_emergency_get(&e) && e.incident_revision==2);
    shutdown.generation=0;
    assert(hc_shutdown_record_publish(&shutdown));
    assert(hc_incident_shutdown_get(&retained) && retained.valid && retained.generation==1);
    assert(hc_emergency_get(&e) && e.incident_revision==2);
    owner=HC_TASK_SAFETY;
    hc_command_t c = {.source = HC_COMMAND_SOURCE_EC11, .operation = HC_COMMAND_OP_POWER_ON,
        .origin = HC_COMMAND_ORIGIN_MANUAL, .timestamp_us = now, .emergency_generation = 1, .admission_epoch = 1, .identifier = 1};
    owner = HC_TASK_CONTROL;
    assert(!hc_recovery_request(&c)); /* pre/post boundary */
    c.timestamp_us = ++now;
    c.origin = HC_COMMAND_ORIGIN_AUTOMATION; assert(!hc_recovery_request(&c));
    c.origin = HC_COMMAND_ORIGIN_MANUAL; c.source = HC_COMMAND_SOURCE_VC02;
    /* Valid new voice ON uses the same authorization as a local toggle. */
    assert(hc_recovery_request(&c) && !hc_recovery_request(&c));
    assert(!hc_recovery_resolve(&c, 0)); /* wrong owner */
    owner = HC_TASK_SAFETY;
    assert(hc_recovery_resolve(&c, 0));
    hc_recovery_record_t r;
    assert(hc_recovery_get(&r) && r.status == HC_RECOVERY_PROVISIONAL);
    assert(hc_emergency_get(&e) && e.latched && !hc_tx_admission_allowed());
    assert(hc_emergency_publish(HC_EMERGENCY_OVERCURRENT)); /* same generation, new cause */
    assert(hc_emergency_get(&e) && e.incident_revision==3 && e.cause_occurrences[HC_EMERGENCY_OVERCURRENT]==2);
    assert(hc_recovery_get(&r) && r.status == HC_RECOVERY_CANCELLED);
    assert(!hc_recovery_resolve(&c, 0));
    owner = HC_TASK_CONTROL;
    assert(!hc_recovery_request(&c));
    ++c.identifier; c.timestamp_us = ++now;
    assert(hc_recovery_request(&c));
    owner = HC_TASK_SAFETY;
    assert(hc_recovery_resolve(&c, HC_RECOVERY_BLOCK_BACKEND));
    assert(hc_recovery_get(&r) && r.status == HC_RECOVERY_DENIED);
    owner = HC_TASK_CONTROL;
    ++c.identifier; c.timestamp_us = ++now;
    assert(hc_recovery_request(&c));
    now += HC_COMMAND_TTL_US;
    assert(hc_recovery_get(&r) && r.status == HC_RECOVERY_CANCELLED);
    assert(hc_recovery_cancel(&c));
    ++c.identifier; c.timestamp_us = ++now;
    assert(hc_recovery_request(&c) && hc_recovery_cancel(&c));
    owner = HC_TASK_SAFETY;
    assert(!hc_recovery_resolve(&c, 0));
    assert(hc_emergency_get(&e) && e.latched && e.generation == 1);
    assert(hc_recovery_get(&r) && r.requests == 4 && r.denied == 1 &&
           r.provisional == 1 && r.cancelled == 3);
#if !HC_DIAG_ACTIVE_PROFILE
    owner = HC_TASK_CONTROL;
    ++c.identifier; c.timestamp_us = ++now;
    assert(hc_recovery_request(&c));
    owner = HC_TASK_SAFETY;
    assert(hc_recovery_resolve(&c, 0));
    assert(!hc_recovery_request_commit(&c));
    owner = HC_TASK_CONTROL;
    assert(hc_recovery_request_commit(&c));
    assert(!hc_tx_admission_grant(1, 1));
    owner = HC_TASK_SAFETY;
    assert(hc_recovery_resolve(&c, 0));
    assert(hc_emergency_get(&e) && !e.latched && e.generation == 1 &&
           e.admission_epoch == 2 && !hc_tx_admission_allowed());
    assert(e.incident_revision==4 && e.clear_time_valid && e.clear_timestamp_us==now);
    owner = HC_TASK_CONTROL;
    assert(!hc_tx_admission_grant(1, 2)); /* commit not yet consumed */
    uint64_t epoch = 0;
    assert(hc_recovery_take_commit(&c, &epoch) && epoch == 2);
    assert(!hc_recovery_take_commit(&c, &epoch) && !hc_tx_admission_grant(1, 1));
    assert(hc_tx_admission_start_check(1, 2) && hc_tx_admission_grant(1, 2));
    owner = HC_TASK_SAFETY;
    assert(hc_emergency_publish(HC_EMERGENCY_OVERTEMPERATURE));
    assert(hc_emergency_get(&e) && e.latched && e.generation == 2 &&
           e.admission_epoch == 3 && e.cause_flags == (1U << HC_EMERGENCY_OVERTEMPERATURE) &&
           !hc_tx_admission_allowed());
    assert(e.incident_revision==5 && !e.clear_time_valid && hc_incident_shutdown_get(&retained) && !retained.valid);
#endif
}

static void recovery_policy_tests(void)
{
    now = 20000000;
    const int64_t boundary = 15000000;
    hc_control_state_t control = hc_control_initial_state(now, true);
    control.power.gate = HC_POWER_OUTPUT_LOW; control.power.oe = HC_POWER_OUTPUT_HIGH;
    control.power.phase = HC_POWER_PHASE_IDLE;
    control.power.start_blockers = HC_POWER_BLOCK_EMERGENCY;
    hc_shutdown_record_t off = {.valid = true, .complete = true, .generation = 1,
        .accepted_us = boundary - 1, .completed_us = boundary};
    hc_render_snapshot_t render = {.valid = true, .timestamp_us = now,
        .transport_status = HC_SUBSYSTEM_READY, .buffer_count = 2, .free_count = 2};
    hc_safety_snapshot_t safety = {0};
    safety.current.qualified = safety.temperature.qualified = true;
    safety.current.last_sequence = safety.temperature.last_sequence = 1;
    hc_telemetry_snapshot_t tel = {0};
    tel.release_us = 1000;
    tel.current.enabled = tel.current.initialized = tel.current.calibration_available = true;
    tel.current.latest_attempt = (hc_current_measurement_t){.available = true, .valid = true,
        .calibration_available = true, .sequence = 1, .started_us = boundary,
        .completed_us = now - 1, .valid_samples = HC_CURRENT_SAMPLE_COUNT, .current_ua = 12000000,
        .context_complete = true, .settled = true,
        .start_context = control.measurement_context, .end_context = control.measurement_context};
    tel.current.last_success = tel.current.latest_attempt;
    tel.temperature.enabled = tel.temperature.initialized = true;
    tel.temperature.latest_attempt = (hc_temperature_measurement_t){.available = true, .valid = true,
        .sampled_valid = true, .sequence = 1, .started_us = boundary - 1000,
        .sampled_us = boundary, .completed_us = boundary + 1000000, .temperature_q4 = 800,
        .sensor_status = HC_DS18B20_OK};
    tel.temperature.last_success = tel.temperature.latest_attempt;
#define BLOCK() hc_recovery_blockers(now, boundary - 1, 1, &off, &control, &render, &tel, &safety, true, true, false, true)
    assert(BLOCK() == 0);
    tel.current.latest_attempt.current_ua = -250000; assert(BLOCK() == 0);
    --tel.current.latest_attempt.current_ua; assert(BLOCK() & HC_RECOVERY_BLOCK_CURRENT_LOW);
    tel.current.latest_attempt.current_ua = 12000001; assert(BLOCK() & HC_RECOVERY_BLOCK_CURRENT_HIGH);
    tel.current.latest_attempt.current_ua = 0;
    ++tel.temperature.latest_attempt.temperature_q4; assert(BLOCK() & HC_RECOVERY_BLOCK_TEMP_HIGH);
    --tel.temperature.latest_attempt.temperature_q4;
    --tel.current.latest_attempt.started_us; assert(BLOCK() & HC_RECOVERY_BLOCK_CURRENT_POST);
    ++tel.current.latest_attempt.started_us;
    --tel.temperature.latest_attempt.sampled_us; assert(BLOCK() & HC_RECOVERY_BLOCK_TEMP_POST);
    ++tel.temperature.latest_attempt.sampled_us;
    tel.current.latest_attempt.context_changed = true; assert(BLOCK() & HC_RECOVERY_BLOCK_CONTEXT);
    tel.current.latest_attempt.context_changed = false;
    tel.current.latest_attempt.completed_us = now - HC_CURRENT_CACHE_MAX_AGE_US;
    assert(BLOCK() & HC_RECOVERY_BLOCK_CURRENT_STALE);
    tel.current.latest_attempt.completed_us = now - 1;
    tel.temperature.latest_attempt.started_us = now - HC_TEMPERATURE_CACHE_MAX_AGE_US - 1000;
    tel.temperature.latest_attempt.sampled_us = now - HC_TEMPERATURE_CACHE_MAX_AGE_US;
    assert(BLOCK() & HC_RECOVERY_BLOCK_TEMP_STALE);
    tel.temperature.latest_attempt.started_us = boundary - 1000;
    tel.temperature.latest_attempt.sampled_us = boundary;
    tel.current.latest_attempt.valid = false; assert(BLOCK() & HC_RECOVERY_BLOCK_CURRENT_DATA);
    tel.current.latest_attempt.valid = true;
    control.power.start_blockers |= HC_POWER_BLOCK_RENDER_BACKEND; assert(BLOCK() & HC_RECOVERY_BLOCK_BACKEND);
    control.power.start_blockers = HC_POWER_BLOCK_EMERGENCY;
    render.outstanding_count = 1; assert(BLOCK() & HC_RECOVERY_BLOCK_TRANSPORT);
    render.outstanding_count = 0;
    off.complete = false; assert(BLOCK() & HC_RECOVERY_BLOCK_SHUTDOWN);
    off.complete = true;
    assert(BLOCK() == 0);
#undef BLOCK
}
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
static void event_ring_tests(void)
{
    assert(hc_tasks_init());
    release(HC_TASK_CONTROL); release(HC_TASK_MONITOR);
    owner = HC_TASK_CONTROL;
    for (unsigned i = 0; i < HC_EVENT_DIAG_CAPACITY; ++i)
        assert(hc_event_diag_push(&(hc_event_diag_t){.kind = HC_EVENT_BUTTON, .timestamp_us = i}));
    assert(!hc_event_diag_push(&(hc_event_diag_t){.kind = HC_EVENT_MODE}));
    hc_event_diag_t e;
    uint32_t dropped = 0;
    assert(!hc_event_diag_take(&e, &dropped));
    owner = HC_TASK_MONITOR;
    for (unsigned i = 0; i < HC_EVENT_DIAG_CAPACITY; ++i)
        assert(hc_event_diag_take(&e, &dropped) && e.timestamp_us == i && dropped == 1);
    assert(!hc_event_diag_take(&e, &dropped) && dropped == 1);
    owner = HC_TASK_CONTROL;
    assert(hc_event_diag_push(&(hc_event_diag_t){.kind = HC_EVENT_ROTATION, .timestamp_us = 100}));
    owner = HC_TASK_MONITOR;
    assert(hc_event_diag_take(&e, &dropped) && e.timestamp_us == 100 && dropped == 1);
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    int scenario = atoi(argv[1]);
    if (scenario < 3) progress_tests(scenario);
    else if (scenario == 3) recovery_ipc_tests();
    else if (scenario == 4) recovery_policy_tests();
    else if (scenario == 6) network_authority_tests();
#if HC_DIAG_ENCODER_COMMANDS_ENABLED && HC_SYS_MONITOR_ENABLED
    else if (scenario == 5) event_ring_tests();
#endif
    else assert(false);
    printf("PASS recovery/progress scenario %d\n", scenario);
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
        source = fixture / "recovery_progress.c"
        source.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "recovery_progress.exe"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "telemetry"):
            command.extend(["-I", str(path)])
        for enabled in (0, 1):
            subprocess.run(command + [f"-DHC_DIAG_ENCODER_COMMANDS_ENABLED={enabled}",
                           str(main_dir / "core/hc_tasks.c"), str(main_dir / "core/hc_emergency.c"),
                           str(source), "-o", str(binary)], check=True)
            for scenario in (*range(5 + enabled), 6):
                subprocess.run([str(binary), str(scenario)], check=True)


if __name__ == "__main__":
    main()
