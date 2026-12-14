"""Lamp-side authenticated INIT/CHALLENGE source checks, synthetic keys."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r"""
#include <assert.h>
#include <string.h>
#include "hc_enp_session.h"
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
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,101,reply,sizeof(reply),&written)==HC_ENP_INIT_IGNORED && !written);
    rx.source[5]=2;
    rx.data[n-1]^=1;
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,102,reply,sizeof(reply),&written)==HC_ENP_INIT_IGNORED && !written);
    assert(!lamp.pending[0].deadline_us);
    rx.data[n-1]^=1;
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,103,reply,sizeof(reply),&written)==HC_ENP_INIT_REPLY);
    assert(written==97);
    enp_packet_view_t view;
    assert(enp_auth_decode(&client,cfg.logical[0].key,1,2,reply,written,&view)==ENP_OK);
    assert(view.header.source_boot==lamp.boot_id && view.header.destination_boot==7 &&
        view.body[0]==ENP_HELLO_CHALLENGE && !memcmp(view.body+1,body+1,16));
    memcpy(first,reply,written);
    for(unsigned i=0;i<2;++i) {
        assert(hc_enp_session_challenge(&lamp,&cfg,&rx,104+i,reply,sizeof(reply),&written)==HC_ENP_INIT_REPLY);
        assert(written==97 && !memcmp(first,reply,written));
    }
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,106,reply,sizeof(reply),&written)==HC_ENP_INIT_IGNORED && !written);
    rx.received_us=2100000;
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,2100001,reply,sizeof(reply),&written)==HC_ENP_INIT_REPLY);
    assert(written==97 && memcmp(first,reply,written));
    h.destination_boot=lamp.boot_id+1;
    assert(enp_auth_encode(&client,cfg.logical[0].key,&h,body,sizeof(body),
        rx.data,sizeof(rx.data),&n)==ENP_OK); rx.length=n;
    assert(hc_enp_session_challenge(&lamp,&cfg,&rx,2100002,reply,sizeof(reply),&written)==HC_ENP_INIT_IGNORED && !written);
    enp_auth_deinit(&client); hc_enp_session_deinit(&lamp);
    assert(!lamp.boot_id && !lamp.auth.ready);
    return 0;
}
"""

def main():
    with tempfile.TemporaryDirectory() as folder:
        tmp=Path(folder)
        (tmp/"esp_err.h").write_text("#pragma once\ntypedef int esp_err_t;\n")
        (tmp/"esp_random.h").write_text("#pragma once\n#include <stddef.h>\nvoid esp_fill_random(void*,size_t);\n")
        (tmp/"fixture.c").write_text(FIXTURE)
        src=ROOT/"main/communication"
        subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-O1","-g",
                        "-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",
                        "-I",str(tmp),"-I",str(src),str(src/"enp_codec.c"),str(src/"enp_auth.c"),
                        str(src/"hc_enp_session.c"),str(tmp/"fixture.c"),"-lmbedcrypto",
                        "-o",str(tmp/"test")],check=True)
        subprocess.run([str(tmp/"test")],check=True)
    print("PASS: authenticated lamp INIT/CHALLENGE, MAC/key binding, duplicate/lifetime bounds")
    print("NOT RUN: target RNG, actual ESP-NOW, complete session or command authorization")


if __name__ == "__main__":
    main()
