// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Included inside zsp_catalog.c under Z5_V052.
// Strict streaming EXPEED 7 straight-barrel IPU command validator plus
// ZSB1 (distinct magic) and Z8M1(flags=1) loaders. Never mutates ZSP2 or KSP1.

enum {
    SB_MIN_PAYLOAD=0x20u,
    SB_PCNNP_HDR=0xB0u,
    SB_TOTAL_MAX=0x178280u,
    SB_SCRATCH_MAX=0x60000u,
    SB_BANK0_MAX_X=112u,
    SB_BANK1_MAX_X=96u,
    SB_BANK_MAX_Y=64u,
    SB_RGB_BYTES=3u*98304u,
    SB_FINE_BYTES=26u*768u,
    SB_COARSE_BYTES=26u*256u
};

enum { SB_MODE_OP=0, SB_MODE_ARGS=1, SB_MODE_COEFF=2 };

struct sb_validator {
    uint8_t mode, got, need, edge, step, acc_src;
    bool has_geom, has_nonlin, in_acc, close_after_coeff, ended;
    uint16_t op, h, w, acc_ow, acc_oh, coeff_left;
    uint16_t args[8];
    uint64_t out_mask;
};

static inline uint32_t sb_align16(uint32_t n) {
    return (n+15u)&~15u;
}

static inline bool sb_len_valid(uint32_t len) {
    return len>=SB_MIN_PAYLOAD && len<=ZSP_MODEL && !(len&1u) &&
           sb_align16(SB_PCNNP_HDR+len)<=SB_TOTAL_MAX;
}

static inline bool sb_fp16_clean(uint16_t word) {
    unsigned mag=word&0x7fffu;
    return mag<0x7c00u && (!mag || mag>=0x0400u);
}

static enum zsp_result sb_finish_args(struct sb_validator *v) {
    uint16_t op=v->op;
    if (op==0x4400u) {
        static const uint16_t leaky[7]={0xaaaa,0xaaaa,0,0x3333,0x3333,0x3333,0x3333};
        for (unsigned i=0;i<7;i++) if (v->args[i]!=leaky[i]) return Z_GRAPH;
        v->has_nonlin=true;
        v->mode=SB_MODE_OP;
        return Z_OK;
    }
    if ((op&0xff00u)==0x4c00u) {
        uint16_t w=v->args[0]&0x0fffu;
        uint16_t sbit=(uint16_t)(v->args[0]>>12);
        if (!w || sbit>1u) return Z_GRAPH;
        v->h=(uint16_t)(op&0xffu);
        v->w=w;
        v->step=(uint8_t)(1u+sbit);
        v->has_geom=true;
        v->mode=SB_MODE_OP;
        return Z_OK;
    }
    if (op==0x200cu || op==0x2200u || op==0x3000u ||
        op==0x3100u || op==0x3200u || op==0x3300u) {
        uint32_t addr=((uint32_t)v->args[0]<<16)|v->args[1];
        uint32_t pitch=v->args[2];
        unsigned x=v->args[3]>>8, y=v->args[3]&0xffu;
        uint16_t mask=v->args[4];
        if ((addr&15u) || (pitch&15u) || !mask || (mask&(mask-1u))) return Z_GRAPH;
        unsigned bank=(op>>8)&1u;
        unsigned max_x=bank ? SB_BANK1_MAX_X:SB_BANK0_MAX_X;
        if (x+v->w>max_x || y+v->h>SB_BANK_MAX_Y) return Z_GRAPH;
        if (op==0x200cu) {
            uint64_t end=(uint64_t)addr+(uint64_t)(v->h-1u)*pitch+v->w;
            if (pitch<v->w || end>SB_RGB_BYTES) return Z_GRAPH;
        } else if (op==0x2200u || op==0x3200u || op==0x3300u) {
            uint64_t row_bytes=(uint64_t)v->w*2u;
            uint64_t end=(uint64_t)addr+(uint64_t)(v->h-1u)*pitch+row_bytes;
            if (pitch<row_bytes || end>SB_SCRATCH_MAX) return Z_GRAPH;
        } else {
            unsigned plane;
            if (addr<SB_FINE_BYTES) {
                if ((addr%768u) || v->w!=24u || v->h!=16u || pitch!=48u) return Z_GRAPH;
                plane=addr/768u;
            } else if (addr<SB_FINE_BYTES+SB_COARSE_BYTES) {
                uint32_t rel=addr-SB_FINE_BYTES;
                if ((rel%256u) || v->w!=12u || v->h!=8u || pitch!=32u) return Z_GRAPH;
                plane=26u+rel/256u;
            } else return Z_GRAPH;
            uint64_t bit=UINT64_C(1)<<plane;
            if (v->out_mask&bit) return Z_GRAPH;
            v->out_mask|=bit;
        }
        v->mode=SB_MODE_OP;
        return Z_OK;
    }
    if (op==0x68a0u || op==0x69a0u) {
        unsigned src=(op>>8)&1u, dst=1u-src;
        unsigned sx=v->args[0]>>8, sy=v->args[0]&0xffu;
        unsigned dx=v->args[1]>>8, dy=v->args[1]&0xffu;
        unsigned smax=src ? SB_BANK1_MAX_X:SB_BANK0_MAX_X;
        unsigned dmax=dst ? SB_BANK1_MAX_X:SB_BANK0_MAX_X;
        if (sx+v->w>smax || sy+v->h>SB_BANK_MAX_Y ||
            dx+(v->w>>1)>dmax || dy+(v->h>>1)>SB_BANK_MAX_Y) return Z_GRAPH;
        v->mode=SB_MODE_OP;
        return Z_OK;
    }
    if ((op&0xf8ffu)==0xa000u) {
        unsigned src=(op>>8)&1u;
        bool first=(op&0x200u)!=0u, last=(op&0x400u)!=0u;
        if (first ? v->in_acc:!v->in_acc) return Z_GRAPH;
        unsigned sx=v->args[0]>>8, sy=v->args[0]&0xffu;
        unsigned smax=src ? SB_BANK1_MAX_X:SB_BANK0_MAX_X;
        if (sx+v->w>smax || sy+v->h>SB_BANK_MAX_Y) return Z_GRAPH;
        unsigned left=(v->edge&0x10u) ? 1u:0u, right=(v->edge&0x40u) ? 1u:0u;
        unsigned top=(v->edge&0x01u) ? 1u:0u, bottom=(v->edge&0x04u) ? 1u:0u;
        unsigned ow=(v->w+left+right+v->step-1u)/v->step;
        unsigned oh=(v->h+top+bottom+v->step-1u)/v->step;
        if (!ow || !oh) return Z_GRAPH;
        if (first) {
            v->acc_ow=(uint16_t)ow;
            v->acc_oh=(uint16_t)oh;
            v->acc_src=(uint8_t)src;
            v->in_acc=true;
        } else if (ow!=v->acc_ow || oh!=v->acc_oh || src!=v->acc_src) return Z_GRAPH;
        {
            if (last && !v->has_nonlin) return Z_GRAPH;
            unsigned dst=1u-src;
            unsigned dx=v->args[1]>>8, dy=v->args[1]&0xffu;
            unsigned dmax=dst ? SB_BANK1_MAX_X:SB_BANK0_MAX_X;
            if (dx+ow>dmax || dy+oh>SB_BANK_MAX_Y) return Z_GRAPH;
        }
        v->close_after_coeff=last;
        v->coeff_left=first ? 272u:256u;
        v->mode=SB_MODE_COEFF;
        return Z_OK;
    }
    return Z_GRAPH;
}

