// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdbool.h>

typedef struct { unsigned total,largest,tail; } M3Pool;
bool m3_read_pool(unsigned,M3Pool *);
