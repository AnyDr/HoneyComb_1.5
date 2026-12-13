"""Host tests of the real Energy Meter; virtual timestamps and synthetic reference traces.

Run: python -B verification/test_energy_meter.py --cc gcc
Model coefficients below are test fixtures only; production model remains unqualified.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile
from test_transport import HEADERS

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hc_energy_meter.h"
#include "energy_config.h"

static hc_energy_snapshot_t e;
static hc_current_channel_t c;
static hc_measurement_context_t ctx = {.valid = true, .power_state = HC_CONTEXT_STANDBY,
    .power_context_revision = 1, .power_completion_revision = 1};

static void reset(void)
{
    hc_energy_meter_init(&e, 0);
    c = (hc_current_channel_t){.enabled = true, .initialized = true,
        .calibration_available = true, .status = HC_SUBSYSTEM_READY};
    ctx = (hc_measurement_context_t){.valid = true, .power_state = HC_CONTEXT_STANDBY,
        .power_context_revision = 1, .power_completion_revision = 1};
    assert(e.initialized && !e.accounted_us && !e.peak_valid && !e.ac_power_valid);
}

static void sample(uint64_t seq, int64_t t, int64_t p, bool valid, bool extrapolated)
{
    hc_energy_meter_observe(&ctx);
    c.latest_attempt = (hc_current_measurement_t){.available = true, .sequence = seq,
        .started_us = t, .completed_us = t, .valid = valid, .calibration_available = true,
        .valid_samples = HC_CURRENT_SAMPLE_COUNT, .current_ua = p / 12, .power_uw = p,
        .negative = p < 0, .extrapolated = extrapolated, .context_complete = true,
        .start_context = ctx, .end_context = ctx};
    if (valid) c.last_success = c.latest_attempt;
    hc_energy_meter_accept(&e, &c, t);
}

static uint64_t numerator(hc_energy_value_t v)
{
    assert(v.uwh <= UINT64_MAX / HC_ENERGY_DENOMINATOR && v.remainder < HC_ENERGY_DENOMINATOR);
    return v.uwh * HC_ENERGY_DENOMINATOR + v.remainder;
}

static void balance(void)
{
    assert(numerator(e.session) == numerator(e.active) + numerator(e.standby) + numerator(e.unclassified));
    assert(e.extrapolated_us <= e.accounted_us && e.ac_accounted_us <= e.accounted_us);
}

static void reference(bool ramp)
{
    reset();
    for (uint64_t i = 0; i <= 12; ++i)
        sample(i + 1, 1000 + (int64_t)i * 5000000,
               ramp ? (int64_t)i * 10000000 : 60000000, true, false);
    assert(e.session.uwh == 1000000 && e.session.remainder == 0 && e.accounted_us == 60000000);
    assert(e.intervals_accounted == 12 && !e.intervals_skipped && e.peak_valid);
    assert(e.peak_power_uw == (ramp ? 120000000U : 60000000U));
    assert(e.standby.uwh == 1000000 && !e.active.uwh && !e.unclassified.uwh);
    balance();
#if HC_PSU_MODEL_QUALIFIED
    /* P0 = 2 W, k = 10%, test range 0..120 W, same eligible intervals. */
    assert(e.ac_power_valid && e.ac_accounted_us == 60000000);
    assert(e.psu_loss.uwh == 133333 && e.psu_loss.remainder == 2400000000U);
    assert(e.ac.uwh == 1133333 && e.ac.remainder == 2400000000U);
#else
    assert(!e.psu_model_qualified && !e.ac_power_valid && !e.ac_accounted_us && !e.ac.uwh);
#endif
    unsigned char before[sizeof e]; memcpy(before, &e, sizeof e);
    hc_energy_meter_accept(&e, &c, c.latest_attempt.completed_us + 1000);
    assert(!memcmp(before, &e, sizeof e));
}

static void irregular(void)
{
    reset();
    const int64_t ts[] = {1000, 1001000, 4201001, 9001002, 10001002, 11001005};
    const int64_t p[] = {1, 1234567, 2345678, 3456789, 4567890, 5678901};
    uint64_t expected = 0;
    for (unsigned i = 0; i < 6; ++i) {
        if (i == 2) { ctx.power_state = HC_CONTEXT_ACTIVE; ++ctx.power_context_revision; }
        if (i == 4) hc_energy_meter_observe(NULL);
        sample(i + 1, ts[i], p[i], true, i == 3);
        if (i) expected += (uint64_t)(p[i - 1] + p[i]) * (uint64_t)(ts[i] - ts[i - 1]);
        assert(numerator(e.session) == expected); balance();
    }
    assert(numerator(e.standby) == (uint64_t)(p[0] + p[1]) * (ts[1] - ts[0]));
    assert(numerator(e.active) == (uint64_t)(p[2] + p[3]) * (ts[3] - ts[2]) +
           (uint64_t)(p[4] + p[5]) * (ts[5] - ts[4]));
    assert(e.extrapolated_us == (uint64_t)(ts[4] - ts[2]) && e.unclassified.uwh > 0);
}

static void gaps(void)
{
    reset();
    sample(1, 1000, 12000000, true, false);
    sample(2, 7001000, 12000000, true, false); /* exactly 7 s excluded */
    sample(3, 8001000, -12000000, true, false); /* no baseline substitution */
    sample(4, 9001000, 12000000, true, false);
    sample(5, 10001000, 12000000, false, false);
    sample(6, 11001000, 12000000, true, false);
    sample(8, 12001000, 12000000, true, false); /* sequence gap */
    sample(9, 12001000, 12000000, true, false); /* same timestamp */
    sample(10, 13001000, 12000000, true, false);
    assert(!e.accounted_us && e.intervals_skipped == 8);
    sample(11, 14001000, 12000000, true, false);
    assert(e.accounted_us == 1000000 && numerator(e.session) == UINT64_C(24000000000000));
    sample(10, 15001000, 12000000, true, false); /* old sequence ignored */
    assert(e.last_attempt_sequence == 11 && e.intervals_accounted == 1); balance();
}

static void overflow(void)
{
    reset();
    sample(1, 1000, 12000000, true, false);
    e.session = e.standby = (hc_energy_value_t){.uwh = UINT64_MAX - 1U};
    sample(2, 1001000, 12000000, true, false);
    assert(e.dc_overflow && e.session.uwh == UINT64_MAX - 1U && e.standby.uwh == e.session.uwh && !e.accounted_us);
    sample(3, 2001000, 12000000, true, false);
    assert(e.dc_overflow && !e.accounted_us && e.intervals_skipped == 2);
    reset();
    sample(1, 1000, INT64_MAX, true, false);
    sample(2, 1001000, INT64_MAX, true, false);
    assert(e.dc_overflow && !e.session.uwh && !e.accounted_us);
    reset(); assert(!e.dc_overflow && !e.session.uwh && !e.last_attempt_sequence);
}

#if HC_PSU_MODEL_QUALIFIED
static void model_range(void)
{
    reset();
    sample(1, 1000, 60000000, true, false);
    sample(2, 1001000, 120000001, true, true); /* outside model range */
    assert(!e.ac_power_valid && !e.ac_accounted_us && e.accounted_us == 1000000);
    sample(3, 2001000, 60000000, true, false);
    assert(e.ac_power_valid && !e.ac_accounted_us);
    sample(4, 3001000, 60000000, true, false);
    assert(e.ac_accounted_us == 1000000 && e.accounted_us == 3000000);
    assert(e.psu_loss_uw == 8000000 && e.ac_power_uw == 68000000);
    e.ac.uwh = UINT64_MAX;
    sample(5, 4001000, 60000000, true, false);
    assert(e.ac_overflow && e.ac.uwh == UINT64_MAX && e.ac_accounted_us == 1000000 && e.accounted_us == 4000000);
    balance();
}
#endif

int main(void)
{
    reference(false); reference(true); irregular(); gaps(); overflow();
#if HC_PSU_MODEL_QUALIFIED
    model_range();
#endif
    printf("PASS Energy Meter qualified=%d\n", HC_PSU_MODEL_QUALIFIED);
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
        harness = fixture / "energy_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        binary = fixture / "energy.exe"
        command = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
        for path in (fixture, main_dir / "config", main_dir / "core", main_dir / "telemetry"):
            command.extend(["-I", str(path)])
        sources = [str(main_dir / "telemetry/hc_energy_meter.c"), str(harness), "-o", str(binary)]
        for flags in ([], ["-DHC_PSU_MODEL_QUALIFIED=1", "-DHC_PSU_P0_UW=2000000",
                           "-DHC_PSU_K_PPM=100000", "-DHC_PSU_MIN_DC_UW=0", "-DHC_PSU_MAX_DC_UW=120000000"]):
            subprocess.run(command + flags + sources, check=True)
            subprocess.run([str(binary)], check=True)
        for flags in (["-DHC_PSU_MODEL_QUALIFIED=2"], ["-DHC_PSU_MODEL_QUALIFIED=1"]):
            result = subprocess.run(command + flags + sources, capture_output=True, text=True)
            assert result.returncode != 0, flags
        print("PASS: unqualified/qualified model traces; 2 invalid configurations rejected")


if __name__ == "__main__":
    main()
