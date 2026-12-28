// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t tail, reserve, floor, pass, deficit[4];
} Z5Admission;
static inline Z5Admission z5_measure(unsigned floor,unsigned reserve,unsigned (*sample)(void)) {
    static const unsigned margin[]={1048576,131072,196608,262144};
    Z5Admission a={.tail=sample(),.reserve=reserve+margin[0],.floor=floor};
    for (unsigned i=0;i<4;i++) {
        unsigned need=floor+reserve+margin[i];
        if (a.tail<need) a.deficit[i]=need-a.tail;
        else a.pass|=1u<<i;
    }
    return a;
}
extern Z5Admission z5_admission;
