// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <string.h>
#include "m2_sd.h"
#include "z5_slim_menu_text.h"
#define CHECK(test) do { if (!(test)) { fprintf(stderr, "line %d: %s\n", __LINE__, #test); return 1; } } while (0)

Z5PowerCache z5_power_cache;
enum { LABEL_HELLO=3016, LABEL_ACTION=3017, TITLE_MAX=40 };
static struct {
    z5_slim_text_table texts;
    z5_dynamic_text power, action;
    uint16_t power_rendered[TITLE_MAX], rendered[TITLE_MAX];
} storage, *ui = &storage;
#include "fenestra_resources.h"
#include "fenestra_core_runtime.h"
#include "session.h"
typedef struct { FxPlatformOwner owner; SessionTrace *log; uint32_t open_errors; } Worker;
#include "m2_functions.h"

/* The card provider must never be invoked by the power binding. */
FxResult fx_native_resource(void *ctx, uint32_t op, const FxNamedBinding *b, FxPlatformOwner *o,
        uint64_t token, uint64_t *cookie, const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)op; (void)b; (void)o; (void)token; (void)cookie; (void)q; (void)a;
    return FX_CAPABILITY;
}

static int power_exchange(uint32_t caps, const Z5PowerSnapshotV1 *expected) {
    Worker w = {0};
    FxPlatform platform = {.abi=FX_PLATFORM_ABI,.count=1,.bindings=power_binding,
                           .io={.context=&w,.resource=resource}};
    CHECK(fx_platform_init(&w.owner, &platform, 2, 1, caps) == FX_OK);
    FxServiceOwner service;
    fx_service_init(&service, 2, 1, caps, (FxServiceBackend){&w, dispatch, NULL});
    FxServiceReply a = {0};
    FxServiceRequest q = {.sequence=1,.generation=1,.operation=FX_S_PLATFORM,
                          .arg={FX_BIND_OPEN,1},.bytes=64,.data="camera.power.detail"};
    FxResult r = fx_service_dispatch(&service, &q, &a);
    if (!expected) {
        CHECK(r == FX_CAPABILITY);
    } else {
        CHECK(r == FX_OK && a.value[0] && a.value[1] == FX_BIND_DEVICE && a.value[2] == FX_CALL_DEVICE);
        q = (FxServiceRequest){.sequence=2,.generation=1,.operation=FX_S_PLATFORM,
                               .arg={FX_BIND_CALL,a.value[0]}};
        CHECK(fx_service_dispatch(&service, &q, &a)==FX_OK && a.bytes==48);
        CHECK(!memcmp(a.data, expected, 48) && !a.value[0] && !a.value[1] && !a.value[2] && !a.value[3]);
        q.sequence=3;
        q.arg[0]=FX_BIND_CLOSE;
        CHECK(fx_service_dispatch(&service, &q, &a)==FX_OK);
    }
    fx_platform_destroy(&w.owner);
    return 0;
}

static Z5RawPowerInfo140 raw;
static uint32_t status;
static int32_t degrees;
static bool measured;
static void info(void *ctx, Z5RawPowerInfo140 *out) { (void)ctx; *out = raw; }
static void battery(void *ctx, uint32_t *out) { (void)ctx; *out = status; }
static bool temp(void *ctx, int32_t *out) {
    (void)ctx;
    if (measured) *out = degrees;
    return measured;
}

