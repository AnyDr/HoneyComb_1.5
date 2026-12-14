#include "hc_enp_diagnostics.h"
#include "hc_enp_state.h"
#include "hc_enp_safety.h"
#include "enp_codec.h"
#include "hc_snapshots.h"
#include "hc_tasks.h"
#include "hc_commands.h"
#include "hc_emergency.h"
#include "task_config.h"
#include "hc_render_schedule.h"
#include "hc_telemetry_policy.h"
#include <limits.h>
#include "esp_timer.h"
#include <string.h>

/* Wire IDs are the explicit sorted register IDs, not native struct offsets.
 * Keep one owner-only workspace. Inactive union members are never read. */
static const uint8_t ids_1[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57
};
static const uint8_t ids_2[] = {
    0x01, 0x02, 0x04, 0x05, 0x06, 0x07
};
static const uint8_t ids_3[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x21, 0x22, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x42, 0x44, 0x45, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4d
};
static const uint8_t ids_4[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
};
static const uint8_t ids_5[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c
};
static const uint8_t ids_8[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11
};
static const uint8_t ids_9[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12
};
static const uint8_t ids_11[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06
};

static const uint8_t ids_6[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22
};
static const uint8_t ids_7[] = {
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x31, 0x32
};
static const uint8_t ids_10[] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69
};

typedef struct { const uint8_t *ids; uint16_t count; } id_list_t;
static id_list_t group_ids(uint8_t group)
{
    switch(group) {
    case 1: return (id_list_t){ids_1,sizeof(ids_1)};
    case 2: return (id_list_t){ids_2,sizeof(ids_2)};
    case 3: return (id_list_t){ids_3,sizeof(ids_3)};
    case 4: return (id_list_t){ids_4,sizeof(ids_4)};
    case 5: return (id_list_t){ids_5,sizeof(ids_5)};
    case 8: return (id_list_t){ids_8,sizeof(ids_8)};
    case 9: return (id_list_t){ids_9,sizeof(ids_9)};
    case 6: return (id_list_t){ids_6,sizeof(ids_6)};
    case 7: return (id_list_t){ids_7,sizeof(ids_7)};
    case 10: return (id_list_t){ids_10,sizeof(ids_10)};
    case 11: return (id_list_t){ids_11,sizeof(ids_11)};
    default: return (id_list_t){0};
    }
}

_Static_assert(HC_TASK_COUNT==7 && HC_TASK_SAFETY==0 && HC_TASK_CONTROL==1 &&
    HC_TASK_TELEMETRY==2 && HC_TASK_INPUT==3 && HC_TASK_MONITOR==4 &&
    HC_TASK_RENDER==5 && HC_TASK_COMMUNICATION==6, "Task metric ID order");
_Static_assert(HC_SUBSYSTEM_UNIMPLEMENTED==0 && HC_SUBSYSTEM_NOT_INITIALIZED==1 &&
    HC_SUBSYSTEM_INITIALIZING==2 && HC_SUBSYSTEM_READY==3 && HC_SUBSYSTEM_DEGRADED==4 &&
    HC_SUBSYSTEM_FAILED==5 && HC_SUBSYSTEM_TIMEOUT==6 && HC_SUBSYSTEM_DISABLED==7,
    "Subsystem wire mapping");
_Static_assert(HC_COMMAND_SOURCE_EC11==0 && HC_COMMAND_SOURCE_VC02==1 &&
    HC_COMMAND_SOURCE_ESPNOW==2 && HC_COMMAND_SOURCE_UNKNOWN==3 &&
    HC_COMMAND_OP_NONE==0 && HC_COMMAND_OP_POWER_TOGGLE==1 &&
    HC_COMMAND_OP_ADJUST_BRIGHTNESS==2 && HC_COMMAND_OP_POWER_ON==3 &&
    HC_COMMAND_OP_POWER_OFF==4 && HC_COMMAND_OP_SELECT_ANIMATION==5 &&
    HC_COMMAND_OP_NEXT_ANIMATION==6 && HC_COMMAND_OP_PREVIOUS_ANIMATION==7 &&
    HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER==8 && HC_COMMAND_OP_SET_ANIMATION_PARAMETER==9 &&
    HC_COMMAND_OP_SET_BRIGHTNESS==10 && HC_COMMAND_OP_STEP_BRIGHTNESS==11 &&
    HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER==12 && HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT==13 &&
    HC_COMMAND_OP_OTA_START==14 && HC_COMMAND_RESULT_ACCEPTED==0 &&
    HC_COMMAND_RESULT_EXECUTED==1 && HC_COMMAND_RESULT_BUSY==2 &&
    HC_COMMAND_RESULT_REJECTED==3 && HC_COMMAND_RESULT_SAFETY_BLOCKED==4 &&
    HC_COMMAND_RESULT_UNSUPPORTED==5 && HC_COMMAND_RESULT_NO_CHANGE==6 &&
    HC_COMMAND_RESULT_NOT_READY==7 && HC_COMMAND_RESULT_INVALID_ARGUMENT==8 &&
    HC_COMMAND_RESULT_INVALID_STATE==9 && HC_COMMAND_RESULT_EXPIRED==10 &&
    HC_COMMAND_RESULT_FAULT_BLOCKED==11 && HC_COMMAND_RESULT_INTERRUPTED==12 &&
    HC_COMMAND_RESULT_FAILED==13 && HC_COMMAND_RESULT_COUNT==14,
    "Command diagnostic wire mapping");

