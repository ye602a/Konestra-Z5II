// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#define CHECK(x) do { if(!(x)) abort(); } while(0)
typedef unsigned z5_guard;
static unsigned pulls,closes,opens,swap,fault;
static char z5_drive='A';
static bool owner_live(void) { return pulls<swap; }
static bool usable(const z5_guard *g) { return g && *g==1; }
static int open_read(const char *path,unsigned flags,unsigned attr) {
    CHECK(path[0]=='A' && !flags && !attr && owner_live());
    opens++;
    return 0;
}
static int close_read(int fd) {
    CHECK(owner_live() && !fd);
    closes++;
    return fault==3;
}
static int z5_dma_read(int fd,uint8_t *dst,unsigned bytes,unsigned *got) {
    CHECK(!fd && dst && owner_live() && bytes);
    *got=pulls ? 0:bytes;
    return ++pulls==fault;
}
#define Z5_OPEN open_read
#define Z5_CLOSE close_read
#define Z5_NO_FILE 0x80000010u
#define FN(addr,t) addr
#include "load.inc"
int main(void) {
    unsigned valid=1,n;
    uint8_t buf[16];
    for (swap=0;swap<4;swap++) for (fault=0;fault<4;fault++) {
        pulls=closes=opens=0;
        int result=load(NULL,&valid,"A:/test",buf,sizeof buf,&n);
        CHECK(opens==(swap!=0) && closes==(opens && owner_live()));
        CHECK((result==0)==(swap>2 && !fault));
    }
    puts("v5 projected load: 16 owner, read and close cases OK");
}
