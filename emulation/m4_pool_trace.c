// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Read-only QEMU plugin, C 1.20. Capture inside the RTOS allocator lock,
 * bracketing the call to the native allocator. No payload or DDR address
 * leaves the guest. Runs with single-thread TCG. */
#include <glib.h>
#include <qemu-plugin.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version=QEMU_PLUGIN_VERSION;
static FILE *log_file;
typedef struct {
    GByteArray *data;
    struct qemu_plugin_register *sp, *handle, *request;
    uint64_t before, size, site, parent;
} Monitor;
static Monitor cpu[4];
static uint64_t stores,nc_bytes;
static void watch(unsigned index,qemu_plugin_meminfo_t info,uint64_t addr,void *user) {
    ++stores;
    if (addr>=0xa013cc000 && addr<0xa013cc000+0x180000)
        nc_bytes+=UINT64_C(1)<<qemu_plugin_mem_size_shift(info);
}
static void finish(qemu_plugin_id_t id,void *user) {
    fprintf(log_file,"U29 stores=%lu NC bytes=%lu\n",stores,nc_bytes);
    fclose(log_file);
    for (unsigned i=0;i<4;i++) if (cpu[i].data) g_byte_array_unref(cpu[i].data);
}

static uint64_t read64(Monitor *m,struct qemu_plugin_register *reg,uint64_t va) {
    uint64_t value=0;
    g_byte_array_set_size(m->data,0);
    if (reg ? qemu_plugin_read_register(reg,m->data)==8 :
        (va && qemu_plugin_read_memory_vaddr(va,m->data,8) && m->data->len==8))
        memcpy(&value,m->data->data,8);
    return value;
}
static void init(qemu_plugin_id_t id,unsigned index) {
    Monitor *m=cpu+index;
    m->data=g_byte_array_new();
    GArray *regs=qemu_plugin_get_registers();
    for (unsigned i=0;i<regs->len;i++) {
        qemu_plugin_reg_descriptor r=g_array_index(regs,qemu_plugin_reg_descriptor,i);
        if (!strcmp(r.name,"sp")) m->sp=r.handle;
        if (!strcmp(r.name,"x20")) m->handle=r.handle;
        if (!strcmp(r.name,"x19")) m->request=r.handle;
    }
    g_array_free(regs,TRUE);
}
static void sample(unsigned index,void *after) {
    Monitor *m=cpu+index;
    if (!m->handle || !m->sp || !m->request) return;
    uint64_t h=read64(m,m->handle,0);
    if (h<0xa1702b000 || h>=0xa17b2b000 || h!=read64(m,NULL,0xa033664e0)) return;
    uint64_t tail=read64(m,NULL,h+16);
    if (!after) {
        uint64_t sp=read64(m,m->sp,0);
        m->before=tail;
        m->size=read64(m,m->request,0);
        m->site=read64(m,NULL,sp+24);
        if (m->site==0x40d316b8) m->site=read64(m,NULL,sp+40);
        /* The 72224-byte fallback has its own 16-byte x19/LR frame. */
        m->parent=m->site==0x40e6d684 ? read64(m,NULL,sp+56) : 0;
    } else if ((m->size>=1024 || m->before>tail) && m->before>=tail) {
        uint64_t site=m->site>=0x40160004 && m->site<0x44000000 ? m->site-4 : 0;
        uint64_t parent=m->parent>=0x40160004 && m->parent<0x44000000 ? m->parent-4 : 0;
        fprintf(log_file,"cpu=%u pc=%lx parent=%lx req=%lu before=%lu after=%lu delta=%lu\n",
                index,site,parent,m->size,m->before,tail,m->before-tail);
    }
}
static void translate(qemu_plugin_id_t id,struct qemu_plugin_tb *tb) {
    for (size_t i=0;i<qemu_plugin_tb_n_insns(tb);++i) {
        struct qemu_plugin_insn *insn=qemu_plugin_tb_get_insn(tb,i);
        uint64_t pc=qemu_plugin_insn_vaddr(insn);
        if (pc>=0x401d0000 && pc<0x401e0000)
            qemu_plugin_register_vcpu_mem_cb(insn,watch,QEMU_PLUGIN_CB_NO_REGS,QEMU_PLUGIN_MEM_W,NULL);
        if (pc==0x4016dfb8 || pc==0x4016dfbc)
            qemu_plugin_register_vcpu_insn_exec_cb(insn,sample,QEMU_PLUGIN_CB_R_REGS,
                                                   (void *)(uintptr_t)(pc&4));
    }
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,const qemu_info_t *info,
                                          int argc,char **argv) {
    if (argc!=1 || strncmp(argv[0],"out=",4) || !(log_file=fopen(argv[0]+4,"wx"))) return -1;
    setvbuf(log_file,NULL,_IOLBF,0);
    qemu_plugin_register_atexit_cb(id,finish,NULL);
    qemu_plugin_register_vcpu_init_cb(id,init);
    qemu_plugin_register_vcpu_tb_trans_cb(id,translate);
    return 0;
}
