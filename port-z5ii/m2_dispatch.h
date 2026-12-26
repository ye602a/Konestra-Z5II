// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M2_DISPATCH_H
#define Z5_M2_DISPATCH_H
#include "z5_safe_format_vnvm.h"

enum { FORMAT, FORMAT_MBR, WRITE_BLOCK, READ_BLOCK, READ_SCHEMA, WRITE_SCHEMA, ERASE_BLOCK };
typedef bool (*RamCheck)(uintptr_t, uint32_t, bool);

/* Only -1 goes to stock. Format succeeds with 0, DataService with 1. */
static int dispatch_format(unsigned op, char drive, const z5_format_vfs *vfs) {
    static const char *const media[]={"DCIM","MISC"};
    uint32_t status=1;
    z5_format_result r=z5_safe_format_handle(op==FORMAT ? Z5_FMT_CMD_STD : Z5_FMT_CMD_MBR,
                                            drive,'A',true,vfs,media,2,&status);
    return r==Z5_SFMT_PASSTHROUGH ? -1 : (int)status;
}

static int dispatch_block(z5_vnvm *v, unsigned op, uint32_t id, uintptr_t ptr,
                          uint32_t bytes, uint64_t now, RamCheck check) {
    unsigned i=0;
    while (i<Z5_VNVM_COUNT && z5_vnvm_specs[i].id!=id) ++i;
    if (i==Z5_VNVM_COUNT) return -1;
    if (!v || !v->latched || v->failed) return 0;
    if (op==ERASE_BLOCK) return z5_vnvm_erase_block(v,id,now)==Z5_VNVM_OK;
    if (op==READ_SCHEMA || op==WRITE_SCHEMA) {
        if ((ptr&7) || !check(ptr,12,false)) return 0;
        const z5_schema *schema=(const z5_schema *)ptr;
        bytes=schema->bytes;
        ptr=(uintptr_t)schema->ptr;
    }
    bool read=op==READ_BLOCK || op==READ_SCHEMA;
    if (bytes!=z5_vnvm_specs[i].bytes || !check(ptr,bytes,read)) return 0;
    z5_vnvm_result r=read ? z5_vnvm_read_block(v,id,(void *)ptr,bytes) :
                           z5_vnvm_write_block(v,id,(const void *)ptr,bytes,now);
    return r==Z5_VNVM_PASSTHROUGH ? -1 : r==Z5_VNVM_OK;
}
#endif