static union {
    struct {
        hc_system_snapshot_t system;
        hc_task_registry_entry_t tasks[HC_TASK_COUNT];
        bool registry[HC_TASK_COUNT], monitor;
    } sys;
    struct {
        hc_control_state_t control;
        hc_emergency_state_t authority;
        bool valid, authority_valid, tx;
    } ctl;
    struct {
        hc_render_snapshot_t render;
        uint8_t state[ENP_STATE_SIZE];
        bool valid;
    } presentation;
    struct {
        hc_safety_snapshot_t snapshot;
        uint8_t record[ENP_SAFETY_SIZE];
        bool valid;
    } safety;
    hc_command_stats_t commands;
    hc_input_metrics_t input;
    hc_telemetry_snapshot_t telemetry;
    hc_render_snapshot_t render;
    hc_communication_metrics_t communication;
} s_work;

static hc_enp_metric_sample_t s_ipc[6];
static bool s_valid;
static uint64_t s_serialized;

/* FPS is sampled only on a requested first Render page. No recurring work
 * or dependency on Monitor. A different job/period invalidates the window. */
static struct {
    bool valid;
    uint64_t request, completed, timestamp_us;
    uint32_t period_us;
} s_fps_previous;
static bool s_fps_valid;
static uint32_t s_fps_milli;

static bool time_valid(int64_t timestamp,uint64_t now)
{ return timestamp>=0 && (uint64_t)timestamp<=now; }

static hc_enp_metric_sample_t sample(uint64_t value,uint8_t width,bool valid,
    int64_t timestamp,uint64_t freshness,uint16_t flags)
{
    hc_enp_metric_sample_t result={0};
    if (!valid) return result;
    result.value=width==8?value:value&((UINT64_C(1)<<(8u*width))-1u);
    result.width=width;
    result.quality=ENP_QUALITY_AVAILABLE|ENP_QUALITY_VALID|flags;
    if (time_valid(timestamp,s_serialized)) {
        result.quality|=ENP_QUALITY_TIMESTAMP_VALID;
        result.timestamp_us=(uint64_t)timestamp;
        if (freshness) result.quality|=s_serialized-result.timestamp_us<freshness?
            ENP_QUALITY_FRESH:ENP_QUALITY_STALE;
    }
    return result;
}

static uint64_t wire(const uint8_t *record,size_t size,size_t offset,size_t width)
{
    uint64_t result=0;
    (void)enp_read_uint(record,size,offset,width,&result);
    return result;
}

