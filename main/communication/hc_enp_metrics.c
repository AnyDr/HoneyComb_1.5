#include "hc_enp_metrics.h"
#include "enp_codec.h"
#include "hc_snapshots.h"
#include "hc_telemetry_policy.h"
#include "esp_timer.h"
#include <string.h>

/* Owner-only bounded workspace; not a second telemetry publisher. */
static hc_telemetry_snapshot_t s_telemetry;
_Static_assert(HC_METRIC_RESPONSE_MAX == 166, "STANDARD metric response");

bool hc_enp_metric_page_begin(hc_enp_metric_page_t *p, uint8_t *out, size_t capacity,
    uint8_t group, uint16_t cursor, uint64_t captured_us, uint64_t serialized_us)
{
    if (!p || !out || capacity < HC_METRIC_PAGE_HEADER || group < 1 || group > 11 ||
        cursor == UINT16_MAX || serialized_us < captured_us) return false;
    *p=(hc_enp_metric_page_t){.out=out,.capacity=capacity,.used=HC_METRIC_PAGE_HEADER,
        .first=cursor,.group=group};
    memset(out,0,HC_METRIC_PAGE_HEADER);
    out[0]=group;
    return enp_write_uint(out,capacity,2,2,cursor) &&
        enp_write_uint(out,capacity,6,8,captured_us) &&
        enp_write_uint(out,capacity,14,8,serialized_us);
}

bool hc_enp_metric_page_append(hc_enp_metric_page_t *p,uint16_t id,
    const hc_enp_metric_sample_t *s)
{
    if (!p || !p->out || !s || p->used>p->capacity || p->count==UINT8_MAX ||
        (id>>8)!=p->group || (s->width!=0 && s->width!=1 && s->width!=2 &&
        s->width!=4 && s->width!=8) || (s->quality&ENP_QUALITY_RESERVED_MASK) ||
        ((s->quality&ENP_QUALITY_VALID) && (!(s->quality&ENP_QUALITY_AVAILABLE) || !s->width)) ||
        (!(s->quality&ENP_QUALITY_VALID) && s->width) ||
        ((s->quality&(ENP_QUALITY_FRESH|ENP_QUALITY_STALE))==
         (ENP_QUALITY_FRESH|ENP_QUALITY_STALE)) ||
        (size_t)HC_METRIC_SAMPLE_HEADER+s->width>p->capacity-p->used)
        return false;
    uint8_t *out=p->out+p->used;
    const size_t size=HC_METRIC_SAMPLE_HEADER+s->width;
    if (!enp_write_uint(out,size,0,2,id) ||
        !enp_write_uint(out,size,2,2,s->quality) ||
        !enp_write_uint(out,size,5,8,(s->quality&ENP_QUALITY_SEQUENCE_VALID)?s->sequence:0) ||
        !enp_write_uint(out,size,13,8,(s->quality&ENP_QUALITY_TIMESTAMP_VALID)?s->timestamp_us:0) ||
        (s->width && !enp_write_uint(out,size,21,s->width,s->value))) return false;
    out[4]=s->width;
    p->used+=size;
    ++p->count;
    return true;
}

bool hc_enp_metric_page_finish(hc_enp_metric_page_t *p,uint16_t total,size_t *written)
{
    if (!written) return false;
    *written=0;
    if (!p || !p->out || !p->count || p->first>=total ||
        (uint32_t)p->first+p->count>total || total==UINT16_MAX) return false;
    const uint16_t next=p->first+p->count==total?UINT16_MAX:(uint16_t)(p->first+p->count);
    if (!enp_write_uint(p->out,p->capacity,4,2,next)) return false;
    p->out[22]=p->count;
    *written=p->used;
    return true;
}

static bool ordered(int64_t start,int64_t end,int64_t release,int64_t now)
{ return release>=0 && start>=release && end>=start && end<=now; }

