// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* Private to port.c. A portable module's name never grants authority. */
static FxResult inspect(void *ctx, const void *data, uint32_t n) {
    Z5Package *p = ctx;
    const uint8_t *file = data;
    const unsigned ui_caps = FX_SDK_MENU | FX_SDK_QUERY | FX_SDK_BINDING;
    const unsigned files = FX_SDK_FILES | FX_SDK_QUERY | FX_SDK_BINDING;
    if (n != p->package_size || n < 128 ||
#ifdef Z5_M3_SD
        (file[8] != 2 && file[8] != 3) ||
#else
        file[8] != 2 ||
#endif
        file[9] || file[10] || file[11] ||
        !same32(file+24, portable) || fx_module_header_entry(file,n) != FX_MODULE_ENTRY_SERVICES)
        return FX_INTEGRITY;
    FxModule *m = &catalog[z5_count];
    unsigned supported = ui_caps | files;
#ifdef Z5_M3_SD
    supported |= FX_SDK_MEMORY;
#endif
#ifdef Z5_M3_SD
    FxResult r = fx_module_inspect_digest(file, n, identity, supported, Z5_PACKAGE_LIMIT, m, p->digest);
#else
    FxResult r = fx_module_inspect_digest(file, n, identity, supported, 256*1024, m, p->digest);
#endif
    if (r != FX_OK) return r;
#ifdef Z5_M3_SD
    /* The pinned inspector decodes little-endian offsets 120/124 and
     * supplies the legacy defaults for v2. Recheck before allocation. */
    if (!fx_module_stacks_valid(m->stacks)) return FX_BOUNDS;
#endif
    if (m->prepared || m->entry_abi != FX_MODULE_ENTRY_SERVICES ||
#ifdef Z5_M3_SD
        (m->optional_capabilities & FX_SDK_NATIVE) ||
#else
        m->optional_capabilities ||
#endif
        m->init_array_count) return FX_CAPABILITY;
    for (unsigned j=0; j<m->segment_count; ++j)
        if (m->segments[j].flags & FX_SEG_NOR_DECL) return FX_CAPABILITY;
#ifdef Z5_M3_SD
    static const uint8_t trusted[32] = Z5_FK_DIGEST;
    p->pinned_fk = equal(p->id,"fk754") && same32(p->digest,trusted) &&
                   m->required_capabilities == files && !m->optional_capabilities;
    if (!p->pinned_fk && (equal(p->id,"fk754") || same32(p->digest,trusted))) return FX_CAPABILITY;
#else
    if (m->required_capabilities & FX_SDK_FILES) {
        static const uint8_t trusted[32] = Z5_FK_DIGEST;
        if (!equal(p->id,"fk754") || !same32(p->digest,trusted) ||
            m->required_capabilities != files) return FX_CAPABILITY;
    } else if (m->required_capabilities & ~((uint64_t)ui_caps)) return FX_CAPABILITY;
#endif
    /* v2/v3 embed body SHA-256, not a CRC field. Bind the complete second
     * read (including its header) to this independent CRC and SHA-256. */
    p->crc = fx_card_payload_crc32(file,n);
    p->allowed = (uint32_t)m->required_capabilities;
#ifdef Z5_M3_SD
    p->allowed |= (uint32_t)m->optional_capabilities & supported;
#endif
    return FX_OK;
}

static int candidate(Z5Package *p, const uint8_t *data, int plugins) {
    *p = (Z5Package){.native="A:\\FENESTRA\\", .logical="FENESTRA/"};
#ifdef Z5_M2_FULL
    p->native[0]=z5_drive;
#endif
    fx_port_decode_module_dirent_name(data, p->name, sizeof p->name);
    unsigned n=0;
    while (p->name[n]) ++n;
    if (n < 5 || !equal(p->name+n-4, ".wlm")) return 0;
#ifdef Z5_V060
    /* Also exclude old SD cards carrying the two bundled samples. */
    if (equal(p->name,"hello.wlm") || equal(p->name,"demo.wlm")) return 0;
#endif
#ifdef Z5_M3_SD
    if (n-4 >= FX_MODULE_ID_BYTES) return 0;
#endif
    for (unsigned k=0; k<n-4; ++k) {
        char c=p->name[k];
#ifdef Z5_M3_SD
        if (c=='~' && k && n-4<=8 && k+1<n-4 && p->name[k+1]>='1' && p->name[k+1]<='9') {
            /* A single DOS numeric tail, never a path or a service name. */
            for (unsigned j=k+1;j<n-4;++j)
                if (p->name[j]<'0' || p->name[j]>'9') return 0;
            p->id[k]=c;
            continue;
        }
#endif
        if (!(c>='a' && c<='z') && !(c>='0' && c<='9') && c!='-' && c!='_') return 0;
        p->id[k]=c;
    }
    for (unsigned k=0; k<z5_count; ++k)
        if (equal(z5_packages[k].id,p->id)) return 0;
    uint64_t size=0;
    for (unsigned k=0;k<8;++k) size |= (uint64_t)data[0x218+k] << (8*k);
#ifdef Z5_M3_SD
    if (size<128 || size>Z5_PACKAGE_LIMIT) return -1;
#else
    if (size<128 || size>65536) return 0;
#endif
    p->package_size=(uint32_t)size;
    /* The pinned SDK stages flat logical paths. Resolve a nested file only
     * at our private VFS boundary, and recheck its observed digest on load. */
    memcpy(p->logical+9,p->name,n+1);
    memcpy(p->native+12,p->name,n+1);
    memcpy(p->actual,p->native,12);
    if (plugins) memcpy(p->actual+12,"PLUGINS\\",8);
    memcpy(p->actual+(plugins?20:12),p->name,n+1);
    return 1;
}

