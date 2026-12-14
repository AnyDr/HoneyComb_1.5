"""Compile the actual Monitor UART formatter with host SDK mocks.

Run: python -B verification/test_diagnostics.py --cc gcc
This tests view selection/formatting, not ESP32 collection or scheduling.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "system_monitor_config.h"
#include "energy_config.h"
#include "resource_config.h"
#include "hc_types.h"
#include "hc_tasks.h"
#include "hc_render_schedule.h"
#include "esp_log.h"
#if HC_DIAG_UART_REPORT_ENABLED
static const char *const TAG = "HC_MON";
void mock_log(const char *tag, const char *fmt, ...)
{
    assert(strcmp(tag, TAG) == 0);
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    putchar('\n');
}
#endif
const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id)
{
    (void)id;
    return NULL;
}
uint32_t hc_tasks_progress_timeout_us(hc_task_id_t id) { (void)id; return 250000; }
#include "report.inc"
int main(void)
{
    hc_system_snapshot_t s = {0};
    hc_monitor_metrics_t *m = &s.monitor;
    m->render_metrics_valid = m->render_fps_valid = m->render_valid = true;
    m->control_valid = m->commands_valid = m->telemetry_valid = true;
    m->safety_valid = m->emergency_valid = m->current_valid = true;
    m->current_fresh = true;
    m->telemetry_status = HC_SUBSYSTEM_DEGRADED;
    m->current.enabled = m->current.initialized = m->current.calibration_available = true;
    m->current.status = HC_SUBSYSTEM_READY;
    m->current.mode = HC_ACQUISITION_NORMAL;
    m->current.quality = (hc_sensor_quality_t){.health = HC_SENSOR_HEALTHY,
        .valid = true, .fresh = true, .usable = true};
    m->current.latest_attempt = (hc_current_measurement_t){
        .available = true, .valid = true, .sequence = 1, .current_ua = 1234567,
        .power_uw = 14814804, .valid_samples = 16};
    m->current.last_success = m->current.latest_attempt;
    m->temperature_valid = m->temperature_fresh = true;
    m->temperature.enabled = m->temperature.initialized = true;
    m->temperature.status = HC_SUBSYSTEM_READY;
    m->temperature.mode = HC_ACQUISITION_ACCELERATED;
    m->temperature.quality = (hc_sensor_quality_t){.health = HC_SENSOR_ACQUIRING,
        .valid = true, .fresh = true, .usable = true};
    m->temperature.latest_attempt = (hc_temperature_measurement_t){
        .available = true, .valid = true, .sampled_valid = true,
        .sequence = 2, .temperature_q4 = -162};
    m->temperature.last_success = m->temperature.latest_attempt;
    m->energy = (hc_energy_snapshot_t){.initialized = true, .peak_valid = true,
        .session.uwh = 1000000, .unclassified.uwh = 1000000, .accounted_us = 60000000,
        .intervals_accounted = 12, .peak_power_uw = 60000000, .peak_current_ua = 5000000};
    m->energy_time_valid = true;
    m->energy_elapsed_us = 120000000;
    m->tasks[HC_TASK_INPUT].registry_valid = m->tasks[HC_TASK_INPUT].operational = true;
    m->tasks[HC_TASK_RENDER].runtime_valid = true;
    m->tasks[HC_TASK_RENDER].stack_hwm_bytes = 4032;
    m->communication_status = HC_SUBSYSTEM_READY;
    m->communication_metrics_valid = m->communication_progress_valid = true;
    m->communication_age_us = 42;
    m->communication_metrics = (hc_communication_metrics_t){
        .valid = true, .transport_valid = true, .radio_config_valid = true,
        .status = HC_SUBSYSTEM_READY, .channel = 6, .bandwidth_mhz = 20,
        .power_save_disabled = true, .encrypted_peers = 2,
        .tx_capacity = 8, .tx_occupancy = 2, .tx_high_water = 4,
        .tx_mac_success = 7, .tx_latency_valid = true, .last_tx_latency_us = 123};
    m->cpu[0].valid = true;
    m->cpu[0].load_permille = 9;
    m->standby = true;
    m->emergency_latched = true;
    m->render_fps_milli = 30000;
    m->previous_report_valid = true;
    m->previous_report_us = 42;
    m->render_metrics.requested_valid = m->render_metrics.completed_valid = true;
    m->render_metrics.requested_revision = 7;
    m->render_metrics.completed_revision = 6;
    m->render_metrics.period_us = HC_RENDER_30FPS_PERIOD_US;
    m->render_metrics.fault_count = 1;
    m->render_metrics.fire_stats_valid = true;
    m->render_metrics.frozen_frame_bytes = 7992U;
    m->render_metrics.fire_steps = 25U;
    m->render_metrics.fire_dropped_steps = 2U;
    m->render_metrics.fire_catchup_hits = 1U;
    s.gpio_inactive_commands_confirmed = true;
    unsigned char before[sizeof s];
    memcpy(before, &s, sizeof s);
    puts("VALID");
    #if HC_DIAG_UART_REPORT_ENABLED
    report(&s);
#endif
    assert(memcmp(before, &s, sizeof s) == 0);
    memset(&s, 0, sizeof s);
    memcpy(before, &s, sizeof s);
    puts("UNAVAILABLE");
    #if HC_DIAG_UART_REPORT_ENABLED
    report(&s);
#endif
    assert(memcmp(before, &s, sizeof s) == 0);
}
'''

GROUP_FLAGS = ['HC_DIAG_SYSTEM_ENABLED', 'HC_DIAG_CONTROL_ENABLED', 'HC_DIAG_COMMANDS_ENABLED', 'HC_DIAG_POWER_ENABLED', 'HC_DIAG_PRESENTATION_ENABLED', 'HC_DIAG_RENDER_TRANSPORT_ENABLED', 'HC_DIAG_TELEMETRY_ENABLED', 'HC_DIAG_SAFETY_ENABLED', 'HC_DIAG_INPUT_AUDIO_ENABLED', 'HC_DIAG_COMMUNICATION_ENABLED', 'HC_DIAG_IPC_ENABLED']
MASTER_FLAGS = ['HC_SYS_MONITOR_ENABLED', 'HC_SYS_MONITOR_LOG_ENABLED', 'HC_SYS_MONITOR_INIT_MEMORY', 'HC_SYS_MONITOR_TASK_DETAILS', 'HC_SYS_MONITOR_PROFILING', 'HC_DIAG_ENCODER_COMMANDS_ENABLED', 'HC_CURRENT_ENABLED', 'HC_TEMPERATURE_ENABLED', 'HC_DIAG_TEST_HEADLESS_RENDER', 'HC_DIAG_TEST_BLACK_FRAME_TX', 'HC_DIAG_TEST_STATIC_DIRTY', 'HC_DIAG_TEST_DYNAMIC_30FPS']

PREFIXES = (
    ("Uptime=", "HEAP ", "STACK ", "MON ", "TASK ", "PROFILE ", "PROGRESS "),
    ("CONTROL ",), ("CMD ",), ("POWER ",), ("PRESENTATION ",),
    ("RENDER ", "SPI "), ("TELEMETRY ",), ("SAFETY ",),
    ("INPUT ",), ("COMM ",), ("IPC ",),
)


def check_output(output, mask, details, profiling):
    valid, unavailable = output.split("UNAVAILABLE\n")
    assert valid.startswith("VALID\n")
    for block in (valid.removeprefix("VALID\n"), unavailable):
        seen = 0
        for line in block.splitlines():
            hits = [index for index, prefixes in enumerate(PREFIXES)
                    if line.startswith(prefixes)]
            assert len(hits) == 1, line
            seen |= 1 << hits[0]
        assert seen == mask, (mask, seen, block)
        assert ("TASK " in block) == bool(mask & 1 and details)
    assert ("PROFILE previous report=42us" in valid) == bool(mask & 1 and profiling)
    assert "PROFILE " not in unavailable
    for bit, expected, missing in (
        (0, "CPU0=0.9% CPU1=N/A", "CPU0=N/A CPU1=N/A"),
        (1, "CONTROL Status=UNIMPLEMENTED", "CONTROL Status=N/A"),
        (2, "CMD Queue=0/16", "CMD N/A"),
        (3, "Standby=YES BootInactiveCommandsAccepted=YES TXAdmissionSnapshot=LOCKED", "Standby=N/A"),
        (4, "requested/prepared/submitted/completed=7/N/A/N/A/6", "PRESENTATION N/A"),
        (5, "FPS target/actual=30.000/30.000", "RENDER transport/metrics=N/A"),
        (6, "Current=VALID Temp=VALID", "Current=N/A Temp=N/A"),
        (7, "Latch=SET", "Latch=N/A"),
        (8, "TaskOperational=YES ProgressFault=0", "TaskOperational=N/A"),
        (9, "ESP-NOW=READY Metrics=VALID ProgressFault=NO", "Metrics=N/A"),
        (10, "RenderMailbox=VALID RenderSnapshot=VALID", "RenderMailbox=N/A RenderSnapshot=N/A"),
    ):
        if mask & (1 << bit):
            assert expected in valid, expected
            assert missing in unavailable, missing
    if mask & (1 << 6):
        assert any(line.startswith("TELEMETRY I=1234567uA DC=14814804uW ")
                   for line in valid.splitlines())
        assert not any(line.startswith("TELEMETRY I=") for line in unavailable.splitlines())
        assert "Current Health=HEALTHY Requested=N/A Mode=NORMAL Fresh=1 Overdue=0 Usable=1" in valid
        assert "Temperature Health=ACQUIRING Requested=N/A Mode=ACCELERATED" in valid
        assert "Current context Complete=0 Changed=0 Settled=N/A" in valid
        assert any(line.startswith("TELEMETRY T=-10.1250C Q4=-162 ")
                   for line in valid.splitlines())
        # TWDT= in System diagnostics is not a temperature measurement.
        assert not any(line.startswith("TELEMETRY T=") for line in unavailable.splitlines())
        assert "Energy DC session=1000000uWh active=0uWh standby=0uWh unclassified=1000000uWh Overflow=0" in valid
        assert "unaccounted=60000000us DC coverage=50.0% AC coverage=0.0%" in valid
        assert "Energy AvgDC=60.000W" in valid
        assert "PSU Model=UNQUALIFIED Loss=N/A AC=N/A Efficiency=N/A PSU Energy=N/A AC Energy=N/A" in valid
        assert "Energy=N/A" in unavailable
    if mask & (1 << 9):
        assert "COMM Age=42us ServiceMax=0us TXQueue=2/8 HWM=4" in valid
        assert "Channel=6 BW=20MHz PowerSaveDisabled=1 EncryptedPeers=2" in valid
        assert "MACsuccess=7" in valid and "TX callback last=123us" in valid
        assert "Init heap=N/A" in valid and "MACsuccess=" not in unavailable
    if mask & (1 << 5):
        assert "RENDER fault first=" in valid
        assert "generate=N/A encode=N/A" in valid
        assert "Fire frozenPixels=7992B steps=25 droppedSteps=2 catchupLimitHits=1" in valid
        assert "PRESENTATION " not in valid or mask & (1 << 4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    source = (main_dir / "diagnostics/hc_system_monitor.c").read_text(encoding="utf-8")
    start = source.index("#if HC_DIAG_UART_REPORT_ENABLED\n#if HC_DIAG_CONTROL_ENABLED")
    end = source.index("/* Absolute monotonic deadlines", start)
    with tempfile.TemporaryDirectory() as directory:
        fixture = Path(directory)
        for path, content in HEADERS.items():
            target = fixture / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")
        (fixture / "report.inc").write_text(source[start:end], encoding="utf-8")
        harness = fixture / "report_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "report.exe"
        command = [args.cc, "-std=c11", "-O0", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "render"):
            command.extend(["-I", str(path)])
        command += [str(harness), "-o", str(binary)]
        configs = [(None, 0, 0), (0, 0, 0)] + [(1 << bit, 0, 0) for bit in range(11)]
        configs += [(0xA1, 0, 0), (0x7FF, 1, 1), (0, 1, 1)]
        for mask, details, profiling in configs:
            selected = 0x7FF if mask is None else mask
            flags = ["-DHC_SYS_MONITOR_LOG_ENABLED=1"] + [
                f"-D{name}={(selected >> bit) & 1}" for bit, name in enumerate(GROUP_FLAGS)]
            flags += [f"-DHC_SYS_MONITOR_TASK_DETAILS={details}", f"-DHC_SYS_MONITOR_PROFILING={profiling}"]
            subprocess.run(command + flags, check=True)
            check_output(subprocess.check_output([str(binary)], text=True),
                         0x7FF if mask is None else mask, details, profiling)
        # Current tracked M06.C qualification profile, with no overrides.
        subprocess.run(command, check=True)
        check_output(subprocess.check_output([str(binary)], text=True),
                     sum(1 << GROUP_FLAGS.index(name) for name in
                         ("HC_DIAG_SYSTEM_ENABLED", "HC_DIAG_RENDER_TRANSPORT_ENABLED",
                          "HC_DIAG_TELEMETRY_ENABLED")), 0, 0)
        # Master off must also suppress explicitly enabled views.
        subprocess.run(command + ["-DHC_SYS_MONITOR_LOG_ENABLED=0"] +
                       [f"-D{name}=1" for name in GROUP_FLAGS], check=True)
        check_output(subprocess.check_output([str(binary)], text=True), 0, 0, 0)
        for invalid in [name + "=2" for name in GROUP_FLAGS + MASTER_FLAGS]:
            result = subprocess.run(command + ["-D" + invalid], capture_output=True, text=True)
            assert result.returncode != 0 and "static assertion failed" in result.stderr, invalid
        active = MASTER_FLAGS[-4:]
        for mask in range(1 << len(active)):
            if bin(mask).count("1") < 2:
                continue
            result = subprocess.run(command + [f"-D{name}={(mask >> i) & 1}" for i, name in enumerate(active)],
                                    capture_output=True, text=True)
            assert result.returncode != 0 and "Select only one active Render diagnostic test" in result.stderr
        print("PASS: 18 UART configurations, 36 valid/unavailable reports, 34 invalid configurations rejected")


if __name__ == "__main__":
    main()
