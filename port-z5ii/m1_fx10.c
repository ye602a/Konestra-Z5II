// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdint.h>
#include <stdatomic.h>

enum { MAPPED=1, CHANGED=2, POOL=4, SLIM=8, MOUNTED=16 };
typedef struct {
    char magic[4];
    uint32_t version, length, flags, begin, end;
    uint64_t free;
    uint32_t step, mount;
    uint8_t reserved[16];
    char project[32], tag[24];
    uint8_t padding[16];
} Header;
_Static_assert(sizeof(Header)==128, "FX10 header");

static int pool_bounds(uintptr_t base, uint32_t size, uintptr_t handle) {
    return base >= 0xa1702b000 && base < 0xa17b2b000 && size >= 48 &&
        size <= 0xa17b2b000 - base && !(handle & 7) &&
        handle >= base && handle-base <= size-48;
}

/* Low byte counts concurrent writers. Each end adds 255, advancing the
 * high 24-bit epoch and dropping a writer in the same atomic operation. */
static uint32_t sequence(const volatile uint8_t *page) {
    uint32_t v = atomic_load((const volatile _Atomic uint32_t *)(page+0x688));
    return ((v >> 8) << 1) | !!(v & 255u);
}

static void snapshot(uint8_t *out, const volatile uint8_t *page, uint64_t tail,
                     uint32_t step, uint32_t mounted
#ifdef Z5_M2_FULL
                     , int full
#endif
                     ) {
    for (unsigned i=0; i<4096; ++i) out[i]=0;
    Header h = {.magic={'F','X','1','0'}, .version=1, .length=4096, .step=step, .mount=mounted,
                .project="fenestra-z5ii v0.1.0-m1", .tag=Z5_BUILD_TAG};
    if (tail <= 0xb00000) { h.flags |= POOL; h.free=tail; }
    if (mounted) h.flags |= MOUNTED;
    if (page) {
        h.flags |= MAPPED;
        h.begin = sequence(page);
#ifdef Z5_M2_FULL
        /* Do not start copying the extension midway through first publication. */
        full = full && atomic_load((const volatile _Atomic uint32_t *)(page+0x700))==0x3246324du;
#endif
        /* Allow only scalar spans. Control +8 is also a pointer in ABI 3.
         * Neither the callback nor any reserved, alias or fault address is copied. */
        static const uint16_t spans[][2] = {
            {0,8}, {16,40}, {0x100,0x130}, {0x140,0x158}, {0x160,0x178}, {0x180,0x188},
            {0x200,0x258}, {0x278,0x458}, {0x478,0x680}
#ifdef Z5_M2_FULL
            , {0x700,0x748} /* M2F2 plus exactly 17 scalar words */
#ifdef Z5_M4
            , {0x7a0,0x7c0} /* M4RO, mode, submit/complete, DMA, reset, unknown, low */
#endif
#endif
        };
        for (unsigned pass=0; pass<2; ++pass) {
            atomic_thread_fence(memory_order_seq_cst);
            for (unsigned i=0; i<sizeof spans/sizeof spans[0]; ++i) {
#ifdef Z5_M2_FULL
#ifdef Z5_M4
                if (spans[i][0]>=0x700 && !full) continue;
#else
                if (spans[i][0]==0x700 && !full) continue;
#endif
#endif
                for (unsigned j=spans[i][0]; j<spans[i][1]; ++j) {
                    unsigned k = j<40 ? j+128 : j;
                    if (!pass) out[k] = page[j];
                    else if (out[k]!=page[j]) h.flags |= CHANGED;
                }
            }
        }
        atomic_thread_fence(memory_order_seq_cst);
        uint32_t magic, publication;
        __builtin_memcpy(&magic,out+0x600,sizeof magic);
        __builtin_memcpy(&publication,out+0x604,sizeof publication);
        if (magic==0x35554946u && publication==5 && !(out[0x84]&4u) &&
            atomic_load((const volatile _Atomic uintptr_t *)(page+0x680))) h.flags |= SLIM;
        h.end = sequence(page);
        if (h.begin!=h.end || (h.begin&1u)) h.flags |= CHANGED;
    }
    for (unsigned i=0; i<sizeof h; ++i) out[i]=((const uint8_t *)&h)[i];
}

