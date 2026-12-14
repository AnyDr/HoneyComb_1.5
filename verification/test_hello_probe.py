"""Lamp-side authenticated session lifecycle and replay checks, synthetic keys."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r"""
#include <assert.h>
#include <string.h>
#include "hc_enp_session.h"
#include "hc_enp_read.h"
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
    rx.source[5]=2;
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,102,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_IGNORED && !written);
    assert(!lamp.pending[0].deadline_us);
    rx.data[n-1]^=1;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,103,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_REPLY);
    assert(written==97);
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
    request[20]=ENP_GET_STATE; request[21]=0; ++h.sequence; rx.received_us=++time;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,request,23,rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_receive(&lamp,&cfg,&cat,&rx,time,reply,sizeof(reply),&written,&ingress)==HC_ENP_RX_ORDINARY);
    assert(hc_enp_read_request(&lamp,&cfg,&cat,&ingress,time,reply,sizeof(reply),&written)==HC_ENP_RX_IGNORED);
    assert(!written && peer->last_exchange_us==last_valid);
    enp_auth_deinit(&client); hc_enp_session_deinit(&lamp);
    assert(!lamp.boot_id && !lamp.auth.ready);
    return 0;
}
"""

def main():
    with tempfile.TemporaryDirectory() as folder:
        tmp=Path(folder)
        (tmp/"esp_err.h").write_text("#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_NOT_FOUND 0x105\n")
        (tmp/"esp_random.h").write_text("#pragma once\n#include <stddef.h>\nvoid esp_fill_random(void*,size_t);\n")
        (tmp/"fixture.c").write_text(FIXTURE)
        src=ROOT/"main/communication"
        subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-O1","-g",
                        "-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",
                        "-I",str(tmp),"-I",str(src),"-I",str(ROOT/"main/animations"),
                        str(src/"enp_codec.c"),str(src/"enp_auth.c"),
                        str(src/"hc_enp_catalogue.c"),str(src/"hc_enp_read.c"),
                        str(src/"hc_enp_session.c"),str(tmp/"fixture.c"),"-lmbedcrypto",
                        "-o",str(tmp/"test")],check=True)
        subprocess.run([str(tmp/"test")],check=True)
    print("PASS: authenticated responder INIT/CHALLENGE/CONFIRM/READY, MAC/key binding, duplicate/lifetime bounds, replay, same-boot watermark, READ gating, heartbeat correlation/RTT, passive silence and availability")
    print("PASS: authenticated catalogue summary/chunk, retry, CRC/version and range/ceiling/permission rejection, liveness isolation")
    print("NOT RUN: target RNG, actual ESP-NOW, initiator, real Registry projection or command authorization")


if __name__ == "__main__":
    main()
