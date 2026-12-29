// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Build v5 without any boot marker service. Exercise the real UX transaction
 * with foreign temp names, media loss and a post-commit read fault. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v050/ux.h"
#include "z5_atomic.h"
#include "zsp/zsp_catalog.h"
#include "m3_boot.h"
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"UX line %d: %s\n",__LINE__,#e); abort(); } } while (0)
#define Z5_NO_FILE 0x80000010u
typedef struct { unsigned generation; char drive; } M3Media;
typedef int (*Open)(const char *,unsigned,unsigned);
typedef unsigned (*Close)(int);
static struct { _Atomic unsigned mode,error,saves,request; } ux;
static const char z5_drive='B';
static bool held,lost,own;
static unsigned foreign,probes,creates,unlinks,fault;
static UxConfig disk,tmp;
static const char cfg[]="B:\\FENESTRA\\UX.CFG";
static char name[]="B:\\FENESTRA\\UX.TMP";
static bool m3_lock(bool card) { CHECK(card && !held); held=true; return true; }
static void m3_unlock(bool card) { CHECK(card && held); held=false; }
static M3Media m3_media(void) { return (M3Media){1,'B'}; }
static bool owner_live(void) { return !lost; }
static bool ticket(void) { return owner_live(); }
static bool m3_mutable(const M3Media *m) { return held && m->generation==1 && ticket(); }
static int open_file(const char *p,unsigned f,unsigned a) {
    CHECK(held && !a && ticket() && !own);
    if (!f) {
        name[sizeof name-2]=probes ? (char)('0'+probes):'P';
        CHECK(probes<10 && !strcmp(p,name));
        if (fault==1) return -9;
        return probes++<foreign ? 7:(int)Z5_NO_FILE;
    }
    CHECK(f==0x301u && probes==foreign+1 && !strcmp(p,name));
    if (fault==2) return -9;
    own=true;
    creates++;
    return 8;
}
static unsigned close_file(int fd) {
    CHECK(held && ticket() && fd==(own ? 8:7));
    return fault==4;
}
static unsigned private_write(const M3Media *m,int fd,const uint8_t *p,unsigned n,unsigned *out) {
    CHECK(m3_mutable(m) && own && fd==8 && n==sizeof tmp);
    memcpy(&tmp,p,n);
    *out=n-(fault==3);
    lost=fault==6;
    return 0;
}
static unsigned m3_remove(const char *p) {
    CHECK(held && own && ticket() && !strcmp(p,name));
    own=false;
    unlinks++;
    return 0;
}
static unsigned rename_file(const char *p,const char *dst) {
    CHECK(held && ticket() && own && !strcmp(p,name) && !strcmp(dst,cfg));
    if (fault==5) return 1;
    disk=tmp;
    own=false;
    return 0;
}
#define guard NULL
static int load(void *s,void *g,const char *p,uint8_t *out,unsigned n,unsigned *actual) {
    CHECK(!s && !g && ticket() && n==sizeof disk);
    bool final=!strcmp(p,cfg);
    CHECK(final || (own && !strcmp(p,name)));
    if ((final && fault==7) || (!final && fault==8)) return -1;
    memcpy(out,final ? &disk:&tmp,n);
    *actual=n;
    return 0;
}
unsigned ux_pending(void) { return ux.request; }
unsigned ux_mode(void) { return ux.mode; }
static bool ux_load_lut(void) { return fault!=9; }
#define FN(id,t) ((t)mock_##id)
#define mock_Z5_OPEN open_file
#define mock_Z5_CLOSE close_file
#define mock_0x402e6f10 rename_file
#include "v050/ux_config.inc"

void boot_cases(void) {
    CHECK(sizeof m3_sd_log==20 && !m3_sd_log.reserved[0] && !m3_sd_log.reserved[1]);
    for (unsigned test=0;test<=20;test++) {
        foreign=test<=10 ? test:0;
        fault=test<=10 ? 0:test-10;
        if (fault==10) { fault=4; foreign=1; }
        probes=creates=unlinks=0;
        own=lost=false;
        disk=(UxConfig){UX_MAGIC,UX_CFG_VERSION,14,0};
        disk.crc=zsp_crc((const uint8_t *)&disk,12);
        ux.mode=14;
        ux.request=1;
        ux.saves=0;
        ux_tick();
        bool commit=(!fault && foreign<10) || fault==7;
        CHECK(!held && !ux.request && ux.saves==commit);
        CHECK(ux.error==(fault==9 ? 2:fault==7 ? 3:!commit));
        CHECK(ux.mode==(commit ? 15u:14u) && disk.mode==ux.mode);
        CHECK(own==lost && unlinks+own+commit==creates);
        if (!fault) CHECK(probes==(foreign==10 ? 10:foreign+1));
        lost=false;
        fault=0;
        ux.mode=0;
        ux_restore_cfg();
        CHECK(ux.mode==disk.mode);
        disk.crc^=1;
        ux.mode=0;
        ux_restore_cfg();
        CHECK(!ux.mode);
    }
    puts("v5 no boot marker, UX.TMP/TM1..9, rollback, owner loss, readback and CRC passed");
}
