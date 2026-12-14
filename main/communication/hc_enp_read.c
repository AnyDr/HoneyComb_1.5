#include "hc_enp_read.h"
#include "hc_enp_state.h"
#include "hc_enp_safety.h"
#include "hc_enp_metrics.h"
#include "hc_enp_diagnostics.h"

#include <string.h>

enum { REQUEST_FIXED = 23, RESPONSE_FIXED = 24, CHUNK_FIELDS = 13 };
_Static_assert(RESPONSE_FIXED + CHUNK_FIELDS + ENP_CHUNK_MAX == ENP_BODY_MAX,
               "Catalogue chunk must fit STANDARD");

static enp_response_status_t read_chunk(const hc_catalogue_t *catalogue,
    const hc_enp_peer_session_t *peer, const uint8_t *args, size_t args_length,
    uint8_t *out, size_t *length)
{
    uint64_t version, crc, offset, wanted;
    if (args_length != CHUNK_FIELDS || args[0] == 0 || args[0] > HC_CATALOGUE_COUNT ||
        !enp_read_uint(args, args_length, 1, 2, &version) ||
        !enp_read_uint(args, args_length, 3, 4, &crc) ||
        !enp_read_uint(args, args_length, 7, 4, &offset) ||
        !enp_read_uint(args, args_length, 11, 2, &wanted))
        return ENP_RESPONSE_INVALID_ARGUMENT;

    const uint8_t *summary = catalogue->summary + 1 + (args[0] - 1u) * 13u;
    uint64_t current_version, current_crc, size;
    if (!enp_read_uint(summary, 13, 1, 2, &current_version) ||
        !enp_read_uint(summary, 13, 5, 4, &size) ||
        !enp_read_uint(summary, 13, 9, 4, &current_crc))
        return ENP_RESPONSE_NOT_READY;
    if (version != current_version || crc != current_crc)
        return ENP_RESPONSE_VERSION_MISMATCH;

    const size_t ceiling = peer->rx_ceiling < ENP_STANDARD_MAX ?
                           peer->rx_ceiling : ENP_STANDARD_MAX;
    const size_t overhead = ENP_HEADER_SIZE + ENP_TAG_SIZE + RESPONSE_FIXED + CHUNK_FIELDS;
    if (ceiling <= overhead || !wanted || wanted > ceiling - overhead ||
        offset >= size || wanted > size - offset)
        return ENP_RESPONSE_INVALID_ARGUMENT;

    if (!hc_catalogue_chunk(catalogue, args[0], (uint32_t)offset,
                           (uint16_t)wanted, out + CHUNK_FIELDS, ENP_CHUNK_MAX))
        return ENP_RESPONSE_NOT_READY;
    memcpy(out, args, CHUNK_FIELDS);
    *length = CHUNK_FIELDS + (size_t)wanted;
    return ENP_RESPONSE_OK;
}

/* This is qualification to submit a future command, not latch-clear
 * authorization. Reuse the coherent, age-checked Safety owner copy. */
static enp_response_status_t permit_safety(uint64_t now, uint32_t generation,
    uint64_t epoch, uint64_t *revision, uint64_t *captured)
{
    uint8_t safety[ENP_SAFETY_SIZE];
    const enp_response_status_t status=hc_enp_safety_read(now,safety,sizeof(safety));
    if (status!=ENP_RESPONSE_OK) return status;
    uint64_t validity,actual_generation,actual_epoch;
    if (!enp_read_uint(safety,sizeof(safety),32,2,&validity) ||
        !enp_read_uint(safety,sizeof(safety),20,4,&actual_generation) ||
        !enp_read_uint(safety,sizeof(safety),12,8,&actual_epoch) ||
        !enp_read_uint(safety,sizeof(safety),24,8,revision) ||
        !enp_read_uint(safety,sizeof(safety),0,8,captured)) return ENP_RESPONSE_NOT_READY;
    if ((validity&3)!=3) return ENP_RESPONSE_NOT_READY;
    if (!safety[34] || !safety[44] || safety[48] || !*revision ||
        *revision==UINT64_MAX || generation==UINT32_MAX || epoch==UINT64_MAX ||
        generation!=actual_generation || epoch!=actual_epoch)
        return ENP_RESPONSE_SAFETY_BLOCKED;
    return ENP_RESPONSE_OK;
}

