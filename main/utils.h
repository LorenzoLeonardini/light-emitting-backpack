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

#define RNG_FORMAT "%02x%02x%02x%02x%02x%02x"
#define RNG_BUF(x) x[0], x[1], x[2], x[3], x[4], x[5]
