#include <assert.h>
#include <stdio.h>
#include "hc_render_schedule.h"

int main(void)
{
    hc_render_schedule_t s = {0};
    uint64_t due = UINT64_MAX, missed = UINT64_MAX;
    assert(hc_render_schedule_next(&s) == UINT64_MAX);
    assert(!hc_render_schedule_take(&s, 0, &due, &missed));
    assert(!hc_render_schedule_set(&s, 1, 0, false));
    assert(!hc_render_schedule_set(&s, 0, UINT64_MAX, false));
    assert(hc_render_schedule_set(&s, 0, 100, false));
    assert(!hc_render_schedule_take(&s, 99, &due, &missed));
    assert(hc_render_schedule_take(&s, 100, &due, &missed) && due == 100 && missed == 0);
    assert(hc_render_schedule_next(&s) == UINT64_MAX);
    assert(hc_render_schedule_set(&s, 0, 200, false));
    assert(hc_render_schedule_take(&s, 300, &due, &missed) && due == 200 && missed == 0);
    const uint64_t epoch = 7000000000ULL; /* >32-bit microsecond wrap */
    assert(hc_render_schedule_set(&s, HC_RENDER_30FPS_PERIOD_US, epoch, true));
    for (uint64_t n = 0; n < 1000000; ++n) {
        const uint64_t expected = epoch + n * 1000000U / 30U;
        assert(hc_render_schedule_next(&s) == expected);
        assert(!hc_render_schedule_take(&s, expected-1, &due, &missed));
        assert(hc_render_schedule_take(&s, expected, &due, &missed) && due == expected && missed == 0);
        assert(!hc_render_schedule_take(&s, expected, &due, &missed));
        assert(hc_render_schedule_set(&s, HC_RENDER_30FPS_PERIOD_US, expected, false));
    }
    assert(hc_render_schedule_set(&s, HC_RENDER_30FPS_PERIOD_US, epoch, true));
    assert(hc_render_schedule_take(&s, epoch + 1234567890123ULL, &due, &missed));
    const uint64_t expected_slot = ((1234567890123ULL + 1U)*30U-1U)/1000000U;
    assert(missed == expected_slot && due == epoch + expected_slot*1000000U/30U);
    assert(hc_render_schedule_next(&s) > epoch + 1234567890123ULL);
    assert(hc_render_schedule_set(&s, 70000, epoch, true));
    assert(hc_render_schedule_take(&s, epoch + 699999, &due, &missed));
    assert(due == epoch+630000 && missed == 9);
    assert(hc_render_schedule_next(&s) == epoch+700000);
    assert(hc_render_schedule_set(&s, HC_RENDER_30FPS_PERIOD_US, 0, true));
    assert(hc_render_schedule_take(&s, INT64_MAX, &due, &missed));
    assert(due <= INT64_MAX && hc_render_schedule_next(&s) > INT64_MAX);
    uint32_t rate = UINT32_MAX;
    assert(hc_render_rate_milli(5, 100, 155, 5000100, &rate) && rate == 30000);
    assert(hc_render_rate_milli(155, 5000100, 155, 10000100, &rate) && rate == 0);
    assert(hc_render_rate_milli(155, 10000100, 156, 15000100, &rate) && rate == 200);
    assert(!hc_render_rate_milli(5, 100, 4, 200, &rate));
    assert(!hc_render_rate_milli(5, 100, 5, 100, &rate));
    assert(!hc_render_rate_milli(5, 100, UINT64_MAX, 200, &rate));
    assert(!hc_render_rate_milli(0, 100, 100000, 101, &rate));
    assert(!hc_render_rate_milli(0, 100, 1, 200, NULL));
    puts("PASS: 1000000 exact cadence slots, static/descriptor/long delay/INT64 boundary and FPS validity");
    return 0;
}
