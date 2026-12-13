#include "hc_energy_meter.h"
#include "energy_config.h"
#include "hc_telemetry_policy.h"

/* Previous eligible point, not a history buffer. Power revision continuity
 * is conservative: any unobserved/changed phase makes the interval unknown. */
static struct {
    int64_t completed_us;
    uint64_t power_uw, loss_uw, ac_uw;
    hc_measurement_context_t context;
    bool valid, extrapolated, ac_valid, context_continuous;
} s_previous;
static int64_t s_last_completed_us;

static bool same_power(const hc_measurement_context_t *a,
                       const hc_measurement_context_t *b)
{
    return hc_context_valid(a) && hc_context_valid(b) &&
        a->power_state == b->power_state &&
        a->power_context_revision == b->power_context_revision &&
        a->power_completion_revision == b->power_completion_revision;
}

static bool add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (b > UINT64_MAX - a) return false;
    *out = a + b;
    return true;
}

static bool add_interval(hc_energy_value_t *out, uint64_t p1, uint64_t p2,
                         uint64_t dt)
{
    uint64_t sum;
    if (!dt || out->remainder >= HC_ENERGY_DENOMINATOR ||
        !add_u64(p1, p2, &sum) || sum > UINT64_MAX / dt) return false;
    const uint64_t numerator = sum * dt;
    const uint64_t remainder = numerator % HC_ENERGY_DENOMINATOR + out->remainder;
    const uint64_t increment = numerator / HC_ENERGY_DENOMINATOR +
                               remainder / HC_ENERGY_DENOMINATOR;
    if (!add_u64(out->uwh, increment, &out->uwh)) return false;
    out->remainder = remainder % HC_ENERGY_DENOMINATOR;
    return true;
}

static bool psu_model(uint64_t dc, uint64_t *loss, uint64_t *ac)
{
#if HC_PSU_MODEL_QUALIFIED
    const uint64_t k = HC_PSU_K_PPM;
    const uint64_t min_dc = HC_PSU_MIN_DC_UW, max_dc = HC_PSU_MAX_DC_UW;
    const uint64_t half = HC_PSU_COEFFICIENT_SCALE / 2U;
    if (dc < min_dc || dc > max_dc || (k && dc > (UINT64_MAX - half) / k)) return false;
    const uint64_t incremental = (dc * k + half) / HC_PSU_COEFFICIENT_SCALE;
    return add_u64(HC_PSU_P0_UW, incremental, loss) && add_u64(dc, *loss, ac);
#else
    (void)dc; (void)loss; (void)ac;
    return false;
#endif
}

void hc_energy_meter_init(hc_energy_snapshot_t *e, int64_t release_us)
{
    *e = (hc_energy_snapshot_t){.release_us = release_us, .initialized = release_us >= 0,
        .psu_model_qualified = HC_PSU_MODEL_QUALIFIED != 0};
    s_previous.valid = false;
    s_previous.context_continuous = false;
    s_last_completed_us = release_us;
}

void hc_energy_meter_observe(const hc_measurement_context_t *context)
{
    if (s_previous.valid && !same_power(&s_previous.context, context))
        s_previous.context_continuous = false;
}

static hc_energy_value_t *category(hc_energy_snapshot_t *e, const hc_current_measurement_t *a)
{
    if (!s_previous.context_continuous || !a->context_complete ||
        !same_power(&s_previous.context, &a->start_context) ||
        !same_power(&s_previous.context, &a->end_context)) return &e->unclassified;
    switch (a->end_context.power_state) {
    case HC_CONTEXT_STARTING: case HC_CONTEXT_ACTIVE: case HC_CONTEXT_STOPPING: return &e->active;
    case HC_CONTEXT_STANDBY: return &e->standby;
    default: return &e->unclassified;
    }
}

/* Commit the whole DC increment or none. AC accounting is independent: a
 * model-range/arithmetic failure must not discard an otherwise valid DC interval. */
