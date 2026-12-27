// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m2_base.h"
#include "m3_services.h"
#include <assert.h>
#include <string.h>

enum { Z5_RUNNING, Z5_SHUTDOWN_DRAIN, Z5_SAFE_FORMAT=1, FEATURES=0 };
static unsigned guard=1, z5_full_diag[]={1}, phase, seen, writes, opens, closes, generation;
static _Atomic unsigned format;
static bool present=true, drain, aborted, locked, readonly, change, cancelled;
static const char *allowed;
char z5_drive;
#define W(n) (&format)
static bool z5_cancelled(unsigned g) { return !g || cancelled; }
static bool z5_aborted(void) { return aborted; }
static bool same_card(void *ctx) { (void)ctx; return present; }
static bool media(void *ctx) { return same_card(ctx) && !phase; }
static unsigned z5_state(unsigned g) { assert(g); return phase; }
static bool running(void) { return !drain && !aborted; }
M3Media m3_media(void) { return (M3Media){NULL,generation,z5_drive}; }
bool m3_lock(bool card) { assert(card && !locked); return locked=true; }
void m3_unlock(bool card) { assert(card && locked); locked=false; }
static bool power(const Z5PowerCache *c,Z5PowerSnapshotV1 *s,Z5External *ext) {
    (void)c;
    *ext=(Z5External){0};
    *s=(Z5PowerSnapshotV1){.abi=Z5_POWER_ABI,.bytes=sizeof *s,.valid=1,.battery_status=Z5_BATT_OK};
    s->slot[0].valid=1;
    s->slot[0].charge_pct=10;
    return true;
}
M3Power m3_power={.read=power};
typedef int32_t (*Open)(const char *,unsigned,unsigned);
typedef uint32_t (*Close)(int32_t);
static int32_t mock_open(const char *p,unsigned flags,unsigned mode) {
    assert(locked && !strcmp(p,allowed) && !mode);
    ++opens;
    if (change) ++generation;
    if (flags) {
        assert(!seen && flags==0x301);
        if (readonly) return -1;
        ++writes;
        seen=1;
    }
    return seen ? 8 : (int32_t)0x80000010u;
}
static uint32_t mock_close(int32_t fd) { assert(locked && fd==8); ++closes; return 0; }
static uint32_t mock_remove(const char *p) {
    assert(locked && !strcmp(p,allowed) && seen);
    if (readonly) return 1;
    ++writes;
    seen=0;
    return 0;
}
#define FN(name,type) ((type)name)
#define Z5_OPEN mock_open
#define Z5_CLOSE mock_close
#define Z5_UNLINK mock_remove
#include "settings.h"

static unsigned attempt(unsigned bit) {
    assert(m3_settings_request(bit));
    assert(!m3_settings_request(bit));
    settings_tick();
    assert(!locked && !(m3_settings_status()&M3_PENDING));
    return m3_settings_status();
}
int main(void) {
    assert(!m3_settings_request(M3_SAFE));
    for (char d='A';d<='B';++d) {
        z5_drive=d;
        for (unsigned bit=1;bit<=2;++bit) {
            char root[]="A:\\SAFE.FLG", vnvm[]="A:\\FENESTRA\\VNVM.ON";
            root[0]=vnvm[0]=d;
            allowed=bit==M3_SAFE ? root : vnvm;
            settings=M3_READY;
            opens=closes=writes=0;
            assert(!m3_settings_request(3));
            phase=Z5_SHUTDOWN_DRAIN;
            assert(attempt(bit)&M3_FAILED);
            phase=Z5_RUNNING;
            drain=true;
            assert(attempt(bit)&M3_FAILED);
            drain=false;
            format=1;
            assert(attempt(bit)&M3_FAILED);
            format=0;
            present=false;
            assert(attempt(bit)&M3_FAILED);
            present=true;
            cancelled=true;
            assert(attempt(bit)&M3_FAILED);
            cancelled=false;
            aborted=true;
            assert(attempt(bit)&M3_FAILED);
            aborted=false;
            assert(!opens);
            change=true;
            assert(attempt(bit)&M3_FAILED);
            change=false;
            m3_power.users[0].floor=20;
            assert(attempt(bit)&M3_LOW_POWER);
            m3_power.users[0].floor=0;
            readonly=true;
            assert(attempt(bit)&M3_FAILED);
            readonly=false;
            assert(!seen && !writes);
            assert(attempt(bit)==(M3_FORMAT|M3_READY|bit));
            assert(seen && writes==1 && closes==2);
            m3_power.users[0].floor=20;
            assert(attempt(bit)&M3_LOW_POWER);
            m3_power.users[0].floor=0;
            readonly=true;
            assert(attempt(bit)&M3_FAILED);
            readonly=false;
            assert(seen && writes==1);
            assert(attempt(bit)==(M3_FORMAT|M3_READY));
            assert(!seen && writes==2);
        }
    }
    return 0;
}
