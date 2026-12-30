// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
/* Caller holds the card lock across probe, create, rename and rollback.
 * 0x301 can truncate. Only proceed on the exact C120 NO_FILE result. */
static int v050_create_temp_if(const M3Media *m,char *path,unsigned suffix,bool (*allowed)(void)) {
    for (unsigned i=0;i<=9;i++) {
        if (!ticket() || !m3_mutable(m)) return -1;
        path[suffix]=i ? (char)('0'+i):'P';
        int old=FN(Z5_OPEN,Open)(path,0,0);
        if ((uint32_t)old==Z5_NO_FILE) {
            if (!ticket() || !m3_mutable(m) || (allowed && !allowed())) return -1;
            return FN(Z5_OPEN,Open)(path,0x301u,0);
        }
        if (old<0 || !owner_live() || FN(Z5_CLOSE,Close)(old)) return -1;
    }
    return -1;
}
static int v050_create_temp(const M3Media *m,char *path,unsigned suffix) {
    return v050_create_temp_if(m,path,suffix,NULL);
}