int main(void) {
    const char *logs[] = {"other", "FK754 MISSING", "FK754 SAFE", "FK754 NO_MAP",
        "FK754 VERIFIED_READONLY", "FK754 VERIFIED_CUSTOM", "FK754 UNKNOWN_MODEL",
        "FK754 BAD_REQ", "FK754 IO", "FK754 GRAPH", "FK754 BODY_CRC", "FK754 FP16",
        "FK754 FORMAT", "FK754 SHORT", "FK754 TRAILING", "FK754 HEADER_CRC"};
    for (unsigned i=0; i<sizeof logs/sizeof logs[0]; ++i)
        CHECK(classify_log(logs[i]) == (i > 9 ? 9 : i));
    CHECK(!classify_log("") && !classify_log("FK754 ") && !classify_log("FK754X IO"));
    Z5PowerSource src = {NULL, info, battery, temp};
    z5_power_cache_init(&z5_power_cache);
    uint64_t cookie = 0;
    FxServiceRequest q = {0};
    FxServiceReply a = {0};
    CHECK(power_resource(FX_RESOURCE_ATTACH, &cookie, NULL, NULL) == FX_OK);
    CHECK(power_resource(FX_RESOURCE_CALL, &cookie, &q, &a) == FX_EMPTY && !a.bytes);
    CHECK(!z5_power_poll_task_update(&z5_power_cache, NULL));
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    Z5PowerSnapshotV1 s;
    CHECK(z5_power_hud_read_snapshot(&z5_power_cache, &s) && !s.valid);
    char title[41] = {0};
    power_title(title, 40, &s);
    CHECK(!strcmp(title, "Hello"));
    uint16_t halves[80], actions[80];
    z5_slim_text_slot slots[4] = {{0}, {.dynamic=&ui->power}, {.dynamic=&ui->action}, {0}};
    ui->texts = (z5_slim_text_table){slots,4,true};
    CHECK(z5_slim_text_init(&ui->power, halves, 40) && update_power(NULL));
    CHECK(z5_slim_text_init(&ui->action, actions, 40) && z5_slim_text_update(&ui->action,"Press 3"));
    raw.valid = 1;
    /* Real Z5II C 1.20 BatteryCheckService writes 0 to slot[0].auth_valid on body battery. */
    raw.usb_charge_state = 1;
    raw.slot[0] = (Z5RawPowerSlot40){.info_valid=0,.auth_valid=0,.charge_pct=87,.shots=12345};
    status = Z5_BATT_OK; measured = true; degrees = 32;
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    CHECK(power_resource(FX_RESOURCE_CALL, &cookie, &q, &a) == FX_OK && a.bytes == 48);
    memcpy(&s, a.data, sizeof s);
    CHECK(s.abi==1 && s.bytes==48 && s.slot[0].shots==12345 && s.slot[0].charge_pct==87);
    power_title(title, 40, &s);
    CHECK(!strcmp(title, "Hello | Body 87% 32C"));
    /* Also verify body fallback when status==0 with live usb_charge_state==1, and error rejection. */
    status = Z5_BATT_NONE;
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    CHECK(z5_power_hud_read_snapshot(&z5_power_cache, &s) && s.slot[0].valid == 1);
    power_title(title, 40, &s);
    CHECK(!strcmp(title, "Hello | Body 87% 32C"));
    status = Z5_BATT_ERROR;
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    CHECK(z5_power_hud_read_snapshot(&z5_power_cache, &s) && !s.slot[0].valid);
    power_title(title, 40, &s);
    CHECK(!strcmp(title, "Hello"));
    status = Z5_BATT_OK;
    raw.grip_attached=1; raw.active_slot=1;
    raw.slot[1] = (Z5RawPowerSlot40){.info_valid=1,.auth_valid=1,.charge_pct=100,.shots=12345};
    raw.usb_charge_state=4; raw.ac_power=1; degrees=-128;
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    CHECK(z5_power_hud_read_snapshot(&z5_power_cache, &s));
    CHECK(memcmp(&s,a.data,48) && a.data[25]==87 && !a.data[5]);
    power_title(title,40,&s);
    CHECK(!strcmp(title,"Hello | GripA 100% -128C USB-PD AC"));
    CHECK(!power_exchange(FX_SDK_QUERY | FX_SDK_BINDING, &s));
    CHECK(!power_exchange(FX_SDK_QUERY, NULL));
    CHECK(!power_exchange(FX_SDK_BINDING, NULL));
    for (size_t cap=1; cap<=40; ++cap) {
        char bounded[41];
        memset(bounded,'!',sizeof bounded);
        power_title(bounded,cap,&s);
        CHECK(!strncmp(bounded,title,cap-1) && bounded[cap]=='!' && strlen(bounded)<cap);
    }
    CHECK(z5_slim_text_update(&ui->power,"Hello | 0123456789012345678901234567890123456789"));
    const uint16_t *ptr;
    uint32_t bytes;
    CHECK(z5_slim_text_resolve(&ui->texts,0,LABEL_HELLO,&ptr,&bytes,NULL,NULL)==Z5_TEXT_BORROWED);
    CHECK(bytes==78 && !ptr[39]);
    z5_slim_text_release(&ui->power,ptr);
    for (unsigned i=0;i<1000;++i) {
        CHECK(update_power(i%2 ? &s : NULL));
        z5_slim_text_hook(0,LABEL_HELLO,&ptr,&bytes);
        CHECK(ptr==ui->power_rendered && bytes==2*(i%2 ? strlen(title) : 5) && !ptr[bytes/2]);
        z5_slim_text_hook(0,LABEL_ACTION,&ptr,&bytes);
        CHECK(ptr==ui->rendered && bytes==14);
        CHECK(!ui->power.readers[0] && !ui->power.readers[1] &&
              !ui->action.readers[0] && !ui->action.readers[1]);
    }
    raw.slot[1].charge_pct=101;
    CHECK(z5_power_poll_task_update(&z5_power_cache, &src));
    CHECK(z5_power_hud_read_snapshot(&z5_power_cache,&s) && !s.slot[1].valid);
    power_title(title,40,&s);
    CHECK(!strcmp(title,"Hello"));
    atomic_store(&z5_power_cache.sequence,1);
    CHECK(!z5_power_hud_read_snapshot(&z5_power_cache,&s));
    q.arg[2]=1;
    CHECK(power_resource(FX_RESOURCE_CALL,&cookie,&q,&a)==FX_ARGUMENT);
    q.arg[2]=0; q.bytes=1;
    CHECK(power_resource(FX_RESOURCE_CALL,&cookie,&q,&a)==FX_ARGUMENT);
    CHECK(power_resource(FX_RESOURCE_DETACH,&cookie,NULL,NULL)==FX_OK && !cookie);
    CHECK(power_resource(FX_RESOURCE_CALL,&cookie,&q,&a)==FX_STALE);
    return 0;
}
