/* Read-only QEMU plugin for the C 1.20 guest. Emits numeric boot events,
 * call sites, and ready flags only. No guest memory or register writes. */
#include <glib.h>
#include <qemu-plugin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
enum { DISPATCH = 0x40d63c94, EXIT_MODE = 0x40d6d5a4, EXIT_OTHER = 0x40d6d54c,
       BOOT = 0x401fd000, VOL = 0x408d1468, READ_LI = 0x40c9ded4 };
typedef struct qemu_plugin_register *Reg;
typedef struct {
    Reg x0, x1, lr;
#ifdef Z5_MENU_PROBE
    Reg x2, x8, x21;
#endif
    unsigned n, menu[8];
} Cpu;
static const uintptr_t menu_sites[] = {
    0x4038e544, 0x40d32f1c, 0x403e6fcc, 0x40330e4c,
    0x4032a700, 0x403b7fa8, 0x403e68ac, 0x40ff69c8
};
static int menu_slot(uintptr_t pc) {
    for (unsigned i = 0; i < G_N_ELEMENTS(menu_sites); ++i)
        if (menu_sites[i] == pc) return (int)i;
    return -1;
}
static Cpu cpus[3];

typedef struct { uint64_t address; const char *name; uint64_t hits[3]; } Site;
static Site sites[] = {
#include "sites.inc"
};
static Site *lookup(uint64_t pc) {
    size_t left = 0, right = G_N_ELEMENTS(sites);
    while (left < right) {
        size_t mid = left + (right-left)/2;
        if (sites[mid].address < pc) left = mid+1;
        else right = mid;
    }
    return left < G_N_ELEMENTS(sites) && sites[left].address == pc ? sites + left : NULL;
}
static void hit(unsigned index, void *data) {
    /* Each RTOS vCPU writes its own counter, read only on VM exit. */
    if (index < 3) ((Site *)data)->hits[index]++;
}
static void summary(qemu_plugin_id_t id, void *userdata) {
    (void)id;
    (void)userdata;
    for (unsigned i = 0; i < G_N_ELEMENTS(sites); ++i) {
        Site *s = sites + i;
        if (s->hits[0] || s->hits[1] || s->hits[2])
            fprintf(stderr, "Z5HIT %s %lu %lu %lu\n", s->name,
                    (unsigned long)s->hits[0], (unsigned long)s->hits[1], (unsigned long)s->hits[2]);
    }
    fprintf(stderr, "Z5DONE %zu\n", G_N_ELEMENTS(sites));
}

