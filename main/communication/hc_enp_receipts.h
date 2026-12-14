#ifndef HC_ENP_RECEIPTS_H
#define HC_ENP_RECEIPTS_H

#include "enp_protocol.h"

/* One Communication owner, no allocation, lock or transport operation.
 * Provisioned slot indices are immutable for this local boot. */
enum {
    HC_RECEIPT_CAPACITY = 32, HC_RECEIPT_SOURCE_MAX = 6,
    HC_COMMAND_SOURCE_RATE = 10, HC_COMMAND_TOTAL_RATE = 20,
    /* Three response opportunities per permitted command (first + two retries).
     * Independent from admission quota; a dropped ACK never rolls back work. */
    HC_ACK_SOURCE_RATE = 3 * HC_COMMAND_SOURCE_RATE,
    HC_ACK_TOTAL_RATE = 3 * HC_COMMAND_TOTAL_RATE,
    HC_COMMAND_CANONICAL_MAX = 36
};
#define HC_RECEIPT_PROTECTED_US UINT64_C(1000000)
#define HC_RECEIPT_LIFETIME_US UINT64_C(30000000)

typedef struct {
    uint64_t source_id, destination_id, source_boot, destination_boot;
    uint64_t stored_us;
    uint8_t bytes[HC_COMMAND_CANONICAL_MAX]; /* command body without receiver token */
    uint8_t length; /* zero = vacant */
    uint8_t receipt;
} hc_receipt_record_t;

typedef struct {
    uint64_t times[HC_ACK_TOTAL_RATE];
    uint8_t sources[HC_ACK_TOTAL_RATE];
    uint8_t head, count;
} hc_receipt_window_t;

typedef struct {
    hc_receipt_record_t records[HC_RECEIPT_CAPACITY];
    hc_receipt_window_t commands, replies;
    uint64_t last_now_us;
    uint64_t duplicates, conflicts, unknown, rate_limited, capacity_busy, reply_limited, retransmissions;
} hc_enp_receipts_t;

/* Called only on a new permitted-rate request with a reserved ledger record.
 * Callback is synchronous and must not reenter the ledger; only ACCEPTED
 * after the existing FIFO has accepted the command. */
typedef enp_receipt_t (*hc_receipt_admit_fn)(void *context, const enp_packet_view_t *view);

/* Zero-initialize once per local boot/session-service lifetime, not HELLO.
 * Watermark belongs to the installed peer session (retained for same boot).
 * Ingress must already be authenticated and session/identity bound. Malformed
 * input returns false without admission or retiring a command ID. */
bool hc_enp_receipt_process(hc_enp_receipts_t *ledger, unsigned source_slot,
    const enp_packet_view_t *view, uint32_t *watermark, uint64_t now_us,
    hc_receipt_admit_fn admit, void *context, enp_receipt_t *receipt);

/* Call for each attempted command ACK, including refusals/duplicates.
 * False means suppress reply, not undo admission. */
bool hc_enp_receipt_reply_allowed(hc_enp_receipts_t *ledger,unsigned source_slot,uint64_t now_us);

#endif