static hc_enp_metric_sample_t system_sample(uint8_t id)
{
    const hc_system_snapshot_t *system=&s_work.sys.system;
    const hc_monitor_metrics_t *m=&system->monitor;
    const bool mv=s_work.sys.monitor && time_valid(system->timestamp_us,s_serialized);
    const int64_t stamp=system->timestamp_us;
#define M(v,w,ok) sample((uint64_t)(v),w,mv&&(ok),stamp,HC_MONITOR_PROGRESS_TIMEOUT_US,0)
    if (id<0x20) {
        switch(id) {
        case 0x01: return M(m->cpu[0].load_permille,2,m->cpu[0].valid);
        case 0x02: return M(m->cpu[1].load_permille,2,m->cpu[1].valid);
        case 0x03: return M(m->internal_heap.free_bytes,4,true);
        case 0x04: return M(m->internal_heap.minimum_free_bytes,4,true);
        case 0x05: return M(m->internal_heap.largest_free_block,4,true);
        case 0x06: return M(m->dma_heap.free_bytes,4,true);
        case 0x07: return M(m->dma_heap.minimum_free_bytes,4,true);
        case 0x08: return M(m->dma_heap.largest_free_block,4,true);
        case 0x09: return M(m->internal_heap.total_bytes,4,true);
        case 0x0a: return M(m->dma_heap.total_bytes,4,true);
        case 0x0b: return M(m->uptime_us,8,true);
        case 0x0c: return M(m->reset_reason,4,true);
        case 0x0d: return M(m->sample_count,8,true);
        case 0x0e: return M(m->missed_samples,8,true);
        case 0x0f: return M(m->max_collection_us,8,true);
        default: return (hc_enp_metric_sample_t){0};
        }
    }
    const unsigned i=(id-0x20u)/8u, field=(id-0x20u)%8u;
    if (i>=HC_TASK_COUNT) return (hc_enp_metric_sample_t){0};
    const hc_task_registry_entry_t *r=&s_work.sys.tasks[i];
    const hc_monitor_task_t *t=&m->tasks[i];
    const bool rv=s_work.sys.registry[i];
    switch(field) {
    case 0: return sample(r->config.core,1,rv,-1,0,ENP_QUALITY_CONFIGURED);
    case 1: return M(t->priority,4,t->runtime_valid);
    case 2: return sample(r->config.stack_bytes,4,rv,-1,0,ENP_QUALITY_CONFIGURED);
    case 3: return M(t->stack_hwm_bytes,4,t->runtime_valid);
    case 4: return sample(r->operational,1,rv,-1,0,0);
    case 5: return sample(r->subsystem_status,1,rv,-1,0,0);
    case 6: return sample(r->progress.max_interval_us,4,rv&&r->progress.valid,
                        r->progress.timestamp_us,hc_tasks_progress_timeout_us((hc_task_id_t)i),0);
    case 7: return sample(r->progress.late_intervals,4,rv&&r->progress.valid,
                        r->progress.timestamp_us,hc_tasks_progress_timeout_us((hc_task_id_t)i),0);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef M
}

static hc_enp_metric_sample_t control_sample(uint8_t group,uint8_t id)
{
    const hc_control_state_t *c=&s_work.ctl.control;
    const bool cv=s_work.ctl.valid && time_valid(c->timestamp_us,s_serialized);
#define C(v,w,ok) sample((uint64_t)(v),w,cv&&(ok),c->timestamp_us,HC_CONTROL_PROGRESS_TIMEOUT_US,0)
    if(group==2) {
        switch(id) {
        case 1: return C(c->control_status,1,true);
        case 2: return C(c->revision,4,true);
        case 4: return C(c->measurement_context.power_context_revision,8,c->measurement_context.valid);
        case 5: return C(c->measurement_context.power_completion_revision,8,c->measurement_context.valid);
        case 6: return C(c->telemetry_refresh_revision,8,true);
        case 7: return C(c->measurement_context.settings_pending,1,c->measurement_context.valid);
        default: return (hc_enp_metric_sample_t){0};
        }
    }
    switch(id) {
    case 1: return C(c->power_status,1,true);
    case 2: return C(c->power.phase,1,true);
    case 3: return C(c->power.gate,1,true);
    case 4: return C(c->power.oe,1,true);
    case 5: return C(c->power.start_blockers,4,true);
    case 6: return C(c->power.faults,4,true);
    case 7: return C(c->power.phase_started_us,8,time_valid(c->power.phase_started_us,s_serialized));
    case 8: return sample(s_work.ctl.tx,1,s_work.ctl.authority_valid,-1,0,0);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef C
}

static hc_enp_metric_sample_t command_sample(uint8_t id)
{
    const hc_command_stats_t *c=&s_work.commands;
    const hc_command_completion_t *last=&c->last_completion;
#define C(v,w) sample((uint64_t)(v),w,s_valid,-1,0,0)
#define L(v,w) sample((uint64_t)(v),w,s_valid&&last->valid,last->timestamp_us,0,ENP_QUALITY_HISTORICAL)
    switch(id) {
    case 1: return C(c->occupancy,4);
    case 2: return C(c->approximate_high_water,4);
    case 3: return C(c->accepted,4);
    case 4: return C(c->rejection_busy,4);
    case 5: return C(c->rejected_infrastructure,4);
    case 6: return L(last->source,1);
    case 7: return L(last->operation,2);
    case 8: return L(last->result,1);
    case 9: return L(last->identifier,4);
    default:
        if(id>=0x21 && id<=0x2d) return C(c->completions[id-0x20],4);
        if(id>=0x42 && id<=0x4d) return C(c->admission_rejected[id-0x40],4);
        return (hc_enp_metric_sample_t){0};
    }
#undef C
#undef L
}

static hc_enp_metric_sample_t presentation_sample(uint8_t id)
{
    const uint8_t *p=s_work.presentation.state;
    const uint16_t v=(uint16_t)wire(p,ENP_STATE_SIZE,20,2);
    const hc_render_snapshot_t *r=&s_work.presentation.render;
    const int64_t ctime=(int64_t)wire(p,ENP_STATE_SIZE,0,8);
    const int64_t ftime=(int64_t)wire(p,ENP_STATE_SIZE,89,8);
    const uint16_t historical=(v&32)?ENP_QUALITY_HISTORICAL:0;
#define D(o,w) sample(wire(p,ENP_STATE_SIZE,o,w),w,s_valid&&(v&2),ctime,HC_CONTROL_PROGRESS_TIMEOUT_US,0)
#define F(o,w) sample(wire(p,ENP_STATE_SIZE,o,w),w,s_valid&&(v&8),ftime,0,historical)
    switch(id) {
    case 1: return D(47,2);
    case 2: return D(51,4);
    case 3: return D(55,1);
    case 4: return D(56,8);
    case 5: return F(64,2);
    case 6: return F(68,4);
    case 7: return F(72,1);
    case 8: return F(73,8);
    case 9: return F(81,8);
    case 10: return F(89,8);
    case 11: return sample(r->requested_revision,8,s_work.presentation.valid&&r->requested_valid,
                           r->timestamp_us,HC_RENDER_PROGRESS_TIMEOUT_US,0);
    case 12: return sample(r->completed_revision,8,s_work.presentation.valid&&r->completed_valid,
                           r->timestamp_us,HC_RENDER_PROGRESS_TIMEOUT_US,0);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef D
#undef F
}

static hc_enp_metric_sample_t safety_sample(uint8_t id)
{
    const uint8_t *p=s_work.safety.record;
    const uint16_t v=(uint16_t)wire(p,ENP_SAFETY_SIZE,32,2);
    const hc_safety_snapshot_t *s=&s_work.safety.snapshot;
    const int64_t stamp=(int64_t)wire(p,ENP_SAFETY_SIZE,0,8);
    const bool sv=s_work.safety.valid&&time_valid(s->timestamp_us,s_serialized);
#define A(o,w,bit) sample(wire(p,ENP_SAFETY_SIZE,o,w),w,s_valid&&(v&(bit)),stamp,0,0)
#define S(f,w) sample((uint64_t)s->f,w,sv,s->timestamp_us,HC_SAFETY_PROGRESS_TIMEOUT_US,0)
    switch(id) {
    case 1: return A(34,1,1);
    case 2: return A(20,4,1);
    case 3: return A(35,1,1);
    case 4: return A(36,4,1);
    case 5: return A(40,4,2);
    case 6: return A(44,1,2);
    case 7: return A(45,1,4);
    case 8: return S(current.condition,1);
    case 9: return S(temperature.condition,1);
    case 10: return S(recovery_requests,4);
    case 11: return S(recovery_denied,4);
    case 12: return S(recovery_provisional,4);
    case 13: return S(recovery_cancelled,4);
    case 14: return S(recovery_committed,4);
    case 15: return S(recovery_consumed,4);
    case 16: return S(max_service_interval_us,8);
    case 17: return S(progress_faults,4);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef A
#undef S
}

static hc_enp_metric_sample_t input_sample(uint8_t id)
{
    const hc_input_metrics_t *i=&s_work.input;
    const bool valid=s_valid&&time_valid(i->timestamp_us,s_serialized);
#define I(f,w) sample((uint64_t)i->f,w,valid,i->timestamp_us,HC_INPUT_PROGRESS_TIMEOUT_US,0)
    switch(id) {
    case 1: return I(encoder_available,1);
    case 2: return I(voice_available,1);
    case 3: return I(buzzer_available,1);
    case 4: return I(mode,1);
    case 5: return I(steps,4);
    case 6: return I(invalid_transitions,4);
    case 7: return I(dropped_events,4);
    case 8: return I(button_events,4);
    case 9: return I(voice_valid,4);
    case 10: return I(voice_invalid,4);
    case 11: return I(voice_unknown,4);
    case 12: return I(voice_errors,4);
    case 13: return I(voice_flushes,4);
    case 14: return I(feedback_dropped,4);
    case 15: return I(alarm_active,1);
    case 16: return I(encoder_error,4);
    case 17: return I(voice_error,4);
    case 18: return I(buzzer_error,4);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef I
}

static void observe_fps(void)
{
    const hc_render_snapshot_t *r=&s_work.render;
    s_fps_valid=false;
    const bool active=s_valid && time_valid(r->timestamp_us,s_serialized) &&
        r->scheduling_active && r->tx_permission && r->requested_valid &&
        r->requested_revision && r->period_us;
    if (!active) { s_fps_previous.valid=false; return; }
    const uint64_t t=(uint64_t)r->timestamp_us;
    const bool same=s_fps_previous.valid &&
        s_fps_previous.request==r->requested_revision &&
        s_fps_previous.period_us==r->period_us;
    if (same && t>=s_fps_previous.timestamp_us &&
        t-s_fps_previous.timestamp_us>=r->period_us)
        s_fps_valid=hc_render_rate_milli(s_fps_previous.completed,s_fps_previous.timestamp_us,
                                       r->completed,t,&s_fps_milli);
    /* Preserve an unfinished same-job measurement window; never renew its
     * timestamp using a request time or repeat the same snapshot. */
    if (!same || s_fps_valid || t<s_fps_previous.timestamp_us ||
        r->completed<s_fps_previous.completed ||
        (t>=s_fps_previous.timestamp_us && t-s_fps_previous.timestamp_us>=r->period_us)) {
        s_fps_previous.valid=true;
        s_fps_previous.request=r->requested_revision;
        s_fps_previous.completed=r->completed;
        s_fps_previous.timestamp_us=t;
        s_fps_previous.period_us=r->period_us;
    }
}

static hc_enp_metric_sample_t render_sample(uint8_t id)
{
    const hc_render_snapshot_t *r=&s_work.render;
    const bool valid=s_valid&&time_valid(r->timestamp_us,s_serialized);
#define R(v,w,ok,flags) sample((uint64_t)(v),w,valid&&(ok),r->timestamp_us,HC_RENDER_PROGRESS_TIMEOUT_US,flags)
#define T(f,w) R(r->f,w,true,0)
#define TIMING(f,member) R(r->f.member,8,r->f.count,0)
#define AVG(f) R(r->f.count?r->f.sum_us/r->f.count:0,8,r->f.count,ENP_QUALITY_CALCULATED)
    switch(id) {
    case 1: return R(s_fps_milli,4,s_fps_valid,ENP_QUALITY_CALCULATED);
    case 2: return R(r->period_us?UINT32_C(1000000000)/r->period_us:0,4,
                     r->period_us&&r->scheduling_active,ENP_QUALITY_CALCULATED|ENP_QUALITY_CONFIGURED);
    case 3: return AVG(render_time);
    case 4: return TIMING(render_time,max_us);
    case 5: return AVG(encode_time);
    case 6: return TIMING(encode_time,max_us);
    case 7: return AVG(tx_time);
    case 8: return TIMING(tx_time,max_us);
    case 9: return T(completed,8);
    case 10: return T(missed,8);
    case 11: return T(dropped,8);
    case 12: return T(encode_errors,8);
    case 13: return T(tx_errors,8);
    case 14: return T(timeouts,8);
    case 15: return T(quarantine_count,1);
    case 16: return R(r->fire_steps,8,r->fire_stats_valid,0);
    case 17: return R(r->fire_dropped_steps,8,r->fire_stats_valid,0);
    case 18: return R(r->fire_catchup_hits,8,r->fire_stats_valid,0);
    case 19: return T(prepared,8);
    case 20: return T(submitted,8);
    case 21: return T(returned,8);
    case 22: return T(free_count,1);
    case 23: return T(ready_count,1);
    case 24: return T(outstanding_count,1);
    case 25: return T(dma_storage_bytes,4);
    case 26: return R(r->frozen_frame_bytes,4,r->fire_stats_valid,0);
    case 27: return T(fault_count,4);
    case 28: return R(r->requested_hz,4,true,ENP_QUALITY_CONFIGURED);
    case 29: return R(r->driver_khz,4,r->transport_status==HC_SUBSYSTEM_READY,0);
    case 30: return AVG(frame_interval);
    case 31: return TIMING(jitter,max_us);
    case 32: return TIMING(render_time,min_us);
    case 33: return TIMING(encode_time,min_us);
    case 34: return TIMING(tx_time,min_us);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef AVG
#undef TIMING
#undef T
#undef R
}

_Static_assert(HC_SENSOR_INITIALIZING==0 && HC_SENSOR_NOT_SAMPLED==1 &&
    HC_SENSOR_HEALTHY==2 && HC_SENSOR_ACQUIRING==3 && HC_SENSOR_ACQUISITION_FAILED==4 &&
    HC_SENSOR_STALE==5 && HC_SENSOR_DISABLED==6 && HC_SENSOR_INVALID_TIMESTAMP==7 &&
    HC_ACQUISITION_NORMAL==0 && HC_ACQUISITION_ACCELERATED==1 &&
    HC_ACQUISITION_RETRY==2 && HC_ACQUISITION_DISABLED==3, "Sensor diagnostic map");
_Static_assert(HC_DS18B20_OK==0 && HC_DS18B20_TRANSPORT==1 && HC_DS18B20_MISSING==2 &&
    HC_DS18B20_STUCK_LOW==3 && HC_DS18B20_RESPONSE==4 && HC_DS18B20_ROM==5 &&
    HC_DS18B20_PARASITE_POWER==6 && HC_DS18B20_CRC==7 && HC_DS18B20_RESOLUTION==8 &&
    HC_DS18B20_CONVERSION==9 && HC_DS18B20_RANGE==10, "DS18B20 diagnostic map");

static int64_t attempt_time(int64_t start,int64_t end,int64_t release)
{
    return release>=0 && start>=release && end>=start && time_valid(end,s_serialized)?end:-1;
}

static hc_enp_metric_sample_t attempt(uint64_t value,uint8_t width,bool available,bool valid,
    int64_t timestamp,uint64_t sequence,uint64_t freshness,uint16_t flags)
{
    if (!available) return (hc_enp_metric_sample_t){0};
    hc_enp_metric_sample_t s=sample(value,width,valid,timestamp,freshness,flags);
    if (!valid) {
        s.quality=ENP_QUALITY_AVAILABLE|flags;
        if (time_valid(timestamp,s_serialized)) {
            s.quality|=ENP_QUALITY_TIMESTAMP_VALID;
            s.timestamp_us=(uint64_t)timestamp;
        }
    }
    s.quality|=ENP_QUALITY_SEQUENCE_VALID;
    s.sequence=sequence;
    return s;
}

static hc_enp_metric_sample_t telemetry_sample(uint8_t id)
{
    const hc_telemetry_snapshot_t *t=&s_work.telemetry;
    if (!s_valid || !t->revision || t->release_us<0 ||
        t->timestamp_us<t->release_us || !time_valid(t->timestamp_us,s_serialized))
        return (hc_enp_metric_sample_t){0};
    const hc_current_measurement_t *a=&t->current.latest_attempt;
    const hc_temperature_measurement_t *b=&t->temperature.latest_attempt;
    const bool ca=t->current.enabled&&a->available, ta=t->temperature.enabled&&b->available;
    const int64_t ct=attempt_time(a->started_us,a->completed_us,t->release_us);
    const int64_t tt=attempt_time(b->started_us,b->completed_us,t->release_us);
    const hc_sensor_quality_t cq=hc_current_quality(&t->current,t->release_us,(int64_t)s_serialized);
    const hc_sensor_quality_t tq=hc_temperature_quality(&t->temperature,t->release_us,(int64_t)s_serialized);
    const uint16_t cf=(a->saturated?ENP_QUALITY_SATURATED:0)|
        ((a->error || cq.health==HC_SENSOR_INVALID_TIMESTAMP || cq.health==HC_SENSOR_ACQUISITION_FAILED)?
         ENP_QUALITY_ERROR:0);
    const uint16_t tf=(b->error || b->sensor_status!=HC_DS18B20_OK ||
        tq.health==HC_SENSOR_INVALID_TIMESTAMP || tq.health==HC_SENSOR_ACQUISITION_FAILED)?ENP_QUALITY_ERROR:0;
#define C(v,w,ok) attempt((uint64_t)(v),w,ca,(ok),ct,a->sequence,HC_CURRENT_CACHE_MAX_AGE_US,cf)
#define B(v,w) attempt((uint64_t)(v),w,ta,true,tt,b->sequence,HC_TEMPERATURE_CACHE_MAX_AGE_US,tf)
#define P(v,w,ok) sample((uint64_t)(v),w,(ok),t->timestamp_us,HC_TELEMETRY_PROGRESS_TIMEOUT_US,0)
    switch(id) {
    case 0x20: return C(a->latest_raw,4,a->raw_valid);
    case 0x21: return C(a->latest_mv,4,a->voltage_valid);
    case 0x22: return C(a->mean_mv,4,a->statistics_valid);
    case 0x23: return C(a->valid_samples,2,true);
    case 0x24: return C(a->failed_samples,2,true);
    case 0x25: return C(a->error,4,true);
    case 0x26: return B(b->error,4);
    case 0x27: return B(b->sensor_status,1);
    /* Age-sensitive health is recomputed from a real owner copy. No new
     * sample timestamp: the observation is about the captured channel. */
    case 0x28: return P(cq.health,1,true);
    case 0x29: return P(tq.health,1,true);
    case 0x2a: return P(t->current.mode,1,true);
    case 0x2b: return P(t->temperature.mode,1,true);
    case 0x2c: return P(t->current.coalesced_requests,4,true);
    case 0x2d: return P(t->energy.dc_overflow,1,t->energy.initialized);
    case 0x2e: return P(t->energy.ac_overflow,1,t->energy.initialized);
    case 0x31: {
        const hc_current_measurement_t *last=&t->current.last_success;
        return attempt((uint64_t)last->current_ua,8,last->available&&last->valid,true,
            attempt_time(last->started_us,last->completed_us,t->release_us),last->sequence,0,
            ENP_QUALITY_HISTORICAL|(last->extrapolated?ENP_QUALITY_EXTRAPOLATED:0));
    }
    case 0x32: {
        const hc_temperature_measurement_t *last=&t->temperature.last_success;
        const int64_t time=last->sampled_valid &&
            attempt_time(last->started_us,last->completed_us,t->release_us)>=0 &&
            last->sampled_us>=last->started_us && last->sampled_us<=last->completed_us?
            last->sampled_us:-1;
        return attempt((uint16_t)last->temperature_q4,2,last->available&&last->valid,true,time,
                       last->sequence,0,ENP_QUALITY_HISTORICAL);
    }
    default: return (hc_enp_metric_sample_t){0};
    }
#undef P
#undef B
#undef C
}

static uint64_t sum_sat(uint64_t a,uint64_t b)
{ return UINT64_MAX-a<b?UINT64_MAX:a+b; }

static hc_enp_metric_sample_t communication_sample(uint8_t id)
{
    const hc_communication_metrics_t *c=&s_work.communication;
    const bool valid=s_valid&&time_valid(c->timestamp_us,s_serialized);
    const bool radio=c->status==HC_SUBSYSTEM_READY;
    const bool transport=c->transport_valid;
    const bool enp=c->session_diagnostics_valid;
#define C(v,w,ok,flags) sample((uint64_t)(v),w,valid&&(ok),c->timestamp_us,HC_COMM_PROGRESS_TIMEOUT_US,flags)
    if(id<0x40) {
        switch(id) {
        case 1: return C(radio,1,true,0);
        case 2: return C(c->channel,1,radio&&c->radio_config_valid,ENP_QUALITY_CONFIGURED);
        case 3: return C(c->peer_count,1,true,0);
        case 4: {
            unsigned online=0;
            for(unsigned i=0;i<c->peer_count&&i<HC_COMM_PEER_METRIC_MAX;++i)
                if(c->peers[i].availability==1&&c->peers[i].session_current) ++online;
            return C(online,1,true,0);
        }
        case 5: return C(c->rx_callbacks,8,transport,0);
        case 6: return C(c->tx_submitted,8,transport,0);
        case 7: return C(sum_sat(sum_sat(c->tx_mac_fail,c->tx_sdk_errors),c->tx_timeouts),8,transport,0);
        case 8: return C(c->rx_drops,8,transport,0);
        case 9: return C(c->tx_queue_drops,8,true,0);
        case 10: return C(sum_sat(c->rx_invalid,c->enp_invalid),8,transport&&enp,0);
        case 11: return C(sum_sat(c->rx_rejected,c->enp_unauthorized),8,transport&&enp,0);
        case 12: return C(c->enp_auth_failed,8,enp,0);
        case 13: return C(c->enp_replay,8,enp,0);
        case 14: return C(c->duplicate_requests,8,c->receipt_diagnostics_valid,0);
        case 15: return C(c->receipt_retransmissions,8,c->receipt_diagnostics_valid,0);
        case 16: return C(c->receipt_used,1,c->receipt_diagnostics_valid,0);
        case 17: return C(c->rx_occupancy,1,transport,0);
        case 18: return C(c->tx_occupancy,1,true,0);
        case 19: {
            const int64_t delta=(int64_t)c->internal_before-c->internal_after_init;
            return C(delta,4,c->init_heap_valid&&delta>=INT32_MIN&&delta<=INT32_MAX,ENP_QUALITY_CALCULATED);
        }
        case 20: return C(c->max_service_us,8,true,0);
        default: return (hc_enp_metric_sample_t){0};
        }
    }
    const unsigned i=(id-0x40u)/7u, field=(id-0x40u)%7u;
    if (!valid || i>=c->peer_count || i>=HC_COMM_PEER_METRIC_MAX || !c->peers[i].device_id)
        return (hc_enp_metric_sample_t){0};
    const hc_communication_peer_metrics_t *peer=&c->peers[i];
    const int64_t rt=peer->rtt_last_us<=INT64_MAX?(int64_t)peer->rtt_last_us:-1;
#define RTT(v,flags) sample((v),8,peer->rtt_count!=0,rt,0,ENP_QUALITY_HISTORICAL|(flags))
    switch(field) {
    case 0: return sample(peer->device_id,8,true,-1,0,ENP_QUALITY_CONFIGURED);
    case 1: return sample((uint8_t)peer->rssi_dbm,1,peer->rssi_valid,
                          peer->rssi_us<=INT64_MAX?(int64_t)peer->rssi_us:-1,
                          UINT64_C(6000000),0);
    case 2: return C(peer->availability,1,true,0);
    case 3: return C(peer->rtt_count,8,true,0);
    case 4: return RTT(peer->rtt_count?peer->rtt_sum_us/peer->rtt_count:0,ENP_QUALITY_CALCULATED);
    case 5: return RTT(peer->rtt_max_us,0);
    case 6: return RTT(peer->rtt_min_us,0);
    default: return (hc_enp_metric_sample_t){0};
    }
#undef RTT
#undef C
}

static void capture_ipc(void)
{
    /* Six counters, independently captured from their actual owners. Reuse
     * the union rather than retaining four large owner copies. */
    bool valid=hc_snapshots_get_control(&s_work.ctl.control)&&s_work.ctl.control.valid;
    const hc_control_state_t *c=&s_work.ctl.control;
    s_ipc[0]=valid?sample(c->publication_errors,4,true,c->timestamp_us,HC_CONTROL_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
    valid=hc_snapshots_get_telemetry(&s_work.telemetry)&&s_work.telemetry.revision;
    const hc_telemetry_snapshot_t *t=&s_work.telemetry;
    s_ipc[1]=valid?sample(t->publication_errors,4,true,t->timestamp_us,HC_TELEMETRY_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
    s_ipc[4]=valid?sample(t->input_read_errors,4,true,t->timestamp_us,HC_TELEMETRY_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
    valid=hc_snapshots_get_safety(&s_work.safety.snapshot)&&s_work.safety.snapshot.revision;
    const hc_safety_snapshot_t *s=&s_work.safety.snapshot;
    s_ipc[2]=valid?sample(s->publication_errors,4,true,s->timestamp_us,HC_SAFETY_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
    s_ipc[3]=valid?sample(s->input_read_errors,4,true,s->timestamp_us,HC_SAFETY_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
    valid=hc_snapshots_try_get_system(&s_work.sys.system)&&s_work.sys.system.monitor.valid;
    const hc_system_snapshot_t *sys=&s_work.sys.system;
    s_ipc[5]=valid?sample(sys->monitor.publication_errors,8,true,sys->timestamp_us,HC_MONITOR_PROGRESS_TIMEOUT_US,0):
        (hc_enp_metric_sample_t){0};
}

enp_response_status_t hc_enp_diagnostics_read(uint8_t group,uint16_t cursor,
    uint64_t now_us,uint8_t *out,size_t capacity,size_t *written)
{
    if(!written) return ENP_RESPONSE_INVALID_ARGUMENT;
    *written=0;
    const id_list_t list=group_ids(group);
    if(!list.count) return ENP_RESPONSE_UNSUPPORTED;
    if(!out || cursor>=list.count || capacity<HC_METRIC_PAGE_HEADER+HC_METRIC_SAMPLE_HEADER)
        return ENP_RESPONSE_INVALID_ARGUMENT;
    if(capacity>HC_METRIC_RESPONSE_MAX) capacity=HC_METRIC_RESPONSE_MAX;
    /* A failed getter may leave its destination unchanged. Never interpret
     * bytes of the previous active union member as this owner's native fields. */
    memset(&s_work,0,sizeof(s_work));
    s_valid=false;
    const int64_t start=esp_timer_get_time();
    if(start<0 || (uint64_t)start<now_us) return ENP_RESPONSE_NOT_READY;
    switch(group) {
    case 1:
        s_work.sys.monitor=hc_snapshots_try_get_system(&s_work.sys.system)&&
                           s_work.sys.system.monitor.valid;
        for(unsigned i=0;i<HC_TASK_COUNT;++i)
            s_work.sys.registry[i]=hc_tasks_get_entry((hc_task_id_t)i,&s_work.sys.tasks[i]);
        break;
    case 2:
    case 4:
        s_work.ctl.valid=hc_snapshots_get_control(&s_work.ctl.control)&&s_work.ctl.control.valid;
        s_work.ctl.authority_valid=group==4&&hc_emergency_get_authority(&s_work.ctl.authority,&s_work.ctl.tx);
        break;
    case 3: s_valid=hc_commands_get_stats(&s_work.commands); break;
    case 5:
        s_valid=hc_enp_state_read((uint64_t)start,s_work.presentation.state,ENP_STATE_SIZE)==ENP_RESPONSE_OK;
        s_work.presentation.valid=hc_snapshots_get_render_metrics(&s_work.presentation.render)&&
                                  s_work.presentation.render.valid;
        break;
    case 8:
        s_valid=hc_enp_safety_read((uint64_t)start,s_work.safety.record,ENP_SAFETY_SIZE)==ENP_RESPONSE_OK;
        s_work.safety.valid=hc_snapshots_get_safety(&s_work.safety.snapshot)&&s_work.safety.snapshot.revision;
        break;
    case 6:
        s_valid=hc_snapshots_get_render_metrics(&s_work.render)&&s_work.render.valid;
        break;
    case 7:
        s_valid=hc_snapshots_get_telemetry(&s_work.telemetry)&&s_work.telemetry.revision;
        break;
    case 9: s_valid=hc_tasks_get_input_metrics(&s_work.input)&&s_work.input.valid; break;
    case 10:
        s_valid=hc_tasks_get_communication_metrics(&s_work.communication)&&s_work.communication.valid;
        break;
    case 11:
        s_serialized=(uint64_t)start;
        capture_ipc();
        break;
    default: return ENP_RESPONSE_UNSUPPORTED;
    }
    const int64_t captured=esp_timer_get_time();
    if(captured<start) return ENP_RESPONSE_NOT_READY;
    const int64_t serialized=esp_timer_get_time();
    if(serialized<captured) return ENP_RESPONSE_NOT_READY;
    s_serialized=(uint64_t)serialized;
    if(group==6 && cursor==0) observe_fps();
    hc_enp_metric_page_t page;
    if(!hc_enp_metric_page_begin(&page,out,capacity,group,cursor,
                                 (uint64_t)captured,s_serialized)) return ENP_RESPONSE_NOT_READY;
    for(unsigned j=cursor;j<list.count;++j) {
        const uint8_t id=list.ids[j];
        hc_enp_metric_sample_t s={0};
        switch(group) {
        case 1: s=system_sample(id); break;
        case 2: case 4: s=control_sample(group,id); break;
        case 3: s=command_sample(id); break;
        case 5: s=presentation_sample(id); break;
        case 6: s=render_sample(id); break;
        case 7: s=telemetry_sample(id); break;
        case 8: s=safety_sample(id); break;
        case 9: s=input_sample(id); break;
        case 10: s=communication_sample(id); break;
        case 11: s=s_ipc[id-1u]; break;
        default: break;
        }
        if(!hc_enp_metric_page_append(&page,(uint16_t)((uint16_t)group<<8|id),&s)) break;
    }
    return hc_enp_metric_page_finish(&page,list.count,written)?
        ENP_RESPONSE_OK:ENP_RESPONSE_INVALID_ARGUMENT;
}
