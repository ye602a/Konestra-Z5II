#include "zsp_catalog.h"

static void copy(void *to, const void *from, unsigned n) {
    uint8_t *d=to;
    const uint8_t *s=from;
    for (unsigned i=0;i<n;i++) d[i]=s[i];
}
static void clear(void *to, unsigned n) {
    uint8_t *d=to;
    for (unsigned i=0;i<n;i++) d[i]=0;
}
bool zsp_equal(const void *a, const void *b, unsigned n) {
    const uint8_t *p=a, *q=b;
    for (unsigned i=0;i<n;i++) if (p[i]!=q[i]) return false;
    return true;
}
static uint32_t le(const uint8_t *p) {
    return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint32_t be(const uint8_t *p) {
    return p[3]|((uint32_t)p[2]<<8)|((uint32_t)p[1]<<16)|((uint32_t)p[0]<<24);
}
static void put(uint8_t *p, uint32_t n) {
    p[0]=(uint8_t)n; p[1]=(uint8_t)(n>>8); p[2]=(uint8_t)(n>>16); p[3]=(uint8_t)(n>>24);
}
#ifdef ZSP_PORT
/* Only the pinned resident functions are callable, using the same hash
 * layout and skeleton dictionary that validated legacy 754 payloads. */
#include "zsp_bind.h"
struct sha { uint32_t h[8], bytes; uint8_t block[64]; };
static void start(struct sha *s) {
    static const uint32_t iv[]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    copy(s->h,iv,32);
    s->bytes=0;
}
#define update ((void (*)(struct sha *,const uint8_t *,unsigned))ZFN_update)
#define finish_hash ((void (*)(struct sha *,uint8_t *))ZFN_finish)
uint32_t zsp_crc(const uint8_t *p,unsigned n) {
    return ((uint32_t (*)(const uint8_t *,unsigned))ZFN_fk_crc32)(p,n);
}
void zsp_sha(const uint8_t *p,unsigned n,uint8_t *out) {
    ((void (*)(const uint8_t *,unsigned,uint8_t *))ZFN_fk_sha256)(p,n,out);
}
static enum zsp_result model(const uint8_t *p,const struct zsp_base *ref) {
    uint32_t at;
    int r=((int (*)(const uint8_t *,const uint8_t *,uint32_t *))ZFN_fk_validate_skeleton)(p,ref->model,&at);
    return r==15 ? Z_FP16:r ? Z_GRAPH:Z_OK;
}
#else
static void put_be(uint8_t *p, uint32_t n) {
    p[3]=(uint8_t)n; p[2]=(uint8_t)(n>>8); p[1]=(uint8_t)(n>>16); p[0]=(uint8_t)(n>>24);
}
#endif
static uint32_t crc_step(uint32_t c, const uint8_t *p, unsigned n) {
    for (unsigned i=0;i<n;i++) {
        c^=p[i];
        for (unsigned bit=0;bit<8;bit++) c=(c>>1)^(0xedb88320u & (0u-(c&1u)));
    }
    return c;
}
#ifndef ZSP_PORT
uint32_t zsp_crc(const uint8_t *p, unsigned n) { return ~crc_step(~0u,p,n); }

/* SHA-256. Domain here is bounded by ZSP_MAX. */
struct sha { uint32_t h[8], bytes; uint8_t block[64]; };
/* All SHA rotations use fixed, non-zero literal counts. */
#define ROTR32(x,k) (((x)>>(k))|((x)<<(32-(k))))
static void compress(struct sha *s) {
#if defined(Z5_V060) && defined(__aarch64__)
    extern const uint32_t k_sha_k[64];
    const uint32_t *k=k_sha_k;
#else
    static const uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
#endif
    uint32_t w[16],a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3];
    uint32_t e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for (unsigned i=0;i<64;i++) {
        unsigned j=i&15;
        if (i<16) w[j]=be(s->block+4*i);
        else {
            uint32_t x=w[(i-15)&15],y=w[(i-2)&15];
            w[j]+=(ROTR32(x,7)^ROTR32(x,18)^(x>>3))+w[(i-7)&15]+(ROTR32(y,17)^ROTR32(y,19)^(y>>10));
        }
        uint32_t t=h+(ROTR32(e,6)^ROTR32(e,11)^ROTR32(e,25))+((e&f)^(~e&g))+k[i]+w[j];
        uint32_t u=(ROTR32(a,2)^ROTR32(a,13)^ROTR32(a,22))+((a&b)^(b&c)^(a&c));
        h=g; g=f; f=e; e=d+t; d=c; c=b; b=a; a=t+u;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d;
    s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static void start(struct sha *s) {
    static const uint32_t iv[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                  0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    copy(s->h,iv,32);
    s->bytes=0;
}
static void update(struct sha *s, const uint8_t *p, unsigned n) {
    while (n) {
        unsigned at=s->bytes&63u, step=64-at;
        if (step>n) step=n;
        copy(s->block+at,p,step);
        p+=step; n-=step; s->bytes+=step;
        if (!(s->bytes&63u)) compress(s);
    }
}
static void finish(struct sha *s, uint8_t out[32]) {
    unsigned i=s->bytes&63;
    s->block[i++]=128;
    if (i>56) {
        clear(s->block+i,64-i);
        compress(s);
        i=0;
    }
    clear(s->block+i,60-i);
    put_be(s->block+60,s->bytes*8u);
    compress(s);
    for (i=0;i<8;i++) put_be(out+4*i,s->h[i]);
}
void zsp_sha(const uint8_t *p, unsigned n, uint8_t out[32]) {
    struct sha s;
    start(&s); update(&s,p,n); finish(&s,out);
}

#ifndef Z5_V050
/* No interpretation of untrusted geometry. The immutable table lives in
   trusted rodata and is checked against the pinned digest during the build. */
static enum zsp_result model(const uint8_t *p, const struct zsp_base *ref) {
    unsigned pos=0;
    for (unsigned i=0;i<1769;i++) {
        struct zsp_span r=zsp_geometry[zsp_order[i]];
        for (unsigned j=0;j<r.repeat;j++) {
            for (unsigned k=0;k<r.mutable_words;k++,pos+=2) {
                unsigned a=p[pos]|((p[pos+1]&127u)<<8);
                if (a>=0x7c00 || (a && a<0x400)) return Z_FP16;
            }
            if (!zsp_equal(p+pos,ref->model+pos,2u*r.fixed_words)) return Z_GRAPH;
            pos+=2u*r.fixed_words;
        }
    }
    return Z_OK;
}
#endif
#define finish_hash finish
#endif
static bool rank_valid(const uint8_t *p, const uint8_t *ref) {
    if (!ref || !zsp_equal(p,ref,24) || !zsp_equal(p+48036,ref+48036,32)) return false;
    for (unsigned i=24;i<48036;i+=4) {
        uint32_t u=le(p+i);
        if ((u&0x7f800000)==0x7f800000 || (i>=48024 && u>0x3f800000)) return false;
    }
    return true;
}
static bool id_valid(const uint8_t *p, unsigned n) {
    for (unsigned i=0;i<n;i++) {
        unsigned c=p[i];
        if (!(c-'a'<26 || c-'0'<10 || c=='.' || c=='-' || c=='_')) return false;
    }
    return true;
}
/* Restricted BMP subset. No overlong, NUL, surrogates or bidi formatting. */
static bool label(const uint8_t *p, unsigned n, bool zh) {
    unsigned chars=0;
    for (unsigned i=0;i<n;chars++) {
        unsigned c=p[i++];
        if (c-32<95) continue;
        if (!zh || c-0xe4>5 || n-i<2) return false;
        unsigned a=p[i++], b=p[i++];
        if (a-128>=64 || b-128>=64) return false;
        unsigned cp=((c&15)<<12)|((a&63)<<6)|(b&63);
        if (cp<0x4e00) return false;
    }
    return chars<=11;
}
static bool policy(const uint8_t *p, unsigned flags) {
    if (p[0]<1 || p[0]>64 || p[1]>1 || p[2]!=(flags&1) || p[3]>3 ||
        p[4]>3 || p[5]>15 || p[6] || p[7]) return false;
    unsigned map=le(p+8), seen=0;
    for (unsigned i=0;i<6;i++,map>>=3) {
        unsigned src=map&7;
        static const uint8_t bit[8]={0,1,2,4,8,16,32,0};
        if (src==7 || (seen&bit[src])) return false;
        seen|=bit[src];
    }
    return !map;
}
static const uint8_t widths[]={72,24,28,64}, heights[]={36,32,36,32};
static const uint16_t tags[]={0x1693,0x169f,0x16a0,0x16a1};
unsigned zsp_icon_size(unsigned i) { return 68+(widths[i]+1)*heights[i]; }
/* Canonical PNG: a single zlib stored block, filter 0. Validate every field,
   all three CRCs, LEN/NLEN and Adler-32 without a decompression heap. */
static bool icon(const uint8_t *p, unsigned i) {
    static const uint8_t start_png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82};
    static const uint8_t end_png[]={0,0,0,0,73,69,78,68,174,66,96,130};
    unsigned n=zsp_icon_size(i)-68;
    const uint8_t *raw=p+48;
    if (!zsp_equal(p,start_png,16) || be(p+16)!=widths[i] || be(p+20)!=heights[i] ||
        le(p+24)!=8 || p[28] || be(p+29)!=zsp_crc(p+12,17) || be(p+33)!=n+11 ||
        !zsp_equal(p+37,"IDAT\x78\x01\x01",7) || le(p+44)!=(n|((65535u-n)<<16)) ||
        be(raw+n+4)!=zsp_crc(p+37,n+15) || !zsp_equal(raw+n+8,end_png,12)) return false;
    unsigned a=1,b=0;
    for (unsigned j=0;j<n;j++) {
        if (!(j%(widths[i]+1)) && raw[j]) return false;
        a=(a+raw[j])%65521; b=(b+a)%65521;
    }
    return be(raw+n)==(b<<16|a);
}

struct stream { struct zsp_reader *in; struct sha hash; uint32_t crc,left; };
static bool take(struct stream *s, uint8_t *dst, unsigned n) {
    if (n>s->left) return false;
    while (n) {
        unsigned k=n>4096 ? 4096:n;
        if (!s->in->read(s->in->ctx,dst,k)) return false;
        s->crc=crc_step(s->crc,dst,k);
        update(&s->hash,dst,k);
        dst+=k; n-=k; s->left-=k;
    }
    return true;
}
#ifdef Z5_V050
/* Match every 16-bit lane against immutable, build-pinned geometry. A run
 * may cross any number of chunk boundaries. No DMA or activation occurs
 * here. An optional sink only stages a candidate until all checks pass. */
static enum zsp_result stream_model(struct stream *s,struct zsp_data *d,const struct zsp_base *ref) {
    if (!d->stage || !ref || !ref->model) return Z_DENIED;
    struct sha hash;
    start(&hash);
    unsigned pos=0,count=0,left=0,at=0;
#ifdef Z5_V052
    uint8_t *window=d->stage;
#else
#define window d->stage
#endif
    for (unsigned i=0;i<1769;i++) {
        struct zsp_span r=zsp_geometry[zsp_order[i]];
        for (unsigned j=0;j<r.repeat;j++) {
            unsigned words=(unsigned)r.mutable_words+r.fixed_words;
            for (unsigned k=0;k<words;k++) {
                if (!left) {
                    if (pos>=ZSP_MODEL) return Z_GRAPH;
                    at=pos;
                    left=ZSP_MODEL-pos>65536u ? 65536u:ZSP_MODEL-pos;
#ifdef Z5_V052
                    if (d->full) window=d->stage+at;
#endif
                    if (!take(s,window,left)) return Z_IO;
                    update(&hash,window,left);
                }
                const uint8_t *p=window+(pos-at);
                if (k<r.mutable_words) {
                    unsigned a=p[0]|((p[1]&127u)<<8);
                    if (a>=0x7c00 || (a && a<0x400)) return Z_FP16;
                    count++;
                } else if (!zsp_equal(p,ref->model+pos,2)) return Z_GRAPH;
                pos+=2;
                left-=2;
                if (!left && d->chunk && !d->chunk(at,window,pos-at)) return Z_CANCELED;
            }
        }
    }
    if (pos!=ZSP_MODEL || count!=714372u) return Z_GRAPH;
#ifndef Z5_V052
#undef window
#endif
    finish_hash(&hash,d->digest);
    return Z_OK;
}
#endif
#ifdef Z5_V052
#include "../v052/zsp2.inc"
#ifdef Z5_V060
#include "../v052/sb_validate.inc"
#endif
#endif
static enum zsp_result fields(struct stream *s, struct zsp_work *w,
                              const struct zsp_base *base, uint32_t idcrc) {
    struct zsp_info *m=&w->candidate;
    struct zsp_data *d=&w->data;
    unsigned flags=m->item.flags;
#ifndef Z5_V050
    unsigned offset=0;
#else
    if (!d->stage || !base || !base->model || ((flags&ZSP_HAS_RANK) && !base->rank)) return Z_DENIED;
    _Static_assert(ZSP_RANK<=65536 && ZSP_ICONS<=65536 && ZSP_TOP<=65536,"window");
#endif
#ifdef ZSP_PORT
    bool review=!d->stage && d->stream;
    if ((flags&ZSP_HAS_RANK) && !d->rank && !(review && d->png)) return Z_DENIED;
    if ((flags&ZSP_HAS_ICONS) && !d->png) return Z_DENIED;
#endif
    static const uint8_t requires[]={0,0,0,4,1,1,2,2,2,2,0};
    static const unsigned lengths[]={64,11,33,12,ZSP_RANK,ZSP_TOP,0,0,0,0,ZSP_MODEL};
    uint8_t *dest[]={(uint8_t*)m->id,(uint8_t*)m->item.en,(uint8_t*)m->item.zh,
#ifdef Z5_V050
                     m->af,d->stage,d->stage,0,0,0,0,d->stage};
#else
                     m->af,d->rank,d->top,0,0,0,0,d->stage};
#endif
    for (unsigned i=0;i<11;i++) {
        if (requires[i] && !(flags&requires[i])) continue;
        unsigned tag=i+1, limit=lengths[i];
        uint8_t tl[8], *to=dest[i];
        if (!limit) {
            tag=tags[i-6];
            limit=zsp_icon_size(i-6);
#ifdef Z5_V050
            to=d->stage;
#else
            to=&d->png[w->bank][offset];
            offset+=limit;
#endif
        }
        if (!take(s,tl,8)) return Z_IO;
        unsigned n=le(tl+4);
        if (le(tl)!=tag || !n || n>limit || (i>=3 && n!=limit)) return Z_FORMAT;
#ifdef ZSP_PORT
        if (review && (i==4 || i>=6)) {
            /* Full TLV-stream CRC/SHA is checked against the header below.
             * Additionally bind the model to the off-card approval record.
             * No data from this mode may be used to publish a live model. */
            struct sha body;
            uint32_t crc=~0u;
            if (i==10) start(&body);
            while (n) {
                unsigned size=n>4096 ? 4096:n;
                if (!take(s,d->stream,size)) return Z_IO;
                if (i==10) {
                    update(&body,d->stream,size);
                    crc=crc_step(crc,d->stream,size);
                }
                n-=size;
            }
            if (i==10) {
                finish_hash(&body,d->digest);
                d->crc=~crc;
            }
            continue;
        }
#endif
#ifdef Z5_V050
        if (i==10) {
            enum zsp_result rc=stream_model(s,d,base);
            if (rc) return rc;
            continue;
        }
#endif
        if (!to) return Z_DENIED;
        if (!take(s,to,n)) return Z_IO;
        switch (i) {
        case 0:
            if (!id_valid(to,n) || zsp_crc(to,n)!=idcrc) return Z_TEXT;
            break;
        case 1: case 2:
            if (!label(to,n,i==2)) return Z_TEXT;
            break;
        case 3:
            if (!policy(to,flags)) return Z_POLICY;
            break;
        case 4:
            if (!rank_valid(to,base->rank)) return Z_RANK;
#ifdef Z5_V052
            if (d->full) copy(d->stage+ZSP_STAGE+4,to,n);
#endif
            break;
        case 5:
            if (to[0]!=1 || to[1]!=32) return Z_TOP;
            for (unsigned j=2;j<n;j++) if (to[j]) return Z_TOP;
            break;
        case 6: case 7: case 8: case 9:
            if (!icon(to,i-6)) return Z_PNG;
            break;
        default: break;
        }
    }
    return s->left ? Z_SIZE:Z_OK;
}
enum zsp_result zsp_read(struct zsp_work *w, const struct zsp_base *base,
                         struct zsp_reader *in, bool legacy) {
    struct zsp_info *m=&w->candidate;
    uint8_t h[64], digest[32];
#if defined(Z5_V050) && !defined(Z5_V052)
    if (legacy) return Z_DENIED;
#endif
    clear(m,sizeof *m);
    if (in->size<64 || in->size>ZSP_MAX) return Z_SIZE;
    if (!in->read(in->ctx,h,64)) return Z_IO;
#ifdef Z5_V052
    if (!base || !base->model || !w->data.stage) return Z_DENIED;
    if (zsp_equal(h,"ZSP2",4)) return read_zsp2(w,base,in,h);
#ifdef Z5_V060
    if (zsp_equal(h,"ZSB1",4)) return read_zsb1(w,in,h);
#endif
    legacy=zsp_equal(h,"Z8M1",4);
#ifdef Z5_V060
    if (legacy) {
        if (le(h+60)!=zsp_crc(h,60)) return Z_CRC;
        if (le(h+12)==1u) return read_z8m1_sb(w,in,h);
    }
#endif
#endif
    if (le(h+60)!=zsp_crc(h,60)) return Z_CRC;
    m->af[0]=2; m->af[3]=3;
    if (legacy) {
        if (in->size!=ZSP_MODEL+64 || !zsp_equal(h,"Z8M1",4) || le(h+4)!=1 ||
            le(h+8)!=4 || le(h+12) || le(h+16)!=ZSP_MODEL || le(h+24) ||
            le(h+28)!=176 || le(h+32)!=754) return Z_FORMAT;
        for (unsigned i=36;i<60;i++) if (h[i]) return Z_FORMAT;
        copy(m->item.en,"Legacy 754",10);
    } else {
        if (!zsp_equal(h,"KSP1",4) || le(h+4)!=(754u<<16|1) ||
            le(h+8)!=in->size || le(h+12)>7 || !le(h+20)) return Z_FORMAT;
        m->item.flags=h[12]; m->item.id_crc=le(h+16); m->revision=le(h+20);
        m->af[2]=h[12]&1;
        zsp_sha(h,64,m->item.key);
    }
    struct stream s;
    s.in=in; s.left=(uint32_t)in->size-64; s.crc=~0u;
    start(&s.hash);
    if (legacy) {
#ifdef Z5_V052
        enum zsp_result r=stream_model(&s,&w->data,base);
        if (r) return r;
#else
        if (!take(&s,w->data.stage,ZSP_MODEL)) return Z_IO;
#endif
    } else {
        enum zsp_result r=fields(&s,w,base,m->item.id_crc);
        if (r) return r;
    }
    if (~s.crc!=le(h+(legacy?20:56))) return Z_CRC;
#ifdef Z5_V052
    m->header_crc=le(h+60);
    m->parameter_crc=~s.crc;
#ifdef Z5_V060
    m->payload_bytes=ZSP_MODEL;
    m->straight_barrel=0;
#endif
    if (w->data.full) m->body_crc=zsp_crc(w->data.stage,ZSP_MODEL);
    if (legacy) m->item.id_crc=m->parameter_crc;
#endif
    finish_hash(&s.hash,digest);
    if (legacy) copy(m->item.key,digest,32);
    else if (!zsp_equal(digest,h+24,32)) return Z_SHA;
#ifdef ZSP_PORT
    if (!legacy && !w->data.stage && w->data.stream) return Z_OK;
#endif
#ifdef Z5_V050
    return Z_OK;
#else
    return model(w->data.stage,base);
#endif
}
enum zsp_result zsp_load(struct zsp_work *w, const struct zsp_base *base,
                         struct zsp_fs *fs, unsigned slot) {
    char path[sizeof "FENESTRA/SUBJECT/S01.ZSP"];
    if (!slot || slot>ZSP_LEGACY) return Z_FORMAT;
    copy(path,"FENESTRA/SUBJECT/S01.ZSP",sizeof path);
    path[19]=(char)('0'+slot);
    struct zsp_reader in;
    enum zsp_result r=fs->open(fs->ctx,slot==ZSP_LEGACY?"FWEXT/PCNNP754.BIN":path,&in);
#ifdef Z5_V052
    if (slot==1 && r==Z_ABSENT) r=fs->open(fs->ctx,"FWEXT/PCNNP754.BIN",&in);
    if (slot==1 && r==Z_ABSENT) r=fs->open(fs->ctx,"FENESTRA/SUBJECT/PCNNP754.BIN",&in);
    if (slot==1 && r==Z_ABSENT) r=fs->open(fs->ctx,"PCNNP754.BIN",&in);
#endif
    if (r) return r;
    r=zsp_read(w,base,&in,slot==ZSP_LEGACY);
    bool done=fs->finish(fs->ctx);
#if defined(ZSP_PORT) || defined(Z5_V050)
    if (r) return r; /* A rejected prefix need not consume the payload. */
#endif
    return done ? r:Z_IO;
}
void zsp_scan(struct zsp_catalog *c, struct zsp_work *w, const struct zsp_base *base,
              struct zsp_fs *fs) {
    clear(c,sizeof *c);
    copy(c->slot[0].en,"Stock Airplane",14);
    copy(c->slot[0].zh,"原厂飞机",12);
    for (unsigned i=1;i<=8;i++) {
        c->status[i]=(uint8_t)zsp_load(w,base,fs,i);
        if (c->status[i]) continue;
        for (unsigned j=1;j<i;j++) {
            if (!c->status[j] && w->candidate.item.id_crc==c->slot[j].id_crc)
                c->status[i]=Z_DUP;
        }
        if (!c->status[i]) copy(&c->slot[i],&w->candidate.item,sizeof c->slot[i]);
    }
}
void zsp_encode(uint8_t out[ZSP_CFG], const struct zsp_choice *c) {
    copy(out,"KAC1",4); put(out+4,c->slot);
    if (c->slot) copy(out+8,c->key,32);
    else clear(out+8,32);
    put(out+40,0); put(out+44,zsp_crc(out,44));
}
enum zsp_result zsp_resolve(struct zsp_choice *c, const uint8_t *cfg, size_t n,
                            int req, bool peer) {
    clear(c,sizeof *c);
    if (peer) return Z_CONFLICT;
    if (n) {
        if (n!=ZSP_CFG || !zsp_equal(cfg,"KAC1",4) || le(cfg+4)>8 || le(cfg+40) ||
            le(cfg+44)!=zsp_crc(cfg,44)) return Z_CONFIG;
        if (!cfg[4] && !zsp_equal(cfg+8,c->key,32)) return Z_CONFIG;
        c->slot=cfg[4]; copy(c->key,cfg+8,32);
    } else if (req) {
        if (req!='1' && req!='3') return Z_CONFIG;
        c->slot=ZSP_LEGACY; c->request=(unsigned)(req-'0');
    }
    return Z_OK;
}
