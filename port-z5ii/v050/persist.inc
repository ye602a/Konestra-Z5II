// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../z5_atomic.h"
#if !defined(Z5_V060) || defined(HOST_TEST)
#include "temp.inc"
#endif
/* Never unlink a name which we only probed. The same card lock covers
 * creation of the absent name, the entire transaction, and any rollback. */
#ifdef Z5_V060
static __attribute__((noinline)) bool save_selection(unsigned slot,unsigned options) {
#else
static __attribute__((noinline)) bool save_slot(unsigned slot) {
#endif
    if (!ticket() || m3_power_file_refused(&m3_power)) return false;
#ifdef Z5_V052
#ifdef Z5_V060
    uint8_t data[V52_CONFIG];
    af_encode(data,slot,options);
#else
    char path[]="A:\\FURRYKON\\AF.CFG",tmp[]="A:\\FURRYKON\\AF.TMP",dir[]="A:\\FURRYKON";
    uint8_t data[V52_CONFIG],back[V52_CONFIG];
    af_encode(data,slot,af_options);
    path[0]=tmp[0]=dir[0]=z5_drive;
#endif
#else
    char path[]="A:\\FURRYKON\\ACTIVE.CFG",tmp[]="A:\\FURRYKON\\ACTIVE.TMP",dir[]="A:\\FURRYKON";
    path[0]=tmp[0]=dir[0]=z5_drive;
    uint8_t data[ZSP_CFG],back[ZSP_CFG];
    struct zsp_choice c={.slot=slot};
    memcpy(c.key,zsp_items.slot[slot].key,32);
    zsp_encode(data,&c);
#endif
#ifdef Z5_V060
    bool committed=false;
    if (!v060_cfg_save_zcfg("A:\\FURRYKON\\AF.CFG",data,sizeof data,NULL,&committed))
        return false;
    z5_add(&zsp_log.saves,1);
    return true;
#else
    (void)FN(Z5_MKDIR,uint32_t (*)(const char *))(dir);
    M3Media m=m3_media();
    int fd=v050_create_temp(&m,tmp,sizeof tmp-2);
    if (fd<0) return false;
    unsigned n=0;
    bool ok=ticket() && !private_write(&m,fd,data,sizeof data,&n) && n==sizeof data;
    if (!owner_live()) return false; /* stale descriptors must not be closed */
    if (FN(Z5_CLOSE,Close)(fd) || !ok || !ticket() ||
        load(NULL,guard,tmp,back,sizeof back,&n) || n!=sizeof data || !zsp_equal(data,back,n) ||
        m3_power_file_refused(&m3_power) || !ticket() ||
        FN(0x402e6f10,unsigned (*)(const char *,const char *))(tmp,path)) {
        if (owner_live() && m3_mutable(&m)) {
            if (m3_remove(tmp)) z5_add(&slim.cleanup_errors,1);
            else z5_add(&slim.cleanup,1);
        }
        return false;
    }
    /* A successful rename transfers ownership. Never unlink the old name
     * or a committed intent if verification of the final path fails. */
    if (!ticket() || load(NULL,guard,path,back,sizeof back,&n) || n!=sizeof data ||
        !zsp_equal(data,back,n)) return false;
    z5_add(&zsp_log.saves,1);
    return true;
#endif
}

#ifdef Z5_V060
static __attribute__((noinline)) bool save_slot(unsigned slot) { return save_selection(slot,af_options); }
#endif