static void init(qemu_plugin_id_t id, unsigned index) {
    (void)id;
    if (index >= 3) return;
    GArray *registers = qemu_plugin_get_registers();
    for (unsigned i = 0; i < registers->len; ++i) {
        qemu_plugin_reg_descriptor r = g_array_index(registers, qemu_plugin_reg_descriptor, i);
        if (!strcmp(r.name, "x0")) cpus[index].x0 = r.handle;
        if (!strcmp(r.name, "x1")) cpus[index].x1 = r.handle;
        if (!strcmp(r.name, "x30")) cpus[index].lr = r.handle;
#ifdef Z5_MENU_PROBE
        if (!strcmp(r.name, "x2")) cpus[index].x2 = r.handle;
        if (!strcmp(r.name, "x8")) cpus[index].x8 = r.handle;
        if (!strcmp(r.name, "x21")) cpus[index].x21 = r.handle;
#endif
    }
    g_array_free(registers, TRUE);
}
static uint64_t reg(Reg r) {
    GByteArray *v = g_byte_array_new();
    uint64_t x = 0;
    if (r && qemu_plugin_read_register(r, v) == sizeof x) memcpy(&x, v->data, sizeof x);
    g_byte_array_free(v, TRUE);
    return x;
}
static uint32_t peek(uint64_t addr, unsigned size) {
    GByteArray *v = g_byte_array_new();
    uint32_t x = 0;
    if (qemu_plugin_read_memory_vaddr(addr, v, size)) memcpy(&x, v->data, size);
    g_byte_array_free(v, TRUE);
    return x;
}
static void observe(unsigned index, void *data) {
    if (index >= 3) return;
    Cpu *cpu = cpus + index;
    uintptr_t pc = (uintptr_t)data;
    uint64_t x0 = reg(cpu->x0), link = reg(cpu->lr);
    unsigned event = 0, sync = 0;
    int m = menu_slot(pc);
    if (m >= 0) {
        if (++cpu->menu[m] > 6 && (cpu->menu[m] & (cpu->menu[m] - 1))) return;
        uint64_t selector = (m == 0 || m == 4) ? reg(cpu->x1) : x0;
        event = selector <= 0x7ffffff ? (unsigned)selector : 0;
        sync = cpu->menu[m];
    } else if (pc == DISPATCH) {
        if (x0 >= 0xa00000000 && x0 < 0xa40000000 - 36) event = peek(x0+32, 4);
        sync = reg(cpu->x1) & 1;
    } else if (pc == VOL) {
        if (++cpu->n != 1 && (cpu->n & (cpu->n - 1))) return;
        event = cpu->n;
    } else if (pc == EXIT_MODE || pc == READ_LI) event = x0 & 0xffffffff;
    fprintf(stderr, "Z5OBS %u %lx %lx %u %u %u %u\n", index, (unsigned long)pc,
            (unsigned long)link, event, sync, peek(0xa04c59708, 4), peek(0xa04c597b0, 1));
}
#ifdef Z5_MENU_PROBE
/* Only decode the declared switch positions. No packet payload dump. */
static bool menu_probe(uintptr_t pc) {
    switch (pc) {
    case 0x40ff69c8: case 0x4038e544: case 0x403b7fa8: case 0x4051412c:
    case 0x40411bc0: case 0x40412f80: case 0x40412f88: case 0x404ae49c:
    case 0x40432b8c: case 0x40513560: case 0x40d6a06c: case 0x40d63c60:
    case 0x40c9088c: case 0x40c90958: case 0x40c9049c: case 0x40d61b94:
#ifdef Z5_TIMER_PROBE
    case 0x40d56110: case 0x40d57530: case 0x40d57c64: case 0x40d595bc:
#endif
    case 0x40d5694c: case 0x40d58a28:
        return true;
    default:
        return false;
    }
}
static void observe_menu(unsigned index, void *data) {
    if (index >= 3) return;
    uintptr_t pc = (uintptr_t)data;
    Cpu *cpu = cpus + index;
    uint64_t x0 = reg(cpu->x0), x1 = reg(cpu->x1);
    uint32_t a = 0, b = 0, c = 0;
    if (pc == 0x40ff69c8) {
        if (x1 < 0xa00000000 || x1 > 0xa3fffffe0 || peek(x1, 4) != 0x7c0202u) return;
        uint64_t body = peek(x1+8, 4) | ((uint64_t)peek(x1+12, 4) << 32);
        if (body < 0xa00000000 || body > 0xa3fffff80 || peek(body, 1) != 1) return;
        const unsigned keys[] = {34, 35, 36, 37, 42, 67, 72, 74};
        for (size_t k=0; k<G_N_ELEMENTS(keys); ++k) {
            if (peek(body+keys[k], 1) == 1) { a=keys[k]; ++b; }
        }
        c = peek(body+15, 1);
    } else if (pc == 0x40c9088c || pc == 0x40c90958) {
        /* Channel zero, pre-filter sample and 4-sample average. */
        if ((uint32_t)reg(cpu->x21) || peek(0xa02f7dfb8, 2) != 0x48) return;
        b = reg(cpu->x8) & 0xffff;
        c = 0x48;
    } else if (pc == 0x40c9049c) {
        if (x0 != 17) return;
        a = x0;
        b = reg(cpu->x2) & 0xffff;
        c = reg(cpu->x8) & 0xffff;
    } else if (pc == 0x40d61b94) {
        if (x0 > 7) return;
        a = x0;
#ifdef Z5_TIMER_PROBE
    } else if (pc == 0x40d56110) {
        /* Only the four IDs emitted from the timer table dispatcher. */
        if (reg(cpu->lr) != 0x40d63610 || x0 < 0xa00000000 || x0 > 0xa3fffffd8) return;
        a = peek(x0 + 32, 4);
        if (a != 0x3000003 && a != 0x3000007 && a != 0x3000008 && a != 0x3000009) return;
    } else if (pc == 0x40d57530 || pc == 0x40d595bc) {
        a = 0;
    } else if (pc == 0x40d57c64) {
        a = x1 & 255;
#endif
    } else if (pc == 0x40d5694c || pc == 0x40d58a28) {
        if (x1 != (pc == 0x40d5694c ? 14u : 0x03000003u)) return;
        a = x1;
    } else if (pc == 0x40d6a06c) {
        if (x0 < 0x5020101 || x0 > 0x5020103) return;
        a = x0;
        if (x0 != 0x5020101 && x1 >= 0xa00000000 && x1 <= 0xa3ffffffc) {
            b = peek(x1, 4);
        }
    } else if (pc == 0x40d63c60) {
        if (x0 != 11 && x0 != 12) return;
        a = x0;
        b = (uint32_t)x1;
    } else if (pc == 0x4051412c) {
        if (x0 < 0xa00000000 || x0 > 0xa3fffffa0 || x1 < 0x2a5 || x1 > 0x2da) return;
        a = peek(x0+2, 2);
        b = x1;
        c = peek(x0+50, 2);
    } else if (pc == 0x4038e544 || pc == 0x403b7fa8) {
        a = pc == 0x4038e544 ? (x0 == 0xa028342c8 ? 1u : x0 == 0xa028496e0 ? 2u : 0u) : x0;
        b = x1;
    } else {
        a = (uint32_t)x0;
        if (a > 1023 || (!a && (pc == 0x40411bc0 || pc == 0x40513560))) return;
    }
    fprintf(stderr, "Z5UI %u %lx %lx %u %u %u\n", index, (unsigned long)pc,
            (unsigned long)reg(cpu->lr), a, b, c);
}
#endif

