// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <string.h>
#include "m2_sd.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\\n",__LINE__,#x); return 1; } } while (0)
Z5PowerCache z5_power_cache;
static unsigned p4,p5,order,valid=1;
static void info(void *ctx,Z5RawPowerInfo140 *raw) {
    (void)ctx;
    *raw=(Z5RawPowerInfo140){.valid=valid,.usb_charge_state=4,.ac_power=1,
                            .slot={{.charge_pct=51}}};
    order=1;
}
static void status(void *ctx,uint32_t *s) { (void)ctx; *s=Z5_BATT_OK; order=order*10+4; }
static bool temp(void *ctx,int32_t *c) { (void)ctx; *c=23; return true; }
static uint32_t prop(void *ctx,uint32_t id) {
    (void)ctx;
    order=order*10+(id==0x4f00?2:id==0x5a00?3:0);
    return id==0x4f00 ? p4 : p5;
}
int main(void) {
    Z5PowerSource src={NULL,info,status,temp,prop};
    z5_power_cache_init(&z5_power_cache);
    for (valid=0;valid<=1;++valid) for (p4=0;p4<=3;++p4) for (p5=0;p5<=2;++p5) {
        CHECK(z5_power_poll_task_update(&z5_power_cache,&src) && order==1234);
        Z5PowerSnapshotV1 s;
        Z5External ext;
        CHECK(z5_power_read_local(&z5_power_cache,&s,&ext));
        CHECK(ext.known==(valid && p4<=2 && p5<=1));
        CHECK(ext.active==(ext.known && (p4==1 || p5==1)));
        char title[48];
        power_title(title,sizeof title,&s,ext);
        CHECK(!strcmp(title,!valid?"Hello":ext.active?"Hello | Body 51% 23C EXT":"Hello | Body 51% 23C"));
        uint64_t cookie=1;
        FxServiceRequest req={0};
        FxServiceReply rep={0};
        CHECK(power_resource(FX_RESOURCE_CALL,&cookie,&req,&rep)==FX_OK && rep.bytes==48);
        CHECK(!memcmp(rep.data,&s,48) && !rep.data[21] && !rep.data[22] && !rep.data[23]);
        if (valid) CHECK(s.usb_charge_state==4 && s.ac_power==1);
    }
    return 0;
}
