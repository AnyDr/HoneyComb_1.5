#include "hc_enp_push.h"
#include "hc_enp_state.h"
#include "hc_enp_safety.h"
#include "hc_enp_diagnostics.h"
#include "hc_enp_metrics.h"
#include <string.h>

#define DIAGNOSTIC_MASK 0x07ffu
#define CYCLE_US ((uint64_t)HC_SUB_PERIOD_MS*1000u)
_Static_assert(ENP_STATE_SIZE>=81 && ENP_SAFETY_SIZE==49,"Push semantic ranges");
static uint8_t rr[HC_TX_CLASS_COUNT];

static bool active(const hc_enp_session_t *s,const hc_provisioning_t *c,
                   unsigned i,uint64_t now,uint16_t mask)
{
    const hc_enp_peer_session_t *p=&s->peers[i];
    return (c->logical[i].permissions&HC_PERMISSION_READ) &&
        p->subscription.push.armed && (p->subscription.mask&mask) &&
        p->subscription.deadline_us>now && hc_enp_session_current(p,now) &&
        hc_enp_session_availability(p,now)!=HC_PEER_OFFLINE;
}

static void tick(hc_enp_subscription_t *s,uint64_t now)
{
    hc_enp_push_state_t *p=&s->push;
    if (now<p->next_cycle_us) return;
    /* Supersede incomplete old cycles. Preserve the nominal period grid,
     * never enqueue missed cycles. Rotate first diagnostic group each cycle. */
    const uint64_t step=CYCLE_US-(now-p->next_cycle_us)%CYCLE_US;
    p->next_cycle_us=now>UINT64_MAX-step?UINT64_MAX:now+step;
    p->telemetry_cursor=0;
    p->telemetry_pending=!!(s->mask&HC_SUB_TELEMETRY);
    p->diagnostic_cursor=0;
    p->diagnostic_pending=s->mask&DIAGNOSTIC_MASK;
    p->diagnostic_group=p->diagnostic_start;
    p->diagnostic_start=(uint8_t)((p->diagnostic_start+1u)%11u);
}

static hc_enp_rx_result_t encode(hc_enp_session_t *s,const hc_provisioning_t *c,
    uint64_t now,hc_tx_priority_t priority,unsigned i,uint8_t type,
    uint8_t *body,size_t length,unsigned *selected,uint8_t *packet,size_t capacity,size_t *written)
{
    const hc_enp_rx_result_t result=hc_enp_session_encode(s,c,i,now,type,
        body,length,packet,capacity,written);
    if (result==HC_ENP_RX_REPLY) {
        *selected=i;
        rr[priority]=(uint8_t)((i+1u)%c->logical_count);
    }
    return result;
}

