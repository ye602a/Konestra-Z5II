// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m2_base.h"
#include "m2_dispatch.h"
#include "dma_card.h"
#include "port_worker.h"
#include "fenestra_memory.h"
#include "native_translation_impl.h"
#include "platform_port_profile.h"
#include "bindings.h"

#define CALL(addr, type) ((type)(uintptr_t)(addr))
#define ROOT "A:\\FENESTRA\\NVM"
#define DIR ROOT "\\D6280B"
enum { MAX_FILE=Z5_VNVM_MAX+Z5_FNVM_HEADER, STACK=32768 };
typedef struct {
    z5_vnvm v;
    uint8_t shadow[Z5_VNVM_TOTAL], scratch[MAX_FILE+1];
    _Alignas(16) uint8_t stack[STACK];
    char name[256];
    FxPortTaskScope task;
} Storage;
static Storage *store;
static atomic_flag shadow_lock, card_lock;
static _Atomic unsigned volatile_mask;

static uint64_t now_ms(void) {
    uint64_t t,f;
    __asm__ volatile("isb; mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=&r"(t),"=&r"(f));
    return f ? (t/f)*1000+(t%f)*1000/f : 0;
}

static bool ram(uintptr_t p,uint32_t bytes,bool write) {
    if (!bytes || p<FX_PORT_DDR_MIN || p>FX_PORT_DDR_MAX-bytes) return false;
    if (store && p<(uintptr_t)(store+1) && p+bytes>(uintptr_t)store) return false;
    for (uintptr_t a=p&~(uintptr_t)4095; a<p+bytes; a+=4096) {
        uint64_t par=fx_translation_probe(a,write ? FX_TRANSLATE_EL1_WRITE : FX_TRANSLATE_EL1_READ);
        if ((par&1) || (par>>56)!=255 || (par&UINT64_C(0x0000fffffffff000))!=a) return false;
    }
    return true;
}

/* Reopen after each deletion. The root is immutable during this operation,
 * descendants always return the first remaining child. */
static int enumerate(const char *dir,unsigned skip,const char *match,uint64_t *token,z5_dirent *out) {
    int32_t fd=-1;
    if (!z5_media_ready() || CALL(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd) || fd<0)
        return -1;
    int result=-1;
    for (unsigned i=0;i<65536 && z5_media_ready();++i) {
        _Alignas(8) uint8_t rec[0x220]={0};
        uint32_t err=CALL(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,rec);
        if (err==0x80000030u) { result=1; break; }
        if (err) break;
        if (rec[0x20e]&8) continue;
        bool wide=rec[14] || rec[15];
        char *name=store->name;
        unsigned n=0;
        for (;n<(wide ? 256u : 14u);++n) {
            unsigned c=wide ? rec[14+2*n]+256u*rec[15+2*n] : rec[n];
            if (!c) break;
            if (c<32 || c>=127 || c=='/' || c=='\\' || c==':') { n=0; break; }
            name[n]=(char)c;
        }
        if (!n || n==(wide ? 256u : 14u)) break;
        name[n]=0;
        if (name[0]=='.' && (n==1 || (n==2 && name[1]=='.'))) continue;
        if (match) {
            unsigned j=0;
            while (j<n && match[j]) {
                char c=name[j];
                if ((c>='a' && c<='z' ? c-32 : c)!=match[j]) break;
                ++j;
            }
            if (j!=n || match[j]) continue;
            uint64_t sum=0;
            for (unsigned k=0;k<sizeof rec;++k) sum=sum*131+rec[k];
            *token=sum;
        } else {
            if (skip) { --skip; continue; }
            *out=(z5_dirent){name,(rec[0x20e]&16) ? Z5_DIR : Z5_FILE};
        }
        result=0;
        break;
    }
    return CALL(Z5_DIR_CLOSE,uint32_t (*)(int32_t))(fd) ? -1 : result;
}
static int list(void *ctx,const char *dir,uint32_t *pos,z5_dirent *out) {
    (void)ctx;
    if (*pos>=65536) return -1;
    unsigned skip=(*pos)++;
    return enumerate(dir,dir[3] ? 0 : skip,NULL,NULL,out);
}
static int stat_entry(void *ctx,const char *file,uint64_t *token) {
    (void)ctx;
    return enumerate("A:\\",0,file+3,token,NULL);
}
static int unlink_entry(void *ctx,const char *path) {
    (void)ctx;
    return !z5_media_ready() || CALL(Z5_UNLINK,uint32_t (*)(const char *))(path);
}
static int remove_dir(void *ctx,const char *path) {
    (void)ctx;
    return !z5_media_ready() || CALL(Z5_RMDIR,uint32_t (*)(const char *))(path);
}
static int guard(uintptr_t arg,uintptr_t ptr,uintptr_t len,uintptr_t reserved,unsigned op) {
    (void)reserved;
    if (z5_aborted()) return -1;
    if (op<=FORMAT_MBR) {
        const char *drive=(const char *)arg;
        if (!ram(arg,2,false) || drive[1]!=':') return 1;
        if (drive[0]=='B' || drive[0]=='b') return -1;
        if (drive[0]!='A' && drive[0]!='a') return 1;
        if (atomic_flag_test_and_set(&card_lock)) return 1;
        const z5_format_vfs fs={.list=list,.stat=stat_entry,.remove_file=unlink_entry,.remove_dir=remove_dir};
        int status=dispatch_format(op,'A',&fs);
        atomic_flag_clear(&card_lock);
        return status;
    }
    uint32_t id=(uint32_t)arg;
    if (id>=128 || !(z5_vnvm_masks[id>>6] & (UINT64_C(1)<<(id&63)))) return -1;
    /* Never spin or sleep in the DataService hook, including on preemption. */
    if (atomic_flag_test_and_set(&shadow_lock)) return 0;
    int status=dispatch_block(&store->v,op,id,ptr,(uint32_t)len,now_ms(),ram);
    atomic_flag_clear(&shadow_lock);
    return status;
}

