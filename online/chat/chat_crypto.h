/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * chat_crypto.h: Brawl Online's chat crypto (upstream docs/chat-protocol.md section 4; a port of
 * core/src/Online/ChatCrypto.cpp) on Monocypher 4.0.2 (online/chat/monocypher/, Brawl Online's
 * own copy, unmodified): Ed25519 identities, X25519 group keys, BLAKE2b-256 pair keys and
 * XChaCha20-Poly1305 boxes. test/test_chat.cpp checks every byte against the protocol's vectors and
 * against upstream's ChatCrypto.cpp compiled into the same test.
 *
 *   kxSig     = Ed25519.sign(identity, "brawlonline-chat-kx-v1" 0 G 0 kx)
 *   pair key  = BLAKE2b-256("brawlonline-chat-key-v1" 0 G 0 X25519(own, theirs) lo hi)
 *   sig       = Ed25519.sign(identity, "brawlonline-chat-msg-v1" 0 G 0 from 0 u64le(seq) text)
 *   plaintext = 0x01 u64le(seq) sig(64) text            (text 1..300 bytes)
 *   AD        = "brawlonline-chat-box-v1" 0 G 0 from 0 to
 *   box       = nonce(24) mac(16) XChaCha20(key, nonce) ^ plaintext
 *
 * Plain C99, no allocation, no libc. Every function that reads received bytes checks lengths first.
 */
#ifndef PPW_CHAT_CRYPTO_H
#define PPW_CHAT_CRYPTO_H

#include <stdint.h>

#define CHAT_MAX_TEXT_BYTES 300
#define CHAT_MAX_BOX_BYTES 512
#define CHAT_PLAINTEXT_VERSION 1
#define CHAT_PLAINTEXT_HEADER (1 + 8 + 64)
#define CHAT_BOX_OVERHEAD (24 + 16)
#define CHAT_MIN_BOX_BYTES (CHAT_BOX_OVERHEAD + CHAT_PLAINTEXT_HEADER + 1) /* 114, mm's minimum */
#define CHAT_MAX_GROUP_ID 96
#define CHAT_UID_LEN 36

/* The longest signed messages and associated data (group ids of CHAT_MAX_GROUP_ID, uids). */
#define CHAT_KXMSG_MAX (22 + 1 + CHAT_MAX_GROUP_ID + 1 + 32)
#define CHAT_SIGMSG_MAX (23 + 1 + CHAT_MAX_GROUP_ID + 1 + CHAT_UID_LEN + 1 + 8 + CHAT_MAX_TEXT_BYTES)
#define CHAT_AD_MAX (23 + 1 + CHAT_MAX_GROUP_ID + 1 + CHAT_UID_LEN + 1 + CHAT_UID_LEN)

/* An Ed25519 key pair (Monocypher's secret: the seed followed by the public key). */
typedef struct {
	uint8_t secret[64];
	uint8_t pub[32];
} ChatIdentity;

/* From its 32-byte seed (the seed is not changed). */
void chat_identity_init(ChatIdentity *id, const uint8_t seed[32]);
void chat_identity_sign(const ChatIdentity *id, const uint8_t *msg, uint32_t len, uint8_t sig[64]);
/* 1 when sig is pub's signature of msg (Monocypher's crypto_ed25519_check, as Dolphin), else 0. */
int chat_verify(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, uint32_t len);
/* The contents of chat-identity.key (64 hex digits, either case, trailing CR, LF or spaces, at most
 * 256 bytes) into seed. 0 on success, -1 when it holds anything else. */
int chat_identity_parse(const char *text, uint32_t len, uint8_t seed[32]);

/* An X25519 group key's public half from its secret. */
void chat_group_public(uint8_t pub[32], const uint8_t secret[32]);

/* The signed messages and the associated data; each returns its length. `group` and the uids are
 * NUL-terminated (a group id is at most CHAT_MAX_GROUP_ID bytes, a uid CHAT_UID_LEN). */
uint32_t chat_kx_message(uint8_t out[CHAT_KXMSG_MAX], const char *group, const uint8_t kx[32]);
uint32_t chat_sig_message(uint8_t out[CHAT_SIGMSG_MAX], const char *group, const char *from, uint64_t seq,
			  const char *text, uint32_t text_len);
uint32_t chat_box_ad(uint8_t out[CHAT_AD_MAX], const char *group, const char *from, const char *to);

/* The pair key of our group key (secret, public) and theirs. 0, or -1 for an all-zero shared
 * secret (a low-order public key: refused). */
int chat_pair_key(uint8_t key[32], const uint8_t own_secret[32], const uint8_t own_pub[32],
		  const uint8_t theirs[32], const char *group);

/* 0x01 u64le(seq) sig text into out (CHAT_PLAINTEXT_HEADER + text_len bytes); returns that length. */
uint32_t chat_plaintext_encode(uint8_t *out, uint64_t seq, const uint8_t sig[64], const char *text,
			       uint32_t text_len);
/* 0 when the version byte is 1 and the text 1..CHAT_MAX_TEXT_BYTES bytes; the text is at
 * plain + CHAT_PLAINTEXT_HEADER, len - CHAT_PLAINTEXT_HEADER bytes. */
int chat_plaintext_decode(const uint8_t *plain, uint32_t len, uint64_t *seq, uint8_t sig[64]);

/* nonce mac ciphertext into box (CHAT_BOX_OVERHEAD + len bytes); returns that length. */
uint32_t chat_seal(uint8_t *box, const uint8_t key[32], const uint8_t nonce[24], const uint8_t *ad,
		   uint32_t ad_len, const uint8_t *plain, uint32_t len);
/* The plaintext of box into plain (box_len - CHAT_BOX_OVERHEAD bytes); returns its length, or -1
 * when the box is too short (no plaintext) or longer than CHAT_MAX_BOX_BYTES, or does not
 * authenticate. */
int chat_open(uint8_t *plain, const uint8_t key[32], const uint8_t *ad, uint32_t ad_len,
	      const uint8_t *box, uint32_t box_len);

/* Lowercase hex of n bytes into out (2n digits and a NUL). */
void chat_hex(char *out, const uint8_t *bytes, uint32_t n);
/* Lowercase or uppercase hex (hex_len digits) into out: returns the byte count, or -1 for an odd
 * length, a non-hex digit or more than max_bytes bytes (ChatCrypto::FromHex). */
int chat_unhex(uint8_t *out, const char *hex, uint32_t hex_len, uint32_t max_bytes);

void chat_wipe(void *secret, uint32_t size);

/* Where group keys and nonces come from. Upstream takes them from the OS's CSPRNG; the Wii has no
 * known one, so this is a BLAKE2b generator keyed by a 32-byte random seed (the SD card's, made by
 * the installer), into which the caller mixes whatever varies (the time base, a boot counter) and
 * which ratchets forward after every use: an old state cannot be recovered from a new one. Only the
 * output reaches the wire, where the protocol asks for random bytes. */
typedef struct {
	uint8_t key[32];
	uint32_t counter;
} ChatRng;

void chat_rng_init(ChatRng *r, const uint8_t seed[32]);
void chat_rng_mix(ChatRng *r, const void *data, uint32_t len);
void chat_rng_bytes(ChatRng *r, uint8_t *out, uint32_t len);

#endif
