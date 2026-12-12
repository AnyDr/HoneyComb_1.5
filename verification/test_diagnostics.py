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
#include "resource_config.h"
#include "hc_types.h"
#include "hc_tasks.h"
#include "hc_render_schedule.h"
#include "esp_log.h"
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
const hc_task_config_t *hc_tasks_get_config(hc_task_id_t id)
{
    (void)id;
    return NULL;
}
#include "report.inc"
int main(void)
{
    hc_system_snapshot_t s = {0};
    hc_monitor_metrics_t *m = &s.monitor;
    m->render_metrics_valid = m->render_fps_valid = m->render_valid = true;
    m->control_valid = m->commands_valid = m->telemetry_valid = true;
    m->safety_valid = m->emergency_valid = m->current_valid = true;
    m->tasks[HC_TASK_INPUT].registry_valid = m->tasks[HC_TASK_INPUT].operational = true;
    m->tasks[HC_TASK_RENDER].runtime_valid = true;
    m->tasks[HC_TASK_RENDER].stack_hwm_bytes = 4032;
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
    s.gpio_inactive_commands_confirmed = true;
    unsigned char before[sizeof s];
    memcpy(before, &s, sizeof s);
    puts("VALID");
    report(&s);
    assert(memcmp(before, &s, sizeof s) == 0);
    memset(&s, 0, sizeof s);
    memcpy(before, &s, sizeof s);
    puts("UNAVAILABLE");
    report(&s);
    assert(memcmp(before, &s, sizeof s) == 0);
}
'''

PREFIXES = (
    ("Uptime=", "HEAP ", "STACK ", "MON ", "TASK ", "PROFILE "),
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
        (3, "Standby=YES InactiveCommandsAccepted=YES LEDActivationAllowed=NO", "Standby=N/A"),
        (4, "requested/prepared/submitted/completed=7/N/A/N/A/6", "PRESENTATION N/A"),
        (5, "FPS target/actual=30.000/30.000", "RENDER transport/metrics=N/A"),
        (6, "Current=VALID Temp=N/A", "Current=N/A Temp=N/A"),
        (7, "Latch=SET", "Latch=N/A"),
        (8, "TaskOperational=YES EC11/VC-02/Buzzer=N/A", "TaskOperational=N/A"),
        (9, "ESP-NOW=UNIMPLEMENTED Metrics=N/A", "Metrics=N/A"),
        (10, "RenderMailbox=VALID RenderSnapshot=VALID", "RenderMailbox=N/A RenderSnapshot=N/A"),
    ):
        if mask & (1 << bit):
            assert expected in valid, expected
            assert missing in unavailable, missing
    if mask & (1 << 5):
        assert "RENDER fault first=" in valid
        assert "generate=N/A encode=N/A" in valid
        assert "PRESENTATION " not in valid or mask & (1 << 4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    main_dir = root / "main"
    source = (main_dir / "diagnostics/hc_system_monitor.c").read_text(encoding="utf-8")
    start = source.index("#if HC_SYS_MONITOR_LOG_ENABLED\nstatic const char *status_name")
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
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "render"):
            command.extend(["-I", str(path)])
        command += [str(harness), "-o", str(binary)]
        configs = [(None, 0, 0), (0, 0, 0)] + [(1 << bit, 0, 0) for bit in range(11)]
        configs += [(0xA1, 0, 0), (0x7FF, 1, 1), (0, 1, 1)]
        for mask, details, profiling in configs:
            flags = [] if mask is None else [f"-DHC_DIAG_UART_GROUP_MASK={mask}U"]
            flags += [f"-DHC_SYS_MONITOR_TASK_DETAILS={details}", f"-DHC_SYS_MONITOR_PROFILING={profiling}"]
            subprocess.run(command + flags, check=True)
            check_output(subprocess.check_output([str(binary)], text=True),
                         0x7FF if mask is None else mask, details, profiling)
        for invalid in ("HC_DIAG_UART_GROUP_MASK=2048U", "HC_DIAG_UART_GROUP_MASK=-1",
                        "HC_DIAG_UART_GROUP_MASK=(1ULL<<32)", "HC_SYS_MONITOR_TASK_DETAILS=2",
                        "HC_SYS_MONITOR_PROFILING=2"):
            result = subprocess.run(command + ["-D" + invalid], capture_output=True, text=True)
            assert result.returncode != 0 and "static assertion failed" in result.stderr, invalid
        print("PASS: 16 UART configurations, 32 valid/unavailable reports, 5 invalid configurations rejected")


if __name__ == "__main__":
    main()
