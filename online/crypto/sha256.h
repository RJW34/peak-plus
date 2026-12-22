/* sha256.h: SHA-256 for the updater (online/wii/update.cpp: the files it downloads) and PPS1 (the
 * slot files it loads). sha256.c is liblzma's public-domain SHA-256, adapted; see its header.
 * No libc: PPS1 links against the game's symbols only.
 */
#ifndef PPW_SHA256_H
#define PPW_SHA256_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint32_t state[8];
	uint64_t size;      /* bytes hashed so far */
	uint8_t block[64];  /* the block being filled */
} PpwSha256;

void ppw_sha256_init(PpwSha256 *c);
void ppw_sha256_update(PpwSha256 *c, const void *data, size_t size);
void ppw_sha256_final(PpwSha256 *c, uint8_t out[32]);

#ifdef __cplusplus
}
#endif

#endif
