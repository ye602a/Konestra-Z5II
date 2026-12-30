// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Included inside zsp_catalog.c. A sequential source reconstructs the
// immutable records into the existing 64 KiB validator without extra staging.
enum { V52_PHYS=1506336 };
struct physical {
    struct zsp_reader *in;
    unsigned pos, fixed, param, blocks, bytes, crc;
    unsigned at, end;
    uint8_t buffer[2048];
};
static bool next_span(struct physical *s,const uint8_t *rom) {
    if (s->pos>ZSP_MODEL-2) return false;
    unsigned op=rom[s->pos]+256u*rom[s->pos+1];
    if (op>=0xa000 && op<=0xa500 && !(op&255)) {
        s->fixed=6;
        s->param=(op==0xa200 || op==0xa300) ? 544:512;
        s->blocks++;
    } else if (op==0x4080 || op==0x4480 || op>>8==0x70 ||
               (!op && s->pos==ZSP_MODEL-2)) s->fixed=2;
    else if (op>>8==0x4c) s->fixed=4;
    else if (op==0x68a0 || op==0x69a0) s->fixed=6;
    else if (op==0x200c || op==0x2200 || op==0x3000 || op==0x3100 || op==0x3200) s->fixed=12;
    else if (op==0x4400) s->fixed=16;
    else return false;
    return s->pos+s->fixed+s->param<=ZSP_MODEL;
}
struct expanded { struct physical src; const uint8_t *rom; };
static bool expand(void *ptr,uint8_t *dst,unsigned n) {
    struct expanded *e=ptr;
    struct physical *s=&e->src;
    while (n) {
        if (!s->fixed && !s->param && !next_span(s,e->rom)) return false;
        unsigned k=n;
        if (s->fixed) {
            if (k>s->fixed) k=s->fixed;
            copy(dst,e->rom+s->pos,k);
            s->fixed-=k;
        } else {
            if (s->at==s->end) {
                unsigned next=V52_PHYS-s->bytes;
                if (next>sizeof s->buffer) next=sizeof s->buffer;
                if (!next || !s->in->read(s->in->ctx,s->buffer,next)) return false;
                s->crc=crc_step(s->crc,s->buffer,next);
                s->at=0; s->end=next; s->bytes+=next;
            }
            if (k>s->param) k=s->param;
            if (k>s->end-s->at) k=s->end-s->at;
            copy(dst,s->buffer+s->at,k);
            s->at+=k; s->param-=k;
        }
        s->pos+=k; n-=k; dst+=k;
    }
    return true;
}
static bool zsp2_text(char *dst,const uint8_t *p,bool en) {
    // 11 BMP characters fit the 34-byte UTF-8 label including its NUL.
    // Reject an unterminated field before writing its twelfth code point.
    if (p[22] || p[23]) return false;
    unsigned used=0;
    bool ended=false;
    for (unsigned i=0;i<12;i++) {
        unsigned c=p[2*i]+256u*p[2*i+1];
        if (!c) { ended=true; continue; }
        if (ended || c<32 || (c>=127 && c<160) || (c>=0xd800 && c<=0xdfff) ||
            (c>=0x202a && c<=0x202e) || (c>=0x2066 && c<=0x2069) || (en && c>126))
            return false;
        if (!dst) continue;
        if (c<128) dst[used++]=(char)c;
        else {
            if (c>=2048) dst[used++]=(char)(0xe0|(c>>12));
            dst[used++]=(char)((c<2048 ? 0xc0:0x80)|((c>>6)&63));
            dst[used++]=(char)(0x80|(c&63));
        }
    }
    if (dst && ended) dst[used]=0;
    return ended && (!en || used);
}
static enum zsp_result read_zsp2(struct zsp_work *w,const struct zsp_base *base,
                                  struct zsp_reader *in,const uint8_t *first) {
    if (in->size!=256+V52_PHYS) return Z_SIZE;
    uint8_t h[256];
    copy(h,first,64);
    if (!in->read(in->ctx,h+64,192)) return Z_IO;
    if (zsp_crc(h,252)!=le(h+252)) return Z_CRC;
    if (le(h+4)!=(754u<<16|2) || le(h+8)!=V52_PHYS || !le(h+12) ||
        !le(h+16) || h[23]) return Z_FORMAT;
    struct zsp_info *m=&w->candidate;
    m->item.id_crc=le(h+16);
    m->af[0]=2; copy(m->af+3,h+20,3); copy(m->af+8,h+24,4);
    if (!policy(m->af,0)) return Z_POLICY;
    if (!zsp2_text(m->item.en,h+28,true) || !zsp2_text(m->item.zh,h+52,false) ||
        !zsp2_text(NULL,h+76,false) || !zsp2_text(NULL,h+100,false)) return Z_TEXT;
    if (!m->item.zh[0]) copy(m->item.zh,m->item.en,sizeof m->item.en);
    zsp_sha(h,sizeof h,m->item.key);
    struct expanded e={.src={.in=in,.crc=~0u},.rom=base->model};
    struct zsp_reader input={&e,ZSP_MODEL,expand};
    struct stream s={.in=&input,.left=ZSP_MODEL,.crc=~0u};
    start(&s.hash);
    enum zsp_result rc=stream_model(&s,&w->data,base);
    if (rc) return rc;
    if (e.src.pos!=ZSP_MODEL || e.src.blocks!=2935 || e.src.at!=e.src.end ||
        e.src.bytes!=V52_PHYS || s.left) return Z_GRAPH;
    if (~e.src.crc!=le(h+12)) return Z_CRC;
    m->parameter_crc=le(h+12);
    m->header_crc=le(h+252);
    m->body_crc=~s.crc;
#ifdef Z5_V060
    m->payload_bytes=ZSP_MODEL;
    m->straight_barrel=0;
#endif
    return Z_OK;
}
bool v052_rank_valid(const uint8_t *p,const uint8_t *ref) {
    return rank_valid(p,ref);
}