static enum zsp_result sb_step_word(struct sb_validator *v, uint16_t word,
                                    uint32_t byte_off, uint32_t payload_len) {
    if (v->mode==SB_MODE_COEFF) {
        if (!sb_fp16_clean(word)) return Z_FP16;
        if (--v->coeff_left==0u) {
            if (v->close_after_coeff) { v->in_acc=false; v->has_nonlin=false; }
            v->mode=SB_MODE_OP;
        }
        return Z_OK;
    }
    if (v->mode==SB_MODE_ARGS) {
        v->args[v->got++]=word;
        return v->got==v->need ? sb_finish_args(v):Z_OK;
    }
    if (v->ended) return Z_GRAPH;
    if (word==0x0000u) {
        if (v->in_acc || byte_off+2u!=payload_len) return Z_GRAPH;
        v->ended=true;
        return Z_OK;
    }
    if (word==0x4080u) {
        return v->in_acc ? Z_GRAPH:Z_OK;
    }
    if (word==0x4480u) {
        v->has_nonlin=true;
        return Z_OK;
    }
    if (word==0x4400u) {
        v->op=word; v->got=0; v->need=7; v->mode=SB_MODE_ARGS;
        return Z_OK;
    }
    if ((word&0xff00u)==0x7000u) {
        uint8_t edge=(uint8_t)(word&0xffu);
        if ((edge&~0x55u) || (edge&0x05u)==0x05u || (edge&0x50u)==0x50u) return Z_GRAPH;
        v->edge=edge;
        return Z_OK;
    }
    if ((word&0xff00u)==0x4c00u) {
        if (!(word&0xffu)) return Z_GRAPH;
        v->op=word; v->got=0; v->need=1; v->mode=SB_MODE_ARGS;
        return Z_OK;
    }
    if (word==0x200cu || word==0x2200u || word==0x3000u ||
        word==0x3100u || word==0x3200u || word==0x3300u) {
        if (v->in_acc || !v->has_geom) return Z_GRAPH;
        v->op=word; v->got=0; v->need=5; v->mode=SB_MODE_ARGS;
        return Z_OK;
    }
    if (word==0x68a0u || word==0x69a0u) {
        if (v->in_acc || !v->has_geom || v->step!=2u || (v->w&1u) || (v->h&1u)) return Z_GRAPH;
        v->op=word; v->got=0; v->need=2; v->mode=SB_MODE_ARGS;
        return Z_OK;
    }
    if ((word&0xf8ffu)==0xa000u) {
        if (!v->has_geom) return Z_GRAPH;
        v->op=word; v->got=0; v->need=2; v->mode=SB_MODE_ARGS;
        return Z_OK;
    }
    /* Reject all 8xxx ops and any other unknown opcode. */
    return Z_GRAPH;
}