static hc_enp_metric_sample_t current(const hc_telemetry_snapshot_t *t,int64_t now,bool power)
{
    const hc_current_channel_t *c=&t->current;
    const hc_current_measurement_t *a=&c->latest_attempt;
    const hc_sensor_quality_t q=hc_current_quality(c,t->release_us,now);
    hc_enp_metric_sample_t s={0};
    if (!c->enabled) return s;
    if (a->available) {
        s.quality|=ENP_QUALITY_AVAILABLE|ENP_QUALITY_SEQUENCE_VALID;
        s.sequence=a->sequence;
        if (ordered(a->started_us,a->completed_us,t->release_us,now)) {
            s.quality|=ENP_QUALITY_TIMESTAMP_VALID;
            s.timestamp_us=(uint64_t)a->completed_us;
        }
        if (a->saturated) s.quality|=ENP_QUALITY_SATURATED;
    }
    if (q.health==HC_SENSOR_ACQUISITION_FAILED || q.health==HC_SENSOR_INVALID_TIMESTAMP ||
        (a->available && a->error)) s.quality|=ENP_QUALITY_ERROR;
    if (q.valid && a->available) {
        s.quality|=ENP_QUALITY_VALID|(q.fresh?ENP_QUALITY_FRESH:ENP_QUALITY_STALE);
        if (a->extrapolated) s.quality|=ENP_QUALITY_EXTRAPOLATED;
        if (power) s.quality|=ENP_QUALITY_CALCULATED|ENP_QUALITY_ESTIMATED;
        s.width=8;
        s.value=(uint64_t)(power?a->power_uw:a->current_ua);
    }
    return s;
}

static hc_enp_metric_sample_t temperature(const hc_telemetry_snapshot_t *t,int64_t now)
{
    const hc_temperature_channel_t *c=&t->temperature;
    const hc_temperature_measurement_t *a=&c->latest_attempt;
    const hc_sensor_quality_t q=hc_temperature_quality(c,t->release_us,now);
    hc_enp_metric_sample_t s={0};
    if (!c->enabled) return s;
    if (a->available) {
        s.quality|=ENP_QUALITY_AVAILABLE|ENP_QUALITY_SEQUENCE_VALID;
        s.sequence=a->sequence;
        if (a->sampled_valid && ordered(a->started_us,a->completed_us,t->release_us,now) &&
            a->sampled_us>=a->started_us && a->sampled_us<=a->completed_us) {
            s.quality|=ENP_QUALITY_TIMESTAMP_VALID;
            s.timestamp_us=(uint64_t)a->sampled_us;
        }
    }
    if (q.health==HC_SENSOR_ACQUISITION_FAILED || q.health==HC_SENSOR_INVALID_TIMESTAMP ||
        (a->available && (a->error || a->sensor_status!=HC_DS18B20_OK)))
        s.quality|=ENP_QUALITY_ERROR;
    if (q.valid && a->available) {
        s.quality|=ENP_QUALITY_VALID|(q.fresh?ENP_QUALITY_FRESH:ENP_QUALITY_STALE);
        s.width=2;
        s.value=(uint16_t)a->temperature_q4;
    }
    return s;
}

/* Accumulators describe the owner snapshot, not a new sensor sample.
 * No fabricated sequence or peak occurrence time. Valid zero is permitted
 * after initialization even before the first accounted interval. */
static hc_enp_metric_sample_t aggregate(const hc_telemetry_snapshot_t *t,
    bool available,bool valid,uint64_t value,uint16_t flags,bool historical)
{
    hc_enp_metric_sample_t s={0};
    if (!available) return s;
    s.quality=ENP_QUALITY_AVAILABLE|flags;
    if (!valid) { s.quality|=ENP_QUALITY_ERROR; return s; }
    s.quality|=ENP_QUALITY_VALID;
    if (historical) s.quality|=ENP_QUALITY_HISTORICAL;
    else {
        s.quality|=ENP_QUALITY_TIMESTAMP_VALID;
        s.timestamp_us=(uint64_t)t->timestamp_us;
    }
    s.value=value;
    s.width=8;
    return s;
}

