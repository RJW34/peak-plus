/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * A port of upstream core/src/Online/ChatCrypto.cpp to C, on the same Monocypher.
 */
#include "chat_crypto.h"
#include "monocypher/monocypher.h"
#include "monocypher/monocypher-ed25519.h"

static uint32_t put(uint8_t *out, uint32_t n, const void *src, uint32_t len)
{
	const uint8_t *s = (const uint8_t *)src;
	uint32_t i;
	for (i = 0; i < len; ++i)
		out[n + i] = s[i];
	return n + len;
}

static uint32_t put_str(uint8_t *out, uint32_t n, const char *s)
{
	while (*s)
		out[n++] = (uint8_t)*s++;
	return n;
}

static uint32_t put_u64(uint8_t *out, uint32_t n, uint64_t v)
{
	int i;
	for (i = 0; i < 8; ++i)
		out[n++] = (uint8_t)(v >> (8 * i));
	return n;
}

void chat_wipe(void *secret, uint32_t size)
{
	crypto_wipe(secret, size);
}

void chat_identity_init(ChatIdentity *id, const uint8_t seed[32])
{
	uint8_t copy[32]; /* crypto_ed25519_key_pair wipes the seed it is given */
	put(copy, 0, seed, 32);
	crypto_ed25519_key_pair(id->secret, id->pub, copy);
}

void chat_identity_sign(const ChatIdentity *id, const uint8_t *msg, uint32_t len, uint8_t sig[64])
{
	crypto_ed25519_sign(sig, id->secret, msg, len);
}

int chat_verify(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, uint32_t len)
{
	return crypto_ed25519_check(sig, pub, msg, len) == 0;
}

int chat_identity_parse(const char *text, uint32_t len, uint8_t seed[32])
{
	if (len > 256)
		return -1;
	while (len && (text[len - 1] == '\n' || text[len - 1] == '\r' || text[len - 1] == ' '))
		--len;
	if (len != 64)
		return -1;
	return chat_unhex(seed, text, len, 32) == 32 ? 0 : -1;
}

void chat_group_public(uint8_t pub[32], const uint8_t secret[32])
{
	crypto_x25519_public_key(pub, secret);
}

uint32_t chat_kx_message(uint8_t out[CHAT_KXMSG_MAX], const char *group, const uint8_t kx[32])
{
	uint32_t n = put_str(out, 0, "brawlonline-chat-kx-v1");
	out[n++] = 0;
	n = put_str(out, n, group);
	out[n++] = 0;
	return put(out, n, kx, 32);
}

uint32_t chat_sig_message(uint8_t out[CHAT_SIGMSG_MAX], const char *group, const char *from, uint64_t seq,
			  const char *text, uint32_t text_len)
{
	uint32_t n = put_str(out, 0, "brawlonline-chat-msg-v1");
	out[n++] = 0;
	n = put_str(out, n, group);
	out[n++] = 0;
	n = put_str(out, n, from);
	out[n++] = 0;
	n = put_u64(out, n, seq);
	return put(out, n, text, text_len);
}

uint32_t chat_box_ad(uint8_t out[CHAT_AD_MAX], const char *group, const char *from, const char *to)
{
	uint32_t n = put_str(out, 0, "brawlonline-chat-box-v1");
	out[n++] = 0;
	n = put_str(out, n, group);
	out[n++] = 0;
	n = put_str(out, n, from);
	out[n++] = 0;
	return put_str(out, n, to);
}

int chat_pair_key(uint8_t key[32], const uint8_t own_secret[32], const uint8_t own_pub[32],
		  const uint8_t theirs[32], const char *group)
{
	uint8_t shared[32], m[23 + 1 + CHAT_MAX_GROUP_ID + 1 + 96];
	const uint8_t *lo, *hi;
	uint8_t any = 0;
	uint32_t n, i;
	int own_first = 0;

	crypto_x25519(shared, own_secret, theirs);
	for (i = 0; i < 32; ++i)
		any |= shared[i];
	if (!any)
		return -1;
	/* std::ranges::lexicographical_compare(own, theirs): own < theirs */
	for (i = 0; i < 32; ++i) {
		if (own_pub[i] != theirs[i]) {
			own_first = own_pub[i] < theirs[i];
			break;
		}
	}
	lo = own_first ? own_pub : theirs;
	hi = own_first ? theirs : own_pub;
	n = put_str(m, 0, "brawlonline-chat-key-v1");
	m[n++] = 0;
	n = put_str(m, n, group);
	m[n++] = 0;
	n = put(m, n, shared, 32);
	n = put(m, n, lo, 32);
	n = put(m, n, hi, 32);
	crypto_blake2b(key, 32, m, n);
	crypto_wipe(shared, sizeof shared);
	crypto_wipe(m, sizeof m);
	return 0;
}

