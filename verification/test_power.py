"""M05.C host checks of actual protective OFF and shared emergency admission.

Run: python -B verification/test_power.py --cc gcc
Protective regression uses inactive-only GPIO mocks; normal sequencing uses simulated GPIO and endpoint records. No physical I/O.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "hc_power.h"
#include "hc_emergency.h"
#include "hc_control_policy.h"
#include "hc_tasks.h"
#include "board_config.h"
#include "power_config.h"
#include "esp_err.h"
#include "animation_registry.h"
#include "hc_snapshots.h"

static int tokens[HC_TASK_COUNT], lock_depth;
bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target)
{ assert(observer == HC_TASK_CONTROL); (void)target; return false; }
static TaskHandle_t owner = &tokens[HC_TASK_CONTROL];
static int64_t now = 1000000;
static unsigned calls, fail_mask;
static bool normal_case;
static int pins[4];
static uint32_t levels[4];
static int64_t times[4];
static hc_power_runtime_t runtime;
static hc_control_state_t control;

int64_t esp_timer_get_time(void) { assert(!lock_depth); return now; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return owner; }
TaskHandle_t hc_tasks_get_notification_handle(hc_task_id_t id)
{ assert(!lock_depth && (unsigned)id < HC_TASK_COUNT); return &tokens[id]; }
void mock_enter(portMUX_TYPE *lock) { assert(!*lock && !lock_depth); *lock = 1; ++lock_depth; }
void mock_exit(portMUX_TYPE *lock) { assert(*lock && lock_depth == 1); *lock = 0; --lock_depth; }
BaseType_t xTaskNotifyIndexed(TaskHandle_t task, UBaseType_t index, uint32_t bits, eNotifyAction action)
{
    assert(!lock_depth && task && index == HC_NOTIFY_INDEX && bits && action == eSetBits);
    return pdTRUE;
}
int gpio_set_level(int pin, uint32_t level)
{
    assert(!lock_depth && owner == &tokens[HC_TASK_CONTROL] && calls < 4);
    assert(normal_case ? ((pin == HC_GPIO_MOSFET_GATE || pin == HC_GPIO_LEVEL_SHIFTER_OE) && level <= 1U) :
           ((pin == HC_GPIO_MOSFET_GATE && level == HC_MOSFET_INACTIVE_LEVEL) ||
            (pin == HC_GPIO_LEVEL_SHIFTER_OE && level == HC_LEVEL_SHIFTER_INACTIVE_LEVEL)));
    assert(!hc_tx_admission_allowed());
    pins[calls] = pin; times[calls] = now; levels[calls] = level;
    return (fail_mask & (1U << calls++)) ? ESP_FAIL : ESP_OK;
}
static void trip(hc_emergency_reason_t reason)
{
    owner = &tokens[HC_TASK_SAFETY];
    assert(hc_emergency_publish(reason));
    owner = &tokens[HC_TASK_CONTROL];
}
static void service(void) { (void)hc_power_service(&runtime, &control); }
static hc_shutdown_record_t record(void)
{
    hc_shutdown_record_t s;
    assert(hc_shutdown_record_get(&s));
    return s;
}
static void expect_fault(uint32_t flags)
{
    hc_power_fault_t f;
    assert(hc_power_fault_get(&f) && f.count && (f.flags & flags) == flags);
    assert(control.power_status == HC_SUBSYSTEM_FAILED && !hc_tx_admission_allowed());
    assert(control.measurement_context.power_state == HC_CONTEXT_FAULT && !control.standby);
    assert(record().complete && (record().faults & flags) == flags);
    const unsigned before = calls;
    now += 1000000; service(); assert(calls == before);
}
static void active_fixture(hc_power_context_state_t state, hc_power_phase_t phase)
{
    control.standby = false;
    control.measurement_context.power_state = state;
    control.power.gate = HC_POWER_OUTPUT_HIGH;
    control.power.oe = HC_POWER_OUTPUT_LOW;
    control.power.phase = phase;
}
static void check_guard(void)
{
    service();
    assert(calls == 1 && pins[0] == HC_GPIO_LEVEL_SHIFTER_OE);
    assert(control.power.phase == HC_POWER_PHASE_OFF_GATE_GUARD && !record().complete);
    now += 9999; service(); assert(calls == 1);
    ++now; service();
    assert(calls == 2 && pins[1] == HC_GPIO_MOSFET_GATE && times[1] - times[0] == 10000);
}
#if !HC_DIAG_ACTIVE_PROFILE
static hc_render_state_t request;
static hc_render_snapshot_t view;
static unsigned requests, acks;
bool hc_tasks_mandatory_progress_ready(void) { return true; }
bool hc_tasks_get_input_metrics(hc_input_metrics_t *copy)
{
    *copy = (hc_input_metrics_t){.valid = true, .encoder_available = true, .timestamp_us = now};
    return true;
}
bool hc_snapshots_publish_render(const hc_render_state_t *s)
{
    assert(owner == &tokens[HC_TASK_CONTROL] && !lock_depth && hc_tx_admission_allowed());
    request = *s; ++requests; return true;
}
bool hc_snapshots_ack_render_completion(uint64_t frame_id)
{
    assert(frame_id == view.mandatory_completion.frame_id);
    ++acks; return true;
}
esp_err_t hc_animation_registry_find(hc_animation_id_t id, const hc_animation_descriptor_t **out)
{
    static const hc_animation_descriptor_t d = {.id = HC_ANIMATION_STATIC_WHITE};
    if (id != d.id) return ESP_ERR_NOT_FOUND;
    *out = &d; return ESP_OK;
}
static void normal_service(void)
{
    view.timestamp_us = now;
    view.tx_permission = hc_tx_admission_allowed();
    service();
    (void)hc_power_normal_service(&runtime, &control, &view);
}
static void endpoint_fixture(hc_frame_kind_t kind, bool wrong)
{
    view.mandatory_completion = (hc_render_completion_t){
        .valid = true, .frame_id = requests, .timestamp_us = now,
        .result = HC_FRAME_COMPLETED, .metadata = {
            .kind = kind, .mandatory = true,
            .request_revision = request.request_revision + (wrong ? 1U : 0U),
            .settings_revision = request.settings_revision,
            .power_revision = request.power_revision,
            .emergency_generation = request.emergency_generation,
            .animation_id = request.animation_id, .parameter = request.parameter,
            .brightness = request.brightness,
        }
    };
}
static void normal_sequence(int scenario)
{
    normal_case = true;
    view = (hc_render_snapshot_t){.valid = true, .timestamp_us = now,
        .transport_status = HC_SUBSYSTEM_READY, .buffer_count = 2, .free_count = 2};
    assert(hc_power_update_readiness(&runtime, &control, &view));
    assert(!control.power.start_blockers && control.standby && !calls && !requests);
    assert(hc_power_request_on(&runtime, &control, &view, 0, 0) == HC_COMMAND_RESULT_ACCEPTED);
    assert(calls == 1 && pins[0] == HC_GPIO_MOSFET_GATE && levels[0] == 1U);
    assert(!hc_tx_admission_allowed() && control.measurement_context.power_state == HC_CONTEXT_STARTING);
    now += HC_POWER_GATE_ON_MIN_US - 1; normal_service(); assert(calls == 1);
    ++now; normal_service(); assert(calls == 2 && pins[1] == HC_GPIO_LEVEL_SHIFTER_OE && !levels[1]);
    now += HC_POWER_OE_ON_MIN_US - 1; normal_service(); assert(!requests && !hc_tx_admission_allowed());
    ++now; normal_service(); assert(requests == 1 && request.request_kind == HC_RENDER_REQUEST_ON);
    if (scenario == 22) {
        trip(HC_EMERGENCY_OVERTEMPERATURE); normal_service();
        assert(!hc_tx_admission_allowed() && calls == 3 && levels[2] == 1U);
        now += HC_POWER_GATE_OFF_MIN_US; normal_service();
        assert(calls == 4 && !levels[3] && control.standby && !acks && requests == 1);
        return;
    }
    now += HC_POWER_ON_VISUAL_US; normal_service();
    assert(requests == 2 && request.request_kind == HC_RENDER_REQUEST_USER && request.mandatory);
    assert(control.measurement_context.power_state == HC_CONTEXT_STARTING);
    endpoint_fixture(HC_FRAME_USER, scenario == 21);
    normal_service();
    if (scenario == 21) {
        assert(!acks && !hc_tx_admission_allowed() && control.power.faults & HC_POWER_FAULT_ENDPOINT);
        now += HC_POWER_GATE_OFF_MIN_US; normal_service();
        expect_fault(HC_POWER_FAULT_ENDPOINT);
        return;
    }
    assert(acks == 1 && control.measurement_context.power_state == HC_CONTEXT_ACTIVE &&
           control.measurement_context.presentation_valid && !control.measurement_context.settings_pending);
    view.mandatory_completion.valid = false;
    assert(hc_power_request_off(&runtime, &control, 0, 0) == HC_COMMAND_RESULT_ACCEPTED);
    assert(requests == 3 && request.request_kind == HC_RENDER_REQUEST_DRAIN);
    normal_service(); assert(requests == 3);
    view.drained_request_revision = request.request_revision;
    normal_service(); assert(requests == 4 && request.request_kind == HC_RENDER_REQUEST_OFF);
    now += HC_POWER_OFF_VISUAL_US; normal_service();
    assert(requests == 5 && request.request_kind == HC_RENDER_REQUEST_BLACK && request.mandatory);
    assert(calls == 2);
    endpoint_fixture(HC_FRAME_BLACK, false); normal_service();
    assert(acks == 2 && calls == 3 && levels[2] == 1U && !hc_tx_admission_allowed());
    now += HC_POWER_GATE_OFF_MIN_US - 1; normal_service(); assert(calls == 3);
    ++now; normal_service();
    assert(calls == 4 && pins[3] == HC_GPIO_MOSFET_GATE && !levels[3] &&
           control.standby && control.measurement_context.power_completion_revision == 2);
    assert(!record().valid); /* ordinary OFF is not an emergency record */
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    const int scenario = atoi(argv[1]);
    assert(hc_emergency_init());
    control = hc_control_initial_state(now, scenario != 14);
    hc_power_init(&runtime, &control, scenario != 14);
    if (scenario == 0) {
        service(); assert(!calls && !record().valid && control.standby);
        assert(control.power_status == HC_SUBSYSTEM_DEGRADED &&
               control.power.start_blockers == HC_POWER_BLOCK_RENDER_BACKEND);
        trip(HC_EMERGENCY_OVERCURRENT); service();
        assert(!calls && record().complete && record().already_inactive && record().generation == 1);
        assert(!record().oe_attempted && !record().gate_attempted && control.standby);
        now += 300000; service(); assert(!calls && record().completed_us == 1000000);
    } else if (scenario >= 1 && scenario <= 7) {
        static const hc_power_phase_t phases[] = {
            HC_POWER_PHASE_ON_GATE_GUARD, HC_POWER_PHASE_ON_OE_GUARD,
            HC_POWER_PHASE_ON_VISUAL, HC_POWER_PHASE_ON_USER_ENDPOINT,
            HC_POWER_PHASE_OFF_DRAIN, HC_POWER_PHASE_OFF_VISUAL, HC_POWER_PHASE_OFF_BLACK_ENDPOINT
        };
        active_fixture(scenario <= 4 ? HC_CONTEXT_STARTING : HC_CONTEXT_STOPPING, phases[scenario-1]);
        trip(HC_EMERGENCY_OVERTEMPERATURE); check_guard();
        assert(control.standby && record().complete && !record().faults && record().generation == 1);
        assert(control.measurement_context.power_completion_revision == 1);
        now += 1000000; service(); assert(calls == 2);
    } else if (scenario == 8) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        fail_mask = 1U; trip(HC_EMERGENCY_RENDER_FAULT); service();
        assert(calls == 2 && times[0] == times[1] && control.power.gate == HC_POWER_OUTPUT_LOW &&
               control.power.oe == HC_POWER_OUTPUT_UNKNOWN);
        expect_fault(HC_POWER_FAULT_OE);
    } else if (scenario == 9 || scenario == 10) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        fail_mask = scenario == 9 ? 2U : 7U;
        trip(HC_EMERGENCY_OVERCURRENT);
        if (scenario == 9) { service(); now += 10000; service(); } else service();
        assert(calls == 3 && pins[2] == HC_GPIO_LEVEL_SHIFTER_OE && record().oe_retry_attempted);
        assert(control.power.gate == HC_POWER_OUTPUT_UNKNOWN);
        expect_fault(HC_POWER_FAULT_GATE | (scenario == 10 ? HC_POWER_FAULT_OE : 0));
    } else if (scenario == 11 || scenario == 12) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        trip(HC_EMERGENCY_OVERCURRENT);
        now += scenario == 11 ? 50001 : 290001;
        service();
        assert(calls == 1 && !record().complete);
        now += scenario == 11 ? 100001 : 10000;
        service(); assert(calls == 2);
        expect_fault(HC_POWER_FAULT_DEADLINE);
    } else if (scenario == 13) {
        active_fixture(HC_CONTEXT_STOPPING, HC_POWER_PHASE_OFF_GATE_GUARD);
        control.power.oe = HC_POWER_OUTPUT_HIGH;
        control.power.phase_started_us = now - 5000;
        trip(HC_EMERGENCY_OVERCURRENT); service(); assert(!calls);
        now += 4999; service(); assert(!calls);
        ++now; service();
        assert(calls == 1 && pins[0] == HC_GPIO_MOSFET_GATE && control.standby &&
               record().complete && !record().oe_attempted);
    } else if (scenario == 14) {
        service(); assert(calls == 1 && record().generation == 0 && !record().complete);
        hc_power_fault_t f; assert(hc_power_fault_get(&f) && (f.flags & HC_POWER_FAULT_ADMISSION));
        now += 5000; trip(HC_EMERGENCY_POWER_FAULT); service();
        assert(calls == 1 && record().generation == 1);
        now += 5000; service(); assert(calls == 2 && times[1] - times[0] == 10000);
        expect_fault(HC_POWER_FAULT_ADMISSION);
    } else if (scenario == 15) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        trip(HC_EMERGENCY_OVERCURRENT); service(); --now; service();
        assert(calls == 2);
        expect_fault(HC_POWER_FAULT_CLOCK);
    } else if (scenario == 16) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        trip(HC_EMERGENCY_OVERCURRENT);
        owner = &tokens[HC_TASK_RENDER];
        hc_shutdown_record_t fake = {.valid = true};
        assert(!hc_power_service(&runtime, &control) && !hc_power_fault_publish(HC_POWER_FAULT_GATE, ESP_FAIL));
        assert(!hc_shutdown_record_publish(&fake) && !calls && !record().valid);
    } else if (scenario == 17) {
        active_fixture(HC_CONTEXT_ACTIVE, HC_POWER_PHASE_IDLE);
        trip(HC_EMERGENCY_OVERCURRENT); now += HC_POWER_EMERGENCY_OE_MAX_US;
        service(); now += HC_POWER_GATE_OFF_MAX_US; service();
        assert(calls == 2 && control.standby && !record().faults);
#if !HC_DIAG_ACTIVE_PROFILE
    } else if (scenario >= 20 && scenario <= 22) {
        normal_sequence(scenario);
#endif
#if HC_DIAG_TEST_BLACK_FRAME_TX
    } else if (scenario == 18) {
        int64_t deadline = 0;
        assert(hc_tx_admission_grant_black_test(&deadline));
        owner = &tokens[HC_TASK_RENDER];
        assert(hc_tx_admission_reserve());
        owner = &tokens[HC_TASK_CONTROL];
        assert(hc_power_fault_publish(HC_POWER_FAULT_GATE, ESP_FAIL));
        assert(!hc_tx_admission_allowed() && !hc_tx_admission_grant_black_test(&deadline));
        owner = &tokens[HC_TASK_RENDER];
        assert(!hc_tx_admission_reserve() && hc_tx_admission_release());
    } else if (scenario == 19) {
        int64_t deadline = 0;
        assert(hc_power_fault_publish(HC_POWER_FAULT_OE, ESP_FAIL));
        assert(!hc_tx_admission_grant_black_test(&deadline) && !hc_tx_admission_allowed());
#endif
    } else assert(false);
    printf("PASS power scenario %d\n", scenario);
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
        source = fixture / "power_test.c"
        source.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "power_test.exe"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-ffunction-sections", "-Wl,--gc-sections"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "animations"):
            command.extend(["-I", str(path)])
        sources = [str(main_dir / "core/hc_power.c"), str(main_dir / "core/hc_emergency.c"), str(source)]
        for flags, cases in (([], [*range(18), 20, 21, 22]), (["-DHC_DIAG_TEST_BLACK_FRAME_TX=1"], range(18, 20))):
            subprocess.run(command + flags + sources + ["-o", str(binary)], check=True)
            for case in cases:
                subprocess.run([str(binary), str(case)], check=True)


if __name__ == "__main__":
    main()
