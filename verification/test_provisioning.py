"""Focused lamp provisioning format test; synthetic credentials only."""
import importlib.util
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("provision_network", ROOT / "tools/provision_network.py")
provision = importlib.util.module_from_spec(spec)
spec.loader.exec_module(provision)

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hc_provisioning.h"
#include "nvs.h"
#include "esp_mac.h"
#include "nvs_flash.h"

static unsigned char data[HC_PROVISION_MAX_SIZE+1];
static size_t length;
static int missing;
static const unsigned char mac[6] = {2,0,0,0,0,1};
esp_err_t esp_read_mac(uint8_t *p, esp_mac_type_t t)
{ assert(t == ESP_MAC_WIFI_STA); memcpy(p,mac,6); return ESP_OK; }
esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_open(const char *n, nvs_open_mode_t mode, nvs_handle_t *h)
{ assert(!strcmp(n,"enp") && mode == NVS_READONLY); *h=1; return missing==1 ? ESP_ERR_NVS_NOT_FOUND : ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h,const char *k,void *out,size_t *n)
{ assert(h==1 && !strcmp(k,"config")); if(missing==2) return ESP_ERR_NVS_NOT_FOUND;
  if(*n<length) return ESP_ERR_INVALID_SIZE;
  memcpy(out,data,length); *n=length; return ESP_OK; }