hc_enp_rx_result_t hc_enp_push_prepare(hc_enp_session_t *s,
    const hc_provisioning_t *c,uint64_t now,hc_tx_priority_t limit,
    unsigned *selected,uint8_t *packet,size_t capacity,size_t *written)
{
    if (!written || !selected) return HC_ENP_RX_ERROR;
    *written=0;
    if (!s || !c || !packet || c->logical_count>HC_PROVISION_MAX_PEERS)
        return HC_ENP_RX_ERROR;
    const unsigned n=c->logical_count;
    if (!n || !s->auth.ready) return HC_ENP_RX_IGNORED;
    bool interested_safety=false,interested_state=false;
    for (unsigned i=0;i<n;++i) {
        if (!active(s,c,i,now,HC_SUB_MASK)) continue;
        tick(&s->peers[i].subscription,now);
        interested_safety|=active(s,c,i,now,HC_SUB_SAFETY);
        interested_state|=active(s,c,i,now,HC_SUB_STATE);
    }
    uint8_t body[ENP_BODY_MAX]={0};
    /* Current semantic Safety fields and retained incident revision are
     * independent of UART. One current copy, at most one incident copy. */
    if (limit>HC_TX_SAFETY && interested_safety) {
        uint8_t current[ENP_SAFETY_SIZE];
        if (hc_enp_safety_read(now,current,sizeof(current))==ENP_RESPONSE_OK) {
            uint64_t revision;
            if (!enp_read_uint(current,sizeof(current),24,8,&revision)) return HC_ENP_RX_ERROR;
            bool attempted_incident=false;
            for (unsigned j=0;j<n;++j) {
                const unsigned i=(rr[HC_TX_SAFETY]+j)%n;
                if (!active(s,c,i,now,HC_SUB_SAFETY)) continue;
                hc_enp_push_state_t *p=&s->peers[i].subscription.push;
                /* Latest incident takes one opportunity, current Safety
                 * follows independently. BUSY cannot block other classes. */
                if (revision && revision!=p->incident_revision && !attempted_incident) {
                    attempted_incident=true;
                    if (hc_enp_incident_read(now,body+17,sizeof(body)-17)==ENP_RESPONSE_OK) {
                        uint64_t actual;
                        if (!enp_read_uint(body+17,ENP_INCIDENT_SIZE,4,8,&actual)) return HC_ENP_RX_ERROR;
                        if (actual && actual!=p->incident_revision) {
                            body[16]=ENP_SAFETY_INCIDENT;
                            const hc_enp_rx_result_t r=encode(s,c,now,HC_TX_SAFETY,i,
                                ENP_SAFETY_EVENT,body,17+ENP_INCIDENT_SIZE,selected,packet,capacity,written);
                            if (r==HC_ENP_RX_REPLY) p->incident_revision=actual;
                            if (r!=HC_ENP_RX_IGNORED) return r;
                        }
                    }
                }
                if (!p->safety_seen || memcmp(current+12,p->safety_signature,sizeof(p->safety_signature))) {
                    body[16]=ENP_SAFETY_CURRENT;
                    memcpy(body+17,current,sizeof(current));
                    const hc_enp_rx_result_t r=encode(s,c,now,HC_TX_SAFETY,i,ENP_SAFETY_EVENT,
                        body,17+sizeof(current),selected,packet,capacity,written);
                    if (r==HC_ENP_RX_REPLY) {
                        memcpy(p->safety_signature,current+12,sizeof(p->safety_signature));
                        p->safety_seen=true;
                    }
                    if (r!=HC_ENP_RX_IGNORED) return r;
                }
            }
        }
    }
    if (limit>HC_TX_STATE) {
        /* A due heartbeat wins within state class, but cannot create a
         * lease; a peer must explicitly subscribe and remain current. */
        for (unsigned j=0;j<n;++j) {
            const unsigned i=(rr[HC_TX_STATE]+j)%n;
            if (!active(s,c,i,now,HC_SUB_MASK)) continue;
            const hc_enp_rx_result_t r=hc_enp_session_probe(s,c,i,now,true,packet,capacity,written);
            if (r==HC_ENP_RX_REPLY) { *selected=i; rr[HC_TX_STATE]=(uint8_t)((i+1u)%n); }
            if (r!=HC_ENP_RX_IGNORED) return r;
        }
        if (interested_state &&
            hc_enp_state_read(now,body+16,sizeof(body)-16)==ENP_RESPONSE_OK) {
            /* Exclude record timestamps, Control sample revision and
             * per-frame completion ID/time; include desired/confirmed tuples,
             * validity, power, faults, epoch and generation. */
            for (unsigned j=0;j<n;++j) {
                const unsigned i=(rr[HC_TX_STATE]+j)%n;
                if (!active(s,c,i,now,HC_SUB_STATE)) continue;
                hc_enp_push_state_t *p=&s->peers[i].subscription.push;
                if (!p->state_seen || memcmp(body+36,p->state_signature,sizeof(p->state_signature))) {
                    const hc_enp_rx_result_t r=encode(s,c,now,HC_TX_STATE,i,ENP_STATE_UPDATE,
                        body,16+ENP_STATE_SIZE,selected,packet,capacity,written);
                    if (r==HC_ENP_RX_REPLY) {
                        memcpy(p->state_signature,body+36,sizeof(p->state_signature));
                        p->state_seen=true;
                    }
                    if (r!=HC_ENP_RX_IGNORED) return r;
                }
            }
        }
    }
    /* Periodic pages only at the actual send opportunity, not serialized
     * into a queue. One page total; failed/skipped pages are not replayed. */
    for (hc_tx_priority_t priority=HC_TX_TELEMETRY;priority<=HC_TX_DIAGNOSTICS && priority<limit;++priority) {
        for (unsigned j=0;j<n;++j) {
            const unsigned i=(rr[priority]+j)%n;
            const bool telemetry=priority==HC_TX_TELEMETRY;
            if (!active(s,c,i,now,telemetry?HC_SUB_TELEMETRY:DIAGNOSTIC_MASK)) continue;
            hc_enp_peer_session_t *peer=&s->peers[i];
            hc_enp_push_state_t *p=&peer->subscription.push;
            if (telemetry?!p->telemetry_pending:!p->diagnostic_pending) continue;
            uint8_t group=7;
            if (!telemetry) {
                for (unsigned g=0;g<11;++g) {
                    const unsigned bit=(p->diagnostic_group+g)%11u;
                    if (p->diagnostic_pending&(1u<<bit)) {
                        group=(uint8_t)(bit+1u);
                        p->diagnostic_group=(uint8_t)bit;
                        break;
                    }
                }
            }
            const size_t ceiling=peer->rx_ceiling<ENP_STANDARD_MAX?peer->rx_ceiling:ENP_STANDARD_MAX;
            const size_t overhead=ENP_HEADER_SIZE+ENP_TAG_SIZE+ENP_TOKEN_SIZE;
            if (ceiling<=overhead) continue;
            const size_t available=ceiling-overhead;
            size_t length=0;
            const enp_response_status_t status=telemetry?
                hc_enp_telemetry_read(group,p->telemetry_cursor,now,body+16,available,&length):
                hc_enp_diagnostics_read(group,p->diagnostic_cursor,now,body+16,available,&length);
            if (status!=ENP_RESPONSE_OK) continue;
            uint64_t next;
            if (!enp_read_uint(body+16,length,4,2,&next)) return HC_ENP_RX_ERROR;
            const hc_enp_rx_result_t r=encode(s,c,now,priority,i,
                telemetry?ENP_TELEMETRY:ENP_DIAGNOSTICS,body,16+length,selected,packet,capacity,written);
            if (r==HC_ENP_RX_REPLY) {
                if (telemetry) {
                    p->telemetry_pending=next!=UINT16_MAX;
                    p->telemetry_cursor=p->telemetry_pending?(uint16_t)next:0;
                } else if (next==UINT16_MAX) {
                    p->diagnostic_pending&=(uint16_t)~(1u<<(group-1u));
                    p->diagnostic_cursor=0;
                    p->diagnostic_group=(uint8_t)(group%11u);
                } else p->diagnostic_cursor=(uint16_t)next;
            }
            if (r!=HC_ENP_RX_IGNORED) return r;
        }
    }
    return HC_ENP_RX_IGNORED;
}
