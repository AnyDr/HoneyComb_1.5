#include "hc_enp_safety.h"
#include "enp_codec.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "task_config.h"
#include "esp_timer.h"
#include <string.h>

/* Single Communication owner, no stack copy of the large Safety record. */
static hc_safety_snapshot_t s_safety;
_Static_assert(ENP_SAFETY_SIZE==49 && ENP_INCIDENT_SIZE==147, "Safety wire widths");
_Static_assert(HC_EMERGENCY_NONE==0 && HC_EMERGENCY_UNIMPLEMENTED==1 &&
    HC_EMERGENCY_RENDER_FAULT==2 && HC_EMERGENCY_OVERCURRENT==3 &&
    HC_EMERGENCY_OVERTEMPERATURE==4 && HC_EMERGENCY_POWER_FAULT==5 &&
    HC_EMERGENCY_TASK_PROGRESS==6 && HC_EMERGENCY_REASON_COUNT==7, "Cause map");
_Static_assert(HC_PROTECTION_UNAVAILABLE==0 && HC_PROTECTION_NORMAL==1 &&
    HC_PROTECTION_WARNING==2 && HC_PROTECTION_PENDING==3 &&
    HC_PROTECTION_CONFIRMED==4, "Protection map");
_Static_assert(HC_RECOVERY_NONE==0 && HC_RECOVERY_PENDING==1 &&
    HC_RECOVERY_DENIED==2 && HC_RECOVERY_PROVISIONAL==3 && HC_RECOVERY_CANCELLED==4 &&
    HC_RECOVERY_COMMIT_REQUESTED==5 && HC_RECOVERY_COMMITTED==6 &&
    HC_RECOVERY_CONSUMED==7, "Recovery map");

static void field(uint8_t *out,size_t size,size_t offset,size_t width,uint64_t value)
{ (void)enp_write_uint(out,size,offset,width,value); }

static bool valid_time(int64_t timestamp,uint64_t now)
{ return timestamp>=0 && (uint64_t)timestamp<=now; }

static bool same_authority(const hc_emergency_state_t *a,const hc_emergency_state_t *b)
{
    return a->generation==b->generation && a->admission_epoch==b->admission_epoch &&
        a->latched==b->latched && a->incident_revision==b->incident_revision &&
        a->reason==b->reason && a->cause_flags==b->cause_flags &&
        !memcmp(a->cause_occurrences,b->cause_occurrences,sizeof(a->cause_occurrences));
}

static bool coherent_safety(const hc_emergency_state_t *e,uint64_t now)
{
    return s_safety.revision && valid_time(s_safety.timestamp_us,now) &&
        now-(uint64_t)s_safety.timestamp_us<HC_SAFETY_PROGRESS_TIMEOUT_US &&
        e->incident_revision!=UINT64_MAX &&
        s_safety.emergency_generation==e->generation &&
        s_safety.emergency_latched==e->latched && s_safety.reason==e->reason &&
        s_safety.cause_flags==e->cause_flags &&
        !memcmp(s_safety.cause_occurrences,e->cause_occurrences,sizeof(e->cause_occurrences)) &&
        (unsigned)s_safety.current.condition<=HC_PROTECTION_CONFIRMED &&
        (unsigned)s_safety.temperature.condition<=HC_PROTECTION_CONFIRMED;
}

static bool matching_recovery(const hc_recovery_record_t *r,const hc_emergency_state_t *e)
{
    if (!e->generation || r->status==HC_RECOVERY_NONE ||
        (unsigned)r->status>HC_RECOVERY_CONSUMED ||
        r->command.emergency_generation!=e->generation) return false;
    if (r->status==HC_RECOVERY_COMMITTED || r->status==HC_RECOVERY_CONSUMED)
        return !e->latched && r->command.admission_epoch<UINT64_MAX &&
            r->command.admission_epoch+1u==e->admission_epoch;
    return e->latched && r->command.admission_epoch==e->admission_epoch;
}