static bool integrate(hc_energy_snapshot_t *e, const hc_current_measurement_t *a, uint64_t dt)
{
    const uint64_t power = (uint64_t)a->power_uw;
    hc_energy_value_t *bucket = category(e, a), total = e->session, part = *bucket;
    uint64_t accounted, extrapolated = e->extrapolated_us;
    if (e->dc_overflow || !add_interval(&total, s_previous.power_uw, power, dt) ||
        !add_interval(&part, s_previous.power_uw, power, dt) ||
        !add_u64(e->accounted_us, dt, &accounted) ||
        ((s_previous.extrapolated || a->extrapolated) && !add_u64(extrapolated, dt, &extrapolated)) ||
        e->intervals_accounted == UINT64_MAX) {
        e->dc_overflow = true;
        return false;
    }
    e->session = total;
    *bucket = part;
    e->accounted_us = accounted;
    e->extrapolated_us = extrapolated;
    ++e->intervals_accounted;
    if (s_previous.ac_valid && e->ac_power_valid && !e->ac_overflow) {
        hc_energy_value_t loss = e->psu_loss, ac = e->ac;
        uint64_t elapsed;
        if (add_interval(&loss, s_previous.loss_uw, e->psu_loss_uw, dt) &&
            add_interval(&ac, s_previous.ac_uw, e->ac_power_uw, dt) &&
            add_u64(e->ac_accounted_us, dt, &elapsed)) {
            e->psu_loss = loss;
            e->ac = ac;
            e->ac_accounted_us = elapsed;
        } else e->ac_overflow = true;
    }
    return true;
}

void hc_energy_meter_accept(hc_energy_snapshot_t *e,
                            const hc_current_channel_t *channel, int64_t now)
{
    const hc_current_measurement_t *a = &channel->latest_attempt;
    if (!e->initialized || !a->available || a->sequence <= e->last_attempt_sequence) return;
    const bool had_attempt = e->last_attempt_sequence != 0;
    const bool consecutive = had_attempt && a->sequence - e->last_attempt_sequence == 1U;
    const bool ordered = a->completed_us > s_last_completed_us;
    const bool eligible = ordered && hc_current_quality(channel, e->release_us, now).valid &&
        a->current_ua >= 0 && a->power_uw >= 0 && !a->negative;
    e->last_attempt_sequence = a->sequence;
    if (ordered && a->completed_us <= now) s_last_completed_us = a->completed_us;
    e->ac_power_valid = false;
    e->psu_loss_uw = e->ac_power_uw = 0;
    if (eligible) {
        const uint64_t current = (uint64_t)a->current_ua, power = (uint64_t)a->power_uw;
        if (!e->peak_valid || current > e->peak_current_ua) e->peak_current_ua = current;
        if (!e->peak_valid || power > e->peak_power_uw) e->peak_power_uw = power;
        e->peak_valid = true;
        e->ac_power_valid = psu_model(power, &e->psu_loss_uw, &e->ac_power_uw);
    }
    bool integrated = false;
    if (eligible && consecutive && s_previous.valid && a->completed_us > s_previous.completed_us) {
        const uint64_t dt = (uint64_t)(a->completed_us - s_previous.completed_us);
        if (dt < HC_ENERGY_MAX_GAP_US) integrated = integrate(e, a, dt);
    }
    if (had_attempt && !integrated && e->intervals_skipped != UINT64_MAX) ++e->intervals_skipped;
    /* Do not use a non-monotonic endpoint as the next integration anchor. */
    s_previous.valid = eligible;
    if (s_previous.valid) {
        s_previous.completed_us = a->completed_us;
        s_previous.power_uw = (uint64_t)a->power_uw;
        s_previous.extrapolated = a->extrapolated;
        s_previous.ac_valid = e->ac_power_valid;
        s_previous.loss_uw = e->psu_loss_uw;
        s_previous.ac_uw = e->ac_power_uw;
        s_previous.context = a->end_context;
        s_previous.context_continuous = a->context_complete && hc_context_valid(&a->end_context);
    }
}
