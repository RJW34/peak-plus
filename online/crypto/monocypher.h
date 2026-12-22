// monocypher.h: the declarations online/crypto/monocypher.c (a part of Monocypher 4.0.2, see its
// header for the licence: BSD-2-Clause OR CC0-1.0, Copyright (c) 2017-2020 Loup Vaillant) needs and
// exports, copied from Monocypher's monocypher.h and monocypher-ed25519.h.

#ifndef PPW_MONOCYPHER_H
#define PPW_MONOCYPHER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Do not rely on the size or content on any of those types,
// they may change without notice.
typedef struct {
	uint64_t hash[8];
	uint64_t input[16];
	uint64_t input_size[2];
	size_t   input_idx;
} crypto_sha512_ctx;

int crypto_verify32(const uint8_t a[32], const uint8_t b[32]);
void crypto_wipe(void *secret, size_t size);
void crypto_eddsa_reduce(uint8_t reduced[32], const uint8_t expanded[64]);
int crypto_eddsa_check_equation(const uint8_t signature[64],
                                const uint8_t public_key[32],
                                const uint8_t h_ram[32]);

void crypto_sha512_init  (crypto_sha512_ctx *ctx);
void crypto_sha512_update(crypto_sha512_ctx *ctx,
                          const uint8_t *message, size_t message_size);
void crypto_sha512_final (crypto_sha512_ctx *ctx, uint8_t hash[64]);

// Ed25519 (RFC 8032, SHA-512): 0 when `signature` is public_key's signature of the message, -1
// when it is not.
int crypto_ed25519_check(const uint8_t signature [64],
                         const uint8_t public_key[32],
                         const uint8_t *message, size_t message_size);

#ifdef __cplusplus
}
#endif

#endif
