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
    if (view->header.type != ENP_REQUEST || !view->body ||
        view->body_length < REQUEST_FIXED) return HC_ENP_RX_IGNORED;
    const uint8_t kind = view->body[20];
    if (kind != ENP_GET_SUMMARY && kind != ENP_GET_CHUNK && kind != ENP_GET_STATE &&
        kind != ENP_GET_SAFETY && kind != ENP_GET_INCIDENT && kind != ENP_GET_TELEMETRY && kind != ENP_GET_DIAGNOSTICS)
        return HC_ENP_RX_IGNORED;
    const unsigned index = ingress->peer_index;
    hc_enp_peer_session_t *peer = &session->peers[index];
    if (!hc_enp_session_current(peer, now_us) ||
        view->header.sequence != peer->rx_sequence ||
        view->header.source_id != config->logical[index].id ||
        view->header.destination_id != config->device_id ||
        view->header.source_boot != peer->source_boot ||
        view->header.destination_boot != session->boot_id)
        return HC_ENP_RX_IGNORED;

    uint64_t query, args_length;
    if (!enp_read_uint(view->body, view->body_length, 16, 4, &query) || !query ||
        !enp_read_uint(view->body, view->body_length, 21, 2, &args_length) ||
        args_length != view->body_length - REQUEST_FIXED)
        return HC_ENP_RX_IGNORED;

    uint8_t body[ENP_BODY_MAX] = {0};
    size_t data_length = 0;
    enp_response_status_t status;
    if (!(config->logical[index].permissions & HC_PERMISSION_READ)) {
        if (session->metrics.unauthorized != UINT64_MAX) ++session->metrics.unauthorized;
        status = ENP_RESPONSE_UNAUTHORIZED;
    } else if (!catalogue || !catalogue->ready)
        status = ENP_RESPONSE_NOT_READY;
    else if (kind == ENP_GET_SUMMARY) {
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
    if (result == HC_ENP_RX_REPLY && status == ENP_RESPONSE_OK)
        hc_enp_session_note_exchange(peer, ingress->received_us);
    return result;
}
