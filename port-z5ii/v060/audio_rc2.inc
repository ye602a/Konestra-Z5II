// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Supervisor is the sole writer. Disarm before changing a descriptor,
 * and keep the DMA allocation pinned until D8 acknowledges retirement. */
#define E3_REG(n) (*(volatile uint32_t *)(uintptr_t)EM_E3_VA_##n)
#define E3_TABLE ((volatile EmE3SlotDesc *)(uintptr_t)EM_E3_VA_SLOTS_0_7)
static void e3_snapshot(EmE3C120Ram *a) {
    for (unsigned i=0;i<EM_E3_SLOT_COUNT;i++) a->slots[i]=E3_TABLE[i];
    a->audioapl_state=E3_REG(AUDIOAPL_STATE);
    a->shtsnd_d8_lock=E3_REG(SHTSND_D8_LOCK);
    a->prop_220a_en=E3_REG(PROP_220A_EN);
    a->prop_1bba_type=E3_REG(PROP_1BBA_TYPE);
    a->prop_1bb2_silent=E3_REG(PROP_1BB2_SILENT);
    a->shutter_vol=E3_REG(SHUTTER_VOL);
    a->prop_2100_cont=E3_REG(PROP_2100_CONT);
    a->prop_2026_drive=E3_REG(PROP_2026_DRIVE);
    a->prop_1a06_hsfc=E3_REG(PROP_1A06_HSFC);
    a->imb_layout_sel=E3_REG(IMB_LAYOUT_SEL);
    a->prop_0600_pxlshift=E3_REG(PROP_0600_PXLSHIFT);
    a->prop_020f_tv_mode=E3_REG(PROP_020F_TV_MODE);
    a->prop_0f3e_movie=E3_REG(PROP_0F3E_MOVIE);
    a->shtsnd_exp_us=*(volatile uint64_t *)EM_E3_VA_SHTSND_EXP_US;
    a->video_mode=*(volatile uint8_t *)EM_E3_VA_VIDEO_MODE;
    a->disp_state=batt_hud_in_liveview()?0:2;
}
static void e3_clean(const void *p,size_t n,void *shadow) {
    if (p!=shadow) batt_hud_dcache_cvac(p,n);
}
static unsigned e3_name(char *dst) {
    z5_entry e;
    if (!z5_card_entry(record,false,&e) || (e.attr&0x18)) return 0;
    unsigned stride=e.utf16le?2:1, n=e.bytes/stride;
    if (n<5 || n>=EM_E3_SOUND_NAME_MAX || e.name[0]==' ') return 0;
    for (unsigned i=0;i<n;i++) {
        if (stride==2 && e.name[2*i+1]) return 0;
        char c=(char)e.name[stride*i];
        if (!(em_upper(c)>='A' && em_upper(c)<='Z') && !em_digit(c) &&
            c!='-' && c!='_' && c!=' ' && c!='~' && !(i==n-4 && c=='.')) return 0;
        dst[i]=c;
    }
    dst[n]=0;
    return dst[n-4]=='.' && em_upper(dst[n-3])=='W' && em_upper(dst[n-2])=='A' &&
           em_upper(dst[n-1])=='V'?n:0;
}
static bool e3_read(unsigned idx,uint8_t *wav,uint8_t *pcm,unsigned cap) {
    char dir[]="A:\\FENESTRA\\SOUNDS", path[sizeof dir+EM_E3_SOUND_NAME_MAX];
    dir[0]=z5_drive;
    memcpy(path,dir,sizeof dir);
    path[sizeof dir-1]='\\';
    int32_t fd=-1;
    if (!ticket() || FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd) || fd<0)
        return false;
    unsigned got=0;
    for (unsigned i=0;i<256 && ticket() && v60.e3.catalog_count<8;i++) {
        memset(record,0,sizeof record);
        if (FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record)) break;
        if (!e3_name(path+sizeof dir)) continue;
        if (!load(NULL,guard,path,wav,cap,&got) && ticket())
            (void)em_e3_catalog_add(&v60.e3,path+sizeof dir,wav,got,pcm,EM_E3_PCM_MAX_BYTES);
    }
    if (!owner_live() || FN(Z5_DIR_CLOSE,Close)(fd) || !ticket() || idx>=v60.e3.catalog_count)
        return false;
    const EmE3SoundMeta *m=&v60.e3.catalog[idx];
    memcpy(path+sizeof dir,m->filename,sizeof m->filename);
    return !load(NULL,guard,path,wav,cap,&got) && ticket() &&
           em_e3_decode_wav_to_pcm(wav,got,pcm,EM_E3_PCM_MAX_BYTES)==(int)m->pcm_bytes;
}
static void e3_load(unsigned request,EmE3C120Ram *a) {
    enum { CAP=EM_E3_PCM_MAX_BYTES+4096 };
    unsigned rem=z5_pool_remaining();
    if (rem<P0_FLOOR+CAP+EM_E3_PCM_MAX_BYTES+512 || !pool0_emulora_begin(&pool0,rem)) return;
    if (m3_lock(true)) {
        void *src=z5_general(CAP+63,0), *raw=z5_general(EM_E3_PCM_MAX_BYTES+63,0);
        uint8_t *pcm=(uint8_t *)(((uintptr_t)raw+63)&~(uintptr_t)63);
        uint8_t *wav=(uint8_t *)(((uintptr_t)src+63)&~(uintptr_t)63);
        unsigned idx=request-1;
        if (src && raw && em_e3_init(&v60.e3,a,e3_clean,a->slots) && e3_read(idx,wav,pcm,CAP) &&
            z5_pool_remaining()>=P0_FLOOR && em_e3_load_active_pcm(&v60.e3,(uint8_t)idx,
                (uintptr_t)pcm,v60.e3.catalog[idx].pcm_bytes,rem,true)) {
            v60.audio_raw=raw;
            v60.e3.enabled=1;
        } else {
            if (raw) FN(Z5_FREE,void (*)(void *))(raw);
            ux.error=1;
        }
        if (src) FN(Z5_FREE,void (*)(void *))(src);
        v60.sound_request=request;
        m3_unlock(true);
    }
    (void)pool0_emulora_end(&pool0);
}
static void v060_audio_tick(bool retire) {
    unsigned req=retire || !ux_live() || (atomic_load(&settings)&M3_SAFE)?0:v60.extra_cfg.wav_mode;
    if (!v60.audio_raw && !req) { v60.sound_request=0; return; }
    EmE3C120Ram a={0};
    e3_snapshot(&a);
    if (!v60.audio_raw && req!=v60.sound_request && !a.shtsnd_d8_lock) {
        e3_load(req,&a);
        e3_snapshot(&a);
    }
    if (!v60.audio_raw) return;
    EmE3AudioEngine *eng=&v60.e3;
    bool unload=req!=v60.sound_request || !ticket();
    bool redirected=eng->slots_redirected;
    eng->cache_ctx=a.slots;
    if (a.shtsnd_d8_lock) {
        if (unload || em_e3_is_apl_deadlock_state(a.audioapl_state) || a.prop_1bb2_silent ||
            a.video_mode || a.prop_0f3e_movie) E3_REG(PROP_220A_EN)=0;
        return;
    }
    if (unload) {
        E3_REG(PROP_220A_EN)=0;
        __asm__ volatile("dsb sy" ::: "memory");
        if (E3_REG(SHTSND_D8_LOCK) || !em_e3_hot_eject_revert(eng,&a,false)) return;
    } else (void)em_e3_tick(eng,&a);
    if (eng->slots_redirected!=redirected) {
        E3_REG(PROP_220A_EN)=0;
        __asm__ volatile("dsb sy" ::: "memory");
        if (!unload && E3_REG(SHTSND_D8_LOCK)) {
            eng->slots_redirected=redirected;
            return;
        }
        for (unsigned i=0;i<EM_E3_SLOT_COUNT;i++) {
            if (!redirected || E3_TABLE[i].pcm_ptr==(uintptr_t)(((uintptr_t)v60.audio_raw+63)&~(uintptr_t)63))
                E3_TABLE[i]=a.slots[i];
        }
        batt_hud_dcache_cvac((const void *)EM_E3_VA_SLOTS_0_7,sizeof a.slots);
    }
    E3_REG(PROP_1BBA_TYPE)=a.prop_1bba_type;
    E3_REG(PROP_220A_EN)=a.prop_220a_en;
    if (unload) {
        FN(Z5_FREE,void (*)(void *))(v60.audio_raw);
        v60.audio_raw=NULL;
        v60.sound_request=0;
    }
}
#undef E3_TABLE
#undef E3_REG
