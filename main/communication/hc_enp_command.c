#include "hc_enp_command.h"
#include "hc_commands.h"
#include "hc_control_policy.h"
#include <string.h>

_Static_assert((int)HC_RECEIPT_SOURCE_MAX==(int)HC_PROVISION_MAX_PEERS,"Receipt peer slots");

typedef struct {
    hc_enp_session_t *session;
    const hc_provisioning_t *config;
    unsigned index;
    uint64_t now_us;
} admission_t;

static enp_receipt_t receipt_for(hc_command_result_t result)
{
    switch(result) {
    case HC_COMMAND_RESULT_ACCEPTED: return ENP_RECEIPT_ACCEPTED;
    case HC_COMMAND_RESULT_BUSY: return ENP_RECEIPT_BUSY;
    case HC_COMMAND_RESULT_NOT_READY: return ENP_RECEIPT_NOT_READY;
    case HC_COMMAND_RESULT_INVALID_ARGUMENT: return ENP_RECEIPT_INVALID_ARGUMENT;
    case HC_COMMAND_RESULT_INVALID_STATE: return ENP_RECEIPT_INVALID_STATE;
    case HC_COMMAND_RESULT_UNSUPPORTED: return ENP_RECEIPT_UNSUPPORTED;
    case HC_COMMAND_RESULT_EXPIRED: return ENP_RECEIPT_EXPIRED;
    case HC_COMMAND_RESULT_SAFETY_BLOCKED: return ENP_RECEIPT_SAFETY_BLOCKED;
    case HC_COMMAND_RESULT_FAULT_BLOCKED: return ENP_RECEIPT_FAULT_BLOCKED;
    default: return ENP_RECEIPT_UNKNOWN;
    }
}

static enp_receipt_t admit(void *context,const enp_packet_view_t *view)
{
    const admission_t *a=context;
    const hc_logical_peer_t *peer=&a->config->logical[a->index];
    if (a->config->role!=HC_ROLE_EXECUTOR || peer->role!=HC_ROLE_CONTROLLER ||
        !(peer->permissions&HC_PERMISSION_CONTROL)) {
        if (a->session->metrics.unauthorized!=UINT64_MAX) ++a->session->metrics.unauthorized;
        return ENP_RECEIPT_UNAUTHORIZED;
    }
    const uint8_t *p=view->body;
    const size_t n=view->body_length;
    uint64_t id,op,epoch,generation;
    if (!enp_read_uint(p,n,16,4,&id) || !enp_read_uint(p,n,20,2,&op) ||
        !enp_read_uint(p,n,22,8,&epoch) || !enp_read_uint(p,n,30,4,&generation))
        return ENP_RECEIPT_INVALID_ARGUMENT;
    /* A wire intent alone is not recovery qualification. */
    uint64_t recovery_revision=0,recovery_deadline=0;
    if (p[34]==ENP_INTENT_MANUAL_RECOVERY) {
        if (!(peer->permissions&HC_PERMISSION_MANUAL_RECOVERY)) {
            if (a->session->metrics.unauthorized!=UINT64_MAX) ++a->session->metrics.unauthorized;
            return ENP_RECEIPT_UNAUTHORIZED;
        }
        hc_enp_permit_t *permit=&a->session->peers[a->index].permit;
        if (permit->status!=ENP_RESPONSE_OK || !permit->deadline_us ||
            permit->request_id!=id || permit->generation!=generation ||
            permit->epoch!=epoch || memcmp(p+36,permit->token,ENP_TOKEN_SIZE))
            return ENP_RECEIPT_SAFETY_BLOCKED;
        if (a->now_us>=permit->deadline_us) return ENP_RECEIPT_EXPIRED;
        recovery_revision=permit->incident_revision;
        recovery_deadline=permit->deadline_us;
        /* Single Communication owner. Consume before the synchronous FIFO
         * adapter even if authority/readiness/queue later rejects the command. */
        permit->deadline_us=0;
        permit->status=ENP_RESPONSE_STALE;
    }
    hc_command_t c={
        .source=HC_COMMAND_SOURCE_ESPNOW,.device_id=peer->id,
        .session_id=view->header.source_boot,.identifier=(uint32_t)id,
        .origin=p[34]==ENP_INTENT_AUTOMATION?HC_COMMAND_ORIGIN_AUTOMATION:HC_COMMAND_ORIGIN_MANUAL,
        .timestamp_us=-1,.emergency_generation=(uint32_t)generation,.admission_epoch=epoch,
        .recovery_incident_revision=recovery_revision,.recovery_permit_deadline_us=recovery_deadline
    };
    int64_t delta;
    uint64_t animation,parameter;
    /* Explicit wire-to-owner mapping. Never cast wire operation to native
     * enum or copy a wire struct. Descriptor validation remains Control's. */
    switch(op) {
    case ENP_POWER_ON: c.operation=HC_COMMAND_OP_POWER_ON; break;
    case ENP_POWER_OFF: c.operation=HC_COMMAND_OP_POWER_OFF; break;
    case ENP_NEXT_ANIMATION: c.operation=HC_COMMAND_OP_NEXT_ANIMATION; break;
    case ENP_PREVIOUS_ANIMATION: c.operation=HC_COMMAND_OP_PREVIOUS_ANIMATION; break;
    case ENP_ADJUST_BRIGHTNESS:
    case ENP_STEP_BRIGHTNESS:
    case ENP_ADJUST_PRIMARY_PARAMETER:
        if (!enp_read_int(p,n,36,4,&delta)) return ENP_RECEIPT_INVALID_ARGUMENT;
        c.operation=op==ENP_ADJUST_BRIGHTNESS?HC_COMMAND_OP_ADJUST_BRIGHTNESS:
                    op==ENP_STEP_BRIGHTNESS?HC_COMMAND_OP_STEP_BRIGHTNESS:
                    HC_COMMAND_OP_ADJUST_PRIMARY_PARAMETER;
        c.args.raw=(int32_t)delta;
        break;
    case ENP_SET_BRIGHTNESS:
        c.operation=HC_COMMAND_OP_SET_BRIGHTNESS; c.args.raw=p[36]; break;
    case ENP_SELECT_ANIMATION:
        if (!enp_read_uint(p,n,36,2,&animation)) return ENP_RECEIPT_INVALID_ARGUMENT;
        c.operation=HC_COMMAND_OP_SELECT_ANIMATION; c.args.animation_id=(uint16_t)animation;
        break;
    case ENP_ADJUST_ANIMATION_PARAMETER:
    case ENP_SET_ANIMATION_PARAMETER:
        if (!enp_read_uint(p,n,36,2,&animation) || !enp_read_uint(p,n,38,2,&parameter) ||
            !enp_read_int(p,n,40,4,&delta)) return ENP_RECEIPT_INVALID_ARGUMENT;
        c.operation=op==ENP_ADJUST_ANIMATION_PARAMETER?HC_COMMAND_OP_ADJUST_ANIMATION_PARAMETER:
                    HC_COMMAND_OP_SET_ANIMATION_PARAMETER;
        c.args.parameter.animation_id=(uint16_t)animation;
        c.args.parameter.parameter_id=(uint16_t)parameter;
        c.args.parameter.value=(int32_t)delta;
        break;
    case ENP_SET_PRIMARY_PARAMETER_LIMIT:
        c.operation=HC_COMMAND_OP_SET_PRIMARY_PARAMETER_LIMIT;
        c.args.limit=p[36]==0?HC_COMMAND_LIMIT_MIN:HC_COMMAND_LIMIT_MAX;
        break;
    default: return ENP_RECEIPT_UNSUPPORTED;
    }
    if (!hc_command_valid(&c)) return ENP_RECEIPT_INVALID_ARGUMENT;
    return receipt_for(hc_commands_submit(&c));
}

