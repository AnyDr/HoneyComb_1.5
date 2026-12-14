"""Lamp-side authenticated session lifecycle and replay checks, synthetic keys."""
from pathlib import Path
import subprocess
import tempfile
import csv

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r"""
#include <assert.h>
#include <string.h>
#include "hc_enp_session.h"
#include "hc_enp_read.h"
#include "hc_enp_push.h"
#include "hc_enp_command.h"
#include "hc_enp_state.h"
#include "hc_enp_safety.h"
#include "hc_enp_metrics.h"
#include "hc_enp_diagnostics.h"
#include "hc_tasks.h"
#include "hc_commands.h"
#include "diag_expected.h"
#include "hc_telemetry_policy.h"
#include "hc_emergency.h"
#include "hc_snapshots.h"
#include "animation_registry.h"
static const hc_animation_parameter_descriptor_t param={
    .id=2,.name="Color Temperature",.units="K",.minimum=2700,.maximum=6500,
    .default_value=4000,.step=100,.behavior=HC_ANIMATION_PARAMETER_CLAMP};
static const hc_animation_descriptor_t effect={
    .id=1,.name="White Light",.parameters=&param,.parameter_count=1,.primary_parameter_id=2};
esp_err_t hc_animation_registry_validate(void) { return ESP_OK; }
esp_err_t hc_animation_registry_count(size_t *n) { *n=1; return ESP_OK; }
esp_err_t hc_animation_registry_at(size_t i,const hc_animation_descriptor_t **d)
{ if(i) return ESP_ERR_NOT_FOUND; *d=&effect; return ESP_OK; }
esp_err_t hc_animation_registry_find(hc_animation_id_t id,const hc_animation_descriptor_t **d)
{ if(id!=effect.id) return ESP_ERR_NOT_FOUND; *d=&effect; return ESP_OK; }
static hc_control_state_t state_control;
static hc_render_snapshot_t state_render;
static hc_emergency_state_t state_authority;
static bool control_copy=true, render_copy=true, authority_copy=true, authority_tx;
static unsigned authority_reads, authority_churn;
static hc_safety_snapshot_t safety_state;
static hc_telemetry_snapshot_t telemetry_state;
static bool telemetry_copy=true;
static hc_system_snapshot_t system_state;
static hc_task_registry_entry_t task_state[HC_TASK_COUNT];
static hc_command_stats_t command_state;
static hc_command_t submitted;
static unsigned submits;
static hc_command_result_t submit_result=HC_COMMAND_RESULT_ACCEPTED;
hc_command_result_t hc_commands_submit(const hc_command_t *c)
{ submitted=*c; ++submits; return submit_result; }
static hc_input_metrics_t input_state;
static hc_communication_metrics_t comm_state;
static bool comm_copy=true;
bool hc_tasks_get_communication_metrics(hc_communication_metrics_t *s)
{ if(!comm_copy) return false; *s=comm_state; return true; }
static bool system_copy=true, registry_copy=true, command_copy=true, input_copy=true;
bool hc_snapshots_try_get_system(hc_system_snapshot_t *s)
{ if(!system_copy) return false; *s=system_state; return true; }
bool hc_tasks_get_entry(hc_task_id_t id,hc_task_registry_entry_t *s)
{ if(!registry_copy||id>=HC_TASK_COUNT) return false; *s=task_state[id]; return true; }
uint32_t hc_tasks_progress_timeout_us(hc_task_id_t id)
{ (void)id; return 1000000; }
bool hc_commands_get_stats(hc_command_stats_t *s)
{ if(!command_copy) return false; *s=command_state; return true; }
bool hc_tasks_get_input_metrics(hc_input_metrics_t *s)
{ if(!input_copy) return false; *s=input_state; return true; }
bool hc_snapshots_get_telemetry(hc_telemetry_snapshot_t *s)
{ if(!telemetry_copy) return false; *s=telemetry_state; return true; }
static hc_shutdown_record_t incident_shutdown;
static hc_recovery_record_t recovery_state;
static bool safety_copy=true, shutdown_copy=true, recovery_copy=true;
static int64_t clock_us;
int64_t esp_timer_get_time(void) { return clock_us; }
bool hc_snapshots_get_safety(hc_safety_snapshot_t *s)
{ if(!safety_copy) return false; *s=safety_state; return true; }
bool hc_incident_shutdown_get(hc_shutdown_record_t *s)
{ if(!shutdown_copy) return false; *s=incident_shutdown; return true; }
bool hc_recovery_get(hc_recovery_record_t *r)
{ if(!recovery_copy) return false; *r=recovery_state; return true; }
bool hc_emergency_get_authority(hc_emergency_state_t *e,bool *tx)
{
    if(!authority_copy) return false;
    *e=state_authority; *tx=authority_tx;
    ++authority_reads;
    if(authority_churn==1) e->admission_epoch+=authority_reads>1;
    if(authority_churn==2) e->admission_epoch+=authority_reads;
    return true;
}
bool hc_emergency_get(hc_emergency_state_t *e)
{ bool tx; return hc_emergency_get_authority(e,&tx); }
bool hc_snapshots_get_control(hc_control_state_t *c)
{ if(!control_copy) return false; *c=state_control; return true; }
bool hc_snapshots_get_render_metrics(hc_render_snapshot_t *r)
{ if(!render_copy) return false; *r=state_render; return true; }
static uint64_t field(const uint8_t *p,size_t offset,size_t width)
{ uint64_t value; assert(enp_read_uint(p,ENP_STATE_SIZE,offset,width,&value)); return value; }

static void state_tests(uint64_t t)
{
    uint8_t s[ENP_STATE_SIZE];
    state_authority=(hc_emergency_state_t){.generation=3,.admission_epoch=7};
    state_control=(hc_control_state_t){.valid=true,.revision=9,.timestamp_us=(int64_t)t,
        .settings_valid=true,.desired_animation_id=1,.desired_parameter=4000,
        .desired_brightness=20,.desired_settings_revision=12,
        .measurement_context={.valid=true,.power_state=HC_CONTEXT_STANDBY},
        .power={.phase=HC_POWER_PHASE_IDLE,.gate=HC_POWER_OUTPUT_LOW,.oe=HC_POWER_OUTPUT_HIGH}};
    state_render=(hc_render_snapshot_t){.valid=true,.timestamp_us=(int64_t)t};
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK);
    assert(field(s,20,2)==23 && s[22]==2 && s[24]==1 && s[25]==2 && !s[26] &&
           field(s,0,8)==t && field(s,8,4)==9 && field(s,12,8)==t &&
           field(s,35,4)==3 && field(s,39,8)==7 &&
           field(s,47,2)==1 && field(s,49,2)==2 && field(s,51,4)==4000 &&
           s[55]==20 && field(s,56,8)==12);
    for(unsigned i=64;i<97;++i) assert(!s[i]);
    state_render.confirmed_user=(hc_render_completion_t){.valid=true,.frame_id=21,
        .timestamp_us=(int64_t)t-1,.result=HC_FRAME_COMPLETED,
        .metadata={.kind=HC_FRAME_USER,.emergency_generation=3,.settings_revision=11,
        .animation_id=1,.parameter=3900,.brightness=19}};
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           field(s,20,2)==63 && field(s,81,8)==21 && field(s,89,8)==t-1);
    state_control.measurement_context=(hc_measurement_context_t){
        .valid=true,.power_state=HC_CONTEXT_ACTIVE,.presentation_valid=true,
        .effect_id=1,.parameter=3900,.brightness=19,.confirmed_settings_revision=11};
    authority_tx=true;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           field(s,20,2)==31 && s[22]==4 && s[26]==1 &&
           field(s,68,4)==3900 && s[72]==19 && field(s,73,8)==11);
    state_render.confirmed_user.metadata.settings_revision=12;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK && field(s,20,2)==23);
    for(unsigned i=64;i<97;++i) assert(!s[i]);
    state_authority.latched=true; authority_tx=false;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           field(s,20,2)==63 && !s[26]); /* cached Control ACTIVE, authority inhibited */
    state_control.desired_animation_id=65535;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK && !(field(s,20,2)&2));
    for(unsigned i=47;i<64;++i) assert(!s[i]);
    control_copy=false; render_copy=false;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK && field(s,20,2)==16);
    for(unsigned i=0;i<20;++i) assert(!s[i]);
    authority_reads=0; authority_churn=1;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_OK && authority_reads==4 &&
           field(s,39,8)==8);
    authority_reads=0; authority_churn=2;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_BUSY && authority_reads==4);
    authority_churn=0; authority_copy=false;
    assert(hc_enp_state_read(t,s,sizeof(s))==ENP_RESPONSE_NOT_READY);
    assert(hc_enp_state_read(t,s,96)==ENP_RESPONSE_INVALID_ARGUMENT);
    authority_copy=control_copy=render_copy=true;
    state_authority.latched=false; authority_tx=false;
    state_control.desired_animation_id=1;
    state_control.measurement_context=(hc_measurement_context_t){.valid=true,.power_state=HC_CONTEXT_STANDBY};
    state_render.confirmed_user.valid=false;
}
static uint64_t value(const uint8_t *p,size_t n,size_t o,size_t w)
{ uint64_t v; assert(enp_read_uint(p,n,o,w,&v)); return v; }
static void safety_tests(uint64_t t)
{
    uint8_t s[ENP_INCIDENT_SIZE];
    clock_us=(int64_t)t;
    state_authority=(hc_emergency_state_t){0};
    safety_state=(hc_safety_snapshot_t){.revision=4,.timestamp_us=(int64_t)t,
        .current={.condition=HC_PROTECTION_NORMAL},.temperature={.condition=HC_PROTECTION_UNAVAILABLE}};
    assert(hc_enp_safety_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           value(s,49,32,2)==3 && s[46]==1 && s[47]==0);
    assert(hc_enp_incident_read(t,s,sizeof(s))==ENP_RESPONSE_OK);
    for(unsigned i=0;i<147;++i) assert(!s[i]);
    state_authority=(hc_emergency_state_t){.latched=true,.generation=1,.admission_epoch=1,
        .incident_revision=3,.timestamp_us=(int64_t)t-50,.reason=HC_EMERGENCY_OVERCURRENT,
        .cause_flags=8,.cause_occurrences={[3]=2}};
    safety_state.emergency_latched=true; safety_state.emergency_generation=1;
    safety_state.reason=HC_EMERGENCY_OVERCURRENT; safety_state.cause_flags=8;
    safety_state.cause_occurrences[3]=2;
    safety_state.recovery_blockers=4; safety_state.current.condition=HC_PROTECTION_CONFIRMED;
    safety_state.trip=(hc_safety_trip_t){.valid=true,.accepted_us=(int64_t)t-50,
        .current_valid=true,.current_ua=-12345,.current_sample_us=(int64_t)t-60,
        .current_quality={.valid=true,.fresh=true},.current_extrapolated=true,
        .temperature_quality={.health=HC_SENSOR_ACQUISITION_FAILED}};
    recovery_state=(hc_recovery_record_t){.status=HC_RECOVERY_DENIED,
        .command={.emergency_generation=1,.admission_epoch=1}};
    incident_shutdown=(hc_shutdown_record_t){.valid=true,.generation=1,
        .accepted_us=(int64_t)t-50,.started_us=(int64_t)t-40,.oe_attempted=true,
        .oe_command_us=(int64_t)t-35,.oe_error=-7,.gate_command_us=-1,.completed_us=-1};
    assert(hc_enp_safety_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           value(s,49,32,2)==7 && s[34]==1 && s[35]==3 && value(s,49,40,4)==4 &&
           s[44]==0 && s[45]==2 && s[46]==4 && s[48]==0);
    assert(hc_enp_incident_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           value(s,147,12,2)==(1|4|16|64|128|256) &&
           value(s,147,4,8)==3 && value(s,147,27,4)==2 &&
           value(s,147,59,8)==(uint64_t)(int64_t)-12345 &&
           value(s,147,69,2)==(1|2|4|64|256|1024) &&
           value(s,147,71,2)==(256|512) && value(s,147,89,2)==4 &&
           value(s,147,135,4)==(uint32_t)-7 && value(s,147,139,4)==0);
    state_authority.latched=false; state_authority.admission_epoch=2;
    state_authority.incident_revision=4; state_authority.clear_time_valid=true;
    state_authority.clear_timestamp_us=(int64_t)t-5;
    recovery_state.status=HC_RECOVERY_COMMITTED;
    /* Cached Safety still says latched: no secondary state or eligibility. */
    assert(hc_enp_safety_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           value(s,49,32,2)==5 && !s[34] && s[45]==6 && !s[44]);
    assert(hc_enp_incident_read(t,s,sizeof(s))==ENP_RESPONSE_OK &&
           (value(s,147,12,2)&2) && value(s,147,51,8)==t-5);
    safety_copy=false;
    assert(hc_enp_safety_read(t,s,sizeof(s))==ENP_RESPONSE_OK && value(s,49,32,2)==5);
    assert(hc_enp_incident_read(t,s,sizeof(s))==ENP_RESPONSE_BUSY);
    safety_copy=true;
    authority_reads=0; authority_churn=2;
    assert(hc_enp_safety_read(t,s,sizeof(s))==ENP_RESPONSE_BUSY);
    authority_churn=0;
    state_authority=(hc_emergency_state_t){0};
    safety_state=(hc_safety_snapshot_t){.revision=4,.timestamp_us=(int64_t)t};
    recovery_state=(hc_recovery_record_t){0};
}
static void telemetry_tests(uint64_t t)
{
    uint8_t page[166];
    size_t length;
    clock_us=(int64_t)t;
    const int64_t release=(int64_t)t-20000000;
    telemetry_state=(hc_telemetry_snapshot_t){.revision=8,.timestamp_us=(int64_t)t,
        .release_us=release,.current={.enabled=true,.initialized=true,.calibration_available=true,
        .latest_attempt={.available=true,.valid=true,.calibration_available=true,
        .sequence=17,.started_us=(int64_t)t-1000,.completed_us=(int64_t)t-500,
        .valid_samples=HC_CURRENT_SAMPLE_COUNT,.current_ua=-12345,.power_uw=-148140,
        .extrapolated=true}},.temperature={.enabled=true,.initialized=true,
        .latest_attempt={.available=true,.valid=true,.sampled_valid=true,.sequence=8,
        .started_us=(int64_t)t-1000,.sampled_us=(int64_t)t-700,.completed_us=(int64_t)t-500,
        .temperature_q4=-16}},.energy={.initialized=true,.peak_valid=true,
        .peak_current_ua=123,.peak_power_uw=1476,.accounted_us=99,.extrapolated_us=3,
        .session={.uwh=42},.intervals_accounted=2}};
    uint16_t cursor=0;
    unsigned seen=0;
    while(cursor!=UINT16_MAX) {
        assert(hc_enp_telemetry_read(7,cursor,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
        assert(length<=166 && page[0]==7 && value(page,length,2,2)==cursor &&
               value(page,length,6,8)==t && value(page,length,14,8)==t && page[22]);
        size_t pos=23;
        for(unsigned j=0;j<page[22];++j,++seen) {
            assert(value(page,length,pos,2)==0x0701u+seen);
            unsigned q=(unsigned)value(page,length,pos+2,2),width=page[pos+4];
            if(seen==0 || seen==1) {
                assert((q&(ENP_QUALITY_VALID|ENP_QUALITY_FRESH|ENP_QUALITY_EXTRAPOLATED))==
                       (ENP_QUALITY_VALID|ENP_QUALITY_FRESH|ENP_QUALITY_EXTRAPOLATED));
                assert(width==8 && value(page,length,pos+5,8)==17 &&
                    value(page,length,pos+13,8)==t-500);
                assert(value(page,length,pos+21,8)==(uint64_t)(int64_t)(seen?-148140:-12345));
                assert(!!(q&ENP_QUALITY_CALCULATED)==(seen==1));
            } else if(seen==2) {
                assert(width==2 && value(page,length,pos+21,2)==(uint16_t)-16 &&
                       value(page,length,pos+13,8)==t-700);
            } else if(seen==7||seen==8||seen==11||seen==12||seen==15) {
                assert(!width && !q);
            } else {
                assert(width==8 && (q&ENP_QUALITY_VALID) && !(q&ENP_QUALITY_SEQUENCE_VALID));
                if(seen==9||seen==10) assert((q&ENP_QUALITY_HISTORICAL) &&
                    !(q&ENP_QUALITY_TIMESTAMP_VALID));
                else assert(value(page,length,pos+13,8)==t);
            }
            pos+=21+width;
        }
        assert(pos==length);
        cursor=(uint16_t)value(page,length,4,2);
        assert(cursor==UINT16_MAX||cursor==seen);
    }
    assert(seen==18);
    clock_us+=(int64_t)HC_CURRENT_CACHE_MAX_AGE_US+1000;
    assert(hc_enp_telemetry_read(7,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
    unsigned q=(unsigned)value(page,length,25,2);
    assert((q&ENP_QUALITY_STALE) && !(q&ENP_QUALITY_FRESH) &&
           value(page,length,36,8)==t-500);
    telemetry_state.current.latest_attempt.saturated=true;
    telemetry_state.temperature.latest_attempt.valid=false;
    telemetry_state.temperature.latest_attempt.sampled_valid=false;
    telemetry_state.temperature.latest_attempt.sensor_status=HC_DS18B20_MISSING;
    assert(hc_enp_telemetry_read(7,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
    q=(unsigned)value(page,length,25,2);
    assert((q&ENP_QUALITY_SATURATED) && (q&ENP_QUALITY_ERROR) && page[27]==0);
    q=(unsigned)value(page,length,67,2);
    assert((q&ENP_QUALITY_ERROR) && !(q&ENP_QUALITY_TIMESTAMP_VALID) && page[69]==0);
    telemetry_state.energy.dc_overflow=true;
    assert(hc_enp_telemetry_read(7,3,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
    assert(page[27]==0 && (value(page,length,25,2)&ENP_QUALITY_ERROR));
    assert(hc_enp_telemetry_read(1,0,t,page,sizeof(page),&length)==ENP_RESPONSE_UNSUPPORTED && !length);
    assert(hc_enp_telemetry_read(7,18,t,page,sizeof(page),&length)==ENP_RESPONSE_INVALID_ARGUMENT);
    assert(hc_enp_telemetry_read(7,9,t,page,51,&length)==ENP_RESPONSE_INVALID_ARGUMENT);
    assert(hc_enp_telemetry_read(7,9,t,page,52,&length)==ENP_RESPONSE_OK &&
           length==52 && page[22]==1 && value(page,length,4,2)==10);
    telemetry_copy=false;
    assert(hc_enp_telemetry_read(7,0,t,page,sizeof(page),&length)==ENP_RESPONSE_BUSY);
    telemetry_copy=true;
    telemetry_state.current.enabled=false;
    assert(hc_enp_telemetry_read(7,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           !value(page,length,25,2) && !page[27]);
    telemetry_state.energy.psu_model_qualified=true;
    telemetry_state.energy.ac_power_valid=true;
    telemetry_state.energy.last_attempt_sequence=17;
    telemetry_state.energy.ac_power_uw=900;
    telemetry_state.current.enabled=true;
    telemetry_state.current.latest_attempt.saturated=false;
    assert(hc_enp_telemetry_read(7,12,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           page[27]==8 && value(page,length,44,8)==900 &&
           value(page,length,36,8)==t-500 && (value(page,length,25,2)&ENP_QUALITY_STALE));
    clock_us=(int64_t)t;
}
static void diagnostic_tests(uint64_t t)
{
    uint8_t page[166];
    size_t length;
    clock_us=(int64_t)t;
    system_state=(hc_system_snapshot_t){.timestamp_us=(int64_t)t,
        .monitor={.valid=true,.cpu={{.valid=true,.load_permille=17},{.valid=true,.load_permille=23}},
                  .internal_heap={.free_bytes=12345},.uptime_us=t,.publication_errors=19}};
    for(unsigned i=0;i<HC_TASK_COUNT;++i) {
        task_state[i]=(hc_task_registry_entry_t){.config={.id=(hc_task_id_t)i,.core=0,.stack_bytes=4096},
            .operational=true,.subsystem_status=HC_SUBSYSTEM_READY,
            .progress={.valid=true,.timestamp_us=(int64_t)t,.max_interval_us=123,.late_intervals=0}};
        system_state.monitor.tasks[i].runtime_valid=true;
        system_state.monitor.tasks[i].priority=6;
        system_state.monitor.tasks[i].stack_hwm_bytes=900;
    }
    state_control=(hc_control_state_t){.valid=true,.revision=5,.timestamp_us=(int64_t)t,
        .settings_valid=true,.desired_animation_id=1,.desired_parameter=4000,
        .desired_settings_revision=4,.desired_brightness=8,.publication_errors=3,
        .measurement_context={.valid=true,.power_state=HC_CONTEXT_STANDBY},
        .power={.phase=HC_POWER_PHASE_IDLE,.gate=HC_POWER_OUTPUT_LOW,.oe=HC_POWER_OUTPUT_HIGH}};
    state_render=(hc_render_snapshot_t){.valid=true,.timestamp_us=(int64_t)t,
        .requested_valid=true,.completed_valid=true,
        .confirmed_user={.valid=true,.timestamp_us=(int64_t)t-1,.frame_id=2,
            .result=HC_FRAME_COMPLETED,.metadata={.kind=HC_FRAME_USER,.animation_id=1,
             .parameter=3900,.brightness=7,.settings_revision=3}}};
    state_authority=(hc_emergency_state_t){.latched=true,.generation=1,.admission_epoch=1,
        .incident_revision=1,.reason=HC_EMERGENCY_OVERCURRENT,.cause_flags=8,
        .cause_occurrences={[3]=1}};
    authority_tx=false; authority_copy=true; authority_churn=0;
    safety_state=(hc_safety_snapshot_t){.revision=3,.timestamp_us=(int64_t)t,
        .emergency_generation=1,.emergency_latched=true,.reason=HC_EMERGENCY_OVERCURRENT,
        .cause_flags=8,.cause_occurrences={[3]=1},.recovery_blockers=2,.publication_errors=6};
    recovery_state=(hc_recovery_record_t){.status=HC_RECOVERY_DENIED,
        .command={.emergency_generation=1,.admission_epoch=1}};
    command_state=(hc_command_stats_t){.accepted=123,.last_completion={.valid=true,
        .source=HC_COMMAND_SOURCE_EC11,.operation=HC_COMMAND_OP_POWER_OFF,
        .result=HC_COMMAND_RESULT_EXECUTED,.identifier=9,.timestamp_us=(int64_t)t-1}};
    input_state=(hc_input_metrics_t){.valid=true,.timestamp_us=(int64_t)t,.voice_error=-5};
    state_render.scheduling_active=true; state_render.tx_permission=true;
    state_render.requested_revision=12; state_render.period_us=33333;
    state_render.transport_status=HC_SUBSYSTEM_READY;
    state_render.fire_stats_valid=true; state_render.completed=30;
    state_render.render_time=(hc_render_timing_t){.count=2,.sum_us=20,.min_us=8,.max_us=12};
    state_render.encode_time=state_render.tx_time=state_render.frame_interval=state_render.jitter=state_render.render_time;
    telemetry_state.revision=5; telemetry_state.timestamp_us=(int64_t)t;
    telemetry_state.publication_errors=7;
    telemetry_state.current.enabled=true;
    telemetry_state.current.latest_attempt.available=true;
    telemetry_state.current.latest_attempt.raw_valid=true;
    telemetry_state.current.latest_attempt.voltage_valid=true;
    telemetry_state.current.latest_attempt.statistics_valid=true;
    telemetry_state.current.latest_attempt.latest_raw=123;
    telemetry_state.current.last_success=telemetry_state.current.latest_attempt;
    telemetry_state.current.last_success.valid=true;
    telemetry_state.temperature.enabled=true;
    telemetry_state.temperature.latest_attempt.available=true;
    telemetry_state.temperature.last_success=telemetry_state.temperature.latest_attempt;
    telemetry_state.temperature.last_success.valid=true;
    comm_state=(hc_communication_metrics_t){.valid=true,.transport_valid=true,
        .radio_config_valid=true,.init_heap_valid=true,.session_diagnostics_valid=true,
        .status=HC_SUBSYSTEM_READY,.timestamp_us=(int64_t)t,.channel=6,.peer_count=1,
        .rx_callbacks=101,.rx_invalid=1,.enp_invalid=2,.rx_rejected=3,.enp_unauthorized=4,
        .enp_auth_failed=5,.enp_replay=6,.tx_mac_fail=2,.tx_sdk_errors=3,.tx_timeouts=4,
        .internal_before=10000,.internal_after_init=8000,
        .peers={{.device_id=2,.availability=1,.session_current=true,.rssi_valid=true,
                 .rssi_dbm=-60,.rssi_us=t-1,.rtt_count=3,.rtt_sum_us=30,
                 .rtt_min_us=8,.rtt_max_us=12,.rtt_last_us=t-1}}};
    telemetry_copy=true;
    unsigned seen=0;
    for(unsigned g=1;g<=11;++g) {
        uint16_t cursor=0;
        while(cursor!=UINT16_MAX) {
            assert(hc_enp_diagnostics_read(g,cursor,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
            assert(length<=166 && page[0]==g && value(page,length,2,2)==cursor && page[22]);
            size_t pos=23;
            for(unsigned j=0;j<page[22];++j,++seen) {
                unsigned id=(unsigned)value(page,length,pos,2),width=page[pos+4];
                unsigned q=(unsigned)value(page,length,pos+2,2);
                assert(seen<sizeof(diag_expected)/sizeof(diag_expected[0]));
                assert(id==diag_expected[seen].id);
                const bool absent=id==0x0601 || (id>=0x0a0e&&id<=0x0a10) ||
                    (id>=0x0a47&&id<=0x0a69);
                if(absent) assert(!width && !q);
                else assert(width==diag_expected[seen].width &&
                    (q&(ENP_QUALITY_AVAILABLE|ENP_QUALITY_VALID))==3);
                if(id==0x0602) assert(value(page,length,pos+21,4)==30000);
                if(id==0x0603) assert(value(page,length,pos+21,8)==10);
                if(id==0x0720) assert(value(page,length,pos+21,4)==123);
                if(id==0x0731 || id==0x0732) assert(q&ENP_QUALITY_HISTORICAL);
                if(id==0x0a07) assert(value(page,length,pos+21,8)==9);
                if(id==0x0a0a) assert(value(page,length,pos+21,8)==3);
                if(id==0x0a0b) assert(value(page,length,pos+21,8)==7);
                if(id==0x0a13) assert(value(page,length,pos+21,4)==2000);
                if(id==0x0a41) assert(value(page,length,pos+21,1)==(uint8_t)-60 &&
                    value(page,length,pos+13,8)==t-1);
                if(id==0x0a44) assert(value(page,length,pos+21,8)==10);
                if(id==0x0103) assert(value(page,length,pos+21,4)==12345);
                if(id==0x0505) assert(q&ENP_QUALITY_HISTORICAL);
                if(id==0x090b) assert(value(page,length,pos+21,4)==0);
                if(id==0x0911) assert(value(page,length,pos+21,4)==(uint32_t)-5);
                if(id==0x0b02) assert(value(page,length,pos+21,4)==7);
                pos+=21+width;
            }
            assert(pos==length);
            cursor=(uint16_t)value(page,length,4,2);
        }
    }
    assert(seen==sizeof(diag_expected)/sizeof(diag_expected[0]) && seen==281);
    system_copy=false;
    assert(hc_enp_diagnostics_read(1,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK && !page[27]);
    assert(hc_enp_diagnostics_read(1,15,t,page,sizeof(page),&length)==ENP_RESPONSE_OK);
    assert(page[27]==1 && (value(page,length,25,2)&ENP_QUALITY_CONFIGURED) &&
           page[49]==0); /* configured core remains; runtime priority N/A */
    assert(hc_enp_diagnostics_read(1,71,t,page,sizeof(page),&length)==ENP_RESPONSE_INVALID_ARGUMENT);
    system_copy=true;
    control_copy=false; telemetry_copy=false; safety_copy=false; system_copy=false;
    assert(hc_enp_diagnostics_read(11,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK && page[22]==6);
    for(unsigned i=0;i<6;++i) assert(!page[27+21*i]);
    control_copy=telemetry_copy=safety_copy=system_copy=true;
    assert(hc_enp_diagnostics_read(9,16,t,page,48,&length)==ENP_RESPONSE_OK &&
           length==48 && page[22]==1 && value(page,length,4,2)==17);
    /* Same active job, real count/time deltas; no Monitor required. */
    clock_us=(int64_t)t+1000000; state_render.timestamp_us=clock_us;
    state_render.completed=60;
    system_copy=false;
    assert(hc_enp_diagnostics_read(6,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           page[27]==4 && value(page,length,44,4)==30000);
    state_render.requested_revision++;
    assert(hc_enp_diagnostics_read(6,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK && !page[27]);
    state_render.scheduling_active=false;
    assert(hc_enp_diagnostics_read(6,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           !page[27] && !page[48]);
    system_copy=true;
    telemetry_state.current.latest_attempt.raw_valid=false;
    assert(hc_enp_diagnostics_read(7,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           !page[27] && (value(page,length,25,2)&ENP_QUALITY_AVAILABLE));
    comm_state.peers[0].rtt_count=0; comm_state.peers[0].rssi_valid=false;
    assert(hc_enp_diagnostics_read(10,21,t,page,sizeof(page),&length)==ENP_RESPONSE_OK &&
           !page[27]); /* peer 1 RSSI absent */
    comm_copy=false;
    assert(hc_enp_diagnostics_read(10,0,t,page,sizeof(page),&length)==ENP_RESPONSE_OK && !page[27]);
    comm_copy=true;
    clock_us=(int64_t)t;
}
static unsigned rng=1;
void esp_fill_random(void *p,size_t n) { memset(p,(int)rng++,n); }

int main(void)
{
    hc_enp_session_t lamp={0}; enp_auth_t client={0};
    assert(hc_enp_session_init(&lamp));
    assert(enp_auth_init(&client)==ENP_OK);
    hc_provisioning_t cfg={.device_id=1,.mac={2,0,0,0,0,1},
        .physical_count=1,.logical_count=1,
        .physical={{.mac={2,0,0,0,0,2}}},
        .logical={{.id=2,.key={3}}}};
    hc_catalogue_t cat={.ready=true,.summary={7}};
    for(unsigned i=0;i<7;++i) { cat.summary[1+13*i]=i+1; cat.summary[2+13*i]=1; }
    cfg.logical[0].permissions=HC_PERMISSION_READ;
    hc_enp_ingress_t ingress;
    hc_espnow_rx_t rx={.source={2,0,0,0,0,2},.destination={2,0,0,0,0,1},
        .received_us=100};
    enp_header_t h={.major=ENP_MAJOR,.minor=ENP_MINOR,.type=ENP_HELLO,
        .source_id=2,.destination_id=1,.source_boot=7};
    uint8_t body[37]={ENP_HELLO_INIT,9};
    assert(enp_write_uint(body,sizeof(body),33,2,250));
    assert(enp_write_uint(body,sizeof(body),35,2,250));
    size_t n,written;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),
        rx.data,sizeof(rx.data),&n)==ENP_OK);
    rx.length=n;
    uint8_t reply[250], first[250];
    rx.source[5]=3;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,101,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED && !written);
    assert(lamp.metrics.unauthorized==1);
    rx.source[5]=2;
    rx.rssi_valid=true; rx.rssi_dbm=-60;
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,102,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED && !written);
    assert(!lamp.pending[0].deadline_us && lamp.metrics.auth_failed==1 &&
           !lamp.metrics.signals[0].valid);
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,103,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==97 && lamp.metrics.signals[0].valid &&
           lamp.metrics.signals[0].dbm==-60 && lamp.metrics.signals[0].received_us==100);
    enp_packet_view_t view;
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
    assert(view.header.source_boot==lamp.boot_id && view.header.destination_boot==7 &&
        view.body[0]==ENP_HELLO_CHALLENGE && !memcmp(view.body+1,body+1,16));
    memcpy(first,reply,written);
    for(unsigned i=0;i<2;++i) {
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,104+i,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
        assert(written==97 && !memcmp(first,reply,written));
    }
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,106,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED && !written);
    rx.received_us=2100000;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100001,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==97 && memcmp(first,reply,written));
    h.destination_boot=lamp.boot_id+1;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),
        rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100002,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED && !written);
    /* Complete current pending exchange, then exercise duplicate, sequence,
     * replacement, expiry, new boot, and READ permission paths. */
    h.destination_boot=lamp.boot_id;
    body[0]=ENP_HELLO_CONFIRM;
    memcpy(body+17,lamp.pending[0].responder,16);
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),
        rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100003,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    assert(!lamp.peers[0].established);
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100004,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==189 && lamp.peers[0].established && !lamp.pending[0].deadline_us);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
    assert(view.body[0]==ENP_HELLO_READY && view.body_length==129 &&
        !memcmp(view.body+37,cat.summary,92));
    memcpy(first,reply,written);
    uint8_t confirm[250]; size_t confirm_n=n; memcpy(confirm,rx.data,n);
    lamp.peers[0].command_watermark=43;
    lamp.peers[0].tx_sequence=11;
    uint8_t hb[29]={0};
    memcpy(hb,lamp.peers[0].responder,16); hb[16]=ENP_HEARTBEAT_PROBE; hb[17]=1;
    h.type=ENP_HEARTBEAT; h.sequence=5;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100005,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(!written && ingress.peer_index==0 && ingress.view.header.sequence==5 &&
        lamp.peers[0].rx_sequence==5 && lamp.peers[0].last_exchange_us==2100004);
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100006,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    h.sequence=4;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100007,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    h.sequence=6; hb[0]^=1;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100008,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    hb[0]^=1; h.source_boot=8;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100009,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    assert(lamp.peers[0].rx_sequence==5);
    memcpy(rx.data,confirm,confirm_n); rx.length=confirm_n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100010,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==189 && !memcmp(reply,first,written) &&
        lamp.peers[0].rx_sequence==5 && lamp.peers[0].tx_sequence==11 &&
        lamp.peers[0].command_watermark==43 && lamp.peers[0].last_exchange_us==2100004);
    h.type=ENP_HELLO; h.sequence=0; h.source_boot=7;
    body[0]=ENP_HELLO_INIT; body[1]=10; memset(body+17,0,16);
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100011,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(lamp.peers[0].rx_sequence==5 && lamp.peers[0].command_watermark==43);
    body[0]=ENP_HELLO_CONFIRM; memcpy(body+17,lamp.pending[0].responder,16);
    body[17]^=1;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100012,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    body[17]^=1;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,2100013,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(lamp.peers[0].rx_sequence==0 && lamp.peers[0].tx_sequence==0 && lamp.peers[0].command_watermark==43);
    assert(!hc_enp_session_current(&lamp.peers[0],2100013+HC_SESSION_RETENTION_US));
    rx.received_us=2100013+HC_SESSION_RETENTION_US;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,rx.received_us,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    assert(lamp.peers[0].command_watermark==43);
    /* Fresh handshake proving a different boot, no READ: empty summary. */
    h.source_boot=9; cfg.logical[0].permissions=0;
    body[0]=ENP_HELLO_INIT; body[1]=11; memset(body+17,0,16);
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,rx.received_us+1,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(lamp.peers[0].source_boot==7 && lamp.peers[0].command_watermark==43);
    body[0]=ENP_HELLO_CONFIRM; memcpy(body+17,lamp.pending[0].responder,16);
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,rx.received_us+2,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==98 && lamp.peers[0].source_boot==9 && lamp.peers[0].command_watermark==0);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK && view.body[37]==0);
    /* Authenticated heartbeat: responder reply, correlation, local RTT,
     * passive silence, availability thresholds, sequence exhaustion. */
    hc_enp_peer_session_t *peer=&lamp.peers[0];
    const uint64_t t=rx.received_us+3;
    assert(hc_enp_session_availability(peer,t)==HC_PEER_ONLINE);
    assert(hc_enp_session_availability(peer,peer->last_exchange_us+HC_PEER_STALE_US-1)==HC_PEER_ONLINE);
    assert(hc_enp_session_availability(peer,peer->last_exchange_us+HC_PEER_STALE_US)==HC_PEER_STALE);
    assert(hc_enp_session_availability(peer,peer->last_exchange_us+HC_PEER_OFFLINE_US)==HC_PEER_OFFLINE);
    assert(hc_enp_session_current(peer,peer->last_exchange_us+HC_PEER_OFFLINE_US));
    assert(hc_enp_session_probe(&lamp,&cfg,0,t,false,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED && !written);
    memset(hb,0,sizeof(hb)); memcpy(hb,peer->responder,16);
    hb[16]=ENP_HEARTBEAT_PROBE; hb[17]=77;
    h.type=ENP_HEARTBEAT; h.sequence=1;
    rx.received_us=t+100;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,t+110,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_session_heartbeat(&lamp,&cfg,&ingress,t+110,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
    assert(written==89 && peer->last_exchange_us==t+100 && peer->tx_sequence==1);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
    assert(view.header.sequence==1 && view.body[16]==ENP_HEARTBEAT_REPLY && view.body[17]==77 &&
           !memcmp(view.body,peer->initiator,16));
    uint64_t uptime;
    assert(enp_read_uint(view.body,view.body_length,21,8,&uptime) && uptime==t+110);
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,t+111,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    assert(hc_enp_session_probe(&lamp,&cfg,0,t+200,true,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
    assert(peer->probe_pending && peer->probe_query==1 && peer->tx_sequence==2);
    assert(hc_enp_session_probe(&lamp,&cfg,0,t+201,true,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    hb[16]=ENP_HEARTBEAT_REPLY; hb[17]=2; h.sequence=2; rx.received_us=t+300;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,t+310,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_session_heartbeat(&lamp,&cfg,&ingress,t+310,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    assert(peer->probe_pending && !peer->rtt_count && peer->last_exchange_us==t+100);
    hb[17]=1; h.sequence=3; rx.received_us=t+400;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,t+410,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_session_heartbeat(&lamp,&cfg,&ingress,t+410,reply,sizeof(reply),&written)==HC_ENP_RX_HANDLED);
    assert(!written && !peer->probe_pending && peer->rtt_count==1 && peer->rtt_min_us==200 &&
           peer->rtt_max_us==200 && peer->rtt_sum_us==200 && peer->last_exchange_us==t+400);
    assert(hc_enp_session_heartbeat(&lamp,&cfg,&ingress,t+411,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    assert(hc_enp_session_probe(&lamp,&cfg,0,t+200+HC_HEARTBEAT_INTERVAL_US,true,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
    assert(peer->probe_query==2 && peer->probe_pending);
    hb[17]=2; h.sequence=4; rx.received_us=t+200+2*HC_HEARTBEAT_INTERVAL_US;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,rx.received_us,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_session_heartbeat(&lamp,&cfg,&ingress,rx.received_us,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    assert(peer->rtt_count==1 && peer->last_exchange_us==t+400);
    h.sequence=UINT32_MAX;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,hb,sizeof(hb),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,rx.received_us,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);
    peer->tx_sequence=UINT32_MAX-1u; peer->command_watermark=43;
    assert(hc_enp_session_probe(&lamp,&cfg,0,rx.received_us,true,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    assert(!peer->established && peer->command_watermark==43 && !written);
    /* Catalogue read fixture with actual immutable streams and HMAC. The
     * responder's current state is installed directly for service isolation;
     * handshake/replay installation was exercised above. */
    hc_catalogue_identity_t identity={.device_id=1,.device_type=1,.mac={2,0,0,0,0,1},
        .name="HoneyComb",.hardware_revision="",.firmware_version="fixture",
        .mcu="ESP32",.build_id="fixture"};
    assert(hc_catalogue_init(&cat,&identity));
    uint64_t time=rx.received_us+100;
    *peer=(hc_enp_peer_session_t){.established=true,.source_boot=9,.last_exchange_us=time,
        .tx_ceiling=250,.rx_ceiling=250,.initiator={21},.responder={22},.command_watermark=43};
    cfg.logical[0].permissions=HC_PERMISSION_READ;
    h.type=ENP_REQUEST; h.sequence=1; h.source_boot=9; h.destination_boot=lamp.boot_id;
    uint8_t request[36]={0}; memcpy(request,peer->responder,16);
    request[16]=1; request[20]=ENP_GET_SUMMARY;
    rx.received_us=++time;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,23,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
    assert(written==176 && peer->last_exchange_us==time && peer->command_watermark==43);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
    assert(view.header.type==ENP_RESPONSE && view.header.sequence==1 &&
        view.body[20]==ENP_GET_SUMMARY && view.body[21]==ENP_RESPONSE_OK &&
        view.body[16]==1 && !memcmp(view.body+24,cat.summary,92));
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED);

    /* Valid arbitrary-offset max chunk, retry with fresh sequence, mismatch,
     * negotiated lower ceiling, permission denial, not ready, invalid range. */
    request[20]=ENP_GET_CHUNK; request[21]=13; request[16]=2;
    const uint8_t *entry=cat.summary+1+6*13;
    request[23]=7; memcpy(request+24,entry+1,2); memcpy(request+26,entry+9,4);
    assert(enp_write_uint(request,sizeof(request),30,4,17));
    assert(enp_write_uint(request,sizeof(request),34,2,153));
    uint8_t expected[153]; assert(hc_catalogue_chunk(&cat,7,17,153,expected,sizeof(expected)));
    uint64_t last_valid=time;
    for(unsigned scenario=0;scenario<8;++scenario) {
        if(scenario==2) request[26]^=1; /* wrong CRC */
        if(scenario==3) { request[26]^=1; peer->rx_ceiling=189; }
        if(scenario==4) { peer->rx_ceiling=250; cfg.logical[0].permissions=0; }
        if(scenario==5) { cfg.logical[0].permissions=HC_PERMISSION_READ; cat.ready=false; }
        if(scenario==6) { cat.ready=true; assert(enp_write_uint(request,sizeof(request),30,4,10449)); }
        if(scenario==7) { assert(enp_write_uint(request,sizeof(request),34,2,1)); }
        ++h.sequence; rx.received_us=++time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,sizeof(request),
            rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        assert(view.header.type==ENP_RESPONSE && view.header.sequence==h.sequence &&
            view.body[20]==ENP_GET_CHUNK && view.body[16]==2);
        static const uint8_t statuses[]={ENP_RESPONSE_OK,ENP_RESPONSE_OK,ENP_RESPONSE_VERSION_MISMATCH,
            ENP_RESPONSE_INVALID_ARGUMENT,ENP_RESPONSE_UNAUTHORIZED,ENP_RESPONSE_NOT_READY,
            ENP_RESPONSE_INVALID_ARGUMENT,ENP_RESPONSE_OK};
        assert(view.body[21]==statuses[scenario]);
        if(scenario<2) {
            assert(written==250 && !memcmp(view.body+24,request+23,13) &&
                   !memcmp(view.body+37,expected,153));
            last_valid=time;
        } else if(scenario==7) {
            assert(written==98 && !memcmp(view.body+24,request+23,13));
            assert(hc_catalogue_chunk(&cat,7,10449,1,expected,sizeof(expected)) &&
                   view.body[37]==expected[0]);
            last_valid=time;
        } else assert(written==84 && view.body_length==24);
        assert(peer->last_exchange_us==last_valid && peer->command_watermark==43);
    }
    state_tests(time);
    request[20]=ENP_GET_STATE; request[21]=0;
    for(unsigned scenario=0;scenario<4;++scenario) {
        if(scenario==1) cfg.logical[0].permissions=0;
        if(scenario==2) {cfg.logical[0].permissions=HC_PERMISSION_READ; authority_copy=false;}
        if(scenario==3) {authority_copy=true; authority_churn=2;}
        ++h.sequence; rx.received_us=++time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,23,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        static const uint8_t expected_status[]={ENP_RESPONSE_OK,ENP_RESPONSE_UNAUTHORIZED,
            ENP_RESPONSE_NOT_READY,ENP_RESPONSE_BUSY};
        assert(view.body[20]==ENP_GET_STATE && view.body[21]==expected_status[scenario]);
        if(!scenario) {
            assert(written==181 && field(view.body+24,20,2)==23 && view.body[46]==2);
            last_valid=time;
        } else assert(written==84 && view.body_length==24);
        assert(peer->last_exchange_us==last_valid && peer->command_watermark==43);
    }
    authority_churn=0;
    safety_tests(time);
    for(unsigned scenario=0;scenario<5;++scenario) {
        request[20]=scenario==0?ENP_GET_SAFETY:ENP_GET_INCIDENT;
        if(scenario==2) cfg.logical[0].permissions=0;
        if(scenario==3) {cfg.logical[0].permissions=HC_PERMISSION_READ; peer->rx_ceiling=189;}
        if(scenario==4) {peer->rx_ceiling=250; state_authority.incident_revision=1;}
        ++h.sequence; rx.received_us=++time; clock_us=(int64_t)time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,23,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        static const uint8_t status[]={ENP_RESPONSE_OK,ENP_RESPONSE_OK,ENP_RESPONSE_UNAUTHORIZED,
            ENP_RESPONSE_INVALID_ARGUMENT,ENP_RESPONSE_BUSY};
        assert(view.body[20]==request[20] && view.body[21]==status[scenario]);
        if(scenario==0) { assert(written==133); last_valid=time; }
        else if(scenario==1) {
            assert(written==231); for(unsigned i=24;i<171;++i) assert(!view.body[i]);
            last_valid=time;
        } else assert(written==84);
        assert(peer->last_exchange_us==last_valid && peer->command_watermark==43);
    }
    telemetry_tests(time);
    request[20]=ENP_GET_TELEMETRY; request[21]=3;
    request[23]=7; request[24]=0; request[25]=0;
    peer->rx_ceiling=189;
    for(unsigned scenario=0;scenario<5;++scenario) {
        if(scenario==1) request[23]=1;
        if(scenario==2) {request[23]=7; request[24]=18;}
        if(scenario==3) {request[24]=0; cfg.logical[0].permissions=0;}
        if(scenario==4) {cfg.logical[0].permissions=HC_PERMISSION_READ; telemetry_copy=false;}
        ++h.sequence; rx.received_us=++time; clock_us=(int64_t)time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,26,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        static const uint8_t statuses[]={ENP_RESPONSE_OK,ENP_RESPONSE_UNSUPPORTED,
            ENP_RESPONSE_INVALID_ARGUMENT,ENP_RESPONSE_UNAUTHORIZED,ENP_RESPONSE_BUSY};
        assert(view.body[20]==ENP_GET_TELEMETRY && view.body[21]==statuses[scenario]);
        if(!scenario) {
            assert(written<=189 && view.body[24]==7 && view.body[46]>0);
            last_valid=time;
        } else assert(written==84);
        assert(peer->last_exchange_us==last_valid && peer->command_watermark==43);
    }
    diagnostic_tests(time);
    request[20]=ENP_GET_DIAGNOSTICS; request[21]=3;
    request[23]=9; request[24]=0; request[25]=0;
    for(unsigned scenario=0;scenario<3;++scenario) {
        if(scenario==1) cfg.logical[0].permissions=0;
        if(scenario==2) {cfg.logical[0].permissions=HC_PERMISSION_READ;request[23]=9;request[24]=18;}
        ++h.sequence; rx.received_us=++time; clock_us=(int64_t)time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,26,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        static const uint8_t statuses[]={ENP_RESPONSE_OK,ENP_RESPONSE_UNAUTHORIZED,ENP_RESPONSE_INVALID_ARGUMENT};
        assert(view.body[20]==ENP_GET_DIAGNOSTICS && view.body[21]==statuses[scenario]);
        if(!scenario) {assert(written<=189 && view.body[24]==9);last_valid=time;}
        else assert(written==84);
        assert(peer->last_exchange_us==last_valid && peer->command_watermark==43);
    }
    /* Actual authenticated dispatch, ledger and wire-to-owner adapter.
     * FIFO owner itself is exercised by test_control, not this double. */
    static hc_enp_receipts_t ledger;
    cfg.role=HC_ROLE_EXECUTOR; cfg.logical[0].role=HC_ROLE_CONTROLLER;
    cfg.logical[0].permissions=HC_PERMISSION_CONTROL;
    h.type=ENP_COMMAND;
    uint8_t command[52]={0};
    memcpy(command,peer->responder,16);
    const uint8_t widths[]={0,0,4,0,0,2,0,0,8,8,1,4,4,1,0};
    for(unsigned op=2;op<=13;++op) {
        if(op==12) time+=1000000; /* strict 10/source window */
        assert(enp_write_uint(command,sizeof(command),16,4,44+op));
        assert(enp_write_uint(command,sizeof(command),20,2,op));
        assert(enp_write_uint(command,sizeof(command),22,8,7));
        assert(enp_write_uint(command,sizeof(command),30,4,3));
        command[34]=ENP_INTENT_INTERACTIVE; command[35]=widths[op];
        memset(command+36,0,16);
        if(op==8||op==9) {
            assert(enp_write_uint(command,sizeof(command),36,2,1));
            assert(enp_write_uint(command,sizeof(command),38,2,2));
            assert(enp_write_int(command,sizeof(command),40,4,-42));
        } else if(op==5) command[36]=1;
        else if(widths[op]==4) assert(enp_write_int(command,sizeof(command),36,4,-42));
        else if(op==10) command[36]=200;
        else if(op==13) command[36]=1;
        ++h.sequence; rx.received_us=++time;
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,command,36+widths[op],
                               rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_command_request(&ledger,&lamp,&cfg,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(written==83 && enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        assert(view.body[22]==ENP_RECEIPT_ACCEPTED && submits==op-1 &&
               submitted.source==HC_COMMAND_SOURCE_ESPNOW && submitted.device_id==cfg.logical[0].id &&
               submitted.session_id==peer->source_boot && submitted.identifier==44+op &&
               submitted.admission_epoch==7 && submitted.emergency_generation==3 &&
               submitted.timestamp_us==-1 && (unsigned)submitted.operation==op);
        if(op==8||op==9) assert(submitted.args.parameter.animation_id==1 &&
            submitted.args.parameter.parameter_id==2 && submitted.args.parameter.value==-42);
        if(op==2||op==11||op==12) assert(submitted.args.raw==-42);
        if(op==10) assert(submitted.args.raw==200);
    }
    /* Duplicate retry, conflict, denied role/permission, cached refusal,
     * unsupported OTA, reject manual recovery without a permit. */
    for(unsigned scenario=0;scenario<8;++scenario) {
        if(scenario==1) command[36]=0;
        if(scenario>=2) {
            uint32_t id=scenario==4?58:56+scenario-(scenario>=5?1:0);
            assert(enp_write_uint(command,sizeof(command),16,4,id));
            assert(enp_write_uint(command,sizeof(command),20,2,
                   scenario==6?ENP_OTA_START:ENP_POWER_ON));
            command[35]=0;
            command[34]=ENP_INTENT_INTERACTIVE;
            if(scenario==2) cfg.logical[0].permissions=0;
            if(scenario==3) {cfg.logical[0].permissions=HC_PERMISSION_CONTROL; cfg.logical[0].role=HC_ROLE_EXECUTOR;}
            if(scenario==4) cfg.logical[0].role=HC_ROLE_CONTROLLER;
            if(scenario==5) submit_result=HC_COMMAND_RESULT_SAFETY_BLOCKED;
            if(scenario==7) {
                command[34]=ENP_INTENT_MANUAL_RECOVERY;
                memset(command+36,1,16);
                cfg.logical[0].permissions=HC_PERMISSION_CONTROL|HC_PERMISSION_MANUAL_RECOVERY;
            }
        }
        ++h.sequence; rx.received_us=++time;
        const size_t length=36+command[35]+(command[34]==ENP_INTENT_MANUAL_RECOVERY?16:0);
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,command,length,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
        assert(hc_enp_command_request(&ledger,&lamp,&cfg,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
        static const uint8_t want[]={ENP_RECEIPT_ACCEPTED,ENP_RECEIPT_REQUEST_ID_CONFLICT,
            ENP_RECEIPT_UNAUTHORIZED,ENP_RECEIPT_UNAUTHORIZED,ENP_RECEIPT_UNAUTHORIZED,
            ENP_RECEIPT_SAFETY_BLOCKED,ENP_RECEIPT_UNSUPPORTED,ENP_RECEIPT_SAFETY_BLOCKED};
        assert(view.body[22]==want[scenario]);
    }
    assert(submits==13 && ledger.duplicates==2 && ledger.retransmissions==2 &&
           ledger.conflicts==1 && peer->command_watermark==62);
    /* Actual authenticated permit request and command service with owner doubles.
     * Time progresses independently of the synthetic controller's clock. */
    time+=2000000; clock_us=(int64_t)time;
    state_authority=(hc_emergency_state_t){.latched=true,.generation=3,
        .admission_epoch=7,.incident_revision=9,.reason=HC_EMERGENCY_OVERCURRENT,
        .cause_flags=1u<<HC_EMERGENCY_OVERCURRENT};
    safety_state=(hc_safety_snapshot_t){.revision=1,.timestamp_us=clock_us,
        .emergency_latched=true,.emergency_generation=3,.recovery_eligible=true,
        .reason=HC_EMERGENCY_OVERCURRENT,.cause_flags=1u<<HC_EMERGENCY_OVERCURRENT};
    authority_tx=false; submit_result=HC_COMMAND_RESULT_ACCEPTED;
    uint8_t permit_request[39]={0},token[16];
    memcpy(permit_request,peer->responder,16);
    permit_request[20]=ENP_GET_PERMIT; permit_request[21]=16;
    assert(enp_write_uint(permit_request,39,23,4,63));
    assert(enp_write_uint(permit_request,39,27,4,3));
    assert(enp_write_uint(permit_request,39,31,8,7));
    #define EXCHANGE(kind,buf,len) do { \
        h.type=(kind); ++h.sequence; rx.received_us=++time; clock_us=(int64_t)time; \
        safety_state.timestamp_us=clock_us; \
        assert(enp_auth_encode(&client,cfg.logical[0].key,&h,(buf),(len),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n; \
        assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY); \
        assert((((kind)==ENP_REQUEST || (kind)==ENP_SUBSCRIPTION)?hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written): \
            hc_enp_command_request(&ledger,&lamp,&cfg,&ingress,time,reply,sizeof(reply),&written))==HC_ENP_RX_REPLY); \
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK); \
    } while(0)
    #define QUERY(q,id) do { assert(enp_write_uint(permit_request,39,16,4,(q))); \
        assert(enp_write_uint(permit_request,39,23,4,(id))); \
        EXCHANGE(ENP_REQUEST,permit_request,39); } while(0)
    cfg.logical[0].permissions=HC_PERMISSION_CONTROL;
    QUERY(100,63); assert(view.body[21]==ENP_RESPONSE_UNAUTHORIZED);
    cfg.logical[0].permissions|=HC_PERMISSION_MANUAL_RECOVERY;
    QUERY(101,63); assert(view.body[21]==ENP_RESPONSE_OK && written==128);
    memcpy(token,view.body+52,16);
    const uint64_t deadline=peer->permit.deadline_us;
    time+=100000;
    QUERY(101,63); assert(view.body[21]==ENP_RESPONSE_OK &&
        !memcmp(token,view.body+52,16) && peer->permit.deadline_us==deadline &&
        value(view.body,view.body_length,48,4)<5000);
    QUERY(101,64); assert(view.body[21]==ENP_RESPONSE_INVALID_ARGUMENT);
    QUERY(100,63); assert(view.body[21]==ENP_RESPONSE_STALE);
    assert(enp_write_uint(command,52,16,4,63));
    assert(enp_write_uint(command,52,20,2,ENP_POWER_ON));
    command[34]=ENP_INTENT_MANUAL_RECOVERY; command[35]=0;
    memcpy(command+36,token,16);
    EXCHANGE(ENP_COMMAND,command,52);
    assert(view.body[22]==ENP_RECEIPT_ACCEPTED && submits==14 &&
        submitted.recovery_incident_revision==9 && submitted.recovery_permit_deadline_us==deadline);
    EXCHANGE(ENP_COMMAND,command,52);
    assert(view.body[22]==ENP_RECEIPT_ACCEPTED && submits==14);
    QUERY(101,63); assert(view.body[21]==ENP_RESPONSE_STALE);
    QUERY(102,64); assert(view.body[21]==ENP_RESPONSE_OK);
    memcpy(command+36,view.body+52,16); command[36]^=1;
    assert(enp_write_uint(command,52,16,4,64));
    EXCHANGE(ENP_COMMAND,command,52);
    assert(view.body[22]==ENP_RECEIPT_SAFETY_BLOCKED && !peer->permit.deadline_us && submits==14);
    QUERY(103,65); assert(view.body[21]==ENP_RESPONSE_OK);
    time=peer->permit.deadline_us;
    QUERY(103,65); assert(view.body[21]==ENP_RESPONSE_STALE);
    QUERY(104,65); assert(view.body[21]==ENP_RESPONSE_OK);
    ++state_authority.incident_revision;
    QUERY(104,65); assert(view.body[21]==ENP_RESPONSE_STALE);
    QUERY(105,65); assert(view.body[21]==ENP_RESPONSE_OK);
    memcpy(command+36,view.body+52,16);
    assert(enp_write_uint(command,52,16,4,65)); submit_result=HC_COMMAND_RESULT_BUSY;
    EXCHANGE(ENP_COMMAND,command,52);
    assert(view.body[22]==ENP_RECEIPT_BUSY && !peer->permit.deadline_us && submits==15);
    QUERY(105,65); assert(view.body[21]==ENP_RESPONSE_STALE);
    /* Fill remaining per-source quota, then retire a permit without admit(). */
    time+=1000000; submit_result=HC_COMMAND_RESULT_ACCEPTED;
    command[34]=ENP_INTENT_INTERACTIVE;
    for(unsigned id=66;id<76;++id) {
        assert(enp_write_uint(command,52,16,4,id));
        EXCHANGE(ENP_COMMAND,command,36);
        assert(view.body[22]==ENP_RECEIPT_ACCEPTED);
    }
    QUERY(106,76); assert(view.body[21]==ENP_RESPONSE_OK);
    command[34]=ENP_INTENT_MANUAL_RECOVERY;
    memcpy(command+36,view.body+52,16);
    assert(enp_write_uint(command,52,16,4,76));
    EXCHANGE(ENP_COMMAND,command,52);
    assert(view.body[22]==ENP_RECEIPT_RATE_LIMITED && !peer->permit.deadline_us && submits==25);
    QUERY(106,76); assert(view.body[21]==ENP_RESPONSE_STALE);
    QUERY(107,77); assert(view.body[21]==ENP_RESPONSE_OK);
    /* Actual authenticated subscription mutations, independently of command IDs. */
    cfg.logical[0].permissions|=HC_PERMISSION_READ;
    uint8_t subscription[31]={0};
    memcpy(subscription,peer->responder,16);
    subscription[20]=ENP_SUBSCRIPTION_REPLACE;
    assert(enp_write_uint(subscription,31,16,4,200));
    assert(enp_write_uint(subscription,31,21,2,HC_SUB_TELEMETRY|HC_SUB_STATE));
    assert(enp_write_uint(subscription,31,23,4,5000));
    assert(enp_write_uint(subscription,31,27,4,30000));
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[20]==ENP_SUBSCRIPTION_RESULT && view.body[21]==ENP_RESPONSE_OK);
    const uint64_t lease_deadline=peer->subscription.deadline_us;
    time+=1000000;
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_OK && peer->subscription.deadline_us==lease_deadline &&
        value(view.body,view.body_length,30,4)<30000);
    subscription[20]=ENP_SUBSCRIPTION_RENEW;
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_INVALID_ARGUMENT);
    assert(enp_write_uint(subscription,31,16,4,201));
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_OK && peer->subscription.deadline_us>lease_deadline);
    assert(enp_write_uint(subscription,31,16,4,199));
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_STALE);
    uint8_t get_sub[23]={0};
    memcpy(get_sub,peer->responder,16);
    get_sub[20]=ENP_GET_SUBSCRIPTIONS;
    assert(enp_write_uint(get_sub,23,16,4,202));
    EXCHANGE(ENP_REQUEST,get_sub,23);
    assert(view.body[21]==ENP_RESPONSE_OK &&
        value(view.body,view.body_length,24,2)==(HC_SUB_TELEMETRY|HC_SUB_STATE));
    /* Keep the permit and command watermark tests independent of lease time. */
    assert(enp_write_uint(subscription,31,16,4,203));
    subscription[20]=ENP_SUBSCRIPTION_CLEAR;
    memset(subscription+21,0,10);
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_OK && !peer->subscription.mask);
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_OK && !peer->subscription.deadline_us);
    assert(enp_write_uint(subscription,31,16,4,204));
    subscription[20]=ENP_SUBSCRIPTION_REPLACE;
    assert(enp_write_uint(subscription,31,21,2,HC_SUB_SAFETY));
    assert(enp_write_uint(subscription,31,23,4,5000));
    assert(enp_write_uint(subscription,31,27,4,30000));
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_INVALID_ARGUMENT && !peer->subscription.mask);
    peer->rx_ceiling=250;
    assert(enp_write_uint(subscription,31,16,4,205));
    EXCHANGE(ENP_SUBSCRIPTION,subscription,31);
    assert(view.body[21]==ENP_RESPONSE_OK && peer->subscription.mask==HC_SUB_SAFETY);
    /* Existing HELLO install resets the entire per-session permit record.
     * Duplicate CONFIRM must not reset it; verified in the earlier fixture. */
    h.type=ENP_HELLO; h.sequence=0;
    body[0]=ENP_HELLO_INIT; body[1]=99; memset(body+17,0,16);
    rx.received_us=++time;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(peer->permit.deadline_us);
    body[0]=ENP_HELLO_CONFIRM; memcpy(body+17,lamp.pending[0].responder,16);
    rx.received_us=++time;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(!peer->permit.deadline_us && !peer->permit.query_id && peer->command_watermark==76 &&
        !peer->subscription.mask && !peer->subscription.query_id && !peer->subscription.deadline_us);
    /* Ordinary owner drafts consume no sequence. Selecting the later
     * receipt before the earlier heartbeat yields increasing wire sequence. */
    {
    lamp.defer_tx=true;
    const uint32_t seq_before=peer->tx_sequence;
    uint8_t hb[29]={0},ack[23]={0},first_draft[250],second_draft[250];
    size_t first_len,second_len;
    hb[16]=ENP_HEARTBEAT_REPLY;
    assert(enp_write_uint(hb,sizeof(hb),17,4,77));
    assert(enp_write_uint(hb,sizeof(hb),21,8,time));
    assert(enp_write_uint(ack,sizeof(ack),16,4,76));
    assert(enp_write_uint(ack,sizeof(ack),20,2,ENP_POWER_OFF));
    ack[22]=ENP_RECEIPT_RATE_LIMITED;
    assert(hc_enp_session_encode(&lamp,&cfg,0,time,ENP_HEARTBEAT,hb,sizeof(hb),
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(hc_enp_session_encode(&lamp,&cfg,0,time,ENP_COMMAND_ACK,ack,sizeof(ack),
        second_draft,sizeof(second_draft),&second_len)==HC_ENP_RX_REPLY);
    assert(peer->tx_sequence==seq_before);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_AUTH_FAILED);
    assert(hc_enp_session_finalize(&lamp,&cfg,0,time,second_draft,sizeof(second_draft),&second_len)==HC_ENP_RX_REPLY);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,second_draft,second_len,&view)==ENP_OK &&
        view.header.sequence==seq_before+1);
    assert(hc_enp_session_finalize(&lamp,&cfg,0,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_OK &&
        view.header.sequence==seq_before+2);
    assert(hc_enp_session_encode(&lamp,&cfg,0,time,ENP_HEARTBEAT,hb,sizeof(hb),
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    peer->initiator[0]^=1;
    assert(hc_enp_session_finalize(&lamp,&cfg,0,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_IGNORED);
    assert(!first_len && peer->tx_sequence==seq_before+2);
    peer->initiator[0]^=1;
    /* Real push scheduler, selected before final sequence. No lease means
     * no autonomous output. Explicit lease creates bounded event/page work. */
    unsigned selected=99;
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_IGNORED);
    state_authority=(hc_emergency_state_t){0};
    safety_state=(hc_safety_snapshot_t){.revision=1,.timestamp_us=(int64_t)time};
    state_control.valid=false; state_render.valid=false;
    clock_us=(int64_t)time;
    peer->subscription=(hc_enp_subscription_t){.mask=HC_SUB_SAFETY|HC_SUB_STATE|HC_SUB_TELEMETRY|1u,
        .deadline_us=time+30000000,.push={.armed=true,.next_cycle_us=time+5000000}};
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_RECEIPT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY && selected==0);
    assert(hc_enp_session_finalize(&lamp,&cfg,selected,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_OK &&
        view.header.type==ENP_SAFETY_EVENT && view.body[16]==ENP_SAFETY_CURRENT);
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_RECEIPT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_IGNORED);
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(hc_enp_session_finalize(&lamp,&cfg,selected,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_OK &&
        view.header.type==ENP_HEARTBEAT);
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(hc_enp_session_finalize(&lamp,&cfg,selected,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_OK &&
        view.header.type==ENP_STATE_UPDATE);
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_IGNORED);
    /* One periodic cycle, a real operational page before diagnostic pages.
     * Hold owner data coherent; emulate valid application exchanges. */
    time+=5000000; clock_us=(int64_t)time;
    peer->last_exchange_us=time;
    safety_state.timestamp_us=clock_us;
    telemetry_copy=true;
    telemetry_state=(hc_telemetry_snapshot_t){.revision=1,.timestamp_us=clock_us,.release_us=0};
    unsigned telem_pages=0,diag_pages=0;
    for (unsigned step=0;step<40;++step) {
        hc_enp_rx_result_t r=hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
            first_draft,sizeof(first_draft),&first_len);
        if (r==HC_ENP_RX_IGNORED) break;
        assert(r==HC_ENP_RX_REPLY && selected==0);
        assert(hc_enp_session_finalize(&lamp,&cfg,selected,time,first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_REPLY);
        assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,first_draft,first_len,&view)==ENP_OK);
        if (view.header.type==ENP_TELEMETRY) { assert(!diag_pages); ++telem_pages; }
        if (view.header.type==ENP_DIAGNOSTICS) ++diag_pages;
    }
    assert(telem_pages && diag_pages && !peer->subscription.push.telemetry_pending &&
        !peer->subscription.push.diagnostic_pending);
    time=peer->subscription.deadline_us; clock_us=(int64_t)time;
    peer->last_exchange_us=time;
    assert(hc_enp_push_prepare(&lamp,&cfg,time,HC_TX_CLASS_COUNT,&selected,
        first_draft,sizeof(first_draft),&first_len)==HC_ENP_RX_IGNORED);
    }
    #undef QUERY
    #undef EXCHANGE
    enp_auth_deinit(&client); hc_enp_session_deinit(&lamp);
    assert(!lamp.boot_id && !lamp.auth.ready);
    return 0;
}
"""