enp_response_status_t hc_enp_safety_read(uint64_t now_us,uint8_t *out,size_t capacity)
{
    if (!out || capacity<ENP_SAFETY_SIZE) return ENP_RESPONSE_INVALID_ARGUMENT;
    memset(out,0,ENP_SAFETY_SIZE);
    hc_emergency_state_t a,b;
    hc_recovery_record_t recovery;
    bool tx_a,tx_b,copied,recovery_copied;
    for (unsigned attempt=0;attempt<2;++attempt) {
        if (!hc_emergency_get_authority(&a,&tx_a)) return ENP_RESPONSE_NOT_READY;
        copied=hc_snapshots_get_safety(&s_safety);
        recovery_copied=hc_recovery_get(&recovery);
        if (!hc_emergency_get_authority(&b,&tx_b) ||
            !same_authority(&a,&b) || tx_a!=tx_b) continue;
        const int64_t captured=esp_timer_get_time();
        if (!valid_time(captured,UINT64_MAX) || (uint64_t)captured<now_us)
            return ENP_RESPONSE_NOT_READY;
        uint16_t validity=1;
        field(out,49,0,8,(uint64_t)captured);
        field(out,49,12,8,b.admission_epoch);
        field(out,49,20,4,b.generation);
        field(out,49,24,8,b.incident_revision);
        field(out,49,34,1,b.latched);
        field(out,49,35,1,b.reason);
        field(out,49,36,4,b.cause_flags);
        field(out,49,48,1,tx_b);
        if (copied && coherent_safety(&b,(uint64_t)captured)) {
            validity|=2;
            field(out,49,8,4,s_safety.revision);
            field(out,49,40,4,s_safety.recovery_blockers);
            field(out,49,44,1,b.latched && !s_safety.recovery_blockers &&
                  s_safety.recovery_eligible);
            field(out,49,46,1,s_safety.current.condition);
            field(out,49,47,1,s_safety.temperature.condition);
        }
        if (recovery_copied && matching_recovery(&recovery,&b)) {
            validity|=4;
            field(out,49,45,1,recovery.status);
        }
        field(out,49,32,2,validity);
        return ENP_RESPONSE_OK;
    }
    return ENP_RESPONSE_BUSY;
}

/* Frozen trip quality: freshness refers to the protective decision, never
 * current sensor freshness. Historical sample time only when actually known. */
static uint16_t trip_quality(const hc_sensor_quality_t *q,bool valid,bool timestamp,
                             bool extrapolated)
{
    uint16_t result=ENP_QUALITY_HISTORICAL;
    if (valid || q->valid) result|=ENP_QUALITY_AVAILABLE;
    if (valid) result|=ENP_QUALITY_VALID;
    if (valid && q->fresh) result|=ENP_QUALITY_FRESH;
    else if (q->overdue || q->health==HC_SENSOR_STALE) result|=ENP_QUALITY_STALE;
    if (extrapolated && valid) result|=ENP_QUALITY_EXTRAPOLATED;
    if (q->health==HC_SENSOR_ACQUISITION_FAILED || q->health==HC_SENSOR_INVALID_TIMESTAMP)
        result|=ENP_QUALITY_ERROR;
    if (timestamp) result|=ENP_QUALITY_TIMESTAMP_VALID;
    return result;
}

