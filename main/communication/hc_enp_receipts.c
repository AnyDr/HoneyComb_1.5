#include "hc_enp_receipts.h"
#include "enp_codec.h"
#include <string.h>

_Static_assert(HC_COMMAND_CANONICAL_MAX == 36, "20 fixed + up to 16 permit");
_Static_assert(HC_ACK_TOTAL_RATE <= UINT8_MAX, "Window index width");

static void increment(uint64_t *n)
{ if (*n != UINT64_MAX) ++*n; }

static bool take(hc_receipt_window_t *window,unsigned slot,uint64_t now,
                 unsigned source_limit,unsigned total_limit)
{
    while (window->count &&
           now-window->times[window->head]>=HC_RECEIPT_PROTECTED_US) {
        window->head=(uint8_t)((window->head+1u)%total_limit);
        --window->count;
    }
    unsigned source_count=0;
    for (unsigned i=0;i<window->count;++i)
        if (window->sources[(window->head+i)%total_limit]==slot) ++source_count;
    if (source_count>=source_limit || window->count>=total_limit) return false;
    const unsigned tail=(window->head+window->count)%total_limit;
    window->times[tail]=now;
    window->sources[tail]=(uint8_t)slot;
    ++window->count;
    return true;
}

static bool same_pair(const hc_receipt_record_t *r,const enp_header_t *h)
{
    return r->source_id==h->source_id && r->destination_id==h->destination_id &&
        r->source_boot==h->source_boot && r->destination_boot==h->destination_boot;
}

bool hc_enp_receipt_process(hc_enp_receipts_t *l,unsigned slot,
    const enp_packet_view_t *v,uint32_t *watermark,uint64_t now,
    hc_receipt_admit_fn admit,void *context,enp_receipt_t *receipt)
{
    if (!l || !v || !watermark || !admit || !receipt ||
        slot>=HC_RECEIPT_SOURCE_MAX || now<l->last_now_us ||
        v->header.type!=ENP_COMMAND || v->body_length<36 ||
        v->body_length>ENP_TOKEN_SIZE+HC_COMMAND_CANONICAL_MAX ||
        enp_codec_validate(v)!=ENP_OK) return false;
    uint64_t id;
    if (!enp_read_uint(v->body,v->body_length,ENP_TOKEN_SIZE,4,&id) || !id)
        return false;
    l->last_now_us=now;
    const uint8_t *canonical=v->body+ENP_TOKEN_SIZE;
    const size_t length=v->body_length-ENP_TOKEN_SIZE;
    hc_receipt_record_t *vacant=NULL,*oldest=NULL;
    for (unsigned i=0;i<HC_RECEIPT_CAPACITY;++i) {
        hc_receipt_record_t *r=&l->records[i];
        if (r->length && now-r->stored_us>=HC_RECEIPT_LIFETIME_US)
            memset(r,0,sizeof(*r));
        if (!r->length) {
            if (!vacant) vacant=r;
            continue;
        }
        /* Request ID is the first four exact canonical LE bytes. */
        if (same_pair(r,&v->header) && !memcmp(r->bytes,canonical,4)) {
            if (r->length==length && !memcmp(r->bytes,canonical,length)) {
                increment(&l->duplicates);
                *receipt=(enp_receipt_t)r->receipt;
            } else {
                increment(&l->conflicts);
                *receipt=ENP_RECEIPT_REQUEST_ID_CONFLICT;
            }
            return true;
        }
        if (now-r->stored_us>=HC_RECEIPT_PROTECTED_US &&
            (!oldest || r->stored_us<oldest->stored_us)) oldest=r;
    }
    if (id<=*watermark) {
        increment(&l->unknown);
        *receipt=ENP_RECEIPT_UNKNOWN;
        return true;
    }

    /* Retire a valid new ID before any possible FIFO admission/refusal.
     * Rate windows are per immutable device slot, not per HELLO or boot. */
    *watermark=(uint32_t)id;
    const bool within_rate=take(&l->commands,slot,now,HC_COMMAND_SOURCE_RATE,HC_COMMAND_TOTAL_RATE);
    if (!within_rate) increment(&l->rate_limited);
    hc_receipt_record_t *r=vacant?vacant:oldest;
    if (!r) {
        increment(&l->capacity_busy);
        *receipt=within_rate?ENP_RECEIPT_BUSY:ENP_RECEIPT_RATE_LIMITED;
        return true;
    }
    /* Reserve first. No other owner can observe an in-progress receipt.
     * Untrusted bytes are never interpreted as native structs. */
    *r=(hc_receipt_record_t){.source_id=v->header.source_id,
        .destination_id=v->header.destination_id,.source_boot=v->header.source_boot,
        .destination_boot=v->header.destination_boot,.stored_us=now,
        .length=(uint8_t)length,.receipt=ENP_RECEIPT_UNKNOWN};
    memcpy(r->bytes,canonical,length);
    enp_receipt_t result=within_rate?admit(context,v):ENP_RECEIPT_RATE_LIMITED;
    /* A broken backend must not imply that reissuing a new ID is safe. */
    if ((unsigned)result>ENP_RECEIPT_RATE_LIMITED) result=ENP_RECEIPT_UNKNOWN;
    r->receipt=(uint8_t)result;
    *receipt=result;
    return true;
}

bool hc_enp_receipt_reply_allowed(hc_enp_receipts_t *l,unsigned slot,uint64_t now)
{
    if (!l || slot>=HC_RECEIPT_SOURCE_MAX || now<l->last_now_us) return false;
    l->last_now_us=now;
    if (take(&l->replies,slot,now,HC_ACK_SOURCE_RATE,HC_ACK_TOTAL_RATE)) return true;
    increment(&l->reply_limited);
    return false;
}
