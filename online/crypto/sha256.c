///////////////////////////////////////////////////////////////////////////////
//
/// \file       sha256.c
/// \brief      SHA-256
///
/// \todo       Crypto++ has x86 ASM optimizations. They use SSE so if they
///             are imported to liblzma, SSE instructions need to be used
///             conditionally to keep the code working on older boxes.
//
//  This code is based on the code found from 7-Zip, which has a modified
//  version of the SHA-256 found from Crypto++ <http://www.cryptopp.com/>.
//  The code was modified a little to fit into liblzma.
//
//  Authors:    Kevin Springle
//              Wei Dai
//              Igor Pavlov
//              Lasse Collin
//
//  This file has been put into the public domain.
//  You can do whatever you want with this file.
//
///////////////////////////////////////////////////////////////////////////////
//
// Peak+: liblzma 5.2.4's src/liblzma/check/sha256.c (as Brawl Online's Dolphin vendors it,
// dolphin/Externals/liblzma/check/sha256.c), changed to stand alone (2026-12-21, RJW34):
//  - its own state (PpwSha256, sha256.h) in place of lzma_check_state, and ppw_ names;
//  - no memcpy and no conv32be/conv64be: byte loops and explicit big-endian loads and stores, so
//    it runs on either byte order and needs no libc (PPS1 links against the game's symbols only);
//  - the digest goes to an out parameter;
//  - the transform's rounds run as loops instead of unrolled (the same macros: R0, R2), which takes
//    about 4 KB less in the Wii's REL and in PPS1's 64 KB plugin heap.
// The K table and the round arithmetic are unchanged. NOTICE lists it.

#include "sha256.h"

// Rotate a uint32_t. GCC can optimize this to a rotate instruction
// at least on x86.
static inline uint32_t
rotr_32(uint32_t num, unsigned amount)
{
        return (num >> amount) | (num << (32 - amount));
}

static uint32_t
load32be(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#define blk0(i) (W[i] = load32be(data + 4 * (i)))
#define blk2(i) (W[i & 15] += s1(W[(i - 2) & 15]) + W[(i - 7) & 15] \
		+ s0(W[(i - 15) & 15]))

#define Ch(x, y, z) (z ^ (x & (y ^ z)))
#define Maj(x, y, z) ((x & (y ^ z)) + (y & z))

#define a(i) T[(0 - i) & 7]
#define b(i) T[(1 - i) & 7]
#define c(i) T[(2 - i) & 7]
#define d(i) T[(3 - i) & 7]
#define e(i) T[(4 - i) & 7]
#define f(i) T[(5 - i) & 7]
#define g(i) T[(6 - i) & 7]
#define h(i) T[(7 - i) & 7]

#define R(i, j, blk) \
	h(i) += S1(e(i)) + Ch(e(i), f(i), g(i)) + SHA256_K[i + j] + blk; \
	d(i) += h(i); \
	h(i) += S0(a(i)) + Maj(a(i), b(i), c(i))
#define R0(i) R(i, 0, blk0(i))
#define R2(i) R(i, j, blk2(i))

#define S0(x) rotr_32(x ^ rotr_32(x ^ rotr_32(x, 9), 11), 2)
#define S1(x) rotr_32(x ^ rotr_32(x ^ rotr_32(x, 14), 5), 6)
#define s0(x) (rotr_32(x ^ rotr_32(x, 11), 7) ^ (x >> 3))
#define s1(x) (rotr_32(x ^ rotr_32(x, 2), 17) ^ (x >> 10))


static const uint32_t SHA256_K[64] = {
	0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5,
	0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
	0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3,
	0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
	0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC,
	0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
	0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7,
	0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
	0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13,
	0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
	0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3,
	0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
	0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5,
	0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
	0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208,
	0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
};


static void
transform(uint32_t state[8], const uint8_t data[64])
{
	uint32_t W[16];
	uint32_t T[8];

	// Copy state[] to working vars.
	for (unsigned int k = 0; k < 8; ++k)
		T[k] = state[k];

	// The 64 operations, as loops (Peak+: not unrolled, for size)
	for (unsigned int i = 0; i < 16; ++i) {
		R0(i);
	}
	for (unsigned int j = 16; j < 64; j += 16) {
		for (unsigned int i = 0; i < 16; ++i) {
			R2(i);
		}
	}

	// Add the working vars back into state[].
	state[0] += a(0);
	state[1] += b(0);
	state[2] += c(0);
	state[3] += d(0);
	state[4] += e(0);
	state[5] += f(0);
	state[6] += g(0);
	state[7] += h(0);
}


void
ppw_sha256_init(PpwSha256 *check)
{
	static const uint32_t s[8] = {
		0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
		0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19,
	};

	for (unsigned int k = 0; k < 8; ++k)
		check->state[k] = s[k];
	check->size = 0;
}


void
ppw_sha256_update(PpwSha256 *check, const void *data, size_t size)
{
	const uint8_t *buf = (const uint8_t *)data;
	// Copy the input data into a temporary buffer. This way we can be
	// called with arbitrarily sized buffers (no need to be multiple of
	// 64 bytes).
	while (size > 0) {
		const size_t copy_start = (size_t)(check->size & 0x3F);
		size_t copy_size = 64 - copy_start;
		if (copy_size > size)
			copy_size = size;

		for (size_t k = 0; k < copy_size; ++k)
			check->block[copy_start + k] = buf[k];

		buf += copy_size;
		size -= copy_size;
		check->size += copy_size;

		if ((check->size & 0x3F) == 0)
			transform(check->state, check->block);
	}
}


void
ppw_sha256_final(PpwSha256 *check, uint8_t out[32])
{
	// Add padding as described in RFC 3174 (it describes SHA-1 but
	// the same padding style is used for SHA-256 too).
	size_t pos = (size_t)(check->size & 0x3F);
	check->block[pos++] = 0x80;

	while (pos != 64 - 8) {
		if (pos == 64) {
			transform(check->state, check->block);
			pos = 0;
		}

		check->block[pos++] = 0x00;
	}

	// Convert the message size from bytes to bits, big-endian.
	const uint64_t bits = check->size * 8;
	for (unsigned int k = 0; k < 8; ++k)
		check->block[56 + k] = (uint8_t)(bits >> (56 - 8 * k));

	transform(check->state, check->block);

	for (size_t i = 0; i < 8; ++i) {
		out[4 * i] = (uint8_t)(check->state[i] >> 24);
		out[4 * i + 1] = (uint8_t)(check->state[i] >> 16);
		out[4 * i + 2] = (uint8_t)(check->state[i] >> 8);
		out[4 * i + 3] = (uint8_t)check->state[i];
	}
}