static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb) {
    (void)id;
    uintptr_t start = qemu_plugin_tb_vaddr(tb);
    if (start < 0x40160000 || start >= 0x41647000) return;
    for (size_t i = 0; i < qemu_plugin_tb_n_insns(tb); ++i) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        uintptr_t pc = qemu_plugin_insn_vaddr(insn);
#ifdef Z5_MENU_PROBE
        if (menu_probe(pc))
            qemu_plugin_register_vcpu_insn_exec_cb(insn, observe_menu, QEMU_PLUGIN_CB_R_REGS, (void *)pc);
#endif
        Site *s = lookup(pc);
        if (s) qemu_plugin_register_vcpu_insn_exec_cb(insn, hit, QEMU_PLUGIN_CB_NO_REGS, s);
        if (pc == DISPATCH || pc == EXIT_MODE || pc == EXIT_OTHER || pc == BOOT ||
            pc == VOL || pc == READ_LI || menu_slot(pc) >= 0)
            qemu_plugin_register_vcpu_insn_exec_cb(insn, observe, QEMU_PLUGIN_CB_R_REGS, (void *)pc);
    }
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                           int argc, char **argv) {
    (void)argc; (void)argv;
    if (!info->system_emulation || strcmp(info->target_name, "aarch64")) return -1;
    qemu_plugin_register_atexit_cb(id, summary, NULL);
    qemu_plugin_register_vcpu_init_cb(id, init);
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    return 0;
}
