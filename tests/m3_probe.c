// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* SDK-only EL0 test. A nonzero module return is a hard failure. */
#include "fenestra_sdk.h"
#include "fenestra_extensions.h"

static FxSdkClient client;
static uint64_t binding,handle;
static unsigned step;
static int matches(const FxServiceReply *a) {
    return a->bytes==4 && a->data[0]=='M' && a->data[1]=='3' &&
           a->data[2]=='O' && a->data[3]=='K';
}
static uint32_t word(const FxServiceReply *a,unsigned offset) {
    const uint8_t *p=a->data+offset;
    return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static int check(const FxServiceReply *a) {
    unsigned expected=step==0 ? FX_CAPABILITY : step==6 ? FX_ARGUMENT :
                      step==16 ? FX_BOUNDS : step==21 ? FX_STALE : step==25 ? FX_IO : FX_OK;
    if (a->result!=expected) return 0;
    switch (step) {
    case 1: case 5: case 15: case 22: case 24: case 33:
        binding=a->value[0];
        return binding!=0;
    case 34:
        return a->bytes==32 && word(a,0)==1 && word(a,4)==32 && word(a,12)<=word(a,8)
            && a->value[0]>=a->value[1] && a->value[0]>=a->value[2] && a->value[2]>0;
    case 2: case 3: case 4: {
        unsigned source=word(a,8),percent=word(a,12);
        return a->bytes==32 && word(a,0)==1 && word(a,4)==32 && source<=2 &&
               (source==1 ? percent<=100 : percent==UINT32_MAX) &&
               !(word(a,16)&~7u) && word(a,20)==(step==3 ? 17u : 0u) && !word(a,28);
    }
    case 7: case 10: case 17: case 26:
        handle=a->value[0];
        return handle && (step!=17 || (!a->value[1] && a->value[2]==8));
    case 8: return a->value[0]==4;
    case 11: case 19: case 27: return matches(a);
    case 25: return !a->value[0] && a->value[3]==0x80000002u;
    case 28: case 29: return a->value[0]==2;
    case 30: return !a->value[0];
    case 31: return a->bytes==4 && word(a,0)==0x5752334du; /* M3RW */
    case 12: return a->value[0]==4;
    case 23: return a->bytes==sizeof(FxModuleSelfInfo) && word(a,0)==1 && word(a,28)==0x370000;
    default: return 1;
    }
}
#define OPEN(name) fx_sdk_open(&client,api,name,1)
#define CALL(op,extra,data,len) fx_sdk_platform(&client,api,FX_BIND_CALL,binding,op,extra,data,len)
int fenestra_module_entry(const FxModuleServices *base) {
    const FxServiceModule *api=(const FxServiceModule *)base;
    if (!base || base->bytes!=sizeof *api || api->capabilities!=0x370000) return 1;
    if (!client.sequence)
        return fx_sdk_lifecycle(&client,api,FX_LIFE_CONFIGURE,FX_MODULE_APP)==FX_OK ? 0 : 4;
    if (client.pending) {
        FxServiceReply a;
        if (fx_sdk_take(&client,api,&a)!=FX_OK) return 5;
        if (client.sequence==1) {
            if (a.result!=FX_OK) return 6;
        } else {
            if (!check(&a)) return (int)step+10;
            ++step;
        }
    }
    FxResult r;
    FxFileRequest f={.name="CHECK.BIN"};
    FxMemoryRequest m={.handle=handle,.bytes=4,.offset=2};
    switch (step) {
    case 0: r=OPEN("probe.unavailable"); break;
    case 1: r=OPEN("camera.power.status"); break;
    case 2: r=CALL(1,0,NULL,0); break;
    case 3: case 4: {
        uint32_t floor[2]={step==3 ? 17u : 0u,0};
        r=CALL(2,0,floor,sizeof floor); break;
    }
    case 5: case 24: r=OPEN("card.files"); break;
    case 6: {
        FxFileRequest denied={.name="..\\BOOT.BIN"};
        r=CALL(FX_FILE_OPEN,0,&denied,sizeof denied); break;
    }
    case 7: case 10:
        f.mode=step==7 ? FX_FILE_WRITE_TRUNCATE : FX_FILE_READ_ONLY;
        r=CALL(FX_FILE_OPEN,0,&f,sizeof f); break;
    case 8: {
        struct { FxFileRequest header; char bytes[5]; } w={{.handle=handle,.bytes=4},"M3OK"};
        r=CALL(FX_FILE_WRITE,0,&w,sizeof f+4); break;
    }
    case 9: case 13: case 32: r=CALL(FX_FILE_CLOSE,handle,NULL,0); break;
    case 11: case 27: case 31: f.handle=handle; f.bytes=4; r=CALL(FX_FILE_READ,0,&f,sizeof f); break;
    case 12: {
        FxFileSeekRequest seek={.handle=handle,.whence=FX_SEEK_CURRENT};
        r=CALL(FX_FILE_SEEK,0,&seek,sizeof seek); break;
    }
    case 14: r=fx_sdk_platform(&client,api,FX_BIND_CLOSE,binding,0,0,NULL,0); break;
    case 15: r=OPEN("core.memory"); break;
    case 16: case 17:
        m=(FxMemoryRequest){.bytes=step==16 ? 16385u : 8u};
        r=CALL(FX_MEMORY_ALLOCATE,0,&m,sizeof m); break;
    case 18: {
        struct { FxMemoryRequest header; char bytes[5]; } w={m,"M3OK"};
        r=CALL(FX_MEMORY_WRITE,0,&w,sizeof m+4); break;
    }
    case 19: case 21: r=CALL(FX_MEMORY_READ,0,&m,sizeof m); break;
    case 20: m.bytes=m.offset=0; r=CALL(FX_MEMORY_RELEASE,0,&m,sizeof m); break;
    case 22: r=OPEN("core.self"); break;
    case 23: r=CALL(0,0,NULL,0); break;
    case 25: case 26:
        f.mode=step==25 ? FX_FILE_CREATE_EXCLUSIVE : FX_FILE_READ_WRITE;
        r=CALL(FX_FILE_OPEN,0,&f,sizeof f); break;
    case 28: case 30: {
        FxFileSeekRequest seek={.handle=handle,.offset=step==28 ? 2 : 0,.whence=FX_SEEK_SET};
        r=CALL(FX_FILE_SEEK,0,&seek,sizeof seek); break;
    }
    case 29: {
        struct { FxFileRequest header; char bytes[3]; } w={{.handle=handle,.bytes=2},"RW"};
        r=CALL(FX_FILE_WRITE,0,&w,sizeof f+2); break;
    }
    case 33: r=OPEN("module.memory"); break;
    case 34: r=CALL(1,0,NULL,0); break;
    case 35: r=fx_sdk_lifecycle(&client,api,FX_LIFE_FINISH,0); break;
    default: return 2;
    }
    return r==FX_OK ? 0 : 3;
}
