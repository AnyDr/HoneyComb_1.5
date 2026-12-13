"""M05.C host checks of actual protective OFF and shared emergency admission.

Run: python -B verification/test_power.py --cc gcc
Active/transition states are fixtures only; GPIO accepts inactive commands only.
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

static int tokens[HC_TASK_COUNT], lock_depth;
bool hc_tasks_progress_failed(hc_task_id_t observer, hc_task_id_t target)
{ assert(observer == HC_TASK_CONTROL); (void)target; return false; }
static TaskHandle_t owner = &tokens[HC_TASK_CONTROL];
static int64_t now = 1000000;
static unsigned calls, fail_mask;
static int pins[4];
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
    assert((pin == HC_GPIO_MOSFET_GATE && level == HC_MOSFET_INACTIVE_LEVEL) ||
           (pin == HC_GPIO_LEVEL_SHIFTER_OE && level == HC_LEVEL_SHIFTER_INACTIVE_LEVEL));
    assert(!hc_tx_admission_allowed());
    pins[calls] = pin; times[calls] = now;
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
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core"):
            command.extend(["-I", str(path)])
        sources = [str(main_dir / "core/hc_power.c"), str(main_dir / "core/hc_emergency.c"), str(source)]
        for flags, cases in (([], range(18)), (["-DHC_DIAG_TEST_BLACK_FRAME_TX=1"], range(18, 20))):
            subprocess.run(command + flags + sources + ["-o", str(binary)], check=True)
            for case in cases:
                subprocess.run([str(binary), str(case)], check=True)


if __name__ == "__main__":
    main()