static enp_response_status_t read_permit(hc_enp_peer_session_t *peer,
    uint32_t query,const uint8_t *args,size_t length,uint64_t now,uint8_t *out)
{
    uint64_t id,generation,epoch;
    if (length!=16 || !enp_read_uint(args,length,0,4,&id) || !id ||
        !enp_read_uint(args,length,4,4,&generation) ||
        !enp_read_uint(args,length,8,8,&epoch)) return ENP_RESPONSE_INVALID_ARGUMENT;
    hc_enp_permit_t *p=&peer->permit;
    if (query<p->query_id) return ENP_RESPONSE_STALE;
    const bool retry=query==p->query_id;
    if (retry) {
        if (p->request_id!=id || p->generation!=generation || p->epoch!=epoch)
            return ENP_RESPONSE_INVALID_ARGUMENT;
        if (p->status!=ENP_RESPONSE_OK) return p->status;
        if (!p->deadline_us || now>=p->deadline_us || id<=peer->command_watermark)
            goto stale;
    } else {
        /* Retire the previous permit even if the replacement is refused.
         * Never regenerate a result for the same mutation ID. */
        *p=(hc_enp_permit_t){.query_id=query,.request_id=(uint32_t)id,
            .generation=(uint32_t)generation,.epoch=epoch,.status=ENP_RESPONSE_STALE};
        if (id<=peer->command_watermark) return p->status;
    }
    uint64_t revision,captured;
    const enp_response_status_t status=permit_safety(now,(uint32_t)generation,epoch,&revision,&captured);
    if (status!=ENP_RESPONSE_OK) {
        /* A transient copy failure on retry must not mint another permit. */
        if (!retry || status==ENP_RESPONSE_SAFETY_BLOCKED) {
            p->status=status;
            p->deadline_us=0;
        }
        return status;
    }
    if (retry) {
        if (revision!=p->incident_revision || captured>=p->deadline_us) goto stale;
    } else {
        if (now>UINT64_MAX-HC_PERMIT_LIFETIME_US ||
            captured>=now+HC_PERMIT_LIFETIME_US ||
            !hc_enp_random_nonzero(p->token,sizeof(p->token))) {
            p->status=ENP_RESPONSE_NOT_READY;
            return p->status;
        }
        p->incident_revision=revision;
        p->deadline_us=now+HC_PERMIT_LIFETIME_US;
        p->status=ENP_RESPONSE_OK;
    }
    const uint64_t remaining=(p->deadline_us-captured)/1000u;
    if (!remaining) goto stale;
    memcpy(out,args,16);
    (void)enp_write_uint(out,44,16,8,p->incident_revision);
    (void)enp_write_uint(out,44,24,4,remaining);
    memcpy(out+28,p->token,ENP_TOKEN_SIZE);
    return ENP_RESPONSE_OK;
stale:
    p->deadline_us=0;
    p->status=ENP_RESPONSE_STALE;
    return p->status;
}

/* Lease time is local monotonic time. Round remaining milliseconds down:
 * the reported lifetime never extends the authoritative deadline. */
static uint32_t subscription_remaining(const hc_enp_subscription_t *s,uint64_t now)
{
    return s->mask && s->deadline_us>now ?
        (uint32_t)((s->deadline_us-now)/1000u):0;
}
static void subscription_result(const hc_enp_subscription_t *s,uint64_t now,uint8_t *out)
{
    const uint32_t remaining=subscription_remaining(s,now);
    (void)enp_write_uint(out,10,0,2,remaining?s->mask:0);
    (void)enp_write_uint(out,10,2,4,remaining?HC_SUB_PERIOD_MS:0);
    (void)enp_write_uint(out,10,6,4,remaining);
}
static enp_response_status_t subscription_mutate(hc_enp_subscription_t *s,
    uint32_t query,const uint8_t *args,size_t length,uint64_t now,uint16_t ceiling)
{
    uint64_t mask,period,lease;
    if (length!=11 || !query ||
        !enp_read_uint(args,length,1,2,&mask) ||
        !enp_read_uint(args,length,3,4,&period) ||
        !enp_read_uint(args,length,7,4,&lease) ||
        (mask&~(uint64_t)HC_SUB_MASK) ||
        (args[0]==ENP_SUBSCRIPTION_CLEAR ? (mask||period||lease) :
        ((args[0]!=ENP_SUBSCRIPTION_REPLACE && args[0]!=ENP_SUBSCRIPTION_RENEW) ||
         !mask || period!=HC_SUB_PERIOD_MS || !lease || lease>HC_SUB_MAX_LEASE_MS)))
        return ENP_RESPONSE_INVALID_ARGUMENT;
    if (query<s->query_id) return ENP_RESPONSE_STALE;
    if (query==s->query_id) {
        if (s->operation!=args[0] || s->request_mask!=mask ||
            s->request_period_ms!=period || s->request_lease_ms!=lease)
            return ENP_RESPONSE_INVALID_ARGUMENT;
        return s->status;
    }
    s->query_id=query;
    s->operation=args[0];
    s->request_mask=(uint16_t)mask;
    s->request_period_ms=(uint32_t)period;
    s->request_lease_ms=(uint32_t)lease;
    if (args[0]==ENP_SUBSCRIPTION_CLEAR) {
        s->mask=0; s->deadline_us=0;
        memset(&s->push,0,sizeof(s->push));
    } else {
        /* Safety subscription includes the entire retained incident, not
         * a silently truncated or permanently unsendable record. */
        if ((mask&HC_SUB_SAFETY) &&
            ceiling<ENP_HEADER_SIZE+ENP_TAG_SIZE+17u+ENP_INCIDENT_SIZE)
            return s->status=ENP_RESPONSE_INVALID_ARGUMENT;
        if (args[0]==ENP_SUBSCRIPTION_RENEW &&
            (!subscription_remaining(s,now) || s->mask!=mask))
            return s->status=ENP_RESPONSE_STALE;
        if (now>UINT64_MAX-lease*1000u)
            return s->status=ENP_RESPONSE_NOT_READY;
        s->mask=(uint16_t)mask;
        s->deadline_us=now+lease*1000u;
        if (args[0]==ENP_SUBSCRIPTION_REPLACE) {
            memset(&s->push,0,sizeof(s->push));
            const uint64_t interval=(uint64_t)HC_SUB_PERIOD_MS*1000u;
            s->push.next_cycle_us=now>UINT64_MAX-interval?UINT64_MAX:now+interval;
        }
    }
    return s->status=ENP_RESPONSE_OK;
}

