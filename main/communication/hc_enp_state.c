#include "hc_enp_state.h"
#include "enp_codec.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "animation_registry.h"

#include <string.h>

/* Single Communication owner. Keep large copy storage off the task stack.
 * Each successful getter overwrites its copy; failed copies are never used. */
static struct {
    hc_control_state_t control;
    hc_render_snapshot_t render;
} s_state;

enum { V_CONTROL=1, V_DESIRED=2, V_RENDER=4, V_CONFIRMED=8,
       V_AUTHORITY=16, V_HISTORICAL=32 };
_Static_assert(ENP_STATE_SIZE == 97, "State wire layout");
_Static_assert(HC_CONTEXT_UNKNOWN==0 && HC_CONTEXT_BOOT==1 && HC_CONTEXT_STANDBY==2 &&
    HC_CONTEXT_STARTING==3 && HC_CONTEXT_ACTIVE==4 && HC_CONTEXT_STOPPING==5 &&
    HC_CONTEXT_EMERGENCY==6 && HC_CONTEXT_FAULT==7, "Power-state wire map");
_Static_assert(HC_POWER_PHASE_IDLE==0 && HC_POWER_PHASE_ON_GATE_GUARD==1 &&
    HC_POWER_PHASE_ON_OE_GUARD==2 && HC_POWER_PHASE_ON_VISUAL==3 &&
    HC_POWER_PHASE_ON_USER_ENDPOINT==4 && HC_POWER_PHASE_OFF_DRAIN==5 &&
    HC_POWER_PHASE_OFF_VISUAL==6 && HC_POWER_PHASE_OFF_BLACK_ENDPOINT==7 &&
    HC_POWER_PHASE_OFF_GATE_GUARD==8, "Power-phase wire map");
_Static_assert(HC_POWER_OUTPUT_UNKNOWN==0 && HC_POWER_OUTPUT_LOW==1 &&
    HC_POWER_OUTPUT_HIGH==2, "Output wire map");

static bool time_valid(int64_t timestamp, uint64_t now)
{
    return timestamp >= 0 && (uint64_t)timestamp <= now;
}

static void field(uint8_t *out, size_t offset, size_t width, uint64_t value)
{
    /* Fixed offsets and widths, values bounded at their native source. */
    (void)enp_write_uint(out, ENP_STATE_SIZE, offset, width, value);
}

static bool tuple(uint8_t *out, size_t offset, uint16_t animation,
                  int32_t parameter, uint8_t brightness, uint64_t revision)
{
    const hc_animation_descriptor_t *descriptor;
    if (!revision || animation == HC_ANIMATION_DIAG_PROGRESSIVE_FILL ||
        hc_animation_registry_find(animation, &descriptor) != ESP_OK ||
        !descriptor || !descriptor->primary_parameter_id || !descriptor->parameters)
        return false;
    const hc_animation_parameter_descriptor_t *primary = NULL;
    for (size_t i=0; i<descriptor->parameter_count; ++i)
        if (descriptor->parameters[i].id==descriptor->primary_parameter_id) {
            primary=&descriptor->parameters[i];
            break;
        }
    if (!primary || parameter<primary->minimum || parameter>primary->maximum)
        return false;
    field(out,offset,2,animation);
    field(out,offset+2,2,primary->id);
    (void)enp_write_int(out,ENP_STATE_SIZE,offset+4,4,parameter);
    field(out,offset+8,1,brightness);
    field(out,offset+9,8,revision);
    return true;
}

