// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* The SD supervisor owns the directory handle, staging record and table
 * catalogue. Freeze it before ux.valid so ISP and APPMENU only read it. */
/* One worker, one aligned staging record. Never DMA into an active bank. */
typedef struct { uint32_t magic,size,crc; UxTable table; } EmuRecord;
static EmuRecord em_stage;
_Static_assert(__builtin_offsetof(EmuRecord,table)==12,"2A51 header");
static int em_read(const char *path) {
    unsigned n=0,bytes=12+sizeof(UxTable);
    if (!ticket()) return -1;
    int rc=load(NULL,guard,path,(uint8_t *)&em_stage,bytes,&n);
    if (!ticket()) return -1;
    if (rc) return rc; /* only NO_FILE (1) permits an alias retry */
    if (n!=bytes || em_stage.magic!=UX_TABLE || em_stage.size!=sizeof(UxTable) ||
        em_stage.crc!=zsp_crc((const uint8_t *)&em_stage.table,sizeof(UxTable)) ||
        !ux_valid_table(&em_stage.table)) return -1;
    return 0;
}
static bool em_digit(char c) { return c>='0' && c<='9'; }
static char em_upper(char c) { return c>='a' && c<='z' ? (char)(c-32):c; }
/* Only an ASCII basename and a single .2A suffix reach the firmware.
 * Prefer the LFN for the title. Some C120 volumes require its 8.3 alias
 * when opening a file. Never accept separators or drive qualifiers. */
static unsigned em_basename(char *out,bool use_alias) {
    z5_entry e;
    if (!z5_card_entry(record,use_alias,&e) || (e.attr&0x18)) return 0;
    unsigned step=e.utf16le ? 2:1,n=e.bytes/step;
    if (n<4 || n>=EM_NAME || !e.name[0] || e.name[0]==' ') return 0;
    for (unsigned i=0;i<n;i++) {
        if (step==2 && e.name[2*i+1]) return 0;
        char c=(char)e.name[i*step];
        if (i<n-3 && !em_digit(c) && !(em_upper(c)>='A' && em_upper(c)<='Z') &&
            c!='_' && c!='-' && c!=' ' && c!='~') return 0;
        out[i]=c;
    }
    out[n]=0;
    return out[n-3]=='.' && out[n-2]=='2' && em_upper(out[n-1])=='A' ? n-3:0;
}
static void em_title(char *dst,const char *src,unsigned n,unsigned index) {
    unsigned i=n>3 && em_digit(src[0]) && em_digit(src[1]) && src[2]=='_' ? 3:0;
    unsigned used=0;
    bool gap=false;
    for (;i<n && used<EM_NAME-2;i++) {
        char c=src[i];
        if (c=='_' || c==' ' || c=='~') { gap=true; continue; }
        if (used && (gap || (em_digit(c) && !em_digit(dst[used-1]) &&
            i+1<n && em_digit(src[i+1])))) dst[used++]=' ';
        gap=false;
        /* F2 has neither uppercase Q/Y nor lowercase j/q. */
        dst[used++]=c=='Y' ? 'y':c=='j' ? 'J':c;
    }
    dst[used]=0;
    for (unsigned j=0;j<used;j++) if (em_upper(dst[j])=='Q') used=0;
    if (!used) {
        memcpy(dst,"Film 00",8);
        dst[5]=(char)('0'+(index+1)/10);
        dst[6]=(char)('0'+(index+1)%10);
    }
}
/* At most EM_LIMIT validated entries. Invalid files consume no slots. */
static char em_names[EM_LIMIT][EM_NAME];
#ifdef Z5_V060
/* Only keep a distinct 8.3 alias. z5_card_entry(true) can fall
 * back to the LFN, which is already in em_names. */