static hc_enp_metric_sample_t operational(const hc_telemetry_snapshot_t *t,
    unsigned i,int64_t now)
{
    const hc_energy_snapshot_t *e=&t->energy;
    const bool dc=e->initialized, ac=dc&&e->psu_model_qualified;
    const uint16_t estimated=ENP_QUALITY_ESTIMATED|ENP_QUALITY_CALCULATED;
    const uint16_t dc_energy=estimated|(e->extrapolated_us?ENP_QUALITY_EXTRAPOLATED:0);
    switch (i) {
    case 0: return current(t,now,false);
    case 1: return current(t,now,true);
    case 2: return temperature(t,now);
    case 3: return aggregate(t,dc,!e->dc_overflow,e->session.uwh,dc_energy,false);
    case 4: return aggregate(t,dc,!e->dc_overflow,e->active.uwh,dc_energy,false);
    case 5: return aggregate(t,dc,!e->dc_overflow,e->standby.uwh,dc_energy,false);
    case 6: return aggregate(t,dc,!e->dc_overflow,e->unclassified.uwh,dc_energy,false);
    case 7: return aggregate(t,ac,!e->ac_overflow,e->psu_loss.uwh,estimated,false);
    case 8: return aggregate(t,ac,!e->ac_overflow,e->ac.uwh,estimated,false);
    case 9: return aggregate(t,dc&&e->peak_valid,true,e->peak_current_ua,0,true);
    case 10: return aggregate(t,dc&&e->peak_valid,true,e->peak_power_uw,estimated,true);
    case 11:
    case 12: {
        /* PSU instantaneous power belongs to the exact accepted current
         * attempt, so it inherits source age/sequence, not publication time. */
        hc_enp_metric_sample_t s={0};
        if (!ac || !e->ac_power_valid || e->last_attempt_sequence!=t->current.latest_attempt.sequence)
            return s;
        s=current(t,now,true);
        if (s.quality&ENP_QUALITY_VALID)
            s.value=i==11?e->psu_loss_uw:e->ac_power_uw;
        return s;
    }
    case 13: return aggregate(t,dc,true,e->accounted_us,0,false);
    case 14: return aggregate(t,dc,true,e->extrapolated_us,0,false);
    case 15: return aggregate(t,ac,true,e->ac_accounted_us,0,false);
    case 16: return aggregate(t,dc,true,e->intervals_accounted,0,false);
    case 17: return aggregate(t,dc,true,e->intervals_skipped,0,false);
    default: return (hc_enp_metric_sample_t){0};
    }
}

enp_response_status_t hc_enp_telemetry_read(uint8_t group,uint16_t cursor,
    uint64_t now_us,uint8_t *out,size_t capacity,size_t *written)
{
    if (!written) return ENP_RESPONSE_INVALID_ARGUMENT;
    *written=0;
    if (group!=7) return ENP_RESPONSE_UNSUPPORTED;
    if (cursor>=HC_TELEMETRY_METRIC_COUNT || !out ||
        capacity<HC_METRIC_PAGE_HEADER+HC_METRIC_SAMPLE_HEADER)
        return ENP_RESPONSE_INVALID_ARGUMENT;
    if (capacity>HC_METRIC_RESPONSE_MAX) capacity=HC_METRIC_RESPONSE_MAX;
    if (!hc_snapshots_get_telemetry(&s_telemetry)) return ENP_RESPONSE_BUSY;
    const int64_t captured=esp_timer_get_time();
    if (captured<0 || (uint64_t)captured<now_us || !s_telemetry.revision ||
        s_telemetry.release_us<0 || s_telemetry.timestamp_us<s_telemetry.release_us ||
        s_telemetry.timestamp_us>captured) return ENP_RESPONSE_NOT_READY;
    const int64_t serialized=esp_timer_get_time();
    if (serialized<captured) return ENP_RESPONSE_NOT_READY;
    hc_enp_metric_page_t page;
    if (!hc_enp_metric_page_begin(&page,out,capacity,group,cursor,
        (uint64_t)captured,(uint64_t)serialized)) return ENP_RESPONSE_NOT_READY;
    for (unsigned i=cursor;i<HC_TELEMETRY_METRIC_COUNT;++i) {
        const hc_enp_metric_sample_t sample=operational(&s_telemetry,i,serialized);
        if (!hc_enp_metric_page_append(&page,(uint16_t)(0x0701u+i),&sample)) break;
    }
    return hc_enp_metric_page_finish(&page,HC_TELEMETRY_METRIC_COUNT,written)?
        ENP_RESPONSE_OK:ENP_RESPONSE_INVALID_ARGUMENT;
}