enp_response_status_t hc_enp_state_read(uint64_t now_us, uint8_t *out, size_t capacity)
{
    if (!out || capacity<ENP_STATE_SIZE) return ENP_RESPONSE_INVALID_ARGUMENT;
    memset(out,0,ENP_STATE_SIZE);
    hc_emergency_state_t before, after;
    bool tx_before, tx_after, control_valid=false, render_valid=false, coherent=false;

    /* Independent zero-wait snapshots bracketed by the authority. Retry once
     * only on an authority transition; never spin or hold a lock while encoding. */
    for (unsigned attempt=0; attempt<2; ++attempt) {
        if (!hc_emergency_get_authority(&before,&tx_before))
            return ENP_RESPONSE_NOT_READY;
        control_valid=hc_snapshots_get_control(&s_state.control) && s_state.control.valid &&
            time_valid(s_state.control.timestamp_us,now_us);
        render_valid=hc_snapshots_get_render_metrics(&s_state.render) && s_state.render.valid &&
            time_valid(s_state.render.timestamp_us,now_us);
        if (hc_emergency_get_authority(&after,&tx_after) &&
            before.generation==after.generation && before.admission_epoch==after.admission_epoch &&
            before.latched==after.latched && tx_before==tx_after) {
            coherent=true;
            break;
        }
    }
    if (!coherent) return ENP_RESPONSE_BUSY;

    const hc_control_state_t *c=&s_state.control;
    const hc_render_snapshot_t *r=&s_state.render;
    const hc_measurement_context_t *m=&c->measurement_context;
    uint16_t valid=V_AUTHORITY;
    field(out,26,1,tx_after);
    field(out,35,4,after.generation);
    field(out,39,8,after.admission_epoch);

    bool active=false, presentation=false;
    if (control_valid &&
        (unsigned)c->power.phase<=HC_POWER_PHASE_OFF_GATE_GUARD &&
        (unsigned)c->power.gate<=HC_POWER_OUTPUT_HIGH &&
        (unsigned)c->power.oe<=HC_POWER_OUTPUT_HIGH &&
        (unsigned)m->power_state<=HC_CONTEXT_FAULT) {
        valid|=V_CONTROL;
        field(out,0,8,(uint64_t)c->timestamp_us);
        field(out,8,4,c->revision);
        /* Invalid measurement context does not imply normal power state. */
        const hc_power_context_state_t power = m->valid || m->power_state==HC_CONTEXT_FAULT ?
            m->power_state : HC_CONTEXT_UNKNOWN;
        field(out,22,1,power);
        field(out,23,1,c->power.phase);
        field(out,24,1,c->power.gate);
        field(out,25,1,c->power.oe);
        field(out,27,4,c->power.start_blockers);
        field(out,31,4,c->power.faults);
        active=power==HC_CONTEXT_ACTIVE && !after.latched && tx_after;
        presentation=active && m->presentation_valid;
    }
    if (control_valid && c->settings_valid &&
        tuple(out,47,c->desired_animation_id,c->desired_parameter,
              c->desired_brightness,c->desired_settings_revision)) valid|=V_DESIRED;

    if (render_valid) {
        valid|=V_RENDER;
        field(out,12,8,(uint64_t)r->timestamp_us);
        const hc_render_completion_t *done=&r->confirmed_user;
        const hc_frame_metadata_t *f=&done->metadata;
        /* Current means both owners agree. A newer DMA result not yet
         * reconciled by Control must not be advertised as current confirmed.
         * Outside a current presentation, a genuine retained DMA record is
         * historical, even if it belongs to a prior emergency generation. */
        const bool current=presentation && f->emergency_generation==after.generation &&
            done->timestamp_us<=c->timestamp_us &&
            f->settings_revision==m->confirmed_settings_revision &&
            f->animation_id==m->effect_id && f->parameter==m->parameter &&
            f->brightness==m->brightness;
        if (done->valid && done->frame_id && done->result==HC_FRAME_COMPLETED &&
            f->kind==HC_FRAME_USER && time_valid(done->timestamp_us,now_us) &&
            done->timestamp_us<=r->timestamp_us && (current || !presentation) &&
            tuple(out,64,f->animation_id,f->parameter,f->brightness,f->settings_revision)) {
            valid|=V_CONFIRMED;
            if (!current) valid|=V_HISTORICAL;
            field(out,81,8,done->frame_id);
            field(out,89,8,(uint64_t)done->timestamp_us);
        }
    }
    field(out,20,2,valid);
    return ENP_RESPONSE_OK;
}