#ifndef Z5_FX10_TEST
#include "dma_card.h"
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n) {
    for (size_t i=0; i<n; ++i) ((uint8_t *)dst)[i]=((const uint8_t *)src)[i];
    return dst;
}
#define LIVE(t, a) (*(const volatile t *)(a))
#define CONTROL ((const volatile uint8_t *)0x401ff000)
uint32_t m1_read(int32_t fd, void *dst, uint32_t n, uint32_t *got) {
    return z5_dma_read(fd, dst, n, got);
}

/* The C 1.20 SFN-only interface rejects four-character extensions
 * before lookup. Never treat a syntax error as absence. Independently
 * exhaust the directory, refusing even ambiguous FAT .FLA aliases. */
static int flag_candidate(const uint8_t *rec) {
    static const char target[]="SAFE.FLAG";
    for (unsigned wide=0; wide<2; ++wide) {
        unsigned n=0, ext=0;
        int match=1;
        for (; n<(wide ? 256u : 14u); ++n) {
            unsigned c = wide ? (unsigned)rec[14+2*n] + 256u*rec[15+2*n] : rec[n];
            if (!c) break;
            if (c>='a' && c<='z') c-=32;
            if (n>=9 || c!=(unsigned)target[n]) match=0;
            ext=(ext<<8)|(c&255u);
        }
        if (n==(wide ? 256u : 14u) || (!wide && !n && !rec[14] && !rec[15]) ||
            (match && n==9) || (!wide && ext==0x2e464c41u)) return 1;
    }
    return 0;
}

