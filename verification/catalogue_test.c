#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hc_enp_catalogue.h"
#include "animation_registry.h"

static const hc_animation_parameter_descriptor_t white_param = {
    .id=2,.name="Color Temperature",.units="K",.minimum=2700,.maximum=6500,
    .default_value=4000,.step=100,.behavior=HC_ANIMATION_PARAMETER_CLAMP};
static const hc_animation_parameter_descriptor_t wave_param = {
    .id=3,.name="Dynamics",.units="steps",.minimum=-10,.maximum=10,
    .default_value=0,.step=1,.behavior=HC_ANIMATION_PARAMETER_WRAP};
static const hc_animation_descriptor_t registry[] = {
    {.id=1,.name="White Light",.parameters=&white_param,.parameter_count=1,.primary_parameter_id=2},
    {.id=HC_ANIMATION_DIAG_PROGRESSIVE_FILL,.name="Not advertised"},
    {.id=2,.name="Wave",.parameters=&wave_param,.parameter_count=1,.primary_parameter_id=3,.frame_interval_us=33333},
};
esp_err_t hc_animation_registry_validate(void) { return ESP_OK; }
esp_err_t hc_animation_registry_count(size_t *n) { *n=3; return ESP_OK; }
esp_err_t hc_animation_registry_at(size_t i,const hc_animation_descriptor_t **d)
{ if(i>=3) return ESP_ERR_NOT_FOUND; *d=&registry[i]; return ESP_OK; }

static unsigned le32(const uint8_t *p)
{ return (unsigned)p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24; }

int main(void)
{
    hc_catalogue_t c;
    hc_catalogue_identity_t identity={.device_id=1,.device_type=1,.mac={2,0,0,0,0,1},
        .name="HoneyComb",.hardware_revision="",.firmware_version="1.5.0",
        .mcu="ESP32",.build_id="fixture"};
    assert(hc_catalogue_init(&c,&identity));
    uint8_t summary[92], chunk[153], again[153];
    size_t written;
    assert(hc_catalogue_summary(&c,true,summary,sizeof(summary),&written) && written==92);
    assert(fwrite(summary,1,written,stdout)==written);
    for(unsigned id=1;id<=7;++id) {
        unsigned size=le32(summary+1+(id-1)*13+5);
        assert(size && size<=16384);
        assert(!hc_catalogue_chunk(&c,id,size,1,chunk,sizeof(chunk)));
        assert(!hc_catalogue_chunk(&c,id,0,0,chunk,sizeof(chunk)));
        assert(!hc_catalogue_chunk(&c,id,0,154,chunk,sizeof(chunk)));
        assert(!hc_catalogue_chunk(&c,id,UINT32_MAX,1,chunk,sizeof(chunk)));
        assert(!hc_catalogue_chunk(&c,id,size-1,2,chunk,sizeof(chunk)));
        assert(!hc_catalogue_chunk(&c,id,0,1,chunk,0));
        for(unsigned offset=0;offset<size;) {
            unsigned n=size-offset>153?153:size-offset;
            assert(hc_catalogue_chunk(&c,id,offset,n,chunk,sizeof(chunk)));
            for(unsigned k=0;k<n;++k) {
                assert(hc_catalogue_chunk(&c,id,offset+k,1,again,sizeof(again)));
                assert(again[0]==chunk[k]);
            }
            assert(fwrite(chunk,1,n,stdout)==n);
            offset+=n;
        }
    }
    assert(!hc_catalogue_chunk(&c,0,0,1,chunk,sizeof(chunk)));
    assert(!hc_catalogue_chunk(&c,8,0,1,chunk,sizeof(chunk)));
    assert(hc_catalogue_summary(&c,false,chunk,1,&written) && written==1 && chunk[0]==0);
    assert(!hc_catalogue_summary(&c,true,chunk,91,&written) && written==0);
    identity.name="\xc0\x80";
    assert(!hc_catalogue_init(&c,&identity));
    assert(!hc_catalogue_summary(&c,true,summary,sizeof(summary),&written));
    identity.name="HoneyComb"; identity.device_id=0;
    assert(!hc_catalogue_init(&c,&identity));
    return 0;
}