static void filename(char path[64],unsigned id,unsigned slot) {
    static const char hex[]="0123456789ABCDEF";
    const char base[]=DIR "\\B_00.0";
    memcpy(path,base,sizeof base);
    path[sizeof base-5]=hex[id>>4];
    path[sizeof base-4]=hex[id&15];
    path[sizeof base-2]=(char)('0'+slot);
}
static z5_record load(unsigned i,unsigned slot,uint8_t *data) {
    char path[64];
    filename(path,z5_vnvm_specs[i].id,slot);
    int32_t fd=CALL(Z5_OPEN,int32_t (*)(const char *,unsigned,unsigned))(path,0,0);
    if ((uint32_t)fd==0x80000010u) return (z5_record){0};
    if (fd>=0) {
        uint32_t n=0;
        uint32_t err=z5_dma_read(fd,data,MAX_FILE+1,&n);
        if (!CALL(Z5_CLOSE,uint32_t (*)(int32_t))(fd) && !err) return (z5_record){data,n};
    }
    /* An unreadable slot may be newer. Never truncate it on this boot. */
    atomic_fetch_or(&volatile_mask,1u<<i);
    return (z5_record){0};
}
static bool save(const z5_flush *job) {
    char path[64];
    filename(path,job->id,job->slot);
    if (!z5_media_ready()) return false;
    CALL(Z5_MKDIR,uint32_t (*)(const char *))(ROOT);
    CALL(Z5_MKDIR,uint32_t (*)(const char *))(DIR);
    int32_t fd=CALL(Z5_OPEN,int32_t (*)(const char *,unsigned,unsigned))(path,0x301,0);
    if (fd<0) return false;
    typedef uint32_t (*Write)(int32_t,const void *,uint32_t,uint32_t *,void *);
    unsigned done=0;
    _Alignas(64) uint8_t bounce[Z5_CHUNK];
    while (done<job->bytes && z5_media_ready()) {
        unsigned n=job->bytes-done, put=0;
        if (n>Z5_CHUNK) n=Z5_CHUNK;
        memcpy(bounce,store->scratch+done,n);
        z5_sync(bounce,1);
        if (CALL(Z5_WRITE,Write)(fd,bounce,n,&put,NULL) || put!=n) break;
        done+=put;
    }
    return !CALL(Z5_CLOSE,uint32_t (*)(int32_t))(fd) && done==job->bytes && z5_media_ready();
}
static void flush_task(void *unused) {
    (void)unused;
    while (!z5_aborted() && fx_port_task_delay_ticks(100)==FX_OK) {
        for (unsigned i=0;i<Z5_VNVM_COUNT && !z5_aborted();++i) {
            if ((atomic_load(&volatile_mask)>>i)&1u || atomic_flag_test_and_set(&card_lock)) continue;
            if (!atomic_flag_test_and_set(&shadow_lock)) {
                z5_flush job;
                int ready=z5_vnvm_begin_flush(&store->v,z5_vnvm_specs[i].id,now_ms(),false,
                                              (z5_buffer){store->scratch,MAX_FILE},&job);
                atomic_flag_clear(&shadow_lock);
                if (ready==1) {
                    bool saved=save(&job);
                    while (atomic_flag_test_and_set(&shadow_lock)) (void)fx_port_task_delay_ticks(1);
                    (void)z5_vnvm_finish_flush(&store->v,&job,saved);
                    atomic_flag_clear(&shadow_lock);
                }
            }
            atomic_flag_clear(&card_lock);
        }
    }
    CALL(0x40185d98,int32_t (*)(void))();
    for (;;) (void)fx_port_task_delay_ticks(1000);
}
FxResult z5_guard_start(uintptr_t alias) {
    const uint8_t target[32]=Z5_EG;
    Storage *s=CALL(Z5_ALLOC,void *(*)(unsigned,unsigned))(sizeof *s,1);
    if (!s || ((uintptr_t)s&15) || !ram((uintptr_t)s,sizeof *s,true)) return FX_BUDGET;
    memset(s,0,sizeof *s);
    store=s;
    z5_buffer buf[Z5_VNVM_COUNT];
    unsigned pos=0;
    for (unsigned i=0;i<Z5_VNVM_COUNT;++i) {
        buf[i]=(z5_buffer){s->shadow+pos,z5_vnvm_specs[i].bytes};
        pos+=buf[i].capacity;
    }
    if (z5_vnvm_latch(&s->v,buf,Z5_VNVM_COUNT,target)) return FX_STATE;
    uint8_t *other=CALL(Z5_ALLOC,void *(*)(unsigned,unsigned))(MAX_FILE+1,0);
    if (!other) return FX_BUDGET;
    for (unsigned i=0;i<Z5_VNVM_COUNT;++i) {
        if (!z5_media_ready() || z5_aborted()) {
            CALL(Z5_FREE,void (*)(void *))(other);
            return FX_INTERRUPTED;
        }
        z5_record a=load(i,0,s->scratch), b=load(i,1,other);
        (void)z5_vnvm_restore(&s->v,z5_vnvm_specs[i].id,a,b);
    }
    CALL(Z5_FREE,void (*)(void *))(other);
    if (z5_aborted()) return FX_INTERRUPTED;
    FxResult r=fx_port_task_start(&s->task,flush_task,NULL,s->stack,STACK);
    if (r==FX_OK) atomic_store((_Atomic uintptr_t *)(alias+0x6b0),(uintptr_t)guard);
    return r;
}