static char em_aliases[EM_LIMIT][13];
static bool em_from_dir;
static bool em_demand_load(unsigned idx) {
    if (idx>=em.count) return false;
    /* Use the same validated, resident copy as C1..C9 binding. */
    for (unsigned i=0;i<EM_CURVES;i++) if (em.channel[i]==idx+1) {
        em_stage.table=em_channel[i];
        return true;
    }
    if (!em_from_dir) {
        char legacy[]="A:\\FENESTRA\\PHOTO.2A";
        legacy[0]=z5_drive;
        return em_read(legacy)==0;
    }
    char dir[]="A:\\FENESTRA\\EMULORA";
    char path[sizeof dir+EM_NAME];
    dir[0]=z5_drive;
    memcpy(path,dir,sizeof dir);
    path[sizeof dir-1]='\\';
    unsigned n=0;
    while (em_names[idx][n] && n<EM_NAME-1) n++;
    memcpy(path+sizeof dir,em_names[idx],n+1);
    int res=em_read(path);
    if (res==1 && em_aliases[idx][0]) {
        unsigned m=0;
        while (m<sizeof em_aliases[idx]-1 && em_aliases[idx][m]) m++;
        memcpy(path+sizeof dir,em_aliases[idx],m+1);
        res=em_read(path);
    }
    return res==0;
}
#endif
static bool em_before(const char *a,const char *b) {
    while (*a && em_upper(*a)==em_upper(*b)) { a++; b++; }
    return em_upper(*a)<em_upper(*b);
}
__attribute__((noinline)) bool ux_load_lut(void) {
    if (atomic_load(&ux.valid)) return true;
    char dir[]="A:\\FENESTRA\\EMULORA";
    char path[sizeof dir+EM_NAME];
    dir[0]=z5_drive;
    memcpy(path,dir,sizeof dir);
    path[sizeof dir-1]='\\';
    int32_t fd=-1;
    if (!ticket()) return false;
    uint32_t rc=FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd);
    bool found=false;
    if (!rc && fd>=0) {
        bool done=false;
        for (unsigned i=0;i<512 && ticket();i++) {
            memset(record,0,sizeof record);
            rc=FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record);
            if (rc==0x80000030u) { done=true; break; }
            if (rc) break;
            char file[EM_NAME],short_name[EM_NAME];
            unsigned n=em_basename(file,false);
            if (!n) continue;
            found=true;
            unsigned alt=em_basename(short_name,true);
            memcpy(path+sizeof dir,file,n+4);
            int result=em_read(path);
            if (result==1 && alt && (em_before(short_name,file) || em_before(file,short_name))) {
                memcpy(path+sizeof dir,short_name,alt+4);
                result=em_read(path);
            }
            if (result) continue;
#ifdef Z5_V060
            bool channel=n==3 && em_upper(file[0])=='C' && file[1]=='0' &&
                         file[2]>='1' && file[2]<='9';
            if (channel && !em_channel) {
                em_channel=af_alloc(NULL,EM_CURVES*sizeof *em_channel);
                if (!em_channel) break; /* close directory and reject incomplete catalogue */
            }
#endif
            unsigned j=em.count;
            while (j && em_before(file,em_names[j-1])) {
                memcpy(em_names[j],em_names[j-1],EM_NAME);
#ifdef Z5_V060
                memcpy(em_aliases[j],em_aliases[j-1],sizeof em_aliases[j]);
#else
                *ux_recipe(j)=*ux_recipe(j-1);
#endif
                j--;
            }
            memcpy(em_names[j],file,n+4);
#ifdef Z5_V060
            if (alt && alt+4<=sizeof em_aliases[j] &&
                (em_before(short_name,file) || em_before(file,short_name)))
                memcpy(em_aliases[j],short_name,alt+4);
            else em_aliases[j][0]=0;
            if (j==0) ux.custom=em_stage.table;
            if (channel) em_channel[file[2]-'1']=em_stage.table;
            em_from_dir=true;
#else
            *ux_recipe(j)=em_stage.table;
#endif
            if (++em.count==EM_LIMIT) { done=true; break; }
        }
        if (!owner_live() || FN(Z5_DIR_CLOSE,Close)(fd) || !done || !ticket()) return false;
    } else if (rc!=Z5_NO_FILE) return false;
    if (!found) {
        char legacy[]="A:\\FENESTRA\\PHOTO.2A";
        legacy[0]=z5_drive;
        if (em_read(legacy)) return false;
        ux.custom=em_stage.table;
        memcpy(em_names[0],"PHOTO.2A",9);
#ifdef Z5_V060
        em_aliases[0][0]=0;
        em_from_dir=false;
#endif
        em.count=1;
    }
    for (unsigned k=0;k<em.count;k++) {
        const char *file=em_names[k];
        unsigned n=0;
        while (file[n]) n++;
        em.key[k]=zsp_crc((const uint8_t *)file,n);
        em_title(em.title[k],file,n-3,k);
        if (n==6 && em_upper(file[0])=='C' && file[1]=='0' &&
            file[2]>='1' && file[2]<='9')
            em.channel[file[2]-'1']=(uint8_t)(k+1);
    }
    if (!em.count || !ticket()) return false;
    atomic_store(&ux.valid,1);
    return true;
}