#ifdef Z5_DYNAMIC
/* Rejected packages do not consume one of the eight executable slots.
 * Keep bounded scalar evidence by directory ordinal, never path pointers. */
struct { uint32_t count, ordinal, status, nested; } z5_rejected;
#endif
static FxResult scan(int plugins) {
    int32_t fd=-1;
#ifdef Z5_M2_FULL
    char path[]="A:\\FENESTRA\\PLUGINS";
    path[0]=z5_drive;
    if (!plugins) path[11]=0;
    if (!z5_media_ready()) return FX_INTERRUPTED;
    uint32_t err=((uint32_t (*)(const char *,int32_t *))Z5_DIR_OPEN)(path,&fd);
#else
    uint32_t err=((uint32_t (*)(const char *,int32_t *))Z5_DIR_OPEN)(
        plugins ? "A:\\FENESTRA\\PLUGINS" : "A:\\FENESTRA", &fd);
#endif
    if (plugins && err==0x80000010u) return FX_OK;
    if (err || fd<0) { trace->native_error=err; return FX_IO; }
    FxResult result=FX_OK;
    for (unsigned j=0; z5_count<Z5_MODULES; ++j) {
        if (z5_aborted()) { result=FX_INTERRUPTED; break; }
        if (j==512) { result=FX_BOUNDS; break; }
        _Alignas(8) uint8_t data[0x220]={0};
        err=((uint32_t (*)(int32_t,void *))Z5_DIR_NEXT)(fd,data);
        if (err==0x80000030u) break;
        if (err) { trace->native_error=err; result=FX_IO; break; }
        ++trace->dir_count;
        Z5Package *p=&z5_packages[z5_count];
#ifdef Z5_M3_SD
        if (data[0x20e]&0x18) continue;
        int match=candidate(p,data,plugins);
        if (!match) continue;
        FxResult r=match<0 ? FX_BOUNDS :
#else
        if ((data[0x20e]&0x18) || !candidate(p,data,plugins)) continue;
        FxResult r=
#endif
            fx_card_boot_read(borrowed->io,p->actual,128,p->package_size,25,5000,inspect,p);
        if (r==FX_OK) {
            trace->seen |= 1u<<z5_count++;
            trace->inspected=trace->seen;
#ifdef Z5_DYNAMIC
        } else {
            z5_rejected.count++;
            z5_rejected.ordinal=j;
            z5_rejected.status=(uint32_t)r;
            z5_rejected.nested=(unsigned)plugins;
            /* A failed close leaves VFS ownership uncertain. A bad file
             * alone never aborts a mounted, otherwise healthy card. */
            if (r==FX_CLOSE || z5_aborted() ||
                borrowed->io->mount_state(borrowed->io->context)!=FX_CARD_MOUNT_READY) {
                result=r;
                break;
            }
        }
#else
        } else if (r==FX_INTERRUPTED || r==FX_CLOSE || r==FX_IO) { result=r; break; }
#endif
    }
    return ((uint32_t (*)(int32_t))Z5_DIR_CLOSE)(fd) ? FX_CLOSE : result;
}

static FxResult load_all(void) {
    trace->phase=2;
    FxResult r=scan(0);
    if (r==FX_OK && z5_count<Z5_MODULES) r=scan(1);
    if (r!=FX_OK) return r;
    trace->phase=3;
#ifndef Z5_DYNAMIC
    r=z5_guard_start(borrowed->alias_address);
    if (r!=FX_OK) return r;
#endif
#if defined(Z5_M2_FULL) && !defined(Z5_M4)
    /* Safe Format, language and static icons only. VNVM waits for the first menu attempt. */
    r=z5_full_start(borrowed->alias_address);
    if (r!=FX_OK) return r;
#ifdef Z5_V060
    /* The supervisor waits for M3_READY, set after menu publication. */
    extern void v060_cold_slot(void);
    if (!z5_aborted()) v060_cold_slot();
#endif
#endif
#ifdef Z5_M3_SD
    if (z5_aborted()) return FX_INTERRUPTED;
#ifndef Z5_V050
    if (z5_count && !m3_boot_arm()) {
        /* No launch on unprotected or stale media. Keep the SD supervisor
         * and settings UI, never remove a marker from a previous boot. */
        z5_count=0;
    }
#endif
    r=z5_workers_start(z5_count);
    if (r!=FX_OK) return r;
#endif
    trace->phase=4;
    for (unsigned i=0;i<z5_count;++i) {
        Z5Package *p=&z5_packages[i];
        trace->current=i;
        volatile SessionTrace *log=i<2 ?
            (volatile SessionTrace *)(borrowed->alias_address+512+512*i) : &z5_extra[i-2];
        z5_or(&active,1u<<i);
        r=z5_run(i,p->package_size,p->allowed,p->digest,&catalog[i],0,log);
#ifdef Z5_DYNAMIC
        if (z5_aborted()) return FX_INTERRUPTED;
        if (isolate_slot(&active,i,r,&log->status)) continue;
        if (log->ui_count) z5_adopt(i);
#else
        if (r!=FX_OK) return r;
#endif
        if (log->app_phase==FX_OWNER_FINISHED) z5_and(&active,~(1u<<i));
        if (i<2) {
            trace->item[i].size=p->package_size;
            trace->item[i].image=catalog[i].bytes;
            trace->item[i].entry=catalog[i].entry_offset;
            trace->item[i].entry_kind=catalog[i].entry_abi;
            trace->item[i].caps=p->allowed;
            trace->item[i].base=log->base;
            trace->item[i].prepared=1;
        }
        trace->prepared |= 1u<<i;
    }
    trace->phase=5;
    return FX_OK;
}