#ifdef Z5_M2_FULL
#include "z5_dual_slot.h"
static int directory_clear(unsigned index, volatile uint32_t *log, char letter) {
#else
static int directory_clear(unsigned index, volatile uint32_t *log) {
#endif
    static const char dirs[][16]={"A:\\","A:\\FWEXT","A:\\FENESTRA","A:\\FURRYKON"};
    int32_t fd=-1;
#ifdef Z5_M2_FULL
    char dir[16];
    memcpy(dir,dirs[index],sizeof dir);
    dir[0]=letter;
    uint32_t rc=((uint32_t (*)(const char *,int32_t *))0x402e7180)(dir,&fd);
#else
    uint32_t rc=((uint32_t (*)(const char *,int32_t *))0x402e7180)(dirs[index],&fd);
#endif
    log[2]=rc;
    if (rc==0x80000010u && index) return 1;
    if (rc || fd<0) return 0;
    int clear=0;
#ifdef Z5_M2_FULL
    for (unsigned n=0; n<4096 && !(LIVE(uint32_t,0x401ff004)&4); ++n) {
#else
    for (unsigned n=0; n<1024 && z5_media_ready(); ++n) {
#endif
        _Alignas(8) uint8_t rec[0x220];
        for (unsigned j=0; j<sizeof rec; ++j) rec[j]=0;
        rc=((uint32_t (*)(int32_t,void *))0x402e7230)(fd,rec);
        log[2]=rc;
        if (rc==0x80000030u) { clear=1; break; }
        if (rc) break;
        if (rec[0x20e] & 0x08u) continue; /* volume label */
        if (flag_candidate(rec)) {
            log[2]=1; /* ambiguous alias or explicit long name */
            break;
        }
    }
    return !((uint32_t (*)(int32_t))0x402e7280)(fd) && clear;
}

/* Checked before opening BOOT, Port and module files. In this VFS 1002
 * denotes pending drive state, not proof of a missing file. */
#ifdef Z5_M2_FULL
#define WORD(a,n) ((_Atomic uint32_t *)((a)+(n)))
static int live(void) {
    return !(atomic_load(WORD(CONTROL,4)) & 4) && !atomic_load(WORD(CONTROL,0x6a8));
}
static bool initialized(unsigned i) {
    return live() && i < 2 && atomic_load(WORD(CONTROL,28)) == 3;
}
static uint32_t probe_file(const char *path, bool allow_dir_fallback) {
    uintptr_t alias=LIVE(uintptr_t,0x401ff028);
    volatile uint32_t *log=(volatile uint32_t *)(alias+0x690);
    if (!live()) return UINT32_MAX;
    int32_t fd=((int32_t (*)(const char *,uint32_t,uint32_t))0x402e6a04)(path,0,0);
    unsigned i=path[3]=='S' ? 0 : path[4]=='W' ? 1 : path[4]=='E' ? 2 : 3;
    log[0]=i+1;
    log[1]=(uint32_t)fd;
    if (fd>=0) return ((uint32_t (*)(int32_t))0x402e6a64)(fd) ? UINT32_MAX : 0;
    if (allow_dir_fallback && (uint32_t)fd==0x80001001u) {
        if (directory_clear(i,log,path[0])) return Z5_NO_FILE;
        if (log[2]==1) return 0; /* explicit flag or unsafe alias */
    }
    return (uint32_t)fd;
}
static bool supported(uint32_t drive) { return drive=='A' || drive=='B'; }
/* The SDK authenticates the staged package before handoff. This predicate
 * only accepts a successful probe in the same live mount transaction. */
static bool candidate(const char *path) { return live() && supported((uint8_t)*path); }
uint32_t m2_resolve(uintptr_t alias) {
    Z5DualSlot s;
    z5_slot_init(&s);
    uint32_t gen=atomic_load(WORD(alias,0x6ac));
    uint32_t old=atomic_load(WORD(alias,0x6c8));
    uint32_t index=atomic_load(WORD(alias,0x6d0));
    if (index) {
        atomic_store(&s.drive_char,'A'+atomic_load(WORD(alias,0x6a0)));
        s.locked_index=index-1;
        s.accepted[0]=old&65535;
        s.accepted[1]=old>>16;
    }
    atomic_store(&s.slot_gen[0],gen&65535);
    atomic_store(&s.slot_gen[1],gen>>16);
    Z5SlotIO io={Z5_SLOT_CB,initialized,Z5_DRIVE_INDEX,Z5_DRIVE_STATUS,probe_file,candidate,supported};
    Z5SlotResult result=z5_slot_resolve(&s,&io);
#ifdef Z5_M4
    if (index && !z5_media_ready()) return Z5_SLOT_PENDING;
#else
    if (index && !z5_media_ready()) return 0;
#endif
    if (result==Z5_SLOT_PENDING || gen!=atomic_load(WORD(alias,0x6ac)) ||
        (index && atomic_load(WORD(alias,0x6a8)))) return Z5_SLOT_PENDING;
    if (result!=Z5_SLOT_READY || !live()) {
        atomic_fetch_or(WORD(alias,4),4u);
        return 0;
    }
    uint32_t drive=z5_slot_drive(&s);
    atomic_store(WORD(alias,0x6a0),drive-'A');
    atomic_store(WORD(alias,0x6d0),s.locked_index+1);
    atomic_store(WORD(alias,0x6c8),gen);
    return live() && gen==atomic_load(WORD(alias,0x6ac)) ? drive : Z5_SLOT_PENDING;
}
int m1_scan(uintptr_t alias) {
    return supported(m2_resolve(alias));
}
#else
int m1_scan(uintptr_t alias) {
    static const char flags[][28] = {
        "A:\\SAFE.FLG", "A:\\FWEXT\\SAFE.FLG", "A:\\FENESTRA\\SAFE.FLG", "A:\\FURRYKON\\SAFE.FLG",
        "A:\\SAFE.FLAG", "A:\\FWEXT\\SAFE.FLAG", "A:\\FENESTRA\\SAFE.FLAG", "A:\\FURRYKON\\SAFE.FLAG"
    };
    volatile uint32_t *log = (volatile uint32_t *)(alias+0x690);
    for (unsigned i=0; i<8; ++i) {
        int32_t fd = z5_media_ready() ?
            ((int32_t (*)(const char *,uint32_t,uint32_t))0x402e6a04)(flags[i],0,0) : -1;
        log[0]=i+1;
        log[1]=(uint32_t)fd;
        if ((uint32_t)fd==0x80000010u) continue;
        if (i>=4 && (uint32_t)fd==0x80001001u && directory_clear(i-4,log)) continue;
        if (fd>=0) ((uint32_t (*)(int32_t))0x402e6a64)(fd);
        atomic_fetch_or((_Atomic uint32_t *)(alias+4),4u);
        return 0;
    }
    return z5_media_ready();
}

#endif

static uint64_t pool_free(void) {
    uintptr_t base=LIVE(uintptr_t,0xa033664f0), handle=LIVE(uintptr_t,0xa033664e0);
    uint32_t size=LIVE(uint32_t,0xa033664e8);
    if (!pool_bounds(base,size,handle)) return UINT64_MAX;
    uint64_t n=LIVE(uint64_t,handle+16);
    return n<=size && handle==LIVE(uintptr_t,0xa033664e0) &&
           base==LIVE(uintptr_t,0xa033664f0) && size==LIVE(uint32_t,0xa033664e8) ? n : UINT64_MAX;
}
static const volatile uint8_t *control(void) {
    uint64_t daif, saved, par;
    __asm__ volatile("mrs %0, daif; msr daifset, #15; mrs %1, par_el1; "
                     "at s1e1r, %3; isb; mrs %2, par_el1; "
                     "msr par_el1, %1; isb; msr daif, %0; isb"
                     :"=&r"(daif),"=&r"(saved),"=&r"(par):"r"(CONTROL):"memory");
    uint64_t pa=par & 0xfffffffff000ull;
    if ((par&1) || pa<0xa00000000 || pa>=0xa40000000 || LIVE(uint32_t,0x401ff01c)!=3)
        return 0;
    return CONTROL;
}
typedef struct { uint32_t length; uint16_t type, opcode; uint32_t tid, param; } Request;
static int reply(const Request *r, uint32_t status, uint32_t mode) {
    ((void (*)(const Request *,uint32_t,uint32_t,void *,uint32_t))0x4080423c)(r,status,0,0,mode);
    return status==0x2001;
}
#ifdef Z5_M4
static int fkb3(uint32_t p) {
    /* Zero, FKB3 and the legacy Studio FKSD selector. */
    return p==0 || p==0x464b4233 || p==0x464b5344;
}
#endif
int m1_check(const void *desc, const Request *r) {
    (void)desc;
    if (!r) return 0;
#ifdef Z5_M5A
    if (r->length==16 && r->type==1 && r->opcode==0x94f0 && r->param==0x4d354131) return 1;
#endif
#ifdef Z5_M4
    if (r->type==1 && r->opcode==0x94f0 &&
        r->length==16 && fkb3(r->param)) return 1;
#endif
#ifdef Z5_M2_FULL
    /* Old FX10 decoders require all trailing bytes to be zero. Opt in
     * explicitly on the same read-only operation, with the same v1 ABI. */
    if (r->length==16 && r->type==1 && r->opcode==0x94f0 && r->param==0x46583131) return 1;
#endif
    if (r->length==16 && r->type==1 && r->opcode==0x94f0 && r->param==0x46583130) return 1;
    return reply(r,0x201d,2);
}
int m1_exec(const void *desc, const Request *r) {
    if (!m1_check(desc,r)) return 0;
    uint8_t *p=((uint8_t *(*)(void))0x4080414c)();
    if ((uintptr_t)p>12 && ((uint32_t (*)(void))0x40804188)()>=4096) {
#ifdef Z5_M2_FULL
#ifdef Z5_M4
#ifdef Z5_M5A
        if (r->param==0x4d354131) {
            if (((uint32_t (*)(void *))0x401daaf4)(p)!=0x2001) return reply(r,0x2019,2);
        } else
#endif
        if (fkb3(r->param)) {
            if (((uint32_t (*)(void *))0x401d0004)(p)!=0x2001) return reply(r,0x2019,2);
        } else
#endif
        snapshot(p,control(),pool_free(),LIVE(uint32_t,0xa03057e18),(uint32_t)z5_mounted(),
                 r->param==0x46583131);
#else
        snapshot(p,control(),pool_free(),LIVE(uint32_t,0xa03057e18),(uint32_t)z5_mounted());
#endif
        if (((uint32_t (*)(const Request *,void *,uint32_t,uint32_t))0x4080452c)
             (r,p,4096,UINT32_MAX)&1u) return reply(r,0x2001,0);
    }
    return reply(r,0x2007,1);
}
#endif