uint32_t chat_plaintext_encode(uint8_t *out, uint64_t seq, const uint8_t sig[64], const char *text,
			       uint32_t text_len)
{
	uint32_t n;
	out[0] = CHAT_PLAINTEXT_VERSION;
	n = put_u64(out, 1, seq);
	n = put(out, n, sig, 64);
	return put(out, n, text, text_len);
}

int chat_plaintext_decode(const uint8_t *plain, uint32_t len, uint64_t *seq, uint8_t sig[64])
{
	int i;
	if (len <= CHAT_PLAINTEXT_HEADER || len > CHAT_PLAINTEXT_HEADER + CHAT_MAX_TEXT_BYTES ||
	    plain[0] != CHAT_PLAINTEXT_VERSION)
		return -1;
	*seq = 0;
	for (i = 0; i < 8; ++i)
		*seq |= (uint64_t)plain[1 + i] << (8 * i);
	put(sig, 0, plain + 9, 64);
	return 0;
}

uint32_t chat_seal(uint8_t *box, const uint8_t key[32], const uint8_t nonce[24], const uint8_t *ad,
		   uint32_t ad_len, const uint8_t *plain, uint32_t len)
{
	put(box, 0, nonce, 24);
	crypto_aead_lock(box + CHAT_BOX_OVERHEAD, box + 24, key, nonce, ad, ad_len, plain, len);
	return CHAT_BOX_OVERHEAD + len;
}

int chat_open(uint8_t *plain, const uint8_t key[32], const uint8_t *ad, uint32_t ad_len,
	      const uint8_t *box, uint32_t box_len)
{
	if (box_len <= CHAT_BOX_OVERHEAD || box_len > CHAT_MAX_BOX_BYTES)
		return -1;
	if (crypto_aead_unlock(plain, box + 24, key, box, ad, ad_len, box + CHAT_BOX_OVERHEAD,
			       box_len - CHAT_BOX_OVERHEAD) != 0)
		return -1;
	return (int)(box_len - CHAT_BOX_OVERHEAD);
}

void chat_hex(char *out, const uint8_t *bytes, uint32_t n)
{
	static const char digits[] = "0123456789abcdef";
	uint32_t i;
	for (i = 0; i < n; ++i) {
		out[2 * i] = digits[bytes[i] >> 4];
		out[2 * i + 1] = digits[bytes[i] & 15];
	}
	out[2 * n] = '\0';
}

static int nibble(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int chat_unhex(uint8_t *out, const char *hex, uint32_t hex_len, uint32_t max_bytes)
{
	uint32_t i;
	if (hex_len % 2 != 0 || hex_len / 2 > max_bytes)
		return -1;
	for (i = 0; i < hex_len / 2; ++i) {
		const int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
		if (hi < 0 || lo < 0)
			return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return (int)(hex_len / 2);
}

/* The generator: key' = BLAKE2b-256 keyed by key of (label, counter, data); output blocks likewise
 * under another label, then the key ratchets. Labels are ours (nothing of it is on the wire). */
static void rng_step(ChatRng *r, const char *label, const void *data, uint32_t len, uint8_t *out,
		     uint32_t out_len)
{
	crypto_blake2b_ctx ctx;
	uint8_t c[4];
	c[0] = (uint8_t)r->counter;
	c[1] = (uint8_t)(r->counter >> 8);
	c[2] = (uint8_t)(r->counter >> 16);
	c[3] = (uint8_t)(r->counter >> 24);
	++r->counter;
	crypto_blake2b_keyed_init(&ctx, out_len, r->key, 32);
	crypto_blake2b_update(&ctx, (const uint8_t *)label, 16);
	crypto_blake2b_update(&ctx, c, 4);
	crypto_blake2b_update(&ctx, (const uint8_t *)data, len);
	crypto_blake2b_final(&ctx, out);
}

void chat_rng_init(ChatRng *r, const uint8_t seed[32])
{
	put(r->key, 0, seed, 32);
	r->counter = 0;
	rng_step(r, "ppw-chat-rng-in ", 0, 0, r->key, 32);
}

void chat_rng_mix(ChatRng *r, const void *data, uint32_t len)
{
	rng_step(r, "ppw-chat-rng-mix", data, len, r->key, 32);
}

void chat_rng_bytes(ChatRng *r, uint8_t *out, uint32_t len)
{
	uint8_t block[64];
	while (len) {
		const uint32_t n = len < 64 ? len : 64;
		uint32_t i;
		rng_step(r, "ppw-chat-rng-out", 0, 0, block, 64);
		for (i = 0; i < n; ++i)
			out[i] = block[i];
		out += n;
		len -= n;
	}
	rng_step(r, "ppw-chat-rng-key", 0, 0, r->key, 32);
	crypto_wipe(block, sizeof block);
}