static enum zsp_result stream_sb_model(struct stream *s, struct zsp_data *d,
                                       uint32_t payload_len) {
    if (!d->stage || !sb_len_valid(payload_len)) return Z_DENIED;
    struct sb_validator v;
    clear(&v,sizeof v);
    struct sha hash;
    start(&hash);
    uint32_t pos=0;
    while (pos<payload_len) {
        uint32_t chunk=payload_len-pos>65536u ? 65536u:payload_len-pos;
        uint8_t *win=d->full ? (d->stage+pos):d->stage;
        if (!take(s,win,chunk)) return Z_IO;
        update(&hash,win,chunk);
        for (uint32_t k=0;k<chunk;k+=2u) {
            uint16_t word=(uint16_t)(win[k]|((uint16_t)win[k+1u]<<8));
            enum zsp_result rc=sb_step_word(&v,word,pos+k,payload_len);
            if (rc) return rc;
        }
        pos+=chunk;
    }
    if (v.mode!=SB_MODE_OP || !v.ended || v.in_acc ||
        v.out_mask!=((UINT64_C(1)<<52)-1u)) return Z_GRAPH;
    if (d->full) {
        uint32_t aligned=sb_align16(SB_PCNNP_HDR+payload_len)-SB_PCNNP_HDR;
        if (aligned>payload_len) clear(d->stage+payload_len,aligned-payload_len);
    }
    finish_hash(&hash,d->digest);
    return Z_OK;
}

static enum zsp_result read_zsb1(struct zsp_work *w, struct zsp_reader *in,
                                 const uint8_t *first) {
    if (in->size<256u+SB_MIN_PAYLOAD || in->size>256u+ZSP_MODEL) return Z_SIZE;
    uint8_t h[256];
    copy(h,first,64);
    if (!in->read(in->ctx,h+64,192)) return Z_IO;
    if (zsp_crc(h,252)!=le(h+252)) return Z_CRC;
    uint32_t payload_len=le(h+8);
    if (le(h+4)!=(754u<<16|1u) || !sb_len_valid(payload_len) ||
        in->size!=(uint64_t)256u+payload_len || !le(h+12) || !le(h+16) ||
        h[23]!=1u) return Z_FORMAT;
    for (unsigned i=108;i<252;i++) if (h[i]) return Z_FORMAT;
    struct zsp_info *m=&w->candidate;
    m->item.id_crc=le(h+16);
    m->af[0]=2; copy(m->af+3,h+20,3); copy(m->af+8,h+24,4);
    if (!policy(m->af,0)) return Z_POLICY;
    if (!zsp2_text(m->item.en,h+28,true) || !zsp2_text(m->item.zh,h+52,false)) return Z_TEXT;
    if (!m->item.zh[0]) copy(m->item.zh,m->item.en,sizeof m->item.en);
    zsp_sha(h,sizeof h,m->item.key);
    struct stream s={.in=in,.left=payload_len,.crc=~0u};
    start(&s.hash);
    enum zsp_result rc=stream_sb_model(&s,&w->data,payload_len);
    if (rc) return rc;
    if (s.left) return Z_SIZE;
    if (~s.crc!=le(h+12)) return Z_CRC;
    if (!zsp_equal(w->data.digest,h+76,32)) return Z_SHA;
    m->header_crc=le(h+252);
    m->parameter_crc=~s.crc;
    m->body_crc=~s.crc;
    m->payload_bytes=payload_len;
    m->straight_barrel=1;
    return Z_OK;
}

static enum zsp_result read_z8m1_sb(struct zsp_work *w, struct zsp_reader *in,
                                    const uint8_t *h) {
    uint32_t payload_len=le(h+16);
    if (!sb_len_valid(payload_len) || in->size!=(uint64_t)64u+payload_len ||
        le(h+4)!=1u || le(h+8)!=4u || le(h+12)!=1u || !le(h+20) ||
        le(h+24) || le(h+28)!=SB_PCNNP_HDR || le(h+32)!=754u) return Z_FORMAT;
    for (unsigned i=36;i<60;i++) if (h[i]) return Z_FORMAT;
    struct zsp_info *m=&w->candidate;
    m->af[0]=2; m->af[3]=3;
    copy(m->item.en,"SB 754",6);
    copy(m->item.zh,"SB 754",6);
    struct stream s={.in=in,.left=payload_len,.crc=~0u};
    start(&s.hash);
    enum zsp_result rc=stream_sb_model(&s,&w->data,payload_len);
    if (rc) return rc;
    if (s.left) return Z_SIZE;
    if (~s.crc!=le(h+20)) return Z_CRC;
    copy(m->item.key,w->data.digest,32);
    m->header_crc=le(h+60);
    m->parameter_crc=~s.crc;
    m->body_crc=~s.crc;
    m->item.id_crc=m->parameter_crc;
    m->payload_bytes=payload_len;
    m->straight_barrel=1;
    return Z_OK;
}