def main():
    with tempfile.TemporaryDirectory() as folder:
        tmp=Path(folder)
        (tmp/"esp_err.h").write_text("#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_NOT_FOUND 0x105\n")
        (tmp/"esp_timer.h").write_text("#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n")
        (tmp/"esp_random.h").write_text("#pragma once\n#include <stddef.h>\nvoid esp_fill_random(void*,size_t);\n")
        (tmp/"freertos").mkdir()
        (tmp/"freertos/FreeRTOS.h").write_text(
            "#pragma once\n#include <stdint.h>\n"
            "#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 160\n#define configNUMBER_OF_CORES 2\n"
            "#define configTICK_RATE_HZ 100\n#define configMAX_PRIORITIES 25\n"
            "typedef uint32_t StackType_t;\ntypedef unsigned UBaseType_t;\n")
        (tmp/"freertos/task.h").write_text("#pragma once\ntypedef enum { eRunning } eTaskState;\ntypedef void *TaskHandle_t;\n")
        widths = {"bool":1,"u8":1,"i8":1,"u16":2,"i16":2,"u32":4,"i32":4,"u64":8,"i64":8}
        with (ROOT/"docs/registers/ENP_Metric_Register.csv").open(newline="", encoding="utf-8") as stream:
            rows = [r for r in csv.DictReader(stream)
                    if r["Catalogue"]=="diagnostic"]
        rows.sort(key=lambda r:int(r["Metric ID"],0))
        (tmp/"diag_expected.h").write_text("static const struct { unsigned id, width; } diag_expected[]={\n"
            + "".join("{"+r["Metric ID"]+","+str(widths[r["Type"]])+"},\n" for r in rows)+"};\n")
        (tmp/"fixture.c").write_text(FIXTURE)
        src=ROOT/"main/communication"
        subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-O1","-g",
                        "-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",
                        "-I",str(tmp),"-I",str(src),"-I",str(ROOT/"main/animations"),
                        "-I",str(ROOT/"main/core"),"-I",str(ROOT/"main/config"),"-I",str(ROOT/"main/telemetry"),"-I",str(ROOT/"main/render"),
                        str(src/"enp_codec.c"),str(src/"enp_auth.c"),
                        str(src/"hc_enp_catalogue.c"),str(src/"hc_enp_read.c"),str(src/"hc_enp_push.c"),str(src/"hc_enp_state.c"),str(src/"hc_enp_safety.c"),str(src/"hc_enp_metrics.c"),str(src/"hc_enp_diagnostics.c"),
                        str(src/"hc_enp_session.c"),str(src/"hc_enp_receipts.c"),str(src/"hc_enp_command.c"),str(ROOT/"main/render/hc_render_schedule.c"),str(tmp/"fixture.c"),"-lmbedcrypto",
                        "-o",str(tmp/"test")],check=True)
        subprocess.run([str(tmp/"test")],check=True)
    print("PASS: authenticated responder INIT/CHALLENGE/CONFIRM/READY, MAC/key binding, duplicate/lifetime bounds, replay, same-boot watermark, READ gating, heartbeat correlation/RTT, passive silence and availability")
    print("PASS: authenticated catalogue summary/chunk, retry, CRC/version and range/ceiling/permission rejection, liveness isolation")
    print("PASS: real GET_STATE serializer and authenticated dispatch with owner doubles, canonical validity, confirmed history, authority transition retry, permission and errors")
    print("PASS: safety/incident wire fields, absent record, retained trip, clear timestamp, authority-only, busy and authenticated read responses")
    print("PASS: operational telemetry mapping, page bounds/cursors, signed values, source freshness, sensor failures, N/A, PSU/energy validity and authenticated responses")
    print("PASS: all 281 diagnostic register IDs/native widths, owner validity, FPS windows, sensor history, radio/RSSI/RTT and unimplemented metrics N/A, permission and ceilings")
    print("PASS: authenticated command dispatch, all 12 operation mappings, exact duplicate/conflict, roles, refusal, permit retry/expiry/revision/retirement and reconnect")
    print("NOT RUN: target RNG, actual ESP-NOW, initiator, real Registry projection or physical command execution")


if __name__ == "__main__":
    main()