hc_enp_rx_result_t hc_enp_command_request(hc_enp_receipts_t *ledger,
    hc_enp_session_t *session,const hc_provisioning_t *config,
    const hc_enp_ingress_t *ingress,uint64_t now_us,
    uint8_t *packet,size_t capacity,size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    *written=0;
    if (!ledger || !session || !session->auth.ready || !config || !ingress || !packet ||
        ingress->peer_index>=config->logical_count || ingress->peer_index>=HC_PROVISION_MAX_PEERS ||
        ingress->received_us>now_us) return HC_ENP_RX_ERROR;
    const enp_packet_view_t *v=&ingress->view;
    if (v->header.type!=ENP_COMMAND || !v->body || v->body_length<36)
        return HC_ENP_RX_IGNORED;
    const unsigned index=ingress->peer_index;
    hc_enp_peer_session_t *peer=&session->peers[index];
    if (!hc_enp_session_current(peer,now_us) || v->header.sequence!=peer->rx_sequence ||
        v->header.source_id!=config->logical[index].id ||
        v->header.destination_id!=config->device_id || v->header.source_boot!=peer->source_boot ||
        v->header.destination_boot!=session->boot_id ||
        memcmp(v->body,peer->local_is_initiator?peer->initiator:peer->responder,ENP_TOKEN_SIZE))
        return HC_ENP_RX_IGNORED;
    uint64_t id,op;
    if (!enp_read_uint(v->body,v->body_length,16,4,&id) ||
        !enp_read_uint(v->body,v->body_length,20,2,&op)) return HC_ENP_RX_IGNORED;
    admission_t context={.session=session,.config=config,.index=index,.now_us=now_us};
    enp_receipt_t receipt;
    const uint64_t duplicates=ledger->duplicates;
    if (!hc_enp_receipt_process(ledger,index,v,&peer->command_watermark,now_us,
                                admit,&context,&receipt)) return HC_ENP_RX_IGNORED;
    /* The ledger retires IDs even without invoking admit() (rate/capacity).
     * A future permit cannot survive retirement of its target command ID. */
    if (peer->permit.deadline_us && peer->permit.request_id<=peer->command_watermark) {
        peer->permit.deadline_us=0;
        peer->permit.status=ENP_RESPONSE_STALE;
    }
    if (!hc_enp_receipt_reply_allowed(ledger,index,now_us)) return HC_ENP_RX_HANDLED;
    uint8_t body[23]={0};
    if (!enp_write_uint(body,sizeof(body),16,4,id) ||
        !enp_write_uint(body,sizeof(body),20,2,op)) return HC_ENP_RX_ERROR;
    body[22]=(uint8_t)receipt;
    /* A failed encode/enqueue never reverses FIFO admission or watermark.
     * Reply order follows sequence order in the existing TX FIFO. */
    const hc_enp_rx_result_t result=hc_enp_session_encode(session,config,index,now_us,
        ENP_COMMAND_ACK,body,sizeof(body),packet,capacity,written);
    if (result==HC_ENP_RX_REPLY) {
        if (ledger->duplicates!=duplicates && ledger->retransmissions!=UINT64_MAX)
            ++ledger->retransmissions; /* encoded duplicate receipt, not MAC delivery */
        if (receipt==ENP_RECEIPT_ACCEPTED) hc_enp_session_note_exchange(peer,ingress->received_us);
    }
    return result;
}
