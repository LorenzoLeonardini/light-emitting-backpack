#pragma once

#include <stdint.h>

typedef struct {
	uint64_t d1;
	uint64_t d2;
} uuid_t;

uuid_t uuid_create();

#define UUIDSTR "%08llx-%04llx-%04llx-%04llx-%012llx"
#define UUID2STR(x)                                                 \
	x.d1 >> 32, x.d1 >> 16 & 0xFFFF, x.d1 & 0xFFFF, x.d2 >> 48, \
		x.d2 & 0xFFFFFFFFFFFF