enp_response_status_t hc_enp_incident_read(uint64_t now_us,uint8_t *out,size_t capacity)
{
    if (!out || capacity<ENP_INCIDENT_SIZE) return ENP_RESPONSE_INVALID_ARGUMENT;
    memset(out,0,ENP_INCIDENT_SIZE);
    hc_emergency_state_t a,b;
    hc_shutdown_record_t shutdown;
    for (unsigned attempt=0;attempt<2;++attempt) {
        if (!hc_emergency_get(&a)) return ENP_RESPONSE_NOT_READY;
        if (!a.incident_revision) return ENP_RESPONSE_OK; /* canonical absent record */
        const bool copied=hc_snapshots_get_safety(&s_safety);
        const bool shutdown_copied=hc_incident_shutdown_get(&shutdown);
        if (!hc_emergency_get(&b) || !same_authority(&a,&b)) continue;
        if (b.incident_revision==UINT64_MAX) return ENP_RESPONSE_BUSY;
        if (!copied || !s_safety.revision ||
            s_safety.emergency_generation!=b.generation ||
            !s_safety.trip.valid || s_safety.trip.accepted_us!=b.timestamp_us)
            return ENP_RESPONSE_BUSY;
        const int64_t captured=esp_timer_get_time();
        if (captured<0 || (uint64_t)captured<now_us ||
            !valid_time(b.timestamp_us,(uint64_t)captured)) return ENP_RESPONSE_NOT_READY;
        uint16_t validity=1|128|256;
        field(out,147,0,4,b.generation);
        field(out,147,4,8,b.incident_revision);
        field(out,147,14,1,b.reason);
        field(out,147,15,4,b.cause_flags);
        for (unsigned i=1;i<HC_EMERGENCY_REASON_COUNT;++i)
            field(out,147,19+4*(i-1),4,b.cause_occurrences[i]);
        field(out,147,43,8,(uint64_t)b.timestamp_us);
        if (b.clear_time_valid && !b.latched && b.clear_timestamp_us>=b.timestamp_us &&
            valid_time(b.clear_timestamp_us,(uint64_t)captured)) {
            validity|=2;
            field(out,147,51,8,(uint64_t)b.clear_timestamp_us);
        }
        const hc_safety_trip_t *trip=&s_safety.trip;
        const bool current_time=trip->current_valid &&
            valid_time(trip->current_sample_us,(uint64_t)b.timestamp_us);
        const bool temp_time=trip->temperature_valid &&
            valid_time(trip->temperature_sample_us,(uint64_t)b.timestamp_us);
        if (trip->current_valid) {
            validity|=4;
            (void)enp_write_int(out,147,59,8,trip->current_ua);
        }
        if (trip->temperature_valid) {
            validity|=8;
            (void)enp_write_int(out,147,67,2,trip->temperature_q4);
        }
        if (current_time) { validity|=16; field(out,147,73,8,(uint64_t)trip->current_sample_us); }
        if (temp_time) { validity|=32; field(out,147,81,8,(uint64_t)trip->temperature_sample_us); }
        field(out,147,69,2,trip_quality(&trip->current_quality,trip->current_valid,
                                       current_time,trip->current_extrapolated));
        field(out,147,71,2,trip_quality(&trip->temperature_quality,trip->temperature_valid,
                                       temp_time,false));
        if (shutdown_copied && shutdown.valid && shutdown.generation==b.generation &&
            shutdown.accepted_us==b.timestamp_us) {
            /* The shutdown record has no independent wire time validity bits.
             * If an attempted action has an invalid clock, omit the record
             * rather than invent a timestamp or suppress its fault elsewhere. */
            const uint64_t t=(uint64_t)captured;
            if (valid_time(shutdown.accepted_us,t) && valid_time(shutdown.started_us,t) &&
                (!shutdown.oe_attempted || valid_time(shutdown.oe_command_us,t)) &&
                (!shutdown.gate_attempted || valid_time(shutdown.gate_command_us,t)) &&
                (!shutdown.complete || valid_time(shutdown.completed_us,t))) {
                validity|=64;
                uint16_t flags=(shutdown.complete?1:0)|(shutdown.already_inactive?2:0)|
                    (shutdown.oe_attempted?4:0)|(shutdown.gate_attempted?8:0)|
                    (shutdown.oe_retry_attempted?16:0);
                field(out,147,89,2,flags);
                field(out,147,91,4,shutdown.faults);
                field(out,147,95,8,(uint64_t)shutdown.accepted_us);
                field(out,147,103,8,(uint64_t)shutdown.started_us);
                if (shutdown.oe_attempted) {
                    field(out,147,111,8,(uint64_t)shutdown.oe_command_us);
                    (void)enp_write_int(out,147,135,4,shutdown.oe_error);
                }
                if (shutdown.gate_attempted) {
                    field(out,147,119,8,(uint64_t)shutdown.gate_command_us);
                    (void)enp_write_int(out,147,139,4,shutdown.gate_error);
                }
                if (shutdown.complete) field(out,147,127,8,(uint64_t)shutdown.completed_us);
                if (shutdown.oe_retry_attempted)
                    (void)enp_write_int(out,147,143,4,shutdown.oe_retry_error);
            }
        }
        field(out,147,12,2,validity);
        return ENP_RESPONSE_OK;
    }
    return ENP_RESPONSE_BUSY;
}
