// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Guest read-only. Single-threaded TCG serializes callbacks.
#include <glib.h>
#include <qemu-plugin.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version=QEMU_PLUGIN_VERSION;
static FILE *out;
static uint64_t stores, model, ba, ring, ready, calls[4];
static const uint64_t sites[]={0x40c0c194,0x40c0c218,0x40c9a694,0x40c9a7b4};

static void write_u29(unsigned cpu,qemu_plugin_meminfo_t info,uint64_t p,void *user) {
    uint64_t n=UINT64_C(1)<<qemu_plugin_mem_size_shift(info);
    ++stores;
    if (p>=0xa013cc000 && p<0xa0154c000) model+=n;
    if (p>=0xa00200000 && p<0xa00280000) ba+=n;
    if (p>=0xa02daefd8 && p<0xa02daefe0) ring+=n;
    if (p==0xa02fbaf64) ready+=n;
}
static void hit(unsigned cpu,void *context) {
    ++*(uint64_t *)context;
}
static void translate(qemu_plugin_id_t id,struct qemu_plugin_tb *tb) {
    for (size_t i=0;i<qemu_plugin_tb_n_insns(tb);i++) {
        struct qemu_plugin_insn *insn=qemu_plugin_tb_get_insn(tb,i);
        uint64_t pc=qemu_plugin_insn_vaddr(insn);
        if (pc>=0x401d0000 && pc<0x401e0000)
            qemu_plugin_register_vcpu_mem_cb(insn,write_u29,QEMU_PLUGIN_CB_NO_REGS,QEMU_PLUGIN_MEM_W,NULL);
        for (unsigned j=0;j<4;j++)
            if (pc==sites[j])
                qemu_plugin_register_vcpu_insn_exec_cb(insn,hit,QEMU_PLUGIN_CB_NO_REGS,calls+j);
    }
}
static void done(qemu_plugin_id_t id,void *user) {
    fprintf(out,"U29 stores=%lu model=%lu ba2=%lu ring=%lu ready=%lu C194=%lu C218=%lu A694=%lu A7B4=%lu\n",
            stores,model,ba,ring,ready,calls[0],calls[1],calls[2],calls[3]);
    fclose(out);
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,const qemu_info_t *info,
                                          int argc,char **argv) {
    if (argc!=1 || strncmp(argv[0],"out=",4) || !(out=fopen(argv[0]+4,"wx"))) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id,translate);
    qemu_plugin_register_atexit_cb(id,done,NULL);
    return 0;
}
