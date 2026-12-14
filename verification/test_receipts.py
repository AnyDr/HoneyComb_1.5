"""Actual receipt ledger + codec, native deterministic virtual time.
No ESP-IDF, authenticated transport, FIFO execution or RF claim."""
from pathlib import Path
import subprocess
import tempfile

HARNESS = r'''
#include "hc_enp_receipts.h"
#include "enp_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static hc_enp_receipts_t l;
static uint32_t marks[6];
static unsigned calls;
static enp_receipt_t backend=ENP_RECEIPT_ACCEPTED;
static uint8_t body[52];
static enp_packet_view_t v;
static unsigned slot;
static uint64_t tick;
static void reset(void)
{
    memset(&l,0,sizeof(l)); memset(marks,0,sizeof(marks));
    calls=0; backend=ENP_RECEIPT_ACCEPTED; tick=0;
}
static void packet(unsigned index,uint64_t boot,uint32_t id,uint8_t brightness)
{
    slot=index;
    memset(body,0,sizeof(body)); body[0]=1;
    v=(enp_packet_view_t){.header={.major=ENP_MAJOR,.minor=ENP_MINOR,
        .type=ENP_COMMAND,.payload_length=37+ENP_TAG_SIZE,
        .source_id=index+10,.destination_id=1,.source_boot=boot,.destination_boot=2,
        .sequence=1},.body=body,.body_length=37};
    assert(enp_write_uint(body,sizeof(body),16,4,id));
    assert(enp_write_uint(body,sizeof(body),20,2,ENP_SET_BRIGHTNESS));
    body[35]=1; body[36]=brightness;
}
static enp_receipt_t admit(void *ctx,const enp_packet_view_t *view)
{
    assert(ctx==&l && view==&v);
    unsigned found=0;
    for(unsigned i=0;i<HC_RECEIPT_CAPACITY;++i)
        if(l.records[i].length && l.records[i].source_boot==view->header.source_boot &&
           l.records[i].source_id==view->header.source_id &&
           !memcmp(l.records[i].bytes,view->body+16,view->body_length-16) &&
           l.records[i].receipt==ENP_RECEIPT_UNKNOWN) ++found;
    assert(found==1); /* reservation exists before backend */
    ++calls;
    return backend;
}
static void check(enp_receipt_t expected)
{
    enp_receipt_t result;
    assert(hc_enp_receipt_process(&l,slot,&v,&marks[slot],tick,admit,&l,&result));
    assert(result==expected);
}
static void identity_and_retry(void)
{
    reset(); packet(0,7,1,80); check(ENP_RECEIPT_ACCEPTED);
    body[0]=2; ++v.header.sequence; /* fresh token/session, same canonical */
    check(ENP_RECEIPT_ACCEPTED);
    body[36]=81; check(ENP_RECEIPT_REQUEST_ID_CONFLICT);
    assert(calls==1 && marks[0]==1 && l.duplicates==1 && l.conflicts==1);
    packet(0,7,3,80); backend=ENP_RECEIPT_SAFETY_BLOCKED;
    check(ENP_RECEIPT_SAFETY_BLOCKED);
    backend=ENP_RECEIPT_ACCEPTED;
    ++v.header.sequence; check(ENP_RECEIPT_SAFETY_BLOCKED);
    packet(0,7,2,80); check(ENP_RECEIPT_UNKNOWN);
    assert(calls==2 && marks[0]==3);
    packet(1,7,1,80); check(ENP_RECEIPT_ACCEPTED);
    /* Fresh proved boot: session owns watermark reset. Quota stays per slot. */
    marks[0]=0; packet(0,8,1,80); check(ENP_RECEIPT_ACCEPTED);
    assert(calls==4 && marks[0]==1);
    /* Permit bytes are part of canonical identity, including last byte. */
    packet(0,8,2,0);
    assert(enp_write_uint(body,sizeof(body),20,2,ENP_POWER_ON));
    body[34]=ENP_INTENT_MANUAL_RECOVERY; body[35]=0; body[51]=1;
    v.body_length=52; v.header.payload_length=68;
    check(ENP_RECEIPT_ACCEPTED); ++body[51];
    check(ENP_RECEIPT_REQUEST_ID_CONFLICT); assert(calls==5);
}
static void rates_and_capacity(void)
{
    reset();
    for(unsigned s=0;s<2;++s) for(unsigned id=1;id<=10;++id) {
        packet(s,7,id,0); check(ENP_RECEIPT_ACCEPTED);
    }
    packet(0,7,11,0); check(ENP_RECEIPT_RATE_LIMITED);
    check(ENP_RECEIPT_RATE_LIMITED);
    packet(2,7,1,0); check(ENP_RECEIPT_RATE_LIMITED);
    assert(calls==20 && marks[0]==11 && marks[2]==1 && l.rate_limited==2);
    /* Fill all slots with recorded refusals; protected window cannot evict. */
    for(unsigned id=2;id<=11;++id) {packet(2,7,id,0);check(ENP_RECEIPT_RATE_LIMITED);}
    packet(2,7,12,0); check(ENP_RECEIPT_RATE_LIMITED);
    check(ENP_RECEIPT_UNKNOWN);
    assert(l.capacity_busy==1 && calls==20);
    tick=999999; packet(1,7,11,0); check(ENP_RECEIPT_RATE_LIMITED);
    tick=1000000; packet(0,7,12,0); check(ENP_RECEIPT_ACCEPTED);
    packet(0,7,1,0); check(ENP_RECEIPT_UNKNOWN); /* oldest evicted */
    assert(calls==21);
    /* Source window is not a fixed wall-clock bucket. */
    reset(); tick=500000;
    for(unsigned id=1;id<=10;++id){packet(0,7,id,0);check(ENP_RECEIPT_ACCEPTED);}
    tick=1000000; packet(0,7,11,0);check(ENP_RECEIPT_RATE_LIMITED);
    tick=1499999; packet(0,7,12,0);check(ENP_RECEIPT_RATE_LIMITED);
    tick=1500000; packet(0,7,13,0);check(ENP_RECEIPT_ACCEPTED);
    assert(calls==11);
}
static void expiry_and_refusals(void)
{
    reset(); backend=ENP_RECEIPT_BUSY; packet(0,7,1,0);check(ENP_RECEIPT_BUSY);
    backend=ENP_RECEIPT_ACCEPTED; tick=29999999;check(ENP_RECEIPT_BUSY);
    tick=30000000;check(ENP_RECEIPT_UNKNOWN);
    assert(calls==1 && marks[0]==1);
    packet(0,7,UINT32_MAX,0);check(ENP_RECEIPT_ACCEPTED);
    packet(0,7,2,0);check(ENP_RECEIPT_UNKNOWN);
    assert(calls==2 && marks[0]==UINT32_MAX);
    enp_receipt_t ignored;
    packet(0,7,3,0); body[35]=9;
    assert(!hc_enp_receipt_process(&l,slot,&v,&marks[slot],tick,admit,&l,&ignored));
    packet(0,7,0,0);
    assert(!hc_enp_receipt_process(&l,slot,&v,&marks[slot],tick,admit,&l,&ignored));
    assert(!hc_enp_receipt_process(&l,slot,&v,&marks[slot],tick-1,admit,&l,&ignored));
    assert(calls==2);
}
static void reply_window(void)
{
    reset();
    for(unsigned s=0;s<2;++s) for(unsigned i=0;i<30;++i)
        assert(hc_enp_receipt_reply_allowed(&l,s,100));
    assert(!hc_enp_receipt_reply_allowed(&l,0,100));
    assert(!hc_enp_receipt_reply_allowed(&l,2,1000099));
    /* ACK suppression does not disable processing or change stored receipt. */
    tick=1000099; packet(2,7,1,0);check(ENP_RECEIPT_ACCEPTED);
    assert(!hc_enp_receipt_reply_allowed(&l,2,tick));
    assert(hc_enp_receipt_reply_allowed(&l,2,1000100));
    tick=1000100; check(ENP_RECEIPT_ACCEPTED);
    assert(calls==1 && l.reply_limited==3);
}
int main(void)
{
    identity_and_retry(); rates_and_capacity(); expiry_and_refusals(); reply_window();
    printf("PASS receipt ledger: canonical dedup, boot/identity, refusals, protected capacity, sliding quotas, expiry, wrap and ACK suppression; workspace=%zu B (host ABI)\n",sizeof(l));
    return 0;
}
'''

def main():
    root = Path(__file__).resolve().parents[1]
    src = root / "main/communication"
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        harness = tmp / "receipt_test.c"
        harness.write_text(HARNESS, encoding="utf-8")
        binary = tmp / "receipt_test"
        subprocess.run(["gcc","-std=c11","-O1","-g","-Wall","-Wextra","-Werror",
                        "-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",
                        "-I",str(src),str(src/"enp_codec.c"),str(src/"hc_enp_receipts.c"),
                        str(harness),"-o",str(binary)],check=True)
        subprocess.run([str(binary)],check=True)

if __name__ == "__main__":
    main()
