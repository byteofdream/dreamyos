/* UUID subset used by Linux-hosted XNU SETUP tools. */
#ifndef XNU_HOST_UUID_H
#define XNU_HOST_UUID_H

#include <stdio.h>
#include <stdlib.h>

typedef unsigned char uuid_t[16];

static inline void uuid_generate(uuid_t out)
{
	FILE *f = fopen("/dev/urandom", "rb");
	if (!f || fread(out, 1, 16, f) != 16) abort();
	fclose(f);
	out[6] = (out[6] & 0x0f) | 0x40;
	out[8] = (out[8] & 0x3f) | 0x80;
}

#endif
