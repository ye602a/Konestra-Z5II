// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#if !defined(Z5_V060) || defined(HOST_TEST)
#include "temp.inc"
#endif
#ifdef Z5_V052
/* EM52 owns preview/hide and the five Emulora selectors. UX51 owns
 * QWERTY, Guides, and LiveView Battery % HUD (bit 5, default OFF).
 * Both files enforce [B1] >10% battery floor (or active USB-PD EXT). */
static bool ux_power(void) {
    if (m3_power_file_refused(&m3_power)) return false;
    Z5PowerSnapshotV1 s;
    Z5External ext;
    if (!m3_power.read(m3_power.cache,&s,&ext)) return false;
    if (ext.known && ext.active) return true;
    if (s.abi!=Z5_POWER_ABI || s.bytes!=sizeof s || s.valid!=1 ||
        s.battery_status!=Z5_BATT_OK || s.active_slot>=(s.grip_attached==1 ? 3:1))
        return false;
    const Z5PowerSlotV1 *slot=&s.slot[s.active_slot];
    return slot->valid==1 && slot->charge_pct>10 && slot->charge_pct<=100 &&
        !(m3_power.exhausted && m3_power.exhausted(&s));
}
#if !defined(Z5_V060) || defined(HOST_TEST)
static bool ux_verify(const char *path,const uint8_t *want,unsigned bytes) {
#ifdef Z5_V060
    uint8_t back[40];
#else
    uint8_t back[sizeof(EmuConfig)];
#endif
    unsigned n=0;
    return ticket() && !load(NULL,guard,path,back,bytes,&n) &&
        n==bytes && zsp_equal(back,want,n) && ticket();
}
#endif
#ifdef Z5_V060
static bool ux_atomic_save(const char *path_in,const char *tmp_in,unsigned tmp_len,
                           const uint8_t *data,unsigned size,bool *committed) {
    (void)tmp_in; (void)tmp_len;
#ifdef HOST_TEST
    char path[32],tmp[32];
    memcpy(path,path_in,tmp_len+1);
    memcpy(tmp,tmp_in,tmp_len+1);
    path[0]=tmp[0]=z5_drive;
    M3Media m=m3_media();
    int fd=v050_create_temp_if(&m,tmp,tmp_len-1,ux_power);
    if (fd<0) return false;
    unsigned n=0;
    bool ok=ticket() && m3_mutable(&m) && ux_power() &&
        !private_write(&m,fd,data,size,&n) && n==size;
    if (!owner_live()) return false;
    if (FN(Z5_CLOSE,Close)(fd) || !ok || !ux_verify(tmp,data,size) ||
        !m3_mutable(&m) || !ux_power() || !ticket() ||
        FN(0x402e6f10,unsigned (*)(const char *,const char *))(tmp,path)) {
        if (owner_live() && m3_mutable(&m) && ux_power()) (void)m3_remove(tmp);
        return false;
    }
    *committed=true;
    return ux_verify(path,data,size);
#else
    return v060_cfg_save_zcfg(path_in,data,size,ux_power,committed);
#endif
}
static bool film_save(unsigned mode,EmuOptions v,bool *committed) {
    EmuConfig ec=em_encode(v,mode,em.key[v.index],zsp_crc);
    ec.version=2;
    ec.options|=(film_pending_policy()+1u)<<13;
    ec.crc=zsp_crc((const uint8_t *)&ec,sizeof ec-4);
    bool ok=ux_atomic_save("A:\\FENESTRA\\EMULORA.CFG","A:\\FENESTRA\\EMULORA.TMP",
                           sizeof("A:\\FENESTRA\\EMULORA.TMP")-1u,(const uint8_t *)&ec,sizeof ec,committed);
    if (*committed) film_restore_policy(film_pending_policy()+1u);
    return ok;
}
#endif
#ifndef Z5_V060
static bool ux_save(unsigned mode,EmuOptions v,bool film,bool *committed) {
    UxConfig cfg={UX_MAGIC,UX_CFG_VERSION,mode,0};
    cfg.crc=zsp_crc((const uint8_t *)&cfg,12);
    EmuConfig ec=em_encode(v,mode,em.key[v.index],zsp_crc);
    const uint8_t *data=film ? (const uint8_t *)&ec:(const uint8_t *)&cfg;
    unsigned size=film ? sizeof ec:sizeof cfg;
    char ux_path[]="A:\\FENESTRA\\UX.CFG",ux_tmp[]="A:\\FENESTRA\\UX.TMP";
    char em_path[]="A:\\FENESTRA\\EMULORA.CFG",em_tmp[]="A:\\FENESTRA\\EMULORA.TMP";
    char *path=film ? em_path:ux_path,*tmp=film ? em_tmp:ux_tmp;
    path[0]=tmp[0]=z5_drive;
    M3Media m=m3_media();
    int fd=v050_create_temp_if(&m,tmp,(film ? sizeof em_tmp:sizeof ux_tmp)-2,ux_power);
    if (fd<0) return false;
    unsigned n=0;
    bool ok=ticket() && m3_mutable(&m) && ux_power() &&
        !private_write(&m,fd,data,size,&n) && n==size;
    if (!owner_live()) return false;
    if (FN(Z5_CLOSE,Close)(fd) || !ok || !ux_verify(tmp,data,size) ||
        !m3_mutable(&m) || !ux_power() || !ticket() ||
        FN(0x402e6f10,unsigned (*)(const char *,const char *))(tmp,path)) {
        if (owner_live() && m3_mutable(&m) && ux_power()) (void)m3_remove(tmp);
        return false;
    }
    /* Do not revert a committed rename if the final read-back fails. */
    *committed=true;
    return ux_verify(path,data,size);
}
#endif
static void ux_restore_cfg(void) {
#ifdef Z5_V060
    EmuConfig ec;
    char film[]="A:\\FENESTRA\\EMULORA.CFG";
    film[0]=z5_drive;
    unsigned mode=0,n=0;
    v060_cfg_restore_all(&mode);
    bool valid=ux_load_lut();
    if (!valid) em.count=0;
    if (!ticket()) return;
    n=0;
#ifdef HOST_TEST
    int rc=load(NULL,guard,film,(uint8_t *)&ec,sizeof ec,&n);
#else
    int rc=v060_cfg_load_zcfg(film,(uint8_t *)&ec,sizeof ec,&n);
#endif
    if (rc!=1) {
        mode&=~(unsigned)EM_SWITCH;
        if (!rc && em_config_ok(&ec,n,zsp_crc)) {
            EmuOptions v=em_unpack_wire(ec.options);
            film_restore_policy(ec.options>>13);
            mode|=ec.flags;
            unsigned i=0;
            while (i<em.count && em.key[i]!=ec.name_crc) i++;
            v.index=i<em.count ? i:0;
            if (i==em.count && (mode&UX_LUT)) { mode&=~(unsigned)UX_LUT; ux.error=2; }
            else if (v.index) {
                if (em_demand_load(v.index)) ux.custom=em_stage.table;
                else { v.index=0; mode&=~(unsigned)UX_LUT; ux.error=2; }
            }
            em.options=em_pack(v);
        } else ux.error=3;
    }
    if ((mode&UX_LUT) && !valid) { mode&=~(unsigned)UX_LUT; ux.error=2; }
    if (ticket()) {
        EmuOptions boot_options=em_unpack(ux_options());
        boot_options.bind=v060_bind();
        em.options=em_pack(boot_options);
        ux.mode=mode;
        v060_sync_gates();
        atomic_store(&em_writer,0);
    }
}
static void ux_tick(void) {
    unsigned request=ux_pending();
    if (!request) return;
    unsigned action=request-1,mode=ux_mode();
    EmuOptions v=em_unpack(ux_options());
    int kind=v060_cfg_step_action(action,&mode,&v);
    bool recipe=action==UX_ACT_RECIPE || action==UX_ACT_FILM_SAVE;
    bool committed=false;
    unsigned error=1;
    if (ticket() && m3_lock(true)) {
        if (!ux.valid && ((mode&UX_LUT) || action==UX_ACT_RECIPE)) error=2;
        else if (!ux_power()) error=4;
        else if (recipe && !em_demand_load(v.index)) error=2;
        else {
            bool saved=false;
            if (kind==1) saved=film_save(mode,v,&committed);
            else if (kind==2) saved=v060_cfg_save_extra(&committed);
            else saved=v060_cfg_save_ux2(mode,&committed);
            if (saved) error=0;
            else if (committed) error=3;
            else if (!ux_power()) error=4;
        }
        m3_unlock(true);
    }
    if (committed && ticket()) {
        /* Do not expose a half-read (or failed-save) recipe. The ISP
         * never spins. Existing readers finish before the 794-byte copy. */
        if (recipe) {
            atomic_store(&em_writer,1);
            for (unsigned tries=0;atomic_load(&af_preview_refs);tries++) {
                if (tries>=50 || !ticket() || fx_port_task_delay_ticks(1)!=FX_OK) {
                    atomic_store(&em_writer,0);
                    if (action==UX_ACT_FILM_SAVE) atomic_store(&film_draft,0);
                    ux.request=0;
                    ux.error=3;
                    return;
                }
            }
            ux.custom=em_stage.table;
            /* An edited file may reuse the same catalogue index. */
            for (unsigned e=0;e<2;e++) em.engine[e].options=~0u;
        }
        v.bind=v060_bind();
#ifdef Z5_DEV
        if (kind==1 || action==UX_ACT_PC_ENTRY) ux.last_reject_mask=0;
#endif
        atomic_store(&em.options,em_pack(v));
        ux.mode=mode;
        v060_sync_gates();
        atomic_store(&em_writer,0);
        if (action==UX_ACT_FILM_SAVE) atomic_store(&film_draft,0);
        z5_add(&ux.saves,1);
    } else if (action==UX_ACT_FILM_SAVE) {
        atomic_store(&film_draft,0);
    }
    ux.error=error;
    ux.request=0;
    wave_notify();
}
#else
    UxConfig cfg;
    EmuConfig ec;
    char path[]="A:\\FENESTRA\\UX.CFG",film[]="A:\\FENESTRA\\EMULORA.CFG";
    path[0]=film[0]=z5_drive;
    unsigned mode=0,n=0;
    if (ticket() && !load(NULL,guard,path,(uint8_t *)&cfg,sizeof cfg,&n) &&
        n==sizeof cfg && cfg.magic==UX_MAGIC && cfg.version==UX_CFG_VERSION &&
        cfg.mode<=UX_ALL && cfg.crc==zsp_crc((const uint8_t *)&cfg,12)) mode=cfg.mode;
    bool valid=ux_load_lut();
    if (!valid) em.count=0;
    if (!ticket()) return;
    n=0;
    int rc=load(NULL,guard,film,(uint8_t *)&ec,sizeof ec,&n);
    if (rc!=1) {
        mode&=~(unsigned)EM_SWITCH;
        if (!rc && em_config_ok(&ec,n,zsp_crc)) {
            EmuOptions v=em_unpack(ec.options);
            mode|=ec.flags;
            unsigned i=0;
            while (i<em.count && em.key[i]!=ec.name_crc) i++;
            v.index=i<em.count ? i:0;
            if (i==em.count && (mode&UX_LUT)) { mode&=~(unsigned)UX_LUT; ux.error=2; }
            em.options=em_pack(v);
        } else ux.error=3;
    }
    if ((mode&UX_LUT) && !valid) { mode&=~(unsigned)UX_LUT; ux.error=2; }
    if (ticket()) ux.mode=mode;
}
static void ux_tick(void) {
    unsigned request=ux_pending();
    if (!request) return;
    unsigned action=request-1,mode=ux_mode();
    EmuOptions v=em_unpack(ux_options());
    bool film=action!=UX_ACT_KEYS && action!=UX_ACT_GUIDES && action!=UX_ACT_BATT_HUD;
    if (action<=UX_ACT_GUIDES || action==UX_ACT_BATT_HUD) mode=ux_next(mode,action);
    else if (action==UX_ACT_RECIPE && em.count) v.index=(v.index+1)%em.count;
    else if (action==UX_ACT_STRENGTH) v.step=(v.step+1)%6;
    else if (action==UX_ACT_TONE) v.tone=(v.tone+1)%4;
    else if (action==UX_ACT_WARMTH) v.warmth=(v.warmth+1)%5;
    else if (action==UX_ACT_BIND) v.bind^=1;
    bool committed=false;
    unsigned error=1;
    if (ticket() && m3_lock(true)) {
        if (!ux.valid && ((mode&UX_LUT) || action==UX_ACT_RECIPE)) error=2;
        else if (!ux_power()) error=4;
        else if (ux_save(mode,v,film,&committed)) error=0;
        else if (committed) error=3;
        else if (!ux_power()) error=4;
        m3_unlock(true);
    }
    if (committed && ticket()) {
        atomic_store(&em.options,em_pack(v));
        ux.mode=mode;
        z5_add(&ux.saves,1);
    }
    ux.error=error;
    ux.request=0;
    wave_notify();
}
#endif
#else
static bool ux_read_cfg(const char *path,UxConfig *cfg) {
    unsigned n=0;
    return ticket() && !load(NULL,guard,path,(uint8_t *)cfg,sizeof *cfg,&n) &&
        n==sizeof *cfg && cfg->magic==UX_MAGIC && cfg->version==UX_CFG_VERSION &&
        cfg->mode<=UX_ALL && cfg->crc==zsp_crc((const uint8_t *)cfg,12) && ticket();
}
static bool ux_save(unsigned mode,bool *committed) {
    UxConfig cfg={UX_MAGIC,UX_CFG_VERSION,mode,0},check;
    cfg.crc=zsp_crc((const uint8_t *)&cfg,12);
    char path[]="A:\\FENESTRA\\UX.CFG",tmp[]="A:\\FENESTRA\\UX.TMP";
    path[0]=tmp[0]=z5_drive;
    M3Media m=m3_media();
    int fd=v050_create_temp(&m,tmp,sizeof tmp-2);
    if (fd<0) return false;
    unsigned n=0;
    bool ok=ticket() && !private_write(&m,fd,(const uint8_t *)&cfg,sizeof cfg,&n) && n==sizeof cfg;
    if (!owner_live()) return false;
    if (FN(Z5_CLOSE,Close)(fd) || !ok || !ux_read_cfg(tmp,&check) || check.mode!=mode ||
        !m3_mutable(&m) || !ticket() ||
        FN(0x402e6f10,unsigned (*)(const char *,const char *))(tmp,path)) {
        if (owner_live() && m3_mutable(&m)) (void)m3_remove(tmp);
        return false;
    }
    /* Successful rename consumes our name. A read-back fault is not a
     * failed write and must never cause unlink or reversion to old RAM. */
    *committed=true;
    return ux_read_cfg(path,&check) && check.mode==mode;
}
static void ux_restore_cfg(void) {
    UxConfig cfg;
    char path[]="A:\\FENESTRA\\UX.CFG";
    path[0]=z5_drive;
    if (ux_read_cfg(path,&cfg)) {
        unsigned mode=cfg.mode;
        if ((mode&UX_LUT) && !ux_load_lut()) {
            mode&=~(unsigned)UX_LUT;
            ux.error=2;
        }
        if (ticket()) ux.mode=mode;
    }
}
static void ux_tick(void) {
    unsigned request=ux_pending();
    if (!request) return;
    unsigned next=ux_next(ux_mode(),request-1);
    bool committed=false;
    unsigned error=1;
    if (ticket() && m3_lock(true)) {
        if ((next&UX_LUT) && !ux_load_lut()) error=2;
        else if (ux_save(next,&committed)) error=0;
        else if (committed) error=3;
        m3_unlock(true);
    }
    if (committed && ticket()) { ux.mode=next; z5_add(&ux.saves,1); }
    ux.error=error;
    ux.request=0;
}
#endif