hc_enp_rx_result_t hc_enp_read_request(hc_enp_session_t *session,
    const hc_provisioning_t *config, const hc_catalogue_t *catalogue,
    const hc_enp_ingress_t *ingress, uint64_t now_us,
    uint8_t *packet, size_t capacity, size_t *written)
{
    if (!written) return HC_ENP_RX_ERROR;
    *written = 0;
    if (!session || !config || !ingress || !packet ||
        ingress->peer_index >= config->logical_count ||
        ingress->peer_index >= HC_PROVISION_MAX_PEERS || ingress->received_us > now_us)
        return HC_ENP_RX_ERROR;

    const enp_packet_view_t *view = &ingress->view;
    const bool mutation=view->header.type==ENP_SUBSCRIPTION;
    if ((!mutation && view->header.type!=ENP_REQUEST) || !view->body ||
        (mutation?view->body_length!=31:view->body_length<REQUEST_FIXED))
        return HC_ENP_RX_IGNORED;
    const uint8_t kind=mutation?ENP_SUBSCRIPTION_RESULT:view->body[20];
    if (kind != ENP_GET_SUMMARY && kind != ENP_GET_CHUNK && kind != ENP_GET_STATE &&
        kind != ENP_GET_SAFETY && kind != ENP_GET_INCIDENT && kind != ENP_GET_TELEMETRY && kind != ENP_GET_DIAGNOSTICS && kind != ENP_GET_PERMIT &&
        kind != ENP_GET_SUBSCRIPTIONS && !mutation)
        return HC_ENP_RX_IGNORED;
    const unsigned index = ingress->peer_index;
    hc_enp_peer_session_t *peer = &session->peers[index];
    if (!hc_enp_session_current(peer, now_us) ||
        view->header.sequence != peer->rx_sequence ||
        view->header.source_id != config->logical[index].id ||
        view->header.destination_id != config->device_id ||
        view->header.source_boot != peer->source_boot ||
        view->header.destination_boot != session->boot_id ||
        memcmp(view->body,peer->local_is_initiator?peer->initiator:peer->responder,ENP_TOKEN_SIZE))
        return HC_ENP_RX_IGNORED;

    uint64_t query, args_length;
    if (!enp_read_uint(view->body,view->body_length,16,4,&query) || !query)
        return HC_ENP_RX_IGNORED;
    if (mutation) args_length=11;
    else if (!enp_read_uint(view->body,view->body_length,21,2,&args_length) ||
        args_length!=view->body_length-REQUEST_FIXED) return HC_ENP_RX_IGNORED;

    uint8_t body[ENP_BODY_MAX] = {0};
    size_t data_length = 0;
    enp_response_status_t status;
    if (kind==ENP_GET_PERMIT) {
        const hc_logical_peer_t *source=&config->logical[index];
        const unsigned required=HC_PERMISSION_CONTROL|HC_PERMISSION_MANUAL_RECOVERY;
        if (config->role!=HC_ROLE_EXECUTOR || source->role!=HC_ROLE_CONTROLLER ||
            (source->permissions&required)!=required) {
            if (session->metrics.unauthorized!=UINT64_MAX) ++session->metrics.unauthorized;
            status=ENP_RESPONSE_UNAUTHORIZED;
        } else if (peer->rx_ceiling<ENP_HEADER_SIZE+ENP_TAG_SIZE+RESPONSE_FIXED+44)
            status=ENP_RESPONSE_INVALID_ARGUMENT;
        else {
            status=read_permit(peer,(uint32_t)query,view->body+REQUEST_FIXED,
                (size_t)args_length,now_us,body+RESPONSE_FIXED);
            if (status==ENP_RESPONSE_OK) data_length=44;
        }
    } else if (!(config->logical[index].permissions & HC_PERMISSION_READ)) {
        if (session->metrics.unauthorized != UINT64_MAX) ++session->metrics.unauthorized;
        status = ENP_RESPONSE_UNAUTHORIZED;
    } else if (!catalogue || !catalogue->ready)
        status = ENP_RESPONSE_NOT_READY;
    else if (mutation || kind==ENP_GET_SUBSCRIPTIONS) {
        if (peer->rx_ceiling<ENP_HEADER_SIZE+ENP_TAG_SIZE+RESPONSE_FIXED+10)
            status=ENP_RESPONSE_INVALID_ARGUMENT;
        else {
            status=mutation?subscription_mutate(&peer->subscription,(uint32_t)query,
                view->body+20,(size_t)args_length,now_us,peer->rx_ceiling):
                args_length?ENP_RESPONSE_INVALID_ARGUMENT:ENP_RESPONSE_OK;
            if (status==ENP_RESPONSE_OK) {
                subscription_result(&peer->subscription,now_us,body+RESPONSE_FIXED);
                data_length=10;
            }
        }
    } else if (kind == ENP_GET_SUMMARY) {
        if (args_length) status = ENP_RESPONSE_INVALID_ARGUMENT;
        else status = hc_catalogue_summary(catalogue, true, body + RESPONSE_FIXED,
                         sizeof(body) - RESPONSE_FIXED, &data_length) ?
                         ENP_RESPONSE_OK : ENP_RESPONSE_NOT_READY;
    } else if (kind == ENP_GET_STATE || kind == ENP_GET_SAFETY || kind == ENP_GET_INCIDENT) {
        const size_t size = kind == ENP_GET_STATE ? ENP_STATE_SIZE :
                            kind == ENP_GET_SAFETY ? ENP_SAFETY_SIZE : ENP_INCIDENT_SIZE;
        if (args_length || peer->rx_ceiling < ENP_HEADER_SIZE + ENP_TAG_SIZE + RESPONSE_FIXED + size)
            status = ENP_RESPONSE_INVALID_ARGUMENT;
        else {
            uint8_t *data = body + RESPONSE_FIXED;
            const size_t available = sizeof(body) - RESPONSE_FIXED;
            if (kind == ENP_GET_STATE) status = hc_enp_state_read(now_us,data,available);
            else if (kind == ENP_GET_SAFETY) status = hc_enp_safety_read(now_us,data,available);
            else status = hc_enp_incident_read(now_us,data,available);
            if (status == ENP_RESPONSE_OK) data_length = size;
        }
    } else if (kind == ENP_GET_TELEMETRY || kind == ENP_GET_DIAGNOSTICS) {
        uint64_t cursor;
        const uint8_t *args=view->body+REQUEST_FIXED;
        const size_t ceiling=peer->rx_ceiling<ENP_STANDARD_MAX?peer->rx_ceiling:ENP_STANDARD_MAX;
        const size_t overhead=ENP_HEADER_SIZE+ENP_TAG_SIZE+RESPONSE_FIXED;
        if (args_length!=3 || !enp_read_uint(args,3,1,2,&cursor) || ceiling<=overhead)
            status=ENP_RESPONSE_INVALID_ARGUMENT;
        else if (kind == ENP_GET_TELEMETRY) status=hc_enp_telemetry_read(args[0],(uint16_t)cursor,now_us,
            body+RESPONSE_FIXED,ceiling-overhead,&data_length);
        else status=hc_enp_diagnostics_read(args[0],(uint16_t)cursor,now_us,
            body+RESPONSE_FIXED,ceiling-overhead,&data_length);
    } else {
        status = read_chunk(catalogue, peer, view->body + REQUEST_FIXED,
                            (size_t)args_length, body + RESPONSE_FIXED, &data_length);
    }
    if (status != ENP_RESPONSE_OK) data_length = 0;
    body[20] = kind;
    body[21] = (uint8_t)status;
    if (!enp_write_uint(body, sizeof(body), 16, 4, query) ||
        !enp_write_uint(body, sizeof(body), 22, 2, data_length))
        return HC_ENP_RX_ERROR;

    hc_enp_rx_result_t result = hc_enp_session_encode(session, config, index, now_us,
        ENP_RESPONSE, body, RESPONSE_FIXED + data_length, packet, capacity, written);
    /* A denied/mismatched/malformed request cannot renew availability. */
    if (result == HC_ENP_RX_REPLY && status == ENP_RESPONSE_OK) {
        hc_enp_session_note_exchange(peer, ingress->received_us);
        if (mutation && !session->defer_tx && peer->subscription.mask &&
            peer->subscription.deadline_us>now_us) peer->subscription.push.armed=true;
    }
    return result;
}
