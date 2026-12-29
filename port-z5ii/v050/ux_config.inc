// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "temp.inc"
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