void nvs_close(nvs_handle_t h) { assert(h==1); }
static void cleared(const hc_provisioning_t *p)
{ const unsigned char *b=(const unsigned char *)p; for(size_t i=0;i<sizeof(*p);++i) assert(!b[i]); }
int main(int argc,char **argv)
{
    assert(argc==2); FILE *f=fopen(argv[1],"rb"); assert(f);
    length=fread(data,1,sizeof(data),f); assert(!ferror(f)); fclose(f);
    hc_provisioning_t p;
    assert(hc_provisioning_load(&p)==ESP_OK);
    assert(p.device_id==1 && p.physical_count==2 && p.logical_count==2);
    assert(p.logical[0].id==2 && p.logical[0].permissions==3);
    assert(p.logical[1].id==3 && p.logical[1].permissions==1);
    hc_provisioning_clear_radio_keys(&p);
    for(size_t i=0;i<sizeof(p.pmk);++i) assert(!p.pmk[i]);
    assert(p.logical[0].key[0] || p.logical[0].key[1] || p.logical[0].key[2]);
    for(size_t n=0;n<length;++n) { assert(!hc_provisioning_decode(data,n,mac,&p)); cleared(&p); }
    unsigned char wrong[6]={2,0,0,0,0,9};
    assert(!hc_provisioning_decode(data,length,wrong,&p)); cleared(&p);
    data[4]=2; assert(!hc_provisioning_decode(data,length,mac,&p)); cleared(&p); data[4]=1;
    data[5]=7; assert(!hc_provisioning_decode(data,length,mac,&p)); cleared(&p); data[5]=2;
    const size_t physical=41+data[40], logical=physical+44;
    data[logical+8]=2; assert(!hc_provisioning_decode(data,length,mac,&p)); cleared(&p); data[logical+8]=0;
    data[logical+10]=4; assert(!hc_provisioning_decode(data,length,mac,&p)); cleared(&p); data[logical+10]=3;
    memset(data+physical+6,0,16); assert(hc_provisioning_load(&p)==ESP_ERR_INVALID_ARG); cleared(&p);
    missing=1; assert(hc_provisioning_load(&p)==ESP_ERR_NOT_FOUND); cleared(&p);
    missing=2; assert(hc_provisioning_load(&p)==ESP_ERR_NOT_FOUND); cleared(&p);
    return 0;
}
"""

def main():
    registry = {"version": 1, "devices": [
        {"id": 1, "name": "Lamp", "mac": "02:00:00:00:00:01", "type": "lamp",
         "role": "executor", "permissions": ["READ"]},
        {"id": 2, "name": "Peer", "mac": "02:00:00:00:00:02", "type": "remote",
         "role": "controller", "permissions": ["READ", "CONTROL"]},
        {"id": 3, "name": "Other", "mac": "02:00:00:00:00:03", "type": "lamp",
         "role": "executor", "permissions": ["READ"]}]}
    master = bytes(range(32))
    configs = provision.make_configs(master, registry)
    a, b = configs[1][0], configs[2][0]
    pa, pb = 41+a[40], 41+b[40]
    assert a[pa+6:pa+22] == b[pb+6:pb+22]
    assert a[pa+44+11:pa+44+43] == b[pb+44+11:pb+44+43]
    c = configs[3][0]
    pc = 41+c[40]
    assert a[22:38] == b[22:38] == c[22:38] == provision.derive(master, b"PMK\0", 16)
    # Pair isolation and unchanged link derivation when adding a device.
    assert a[pa+28:pa+44] == c[pc+6:pc+22]
    assert a[pa+6:pa+22] != a[pa+28:pa+44]
    assert a[pa+44+54:pa+44+86] == c[pc+44+11:pc+44+43]
    assert a[pa+44+11:pa+44+43] != a[pa+44+54:pa+44+86]
    two = provision.make_configs(master, dict(registry, devices=registry["devices"][:2]))[1][0]
    assert two[22:38] == a[22:38]
    assert two[pa:pa+22] == a[pa:pa+22]
    assert two[pa+22:pa+65] == a[pa+44:pa+87]
    rotated = provision.make_configs(bytes(range(1,33)), registry)
    assert rotated[1][0][22:38] != a[22:38]
    assert rotated[1][0][22:38] == rotated[2][0][22:38]
    assert len(a) <= 479
    assert a == provision.make_configs(master, dict(registry, devices=registry["devices"][::-1]))[1][0]
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        (tmp/"esp_err.h").write_text("#pragma once\n#include <stdint.h>\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n#define ESP_ERR_INVALID_ARG 0x102\n#define ESP_ERR_INVALID_SIZE 0x104\n#define ESP_ERR_NOT_FOUND 0x105\n#define ESP_ERR_NVS_NOT_FOUND 0x1102\n")
        (tmp/"nvs.h").write_text('#pragma once\n#include <stddef.h>\n#include "esp_err.h"\ntypedef unsigned nvs_handle_t;\ntypedef int nvs_open_mode_t;\n#define NVS_READONLY 0\nesp_err_t nvs_open(const char*,nvs_open_mode_t,nvs_handle_t*);\nesp_err_t nvs_get_blob(nvs_handle_t,const char*,void*,size_t*);\nvoid nvs_close(nvs_handle_t);\n')
        (tmp/"nvs_flash.h").write_text('#pragma once\n#include "esp_err.h"\nesp_err_t nvs_flash_init(void);\n')
        (tmp/"esp_mac.h").write_text('#pragma once\n#include "esp_err.h"\ntypedef int esp_mac_type_t;\n#define ESP_MAC_WIFI_STA 0\nesp_err_t esp_read_mac(uint8_t*,esp_mac_type_t);\n')
        (tmp/"fixture.c").write_text(HARNESS)
        (tmp/"record.bin").write_bytes(a)
        src = ROOT/"main/communication"
        subprocess.run(["gcc","-std=c11","-Wall","-Wextra","-Werror","-O1","-g",
                        "-fsanitize=address,undefined","-fno-sanitize-recover=all","-no-pie",
                        "-I",str(tmp),"-I",str(src),str(src/"hc_provisioning.c"),
                        str(tmp/"fixture.c"),"-lmbedcrypto","-o",str(tmp/"test")],check=True)
        subprocess.run([str(tmp/"test"),str(tmp/"record.bin")],check=True)
    print("PASS: synthetic deterministic provisioning, common network PMK, distinct shared per-link keys, lamp NVS decode/reject paths")
    print("NOT RUN: actual NVS image generator, flash, SDK MAC/radio, RF")


if __name__ == "__main__":
    main()
