// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// C1 tests: online/chat's C against Brawl Online's own chat code, compiled into this program from
// upstream/brawlonline.net (core/src/Online/ChatCrypto.cpp and ChatText.cpp, unedited, with
// test/shim for the two Dolphin headers they include), the protocol's test vectors
// (docs/chat-protocol.md section 4) and the cases of upstream's own unit tests
// (dolphin/Source/UnitTests/Core/Online/ChatCryptoTest.cpp, ChatTextTest.cpp, ChatTest.cpp,
// QuickChatTest.cpp), ported. Upstream's ChatCrypto plays the other players: what it seals we open,
// what we seal it opens and verifies. build_chat_tests.cmd builds and runs it.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <picojson.h>

#include "BrawlOnline/Online/ChatCrypto.h"
#include "BrawlOnline/Online/ChatText.h"
#include "Common/Random.h"

extern "C" {
#include "../chat.h"
#include "../chat_crypto.h"
#include "../chat_quick.h"
#include "../chat_text.h"
}

namespace CC = Online::ChatCrypto;
namespace CT = Online::ChatText;

static int g_checks = 0, g_failures = 0;

#define CHECK(c)                                                                                   \
  do                                                                                               \
  {                                                                                                \
    ++g_checks;                                                                                    \
    if (!(c))                                                                                      \
    {                                                                                              \
      ++g_failures;                                                                                \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                   \
    }                                                                                              \
  } while (0)

// Upstream's ChatCrypto takes its randomness here.
static std::mt19937_64 s_random(20261222);
void Common::Random::Generate(void* buffer, std::size_t size)
{
  auto* p = static_cast<unsigned char*>(buffer);
  for (std::size_t i = 0; i < size; ++i)
    p[i] = static_cast<unsigned char>(s_random());
}

static std::string upstream_dir;

namespace
{
std::string Hex(const void* p, size_t n)
{
  std::string s(2 * n, '\0');
  chat_hex(s.data(), static_cast<const uint8_t*>(p), static_cast<uint32_t>(n));
  return s;
}
template <class T>
std::string Hex(const T& v)
{
  return Hex(v.data(), v.size());
}

std::string U8(std::u32string_view cps)
{
  std::string out;
  for (const char32_t cp : cps)
  {
    if (cp < 0x80)
      out.push_back(static_cast<char>(cp));
    else if (cp < 0x800)
    {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

CC::Key32 Fill(u8 v)
{
  CC::Key32 k;
  k.fill(v);
  return k;
}

CC::Key32 SeqBytes(u8 start)
{
  CC::Key32 k;
  for (size_t i = 0; i < k.size(); ++i)
    k[i] = static_cast<u8>(start + i);
  return k;
}

// Ours, as std::optional like upstream's.
std::optional<std::string> Clean(const std::string& s, size_t max_cp = CHAT_MAX_MESSAGE_CODE_POINTS,
                                 size_t max_bytes = CHAT_MAX_MESSAGE_BYTES)
{
  std::vector<char> out(max_bytes + 1);
  const int n = chat_clean(s.data(), static_cast<uint32_t>(s.size()), static_cast<uint32_t>(max_cp),
                           static_cast<uint32_t>(max_bytes), out.data(), static_cast<uint32_t>(out.size()));
  if (n < 0)
    return std::nullopt;
  return std::string(out.data(), static_cast<size_t>(n));
}
}  // namespace

// ---------------------------------------------------------------------------------------------
// Crypto

static void test_vectors()
{
  const std::string group = "room-KFQB-12";
  const char* from = "11111111-1111-4111-8111-111111111111";
  const char* to = "22222222-2222-4222-8222-222222222222";
  const std::string text = "hello \xEF\xBD\x97\xEF\xBD\x8F\xEF\xBD\x92\xEF\xBD\x8C\xEF\xBD\x84 "
                           "\xE3\x81\xAD\xE3\x81\x93";
  CHECK(text.size() == 28);
  uint8_t nonce[24];
  for (int i = 0; i < 24; ++i)
    nonce[i] = static_cast<uint8_t>(0x80 + i);

  ChatIdentity sender, recipient;
  const auto s_seed = SeqBytes(0x00), r_seed = SeqBytes(0x20);
  chat_identity_init(&sender, s_seed.data());
  chat_identity_init(&recipient, r_seed.data());
  CHECK(Hex(sender.pub, 32) == "03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8");
  CHECK(Hex(recipient.pub, 32) == "29acbae141bccaf0b22e1a94d34d0bc7361e526d0bfe12c89794bc9322966dd7");
  const auto s_kx_secret = SeqBytes(0x40), r_kx_secret = SeqBytes(0x60);
  uint8_t s_kx[32], r_kx[32];
  chat_group_public(s_kx, s_kx_secret.data());
  chat_group_public(r_kx, r_kx_secret.data());
  CHECK(Hex(s_kx, 32) == "79a631eede1bf9c98f12032cdeadd0e7a079398fc786b88cc846ec89af85a51a");
  CHECK(Hex(r_kx, 32) == "675dd574ed7789310b3d2e7681f3790b466c773b1521fecf36577958371ea52f");

  uint8_t m[CHAT_SIGMSG_MAX], sig[64];
  uint32_t n = chat_kx_message(m, group.c_str(), s_kx);
  chat_identity_sign(&sender, m, n, sig);
  CHECK(Hex(sig, 64) == "47ec39ad5b0e785b3ad40d3afb9d876439e9cbfc6ccc4c36bc8e0e2778b11581"
                        "ff51f27cce788697fdf08e404a897a7a4fff7b0b2f084cbfab00288ce939250d");
  CHECK(chat_verify(sender.pub, sig, m, n) == 1);

  uint8_t pair[32], pair2[32];
  CHECK(chat_pair_key(pair, s_kx_secret.data(), s_kx, r_kx, group.c_str()) == 0);
  CHECK(Hex(pair, 32) == "b58346539534a6603561da2c02479171669efd69a12ccc8114ba6d570ec54fc5");
  CHECK(chat_pair_key(pair2, r_kx_secret.data(), r_kx, s_kx, group.c_str()) == 0);
  CHECK(std::memcmp(pair, pair2, 32) == 0);

  n = chat_sig_message(m, group.c_str(), from, 1, text.data(), static_cast<uint32_t>(text.size()));
  chat_identity_sign(&sender, m, n, sig);
  CHECK(Hex(sig, 64) == "655a160d056df1f602c0aa45e60e8c9002956eff9d3ec1f96c65a447d180715e"
                        "748199ea5b8c356e62a120f1278ecd49dbd038dd5114d1d4f7115c2ac168660a");
  uint8_t plain[CHAT_MAX_BOX_BYTES];
  const uint32_t pl = chat_plaintext_encode(plain, 1, sig, text.data(), static_cast<uint32_t>(text.size()));
  CHECK(Hex(plain, pl) ==
        "010100000000000000655a160d056df1f602c0aa45e60e8c9002956eff9d3ec1f96c65a447d180715e"
        "748199ea5b8c356e62a120f1278ecd49dbd038dd5114d1d4f7115c2ac168660a68656c6c6f20efbd97"
        "efbd8fefbd92efbd8cefbd8420e381ade38193");
  uint8_t ad[CHAT_AD_MAX];
  const uint32_t al = chat_box_ad(ad, group.c_str(), from, to);
  CHECK(Hex(ad, al) ==
        "627261776c6f6e6c696e652d636861742d626f782d763100726f6f6d2d4b4651422d313200313131313131"
        "31312d313131312d343131312d383131312d3131313131313131313131310032323232323232322d323232"
        "322d343232322d383232322d323232323232323232323232");
  uint8_t box[CHAT_MAX_BOX_BYTES];
  const uint32_t bl = chat_seal(box, pair, nonce, ad, al, plain, pl);
  CHECK(Hex(box, bl) ==
        "808182838485868788898a8b8c8d8e8f90919293949596972006179349a1893a3f0f1207a3f24df6a42108"
        "13228f3094a7319f3945640c4c55a3a6b54d78bff9f56e520e248754480102d74ec7034e692b38caddc70c"
        "057d50bff23530fa4e1d4f4a563f23b3e9b4eecd2101486f3a1a5a0111b29cbdd0d3168dc69757a22428c3"
        "b191ac6cb7289fd9dd2f6722");
  uint8_t opened[CHAT_MAX_BOX_BYTES];
  CHECK(chat_open(opened, pair2, ad, al, box, bl) == static_cast<int>(pl));
  CHECK(std::memcmp(opened, plain, pl) == 0);
  uint64_t seq = 0;
  uint8_t sig2[64];
  CHECK(chat_plaintext_decode(opened, pl, &seq, sig2) == 0 && seq == 1 && std::memcmp(sig, sig2, 64) == 0);
}

static void test_crypto_ported()
{
  // ChatCrypto.Hex
  uint8_t b[8];
  char h[17];
  const uint8_t abc[] = {0x00, 0xAB, 0xFF};
  chat_hex(h, abc, 3);
  CHECK(std::string(h) == "00abff");
  CHECK(chat_unhex(b, "00abFF", 6, 3) == 3 && b[0] == 0 && b[1] == 0xAB && b[2] == 0xFF);
  CHECK(chat_unhex(b, "0", 1, 3) == -1);
  CHECK(chat_unhex(b, "zz", 2, 3) == -1);
  CHECK(chat_unhex(b, "00112233", 8, 3) == -1);

  // ChatCrypto.SignAndVerify
  ChatIdentity a, a2, bb;
  const auto f1 = Fill(1), f2 = Fill(2);
  chat_identity_init(&a, f1.data());
  chat_identity_init(&a2, f1.data());
  chat_identity_init(&bb, f2.data());
  uint8_t sig[64];
  chat_identity_sign(&a, reinterpret_cast<const uint8_t*>("hello"), 5, sig);
  CHECK(chat_verify(a.pub, sig, reinterpret_cast<const uint8_t*>("hello"), 5));
  CHECK(!chat_verify(a.pub, sig, reinterpret_cast<const uint8_t*>("hellp"), 5));
  sig[10] ^= 1;
  CHECK(!chat_verify(a.pub, sig, reinterpret_cast<const uint8_t*>("hello"), 5));
  sig[10] ^= 1;
  CHECK(!chat_verify(bb.pub, sig, reinterpret_cast<const uint8_t*>("hello"), 5));
  CHECK(std::memcmp(a.pub, a2.pub, 32) == 0);

  // ChatCrypto.PairKeysAgree
  const auto s3 = Fill(3), s4 = Fill(4);
  uint8_t p3[32], p4[32], k34[32], k43[32], k34b[32];
  chat_group_public(p3, s3.data());
  chat_group_public(p4, s4.data());
  CHECK(chat_pair_key(k34, s3.data(), p3, p4, "room-KFQB-12") == 0);
  CHECK(chat_pair_key(k43, s4.data(), p4, p3, "room-KFQB-12") == 0);
  CHECK(std::memcmp(k34, k43, 32) == 0);
  CHECK(chat_pair_key(k34b, s3.data(), p3, p4, "room-KFQB-13") == 0 && std::memcmp(k34, k34b, 32) != 0);
  const uint8_t zero32[32] = {};
  CHECK(chat_pair_key(k34b, s3.data(), p3, zero32, "room-KFQB-12") == -1);
  // Other low-order points refused too (X25519 of them is all zero for every clamped scalar).
  uint8_t one[32] = {1};
  CHECK(chat_pair_key(k34b, s3.data(), p3, one, "room-KFQB-12") == -1);

  // ChatCrypto.BoxRoundTripAndTampering
  const char* ua = "11111111-1111-4111-8111-111111111111";
  const char* ub = "22222222-2222-4222-8222-222222222222";
  const std::string text = "hello \xEF\xBD\x97\xEF\xBD\x8F\xEF\xBD\x92\xEF\xBD\x8C\xEF\xBD\x84 "
                           "\xE3\x81\xAD\xE3\x81\x93";
  uint8_t m[CHAT_SIGMSG_MAX], plain[CHAT_MAX_BOX_BYTES], ad[CHAT_AD_MAX], box[CHAT_MAX_BOX_BYTES],
      out[CHAT_MAX_BOX_BYTES], nonce[24] = {9};
  uint32_t n = chat_sig_message(m, "room-KFQB-12", ua, 1, text.data(), static_cast<uint32_t>(text.size()));
  chat_identity_sign(&a, m, n, sig);
  const uint32_t pl = chat_plaintext_encode(plain, 1, sig, text.data(), static_cast<uint32_t>(text.size()));
  const uint32_t al = chat_box_ad(ad, "room-KFQB-12", ua, ub);
  const uint32_t bl = chat_seal(box, k34, nonce, ad, al, plain, pl);
  CHECK(bl == CHAT_BOX_OVERHEAD + pl);
  CHECK(chat_open(out, k34, ad, al, box, bl) == static_cast<int>(pl) && std::memcmp(out, plain, pl) == 0);
  int flips_refused = 0;
  for (uint32_t i = 0; i < bl; ++i)
  {
    box[i] ^= 1;
    flips_refused += chat_open(out, k34, ad, al, box, bl) < 0;
    box[i] ^= 1;
  }
  CHECK(flips_refused == static_cast<int>(bl));
  uint8_t ad2[CHAT_AD_MAX];
  CHECK(chat_open(out, k34, ad2, chat_box_ad(ad2, "room-KFQB-12", ub, ua), box, bl) < 0);
  CHECK(chat_open(out, k34, ad2, chat_box_ad(ad2, "room-KFQB-13", ua, ub), box, bl) < 0);
  CHECK(chat_open(out, k34, ad, al, box, CHAT_BOX_OVERHEAD) < 0);
  CHECK(chat_open(out, k34, ad, al, box, 10) < 0);
  CHECK(chat_open(out, k34, ad, al, box, CHAT_MAX_BOX_BYTES + 1) < 0);
  const auto f9 = Fill(9);
  CHECK(chat_open(out, f9.data(), ad, al, box, bl) < 0);

  // ChatCrypto.Plaintext
  const uint8_t z64[64] = {};
  uint64_t seq;
  uint8_t s2[64];
  const std::string a300(CHAT_MAX_TEXT_BYTES, 'a'), a301(CHAT_MAX_TEXT_BYTES + 1, 'a');
  uint8_t big[CHAT_PLAINTEXT_HEADER + CHAT_MAX_TEXT_BYTES + 1];
  CHECK(chat_plaintext_decode(big, chat_plaintext_encode(big, 1, z64, "", 0), &seq, s2) == -1);
  CHECK(chat_plaintext_decode(big, chat_plaintext_encode(big, 1, z64, a300.data(), 300), &seq, s2) == 0);
  CHECK(chat_plaintext_decode(big, chat_plaintext_encode(big, 1, z64, a301.data(), 301), &seq, s2) == -1);
  n = chat_plaintext_encode(big, 0x0102030405060708ull, z64, "x", 1);
  CHECK(chat_plaintext_decode(big, n, &seq, s2) == 0 && seq == 0x0102030405060708ull);
  big[0] = 2;
  CHECK(chat_plaintext_decode(big, n, &seq, s2) == -1);
  CHECK(chat_plaintext_decode(big, CHAT_PLAINTEXT_HEADER, &seq, s2) == -1);
  CHECK(chat_plaintext_decode(big, 0, &seq, s2) == -1);

  // ChatCrypto.SignedMessagesAreUnambiguous
  uint8_t x[CHAT_SIGMSG_MAX], y[CHAT_SIGMSG_MAX];
  uint32_t xn = chat_sig_message(x, "ab", "c", 1, "x", 1), yn = chat_sig_message(y, "a", "bc", 1, "x", 1);
  CHECK(!(xn == yn && std::memcmp(x, y, xn) == 0));
  xn = chat_kx_message(x, "ab", zero32);
  yn = chat_kx_message(y, "a", zero32);
  CHECK(!(xn == yn && std::memcmp(x, y, xn) == 0));
  xn = chat_box_ad(x, "g", "a", "b");
  yn = chat_box_ad(y, "g", "b", "a");
  CHECK(!(xn == yn && std::memcmp(x, y, xn) == 0));
}

// Our C against upstream's ChatCrypto.cpp on random keys, groups, texts and nonces: the same bytes
// out of every function, and each side opens and verifies the other's boxes.
static void test_crypto_differential()
{
  std::mt19937 rng(7);
  const std::string chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:+-";
  int same_pub = 0, same_sig = 0, same_pair = 0, same_box = 0, cross_open = 0, cases = 300;
  for (int c = 0; c < cases; ++c)
  {
    CC::Key32 seed, kx_a, kx_b;
    for (auto& v : seed) v = static_cast<u8>(rng());
    for (auto& v : kx_a) v = static_cast<u8>(rng());
    for (auto& v : kx_b) v = static_cast<u8>(rng());
    std::string group;
    const int gl = 1 + static_cast<int>(rng() % CHAT_MAX_GROUP_ID);
    for (int i = 0; i < gl; ++i)
      group += chars[rng() % chars.size()];
    std::string from = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", to = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    for (char& ch : from)
      if (ch != '-') ch = "0123456789abcdef"[rng() % 16];
    std::string text;
    const int tl = 1 + static_cast<int>(rng() % CHAT_MAX_TEXT_BYTES);
    for (int i = 0; i < tl; ++i)
      text.push_back(static_cast<char>(rng()));  // raw bytes: crypto does not care
    const u64 seq = (static_cast<u64>(rng()) << 32) | rng();

    const CC::Identity bo_id(seed);
    ChatIdentity id;
    chat_identity_init(&id, seed.data());
    same_pub += std::memcmp(id.pub, bo_id.PublicKey().data(), 32) == 0;

    const auto bo_msg = CC::MessageSigMessage(group, from, seq, text);
    uint8_t m[CHAT_SIGMSG_MAX], sig[64];
    const uint32_t mn = chat_sig_message(m, group.c_str(), from.c_str(), seq, text.data(), static_cast<uint32_t>(text.size()));
    chat_identity_sign(&id, m, mn, sig);
    const auto bo_sig = bo_id.Sign(bo_msg);
    same_sig += mn == bo_msg.size() && std::memcmp(m, bo_msg.data(), mn) == 0 && std::memcmp(sig, bo_sig.data(), 64) == 0 &&
                CC::Verify(bo_id.PublicKey(), CC::Sig64(bo_sig), bo_msg);

    const auto ga = CC::GroupKeyFromSecret(kx_a), gb = CC::GroupKeyFromSecret(kx_b);
    uint8_t pa[32], pair[32];
    chat_group_public(pa, kx_a.data());
    const auto bo_pair = CC::PairKey(ga, gb.public_key, group);
    const int ok = chat_pair_key(pair, kx_a.data(), pa, gb.public_key.data(), group.c_str());
    same_pair += std::memcmp(pa, ga.public_key.data(), 32) == 0 && bo_pair && ok == 0 &&
                 std::memcmp(pair, bo_pair->data(), 32) == 0;
    if (!bo_pair)
      continue;

    CC::Nonce24 nonce;
    for (auto& v : nonce) v = static_cast<u8>(rng());
    const auto bo_plain = CC::EncodePlaintext(seq, bo_sig, text);
    const auto bo_ad = CC::AssociatedData(group, from, to);
    const auto bo_box = CC::Seal(*bo_pair, nonce, bo_ad, bo_plain);
    uint8_t plain[CHAT_MAX_BOX_BYTES], ad[CHAT_AD_MAX], box[CHAT_MAX_BOX_BYTES], out[CHAT_MAX_BOX_BYTES];
    const uint32_t pl = chat_plaintext_encode(plain, seq, sig, text.data(), static_cast<uint32_t>(text.size()));
    const uint32_t al = chat_box_ad(ad, group.c_str(), from.c_str(), to.c_str());
    const uint32_t bl = chat_seal(box, pair, nonce.data(), ad, al, plain, pl);
    same_box += pl == bo_plain.size() && std::memcmp(plain, bo_plain.data(), pl) == 0 && al == bo_ad.size() &&
                std::memcmp(ad, bo_ad.data(), al) == 0 && bl == bo_box.size() &&
                std::memcmp(box, bo_box.data(), bl) == 0;
    // Each side opens the other's box (with the other direction's pair key).
    const auto pb = CC::PairKey(gb, ga.public_key, group);
    const auto bo_open = CC::Open(*pb, bo_ad, std::span<const u8>(box, bl));
    const int our_open = chat_open(out, pb->data(), ad, al, bo_box.data(), static_cast<uint32_t>(bo_box.size()));
    uint64_t s = 0;
    uint8_t sg[64];
    const auto dec = bo_open ? CC::DecodePlaintext(*bo_open) : std::nullopt;
    cross_open += bo_open && dec && dec->seq == seq && dec->text == text && our_open == static_cast<int>(pl) &&
                  chat_plaintext_decode(out, pl, &s, sg) == 0 && s == seq &&
                  chat_verify(bo_id.PublicKey().data(), sg, m, mn);
  }
  std::printf("   %d random cases: identity %d, signature %d, pair key %d, box %d, cross-open %d\n", cases,
              same_pub, same_sig, same_pair, same_box, cross_open);
  CHECK(same_pub == cases && same_sig == cases && same_pair == cases && same_box == cases && cross_open == cases);

  // Hex and plaintext parsing agree on random and mutated input.
  int hex_same = 0, plain_same = 0;
  const std::string hexchars = "0123456789abcdefABCDEFxg ";
  for (int c = 0; c < 20000; ++c)
  {
    std::string s;
    const int n = static_cast<int>(rng() % 12);
    for (int i = 0; i < n; ++i)
      s += hexchars[rng() % hexchars.size()];
    const size_t max = rng() % 6;
    uint8_t out[16];
    const int ours = chat_unhex(out, s.data(), static_cast<uint32_t>(s.size()), static_cast<uint32_t>(max));
    const auto bo = CC::FromHex(s, max);
    hex_same += (ours < 0 && !bo) || (bo && ours == static_cast<int>(bo->size()) && std::equal(bo->begin(), bo->end(), out));

    std::vector<u8> p(rng() % 400);
    for (auto& v : p) v = static_cast<u8>(rng());
    if (!p.empty() && rng() % 2) p[0] = 1;
    uint64_t seq;
    uint8_t sig[64];
    const int od = chat_plaintext_decode(p.data(), static_cast<uint32_t>(p.size()), &seq, sig);
    const auto bd = CC::DecodePlaintext(p);
    plain_same += (od < 0 && !bd) || (bd && od == 0 && bd->seq == seq && std::memcmp(bd->signature.data(), sig, 64) == 0);
  }
  CHECK(hex_same == 20000);
  CHECK(plain_same == 20000);

  // chat-identity.key, as upstream's ReadIdentityFile reads it.
  uint8_t seed[32];
  const std::string lower(64, 'a');
  CHECK(chat_identity_parse(lower.data(), 64, seed) == 0 && seed[0] == 0xAA);
  const std::string upper = std::string(64, 'A') + "\r\n  ";
  CHECK(chat_identity_parse(upper.data(), static_cast<uint32_t>(upper.size()), seed) == 0 && seed[31] == 0xAA);
  CHECK(chat_identity_parse("not hex", 7, seed) == -1);
  CHECK(chat_identity_parse(lower.data(), 63, seed) == -1);
  const std::string tabbed = lower + "\t";
  CHECK(chat_identity_parse(tabbed.data(), static_cast<uint32_t>(tabbed.size()), seed) == -1);
  const std::string spaced = lower + std::string(193, ' ');  // 257 bytes: over upstream's 256
  CHECK(chat_identity_parse(spaced.data(), static_cast<uint32_t>(spaced.size()), seed) == -1);

  // The generator: the same seed and mixes give the same bytes, any difference changes them.
  ChatRng r1, r2;
  const auto s5 = Fill(5);
  chat_rng_init(&r1, s5.data());
  chat_rng_init(&r2, s5.data());
  uint8_t o1[100], o2[100];
  chat_rng_bytes(&r1, o1, 100);
  chat_rng_bytes(&r2, o2, 100);
  CHECK(std::memcmp(o1, o2, 100) == 0);
  chat_rng_mix(&r1, "t1", 2);
  chat_rng_mix(&r2, "t2", 2);
  chat_rng_bytes(&r1, o1, 100);
  chat_rng_bytes(&r2, o2, 100);
  CHECK(std::memcmp(o1, o2, 100) != 0);
  chat_rng_bytes(&r1, o2, 100);
  CHECK(std::memcmp(o1, o2, 100) != 0);
}

// ---------------------------------------------------------------------------------------------
// Text

static void test_text_ported()
{
  CHECK(Clean("gg one more?") == "gg one more?");
  CHECK(Clean(U8(U"ねこ ｗｏｒｌｄ 漢字 café Ωμέγα привет")) == U8(U"ねこ ｗｏｒｌｄ 漢字 café Ωμέγα привет"));
  CHECK(Clean("<script>alert(1)</script> %s%n%x {}") == "<script>alert(1)</script> %s%n%x {}");
  CHECK(Clean("ok\xFF") == std::nullopt);
  CHECK(Clean("\xC0\xAF") == std::nullopt);
  CHECK(Clean("\xE0\x80\xAF") == std::nullopt);
  CHECK(Clean("\xED\xA0\x80") == std::nullopt);
  CHECK(Clean("\xF4\x90\x80\x80") == std::nullopt);
  CHECK(Clean("abc\xE3\x81") == std::nullopt);
  CHECK(Clean("\x80") == std::nullopt);
  CHECK(Clean(std::string("a\0b", 3)) == "ab");
  CHECK(Clean("a\r\nb\tc\x1B[31md\x7F") == "abc[31md");
  CHECK(Clean(U8(U"x\u0085y\u009Bz")) == "xyz");
  CHECK(Clean(U8(U"\u202Eevil\u202C \u2066a\u2069\u200F\u061C")) == "evil a");
  CHECK(Clean(U8(U"zero\u200Bwidth\u200D\u2060\uFEFF")) == "zerowidth");
  CHECK(Clean(U8(U"tag\U000E0041\U000E007F var\uFE0F\U000E0100")) == "tag var");
  CHECK(Clean(U8(U"pua\uE000\U000F0000\U0010FFFD")) == "pua");
  CHECK(Clean(U8(U"non\uFDD0\uFFFE\U0001FFFF")) == "non");
  CHECK(Clean(U8(U"fill\u3164\u115F\uFFA0er")) == "filler");
  CHECK(Clean(U8(U"line\u2028para\u2029")) == "linepara");
  CHECK(Clean(U8(U"\u200B\u202E")) == std::nullopt);
  CHECK(Clean("   a    b   ") == "a b");
  CHECK(Clean(U8(U"a\u00A0\u3000\u2003b")) == "a b");
  CHECK(Clean(U8(U"\u3000\u00A0")) == std::nullopt);
  CHECK(Clean("a \x01 b") == "a b");
  CHECK(Clean(U8(U"e\u0301\u0302\u0303\u0304\u0305x")) == U8(U"e\u0301\u0302x"));
  CHECK(Clean(U8(U"e\u0301\u200B\u0302\u0303")) == U8(U"e\u0301\u0302"));
  CHECK(Clean(U8(U"か\u3099")) == U8(U"か\u3099"));
  const std::string kana = U8(std::u32string(150, U'ね'));
  CHECK(Clean(kana) && Clean(kana)->size() == CHAT_MAX_MESSAGE_CODE_POINTS * 3);
  const std::string ascii(500, 'a');
  CHECK(Clean(ascii)->size() == CHAT_MAX_MESSAGE_CODE_POINTS);
  CHECK(Clean(ascii, 1000, CHAT_MAX_MESSAGE_BYTES)->size() == CHAT_MAX_MESSAGE_BYTES);
  const std::string emoji = U8(std::u32string(200, U'\U0001F600'));
  CHECK(Clean(emoji, 1000, 301) && Clean(emoji, 1000, 301)->size() == 300);
  CHECK(Clean(ascii, CHAT_MAX_NAME_CODE_POINTS)->size() == CHAT_MAX_NAME_CODE_POINTS);
  CHECK(Clean("ab cd", 3, 300) == "ab");
  const std::string anb = U8(U"aねb");
  CHECK(chat_utf8_truncate(anb.data(), static_cast<uint32_t>(anb.size()), 2, 100) == U8(U"aね").size());
  CHECK(chat_utf8_truncate(anb.data(), static_cast<uint32_t>(anb.size()), 10, 3) == 1);
  CHECK(chat_utf8_truncate("", 0, 10, 10) == 0);
}

// Our cleaner against upstream's Clean, on upstream's fuzz generator, random bytes, and every code
// point alone and around combining marks and spaces.
static void test_text_differential()
{
  int compared = 0, differ = 0;
  const auto cmp = [&](const std::string& s, size_t max_cp, size_t max_bytes) {
    ++compared;
    const auto ours = Clean(s, max_cp, max_bytes);
    const auto theirs = CT::Clean(s, max_cp, max_bytes);
    if (ours != theirs)
    {
      if (++differ <= 5)
        std::printf("  differ on %s (%zu, %zu)\n", Hex(s).c_str(), max_cp, max_bytes);
    }
  };
  std::mt19937 rng(20261010);
  const std::vector<std::string> pieces = {
      "a", " ", "\t", "\n", "\x7F", U8(U"\u0301"), U8(U"\u202E"), U8(U"\u200B"), U8(U"ね"), U8(U"\u3000"),
      U8(U"\uFEFF"), U8(U"\U000E0041"), U8(U"\U0001F600"), U8(U"\uE000"), "\xFF", "\xC3", U8(U"\u3099"),
      U8(U"\u00A0"), "%n", "##"};
  for (int i = 0; i < 200000; ++i)
  {
    std::string s;
    const int n = static_cast<int>(rng() % 160);
    for (int k = 0; k < n; ++k)
    {
      if (rng() % 4 == 0)
        s.push_back(static_cast<char>(rng() & 0xFF));
      else
        s += pieces[rng() % pieces.size()];
    }
    cmp(s, 1 + rng() % 120, 4 + rng() % 400);
    cmp(s, CHAT_MAX_MESSAGE_CODE_POINTS, CHAT_MAX_MESSAGE_BYTES);
  }
  for (char32_t cp = 0; cp <= 0x10FFFF; ++cp)
  {
    if (cp >= 0xD800 && cp <= 0xDFFF)
      continue;
    const std::string c = U8(std::u32string(1, cp));
    cmp("a" + c + "b", 100, 300);
    if ((cp & 0xFF) == 0 || cp < 0x3100)
    {
      cmp(" " + c + c + c + " " + U8(U"\u0301\u0301\u0301"), 100, 300);
      cmp(c + U8(U"\u0301\u0302\u0303") + c, 3, 8);
    }
  }
  // Truncate and DecodeUtf8 too.
  int tr = 0, dec = 0;
  for (int i = 0; i < 50000; ++i)
  {
    std::string s;
    const int n = static_cast<int>(rng() % 40);
    for (int k = 0; k < n; ++k)
      s += rng() % 3 ? pieces[rng() % pieces.size()] : std::string(1, static_cast<char>(rng()));
    const auto valid = CT::Clean(s, 1000, 1000);
    if (valid)
    {
      const uint32_t mc = rng() % 30, mb = rng() % 90;
      tr += chat_utf8_truncate(valid->data(), static_cast<uint32_t>(valid->size()), mc, mb) ==
            CT::Truncate(*valid, mc, mb).size();
    }
    else
      ++tr;
    size_t p1 = 0;
    uint32_t p2 = 0;
    bool same = true;
    while (same)
    {
      const auto a = CT::DecodeUtf8(s, &p1);
      const int32_t b = chat_utf8_decode(s.data(), static_cast<uint32_t>(s.size()), &p2);
      same = (!a && b < 0 && p1 == p2) || (a && b >= 0 && static_cast<int32_t>(*a) == b && p1 == p2);
      if (!a || b < 0)
        break;
    }
    dec += same;
  }
  std::printf("   cleaner: %d inputs compared with upstream's, %d differ; truncate %d/50000, decode %d/50000\n",
              compared, differ, tr, dec);
  CHECK(differ == 0);
  CHECK(tr == 50000 && dec == 50000);
}

// ---------------------------------------------------------------------------------------------
// The chat member (upstream ChatTest.cpp, ported)

namespace
{
constexpr char GROUP[] = "room-KFQB-12";
constexpr char MATCH[] = "mode.unranked-2026-10-21T14:42:55.233Z-4cd";
constexpr char ME[] = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
constexpr char BOB[] = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
constexpr char CAROL[] = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";

ChatState s_st;
std::vector<std::string> s_out;
uint32_t s_now = 1000;

void Capture(void*, const char* json, uint32_t len)
{
  s_out.emplace_back(json, len);
}

// Another player, as upstream's Dolphin acts (its own ChatCrypto).
struct Peer
{
  Peer(const char* uid_, u8 seed) : uid(uid_), id(Fill(seed)), kx(CC::GroupKeyFromSecret(Fill(seed + 100))) {}
  std::string uid;
  CC::Identity id;
  CC::GroupKey kx;
  u64 seq = 0;

  picojson::object Member(const std::string& group, const std::string& name) const
  {
    picojson::object m;
    m["uid"] = picojson::value(uid);
    m["displayName"] = picojson::value(name);
    m["connectCode"] = picojson::value(name.substr(0, 3) + "#1");
    m["idKey"] = picojson::value(CC::ToHex(id.PublicKey()));
    m["kx"] = picojson::value(CC::ToHex(kx.public_key));
    m["kxSig"] = picojson::value(CC::ToHex(id.Sign(CC::KxSigMessage(group, kx.public_key))));
    return m;
  }

  std::string Box(const std::string& group, const CC::Key32& to_kx, const std::string& to, const std::string& text,
                  std::optional<u64> force_seq = {})
  {
    const u64 n = force_seq ? *force_seq : ++seq;
    const CC::Sig64 sig = id.Sign(CC::MessageSigMessage(group, uid, n, text));
    const auto key = *CC::PairKey(kx, to_kx, group);
    return CC::ToHex(CC::Seal(key, CC::RandomNonce(), CC::AssociatedData(group, uid, to), CC::EncodePlaintext(n, sig, text)));
  }
};

std::string Json(const picojson::object& o)
{
  return picojson::value(o).serialize();
}

int Feed(const std::string& json)
{
  return chat_on_server_message(&s_st, json.data(), static_cast<uint32_t>(json.size()), s_now);
}

// chat_step until nothing is left (a PC: no budget), returning what was sent.
std::vector<picojson::object> Pump(const char* type = nullptr)
{
  for (int i = 0; i < 100 && chat_step(&s_st, s_now, 1000); ++i)
    ;
  std::vector<picojson::object> out;
  for (const std::string& json : s_out)
  {
    picojson::value v;
    const std::string err = picojson::parse(v, json);
    CHECK(err.empty() && v.is<picojson::object>());
    if (!v.is<picojson::object>())
      continue;
    if (!type || v.get<picojson::object>()["type"].get<std::string>() == type)
      out.push_back(v.get<picojson::object>());
  }
  s_out.clear();
  return out;
}

std::vector<std::string> Texts()
{
  std::vector<std::string> out;
  for (uint32_t i = 0; i < chat_line_count(&s_st); ++i)
    out.push_back(chat_line(&s_st, i)->text);
  return out;
}

std::string my_id_hex()
{
  return chat_key_hex(&s_st);
}

void Reset(const char* uid = ME)
{
  const auto seed = Fill(0x11), rnd = Fill(0x22);
  chat_init(&s_st, seed.data(), rnd.data(), uid, Capture, nullptr, nullptr);
  s_out.clear();
  s_now = 1000;
}

picojson::object MyMember(std::optional<CC::Key32> kx = {}, std::optional<CC::Sig64> sig = {})
{
  picojson::object m;
  m["uid"] = picojson::value(ME);
  m["displayName"] = picojson::value("me");
  m["connectCode"] = picojson::value("ME#1");
  m["idKey"] = picojson::value(my_id_hex());
  m["kx"] = kx ? picojson::value(CC::ToHex(*kx)) : picojson::value();
  m["kxSig"] = sig ? picojson::value(CC::ToHex(*sig)) : picojson::value();
  return m;
}

std::string Group(const picojson::array& members, const std::string& group = GROUP, const std::string& kind = "room")
{
  picojson::object o;
  o["type"] = picojson::value("chat-group");
  o["group"] = picojson::value(group);
  o["kind"] = picojson::value(kind);
  o["you"] = picojson::value(ME);
  o["members"] = picojson::value(members);
  return Json(o);
}

std::string Msg(const std::string& from, const std::string& box, const std::string& group = GROUP)
{
  picojson::object o;
  o["type"] = picojson::value("chat-msg");
  o["group"] = picojson::value(group);
  o["from"] = picojson::value(from);
  o["box"] = picojson::value(box);
  return Json(o);
}

// Joins GROUP with `peers`, answers with this player's own group key as mm would echo it, and
// returns that key (upstream's Join).
CC::Key32 Join(std::vector<Peer*> peers, const std::string& group = GROUP, const std::string& kind = "room")
{
  picojson::array members{picojson::value(MyMember())};
  for (Peer* p : peers)
    members.emplace_back(p->Member(group, p->uid == BOB ? "bob" : "carol"));
  CHECK(Feed(Group(members, group, kind)) == 1);
  std::optional<CC::Key32> kx;
  std::optional<CC::Sig64> sig;
  for (auto& o : Pump("chat-key"))
  {
    CHECK(o["group"].get<std::string>() == group);
    kx = CC::FromHexFixed<32>(o["kx"].get<std::string>());
    sig = CC::FromHexFixed<64>(o["sig"].get<std::string>());
  }
  CHECK(kx && sig);
  if (!kx || !sig)
    return {};
  CHECK(CC::Verify(*CC::FromHexFixed<32>(my_id_hex()), *sig, CC::KxSigMessage(group, *kx)));
  members[0] = picojson::value(MyMember(kx, sig));
  CHECK(Feed(Group(members, group, kind)) == 1);
  CHECK(Pump().empty());  // mm has our key now: nothing more to send
  return *kx;
}

// What a chat-send's box for `peer` says, opened and verified with upstream's code.
std::optional<CC::Plaintext> OpenFor(const picojson::object& send, Peer& peer, const CC::Key32& my_kx,
                                     const std::string& group = GROUP)
{
  const auto& boxes = send.at("boxes").get<picojson::object>();
  if (!boxes.contains(peer.uid))
    return std::nullopt;
  const auto box = CC::FromHex(boxes.at(peer.uid).get<std::string>(), CC::MAX_BOX_BYTES);
  const auto key = CC::PairKey(peer.kx, my_kx, group);
  const auto plain = CC::Open(*key, CC::AssociatedData(group, ME, peer.uid), *box);
  if (!plain)
    return std::nullopt;
  auto p = CC::DecodePlaintext(*plain);
  if (!p || !CC::Verify(*CC::FromHexFixed<32>(my_id_hex()), p->signature, CC::MessageSigMessage(group, ME, p->seq, p->text)))
    return std::nullopt;
  return p;
}
}  // namespace

static void test_chat_exchange()
{
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob});
  CHECK(s_st.kind == CHAT_ROOM);
  CHECK(Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "gg ｗｐ ねこ"))) == 1);
  Pump();
  CHECK(Texts() == std::vector<std::string>{"gg ｗｐ ねこ"});
  CHECK(chat_line(&s_st, 0)->kind == CHAT_LINE_MESSAGE && std::string(chat_line(&s_st, 0)->name) == "bob");

  const std::string typed = U8(U"  one   more?\u202E ");
  CHECK(chat_send(&s_st, typed.data(), static_cast<uint32_t>(typed.size()), s_now) == CHAT_SENT);
  const auto out = Pump();
  CHECK(out.size() == 1 && out[0].at("type").get<std::string>() == "chat-send");
  if (out.size() == 1)
  {
    CHECK(out[0].at("boxes").get<picojson::object>().size() == 1);
    const auto p = OpenFor(out[0], bob, my_kx);
    CHECK(p && p->text == "one more?" && p->seq == 1);
  }
  CHECK(Texts().back() == "one more?" && chat_line(&s_st, 1)->kind == CHAT_LINE_OWN);
  // A name sent with escapes and an emoji as a surrogate pair, a bidi override in it.
  Reset();
  Peer bob2(BOB, 2);
  picojson::object m = bob2.Member(GROUP, "x");
  std::string g = Group({picojson::value(MyMember()), picojson::value(m)});
  const std::string name_json = "\"displayName\":\"x\"";
  g.replace(g.find(name_json), name_json.size(), "\"displayName\":\"b\\u00f6b \\ud83d\\ude00\\u202e!\"");
  CHECK(Feed(g) == 1);
  const ChatMember* bm = chat_member(&s_st, 1);
  CHECK(bm && std::string(bm->name) == U8(U"böb \U0001F600!"));
}

static void test_chat_refuses()
{
  Reset();
  Peer bob(BOB, 2), carol(CAROL, 3);
  const CC::Key32 my_kx = Join({&bob, &carol});
  const std::string good = bob.Box(GROUP, my_kx, ME, "first");
  CHECK(Feed(Msg(BOB, good)) == 1);
  Feed(Msg(BOB, good));
  Pump();
  CHECK(s_st.counters.drop_replay == 1);
  Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "old", 1)));
  Pump();
  CHECK(s_st.counters.drop_replay == 2);
  Feed(Msg(CAROL, bob.Box(GROUP, my_kx, ME, "not carol")));
  Pump();
  CHECK(s_st.counters.drop_box == 1);
  Feed(Msg(BOB, bob.Box(GROUP, my_kx, CAROL, "for carol")));
  Pump();
  CHECK(s_st.counters.drop_box == 2);
  {
    const u64 n = ++bob.seq;
    const CC::Sig64 sig = carol.id.Sign(CC::MessageSigMessage(GROUP, BOB, n, "forged"));
    const auto key = *CC::PairKey(bob.kx, my_kx, GROUP);
    Feed(Msg(BOB, CC::ToHex(CC::Seal(key, CC::RandomNonce(), CC::AssociatedData(GROUP, BOB, ME),
                                     CC::EncodePlaintext(n, sig, "forged")))));
    Pump();
    CHECK(s_st.counters.drop_signature == 1);
  }
  Feed(Msg(ME, good));
  Feed(Msg("dddddddd-dddd-4ddd-8ddd-dddddddddddd", good));
  Feed(Msg(BOB, bob.Box("room-KFQB-13", my_kx, ME, "x"), "room-KFQB-13"));
  CHECK(s_st.counters.drop_member == 3);
  Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "\xFF\xFE")));
  Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, U8(U"\u200B\u202E"))));
  Pump();
  CHECK(s_st.counters.drop_text == 2);
  Feed(Msg(BOB, "zz"));
  Feed(Msg(BOB, std::string(2 * (CHAT_MAX_BOX_BYTES + 1), 'a')));
  Pump();
  CHECK(Texts() == std::vector<std::string>{"first"});
}

static void test_chat_rate()
{
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob});
  for (int i = 0; i < 30; ++i)
  {
    Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "spam")));
    Pump();
  }
  // All at one time: the burst of 8, then nothing.
  CHECK(s_st.counters.accepted == CHAT_RECEIVE_BURST);
  CHECK(s_st.counters.drop_rate == 30 - CHAT_RECEIVE_BURST);
  // 1.5 a second: 2 seconds later 3 more.
  s_now += 2000;
  for (int i = 0; i < 5; ++i)
  {
    Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "later")));
    Pump();
  }
  CHECK(s_st.counters.accepted == CHAT_RECEIVE_BURST + 3);
  // Our own: 5 in 5 s, then 30 a minute.
  int sent = 0;
  for (int i = 0; i < 8; ++i)
    sent += chat_send(&s_st, "hi", 2, s_now) == CHAT_SENT;
  CHECK(sent == CHAT_MAX_PENDING);  // the queue of unsent lines is full first (no chat_step)
  Pump();
  for (int i = 0; i < 8; ++i)
    sent += chat_send(&s_st, "hi", 2, s_now) == CHAT_SENT;
  CHECK(sent == CHAT_SEND_BURST);
  Pump();
  for (int k = 1; k <= 12; ++k)
  {
    for (int i = 0; i < 5; ++i)
      sent += chat_send(&s_st, "hi", 2, s_now + 5000 * k) == CHAT_SENT;
    s_now += 0;
    Pump();
  }
  CHECK(sent == CHAT_SEND_PER_MINUTE);
}

static void test_chat_members_keys()
{
  Reset();
  Peer bob(BOB, 2), carol(CAROL, 3);
  const CC::Key32 my_kx = Join({&bob});
  picojson::object c = carol.Member(GROUP, "carol");
  c["kxSig"] = picojson::value(CC::ToHex(bob.id.Sign(CC::KxSigMessage(GROUP, carol.kx.public_key))));
  picojson::array members{picojson::value(MyMember(my_kx, {})), picojson::value(bob.Member(GROUP, "bob")),
                          picojson::value(c)};
  Feed(Group(members));
  Pump();
  CHECK(s_st.counters.bad_keys >= 1);
  CHECK(chat_member(&s_st, 2) && !chat_member(&s_st, 2)->has_pair && !chat_member(&s_st, 2)->has_kx);
  CHECK(Texts().back() == "carol joined");
  CHECK(chat_send(&s_st, "hi", 2, s_now) == CHAT_SENT);
  for (auto& o : Pump("chat-send"))
  {
    CHECK(o["boxes"].get<picojson::object>().contains(BOB));
    CHECK(!o["boxes"].get<picojson::object>().contains(CAROL));
  }
  members.pop_back();
  Feed(Group(members));
  Pump();
  CHECK(Texts().back() == "carol left");
  Feed(R"({"type":"chat-group","group":null})");
  CHECK(s_st.kind == CHAT_NONE);
  CHECK(Texts().empty());
  CHECK(chat_send(&s_st, "hi", 2, s_now) == CHAT_NO_GROUP);
}

static void test_chat_bad_groups()
{
  Reset();
  Peer bob(BOB, 2);
  const auto ok = [&] { return picojson::array{picojson::value(MyMember()), picojson::value(bob.Member(GROUP, "bob"))}; };
  {
    picojson::object o;
    o["type"] = picojson::value("chat-group");
    o["group"] = picojson::value(GROUP);
    o["kind"] = picojson::value("room");
    o["you"] = picojson::value(BOB);
    o["members"] = picojson::value(ok());
    Feed(Json(o));
  }
  Feed(Group(ok(), "room KFQB"));
  Feed(Group(ok(), std::string(97, 'a')));
  Feed(Group(ok(), GROUP, "party"));
  Feed(Group({picojson::value(bob.Member(GROUP, "bob"))}));
  {
    auto five = ok();
    for (int i = 0; i < 3; ++i)
      five.push_back(five[1]);
    Feed(Group(five));
  }
  {
    auto bad = ok();
    bad[1].get<picojson::object>()["idKey"] = picojson::value("00");
    Feed(Group(bad));
  }
  {
    auto bad = ok();
    bad[1].get<picojson::object>()["uid"] = picojson::value("BBBBBBBB-bbbb-4bbb-8bbb-bbbbbbbbbbbb");
    Feed(Group(bad));
  }
  CHECK(s_st.counters.bad_groups == 8);
  CHECK(s_st.kind == CHAT_NONE);
  // Ours as well: duplicates, a malformed kx, a name that is not a string.
  {
    auto dup = ok();
    dup.push_back(dup[1]);
    Feed(Group(dup));
    auto bad = ok();
    bad[1].get<picojson::object>()["kx"] = picojson::value("12");
    Feed(Group(bad));
    auto bad2 = ok();
    bad2[1].get<picojson::object>()["displayName"] = picojson::value(5.0);
    Feed(Group(bad2));
  }
  CHECK(s_st.counters.bad_groups == 11);
  CHECK(s_st.kind == CHAT_NONE);
}

static void test_chat_hostile_json()
{
  Reset();
  CHECK(Feed(R"({"type":"room-state"})") == 0);
  CHECK(Feed("garbage \"chat-") == 0);
  CHECK(Feed(std::string(5000, '[') + "\"chat-" + std::string(5000, ']')) == 0);
  CHECK(Feed(R"({"type":"chat-msg"})" + std::string(9000, ' ')) == 0);
  CHECK(Feed(R"({"type":"chat-msg"})") == 1);
  CHECK(Feed(R"({"type":"chat-msg","group":1,"from":[],"box":{}})") == 1);
  CHECK(Feed(R"({"type":"chat-group","group":"g","members":"x"})") == 1);
  CHECK(Feed(R"({"type":"chat-error","error":"\u0000\u202E"})") == 1);
  CHECK(Feed(R"({"type":"chat-whatever"})") == 1);
  CHECK(s_st.kind == CHAT_NONE);
  // An error in a group: a cleaned line, or "Chat error." when nothing is left of it.
  Peer bob(BOB, 2);
  Join({&bob});
  Feed(R"({"type":"chat-error","op":"chat-send","error":"\u0000\u202E"})");
  Feed(R"({"type":"chat-error","op":"chat-send","error":"You're  sending messages too fast."})");
  Feed(R"({"type":"chat-reported","from":"bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"})");
  const auto t = Texts();
  CHECK(t.size() == 3 && t[0] == "Chat error." && t[1] == "You're sending messages too fast." && t[2] == "Reported bob.");
}

static void test_chat_fuzz()
{
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob});
  std::vector<std::string> seeds = {
      Msg(BOB, bob.Box(GROUP, my_kx, ME, "seed message")),
      Group({picojson::value(MyMember()), picojson::value(bob.Member(GROUP, "bob"))}),
      R"({"type":"chat-error","op":"chat-send","error":"slow down"})",
      R"({"type":"chat-reported","from":"bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb"})",
  };
  std::mt19937 rng(1010);
  for (int i = 0; i < 20000; ++i)
  {
    std::string s = seeds[rng() % seeds.size()];
    const int edits = 1 + static_cast<int>(rng() % 8);
    for (int k = 0; k < edits && !s.empty(); ++k)
    {
      const size_t at = rng() % s.size();
      switch (rng() % 4)
      {
      case 0: s[at] = static_cast<char>(rng() & 0xFF); break;
      case 1: s.erase(at, 1 + rng() % 8); break;
      case 2: s.insert(at, 1, static_cast<char>(rng() & 0xFF)); break;
      case 3: s.insert(at, s.substr(rng() % s.size(), rng() % 32)); break;
      }
    }
    Feed(s);
    if (i % 997 == 0)
      Pump();
  }
  Pump();
  // Still working afterwards: back into the group with Bob, a line each way.
  Reset();
  Peer bob2(BOB, 2);
  const CC::Key32 kx2 = Join({&bob2});
  Feed(Msg(BOB, bob2.Box(GROUP, kx2, ME, "still here")));
  Pump();
  CHECK(!Texts().empty() && Texts().back() == "still here");
}

static void test_chat_key_put_back()
{
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob});
  const auto me = MyMember(my_kx, {});
  const std::string old_box = bob.Box(GROUP, my_kx, ME, "under the first key");
  Feed(Msg(BOB, old_box));
  Pump();
  const CC::GroupKey first = bob.kx;
  bob.kx = CC::GroupKeyFromSecret(Fill(77));
  bob.seq = 0;
  Feed(Group({picojson::value(me), picojson::value(bob.Member(GROUP, "bob"))}));
  Feed(Msg(BOB, bob.Box(GROUP, my_kx, ME, "under the second key")));
  Pump();
  CHECK(s_st.counters.accepted == 2);
  bob.kx = first;
  Feed(Group({picojson::value(me), picojson::value(bob.Member(GROUP, "bob"))}));
  Feed(Msg(BOB, old_box));
  Pump();
  CHECK(s_st.counters.drop_replay == 1);
  CHECK(s_st.counters.accepted == 2);
}

static void test_chat_rejoin()
{
  // AMatchGroupIsRejoinedAfterTheConnectionDrops
  Reset();
  Peer bob(BOB, 2);
  CHECK(Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match")) == 1);
  const auto keys = Pump("chat-key");
  CHECK(keys.size() == 1);
  if (keys.size() != 1)
    return;
  const auto my_kx = CC::FromHexFixed<32>(keys[0].at("kx").get<std::string>());
  const std::string first = bob.Box(MATCH, *my_kx, ME, "first");
  Feed(Msg(BOB, first, MATCH));
  Pump();
  chat_connection_lost(&s_st);
  CHECK(s_st.kind == CHAT_MATCH && s_st.rejoin_due);
  CHECK(Texts() == (std::vector<std::string>{"first", "Lost the connection to the server. Reconnecting..."}));
  CHECK(chat_send(&s_st, "hi", 2, s_now) == CHAT_NO_READERS);
  const auto rejoins = Pump("chat-rejoin");
  CHECK(rejoins.size() == 1);
  if (rejoins.size() == 1)
  {
    CHECK(rejoins[0].at("group").get<std::string>() == MATCH);
    const auto& uids = rejoins[0].at("members").get<picojson::array>();
    CHECK(uids.size() == 2 && uids[0].get<std::string>() == ME && uids[1].get<std::string>() == BOB);
  }
  CHECK(Pump("chat-rejoin").empty());
  picojson::object bob_no_key = bob.Member(MATCH, "bob");
  bob_no_key["kx"] = picojson::value();
  bob_no_key["kxSig"] = picojson::value();
  Feed(Group({picojson::value(MyMember()), picojson::value(bob_no_key)}, MATCH, "match"));
  CHECK(Texts().back() == "Reconnected.");
  CHECK(!s_st.rejoin_due && !s_st.rejoin_sent);
  const auto again = Pump("chat-key");
  CHECK(again.size() == 1 && CC::FromHexFixed<32>(again[0].at("kx").get<std::string>()) == my_kx);
  Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match"));
  Feed(Msg(BOB, first, MATCH));
  Pump();
  CHECK(s_st.counters.drop_replay == 1);
  Feed(Msg(BOB, bob.Box(MATCH, *my_kx, ME, "second"), MATCH));
  Pump();
  CHECK(Texts().back() == "second");
  CHECK(chat_send(&s_st, "hi", 2, s_now) == CHAT_SENT);
  // The match's session ends: chat-leave, and the group is gone.
  Pump();
  chat_leave_match(&s_st);
  const auto leaves = Pump("chat-leave");
  CHECK(leaves.size() == 1 && leaves[0].at("group").get<std::string>() == MATCH);
  CHECK(s_st.kind == CHAT_NONE);

  // ARefusedRejoinEndsTheGroup
  Reset();
  Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match"));
  Pump();
  chat_connection_lost(&s_st);
  CHECK(Pump("chat-rejoin").size() == 1);
  Feed(R"({"type":"chat-error","op":"chat-rejoin","error":"You are not in this chat."})");
  CHECK(s_st.kind == CHAT_NONE);
  chat_connection_lost(&s_st);
  CHECK(s_st.kind == CHAT_NONE && Texts().empty());

  // Without an answer for 100 s the group ends.
  Reset();
  Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match"));
  Pump();
  chat_connection_lost(&s_st);
  Pump();
  s_now += CHAT_REJOIN_WAIT_MS;
  Pump();
  CHECK(s_st.kind == CHAT_MATCH);
  s_now += 1;
  Pump();
  CHECK(s_st.kind == CHAT_NONE);

  // ARoomGroupComesBackWithItsRoom
  Reset();
  Peer rbob(BOB, 2);
  const CC::Key32 kx = Join({&rbob});
  Feed(Msg(BOB, rbob.Box(GROUP, kx, ME, "first")));
  Pump();
  chat_connection_lost(&s_st);
  CHECK(s_st.kind == CHAT_ROOM && s_st.rejoin_due);
  CHECK(chat_send(&s_st, "hi", 2, s_now) == CHAT_NO_READERS);
  CHECK(Pump("chat-rejoin").empty());
  picojson::object nokey = rbob.Member(GROUP, "bob");
  nokey["kx"] = picojson::value();
  nokey["kxSig"] = picojson::value();
  Feed(Group({picojson::value(MyMember()), picojson::value(nokey)}));
  CHECK(Texts() == (std::vector<std::string>{"first", "Lost the connection to the server. Reconnecting...", "Reconnected."}));
  const auto rk = Pump("chat-key");
  CHECK(rk.size() == 1 && CC::FromHexFixed<32>(rk[0].at("kx").get<std::string>()) == kx);
  Feed(Group({picojson::value(MyMember()), picojson::value(rbob.Member(GROUP, "bob"))}));
  Feed(Msg(BOB, rbob.Box(GROUP, kx, ME, "second")));
  Pump();
  CHECK(Texts().back() == "second");
  chat_connection_lost(&s_st);
  Pump();
  Feed(Group({picojson::value(MyMember())}, "mods-QVDS-3"));
  CHECK(!s_st.rejoin_due && !s_st.rejoin_sent);
  CHECK(Texts().empty());
  chat_connection_lost(&s_st);
  CHECK(s_st.kind == CHAT_ROOM);
  Feed(R"({"type":"chat-group","group":null})");
  CHECK(s_st.kind == CHAT_NONE);
}

// The budget: no public-key work with 0 (a match), at most n with n; lines that come in a match wait
// in order and are the same lines afterwards; a full queue drops; a key change drops what waits.
static void test_chat_budget()
{
  Reset();
  Peer bob(BOB, 2);
  CHECK(Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match")) == 1);
  CHECK(chat_step(&s_st, s_now, 0) == 1 && s_out.empty() && s_st.counters.pk_ops == 0);
  int steps = 0;
  while (chat_step(&s_st, s_now, 1))
    ++steps;
  // Our X25519 public key, Bob's kxSig, the pair key, our kxSig: 4 operations, 1 per step.
  std::printf("   group setup: %u public-key operations (%d steps with 1 each before the last)\n", s_st.counters.pk_ops, steps);
  CHECK(s_st.counters.pk_ops == 4 && steps == 3);
  const auto keys = Pump("chat-key");
  CHECK(keys.size() == 1);
  if (keys.size() != 1)
    return;
  const auto kx = *CC::FromHexFixed<32>(keys[0].at("kx").get<std::string>());
  CC::Sig64 sig = *CC::FromHexFixed<64>(keys[0].at("sig").get<std::string>());
  // mm echoes our key: recognised as ours without a verification.
  const uint32_t before = s_st.counters.pk_ops;
  Feed(Group({picojson::value(MyMember(kx, sig)), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match"));
  CHECK(chat_step(&s_st, s_now, 0) == 0 && s_st.counters.pk_ops == before && s_out.empty());

  // In a match: 10 lines arrive, 8 wait, 2 are dropped; nothing is verified until the budget comes.
  for (int i = 0; i < 10; ++i)
  {
    Feed(Msg(BOB, bob.Box(MATCH, kx, ME, "line " + std::to_string(i)), MATCH));
    s_now += 10;
    CHECK(chat_step(&s_st, s_now, 0) == 1);
  }
  CHECK(s_st.counters.drop_queue == 2 && s_st.counters.pk_ops == before && Texts().empty());
  int menu_steps = 0;
  while (chat_step(&s_st, s_now, 1))
    ++menu_steps;
  CHECK(menu_steps == 7 && s_st.counters.accepted == 8 && s_st.counters.pk_ops == before + 8);
  const auto t = Texts();
  CHECK(t.size() == CHAT_MAX_LINES && t.front() == "line 2" && t.back() == "line 7");

  // A line waiting when Bob's key changes is dropped (upstream would have shown it). (10 s later:
  // the burst above emptied Bob's receive allowance.)
  s_now += 10000;
  Feed(Msg(BOB, bob.Box(MATCH, kx, ME, "before the change"), MATCH));
  bob.kx = CC::GroupKeyFromSecret(Fill(88));
  bob.seq = 0;
  Feed(Group({picojson::value(MyMember(kx, sig)), picojson::value(bob.Member(MATCH, "bob"))}, MATCH, "match"));
  Feed(Msg(BOB, bob.Box(MATCH, kx, ME, "after the change"), MATCH));
  Pump();
  CHECK(s_st.counters.drop_stale == 1);
  CHECK(Texts().back() == "after the change");

  // A line waiting when the connection drops is dropped too.
  Feed(Msg(BOB, bob.Box(MATCH, kx, ME, "lost"), MATCH));
  chat_connection_lost(&s_st);
  Pump();
  CHECK(s_st.counters.drop_stale == 2);
}

static void test_chat_hidden()
{
  Reset();
  Peer bob(BOB, 2), carol(CAROL, 3);
  Join({&bob, &carol});
  const std::string file = std::string("{\"hidden\": [\"not-a-uid\", 5, \"") + BOB + "\"]}";
  CHECK(chat_hidden_contains(file.data(), static_cast<uint32_t>(file.size()), BOB) == 1);
  CHECK(chat_hidden_contains(file.data(), static_cast<uint32_t>(file.size()), CAROL) == 0);
  CHECK(chat_hidden_contains("[]", 2, BOB) == -1);
  CHECK(chat_hidden_contains("{\"hidden\":{}}", 13, BOB) == -1);
  CHECK(chat_hidden_apply(&s_st, file.data(), static_cast<uint32_t>(file.size())) == 0);
  CHECK(chat_member(&s_st, 1)->hidden && !chat_member(&s_st, 2)->hidden && !chat_all_others_hidden(&s_st));
  chat_set_hidden(&s_st, CAROL, 1);
  CHECK(chat_all_others_hidden(&s_st));
  CHECK(chat_hidden_apply(&s_st, "{\"hidden\"", 9) == -1 && chat_member(&s_st, 2)->hidden);  // damaged: kept
  // Only the first 500 uids count.
  std::string big = "{\"hidden\":[";
  for (int i = 0; i < 500; ++i)
  {
    char u[40];
    std::snprintf(u, sizeof u, "%s\"%08x-0000-4000-8000-000000000000\"", i ? "," : "", i);
    big += u;
  }
  big += std::string(",\"") + BOB + "\"]}";
  CHECK(chat_hidden_contains(big.data(), static_cast<uint32_t>(big.size()), BOB) == 0);
  CHECK(chat_hidden_contains(big.data(), static_cast<uint32_t>(big.size()), "000001f3-0000-4000-8000-000000000000") == 1);
  // A new member starts unignored; members_serial says when to apply the file again.
  const uint32_t serial = s_st.members_serial;
  Feed(Group({picojson::value(MyMember()), picojson::value(bob.Member(GROUP, "bob"))}));
  CHECK(s_st.members_serial != serial && chat_member(&s_st, 1)->hidden);

  // An ignored player's lines arrive marked, so the Wii leaves them out; the others' are not.
  Reset();
  Peer bob2(BOB, 2), carol2(CAROL, 3);
  const CC::Key32 my_kx = Join({&bob2, &carol2});
  CHECK(chat_hidden_apply(&s_st, file.data(), static_cast<uint32_t>(file.size())) == 0);
  Feed(Msg(BOB, bob2.Box(GROUP, my_kx, ME, "from bob")));
  Feed(Msg(CAROL, carol2.Box(GROUP, my_kx, ME, "from carol")));
  Pump();
  CHECK(chat_line_count(&s_st) == 2 && chat_line(&s_st, 0)->hidden && std::string(chat_line(&s_st, 0)->text) == "from bob" &&
        !chat_line(&s_st, 1)->hidden);
}

// Two of ours in a match group through a pretend mm: both ends of the protocol in C, one public-key
// operation per frame, as on a Wii's menus.
static void test_chat_two_wiis()
{
  struct Side
  {
    ChatState st;
    std::vector<std::string> out;
  };
  static Side a, b;
  const char* ua = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
  const char* ub = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
  const auto cap = [](void* ctx, const char* json, uint32_t len) { static_cast<Side*>(ctx)->out.emplace_back(json, len); };
  const auto f1 = Fill(1), f2 = Fill(2), r1 = Fill(3), r2 = Fill(4);
  chat_init(&a.st, f1.data(), r1.data(), ua, cap, nullptr, &a);
  chat_init(&b.st, f2.data(), r2.data(), ub, cap, nullptr, &b);
  // mm's group: each member's kx as published.
  std::string kx[2] = {"", ""}, sg[2] = {"", ""};
  const auto group_json = [&](const char* you) {
    picojson::array members;
    const char* uids[2] = {ua, ub};
    const ChatState* sts[2] = {&a.st, &b.st};
    for (int i = 0; i < 2; ++i)
    {
      picojson::object m;
      m["uid"] = picojson::value(uids[i]);
      m["displayName"] = picojson::value(i ? "wii b" : "wii a");
      m["connectCode"] = picojson::value(i ? "WIIB#2" : "WIIA#1");
      m["idKey"] = picojson::value(chat_key_hex(sts[i]));
      m["kx"] = kx[i].empty() ? picojson::value() : picojson::value(kx[i]);
      m["kxSig"] = sg[i].empty() ? picojson::value() : picojson::value(sg[i]);
      members.emplace_back(m);
    }
    picojson::object o;
    o["type"] = picojson::value("chat-group");
    o["group"] = picojson::value(MATCH);
    o["kind"] = picojson::value("match");
    o["you"] = picojson::value(you);
    o["members"] = picojson::value(members);
    return Json(o);
  };
  const auto broadcast = [&] {
    const std::string ga = group_json(ua), gb = group_json(ub);
    chat_on_server_message(&a.st, ga.data(), static_cast<uint32_t>(ga.size()), 0);
    chat_on_server_message(&b.st, gb.data(), static_cast<uint32_t>(gb.size()), 0);
  };
  // mm: chat-key updates the group; chat-send becomes chat-msg for each box.
  const auto relay = [&](Side& from, int idx, Side& to, const char* from_uid, const char* to_uid) {
    for (const std::string& json : from.out)
    {
      picojson::value v;
      picojson::parse(v, json);
      auto& o = v.get<picojson::object>();
      const std::string type = o["type"].get<std::string>();
      if (type == "chat-key")
      {
        kx[idx] = o["kx"].get<std::string>();
        sg[idx] = o["sig"].get<std::string>();
        broadcast();
      }
      else if (type == "chat-send")
      {
        for (auto& [uid, box] : o["boxes"].get<picojson::object>())
        {
          CHECK(uid == to_uid);
          const std::string m = std::string("{\"type\":\"chat-msg\",\"group\":\"") + MATCH + "\",\"from\":\"" + from_uid +
                                "\",\"box\":\"" + box.get<std::string>() + "\"}";
          chat_on_server_message(&to.st, m.data(), static_cast<uint32_t>(m.size()), 0);
        }
      }
    }
    from.out.clear();
  };
  broadcast();
  int frames = 0;
  for (; frames < 50; ++frames)
  {
    const int wa = chat_step(&a.st, frames * 16, 1), wb = chat_step(&b.st, frames * 16, 1);
    relay(a, 0, b, ua, ub);
    relay(b, 1, a, ub, ua);
    if (!wa && !wb && chat_member(&a.st, 1)->has_pair && chat_member(&b.st, 0)->has_pair && a.out.empty() &&
        b.out.empty())
      break;
  }
  std::printf("   two of ours, 1 public-key operation per frame: both can read after %d frames\n", frames + 1);
  CHECK(chat_member(&a.st, 1)->has_pair && chat_member(&b.st, 0)->has_pair);
  CHECK(chat_send(&a.st, "ggs", 3, 2000) == CHAT_SENT);
  CHECK(chat_send(&b.st, U8(U"well played ねこ").c_str(), static_cast<uint32_t>(U8(U"well played ねこ").size()), 2000) == CHAT_SENT);
  for (int i = 0; i < 6; ++i)
  {
    chat_step(&a.st, 3000, 1);
    chat_step(&b.st, 3000, 1);
    relay(a, 0, b, ua, ub);
    relay(b, 1, a, ub, ua);
  }
  CHECK(chat_line_count(&b.st) == 2 && std::string(chat_line(&b.st, 1)->text) == "ggs" &&
        std::string(chat_line(&b.st, 1)->name) == "wii a");
  CHECK(chat_line_count(&a.st) == 2 && std::string(chat_line(&a.st, 1)->text) == U8(U"well played ねこ"));
}

// ---------------------------------------------------------------------------------------------
// Quick chat (upstream QuickChatTest.cpp: the file and the presses)

static void test_quick_chat()
{
  const auto json = [](const std::vector<std::string>& messages, int version = 1) {
    std::string out = "{\"version\": " + std::to_string(version) + ", \"messages\": [";
    for (size_t i = 0; i < messages.size(); ++i)
      out += (i ? ", \"" : "\"") + messages[i] + "\"";
    return out + "]}";
  };
  static ChatQcMessages m, untouched;
  std::vector<std::string> v(16, "");
  v[0] = "  gg  wp ";
  v[5] = "\\u202eflip";
  v[15] = U8(U"ねこ");
  std::string j = json(v);
  CHECK(chat_qc_parse(j.data(), static_cast<uint32_t>(j.size()), &m) == 0);
  CHECK(std::string(m.text[0]) == "gg wp" && std::string(m.text[5]) == "flip" && std::string(m.text[15]) == U8(U"ねこ") &&
        m.text[1][0] == 0);
  v.assign(16, "");
  v[3] = std::string(150, 'a');
  j = json(v);
  CHECK(chat_qc_parse(j.data(), static_cast<uint32_t>(j.size()), &m) == 0 && std::strlen(m.text[3]) == 100);
  const std::string bad[] = {json(std::vector<std::string>(15, "a")), json(std::vector<std::string>(17, "a")),
                             json(std::vector<std::string>(16, "a"), 2),
                             "{\"version\": 1, \"messages\": [1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]}", "[]", "not json"};
  for (const std::string& b : bad)
    CHECK(chat_qc_parse(b.data(), static_cast<uint32_t>(b.size()), &untouched) == -1);

  // The defaults are the launcher's (its golden file).
  std::ifstream f(upstream_dir + "/launcher/src-tauri/crates/common/tests/golden/quick_chat.json", std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  picojson::value g;
  CHECK(picojson::parse(g, ss.str()).empty());
  if (g.is<picojson::object>())
  {
    const auto& d = g.get<picojson::object>().at("constants").get<picojson::array>()[0].get<picojson::object>().at("DEFAULT_QUICK_CHAT").get<picojson::array>();
    int same = 0;
    for (int i = 0; i < 16; ++i)
      same += d[i].get<std::string>() == chat_qc_defaults[i];
    CHECK(d.size() == 16 && same == 16);
  }

  // Presses (QuickChatTest's Some(): Up/Up "ggs", Up/Right "one more?", Left/Down "brb").
  std::memset(&m, 0, sizeof m);
  std::strcpy(m.text[chat_qc_index(CHAT_QC_UP, CHAT_QC_UP)], "ggs");
  std::strcpy(m.text[chat_qc_index(CHAT_QC_UP, CHAT_QC_RIGHT)], "one more?");
  std::strcpy(m.text[chat_qc_index(CHAT_QC_LEFT, CHAT_QC_DOWN)], "brb");
  ChatQuick q{};
  CHECK(chat_qc_press(&q, &m, CHAT_QC_UP, 1000) == -1 && q.open && q.group == CHAT_QC_UP);
  int idx = chat_qc_press(&q, &m, CHAT_QC_RIGHT, 1030);
  CHECK(idx >= 0 && std::string(m.text[idx]) == "one more?");
  chat_qc_result(&q, 1);
  CHECK(!q.open);
  CHECK(chat_qc_press(&q, &m, CHAT_QC_LEFT, 1050) == -1 && q.open && q.group == CHAT_QC_LEFT);
  q = {};
  chat_qc_press(&q, &m, CHAT_QC_UP, 1000);
  idx = chat_qc_press(&q, &m, CHAT_QC_UP, 1000);
  CHECK(idx >= 0 && std::string(m.text[idx]) == "ggs");
  q = {};
  CHECK(chat_qc_press(&q, &m, CHAT_QC_RIGHT, 1000) == -1 && !q.open);  // empty group
  chat_qc_press(&q, &m, CHAT_QC_LEFT, 1000);
  CHECK(q.open && chat_qc_press(&q, &m, CHAT_QC_UP, 1010) == -1 && !q.open);  // unset slot closes
  chat_qc_press(&q, &m, CHAT_QC_UP, 1020);
  CHECK(q.open);
  q = {};
  chat_qc_press(&q, &m, CHAT_QC_UP, 1000);
  CHECK(chat_qc_tick(&q, 1000 + CHAT_QC_OPEN_MS - 1, 1) && !chat_qc_tick(&q, 1000 + CHAT_QC_OPEN_MS, 1));
  chat_qc_press(&q, &m, CHAT_QC_UP, 1000);
  CHECK(chat_qc_press(&q, &m, CHAT_QC_CANCEL, 1010) == -1 && !q.open);
  chat_qc_press(&q, &m, CHAT_QC_UP, 1000);
  CHECK(!chat_qc_tick(&q, 1001, 0));  // not usable any more
  q = {};
  chat_qc_press(&q, &m, CHAT_QC_LEFT, 1000);
  idx = chat_qc_press(&q, &m, CHAT_QC_DOWN, 1000);
  CHECK(std::string(m.text[idx]) == "brb");
  chat_qc_result(&q, 0);  // refused (too fast): stays open
  CHECK(q.open);
  CHECK(chat_qc_any(&m) && !chat_qc_any(&untouched));

  // A quick message through the chat as BO's player receives it.
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob});
  ChatQcMessages defaults;
  chat_qc_set_defaults(&defaults);
  q = {};
  chat_qc_press(&q, &defaults, CHAT_QC_RIGHT, s_now);
  idx = chat_qc_press(&q, &defaults, CHAT_QC_DOWN, s_now);
  CHECK(idx == 6);
  chat_qc_result(&q, chat_send(&s_st, defaults.text[idx], static_cast<uint32_t>(std::strlen(defaults.text[idx])), s_now) == CHAT_SENT);
  const auto sends = Pump("chat-send");
  CHECK(sends.size() == 1 && !q.open);
  if (sends.size() == 1)
  {
    const auto p = OpenFor(sends[0], bob, my_kx);
    CHECK(p && p->text == "nerf jigglypuff");
  }
}

// ---------------------------------------------------------------------------------------------
// Quick chat on the controllers (upstream QuickChatTest.cpp's FilterPad cases, through chat_qc_pads)

namespace
{
struct Pads
{
  ChatQcPads p;
  ChatQcMessages m;
  uint32_t mask[4];
  // One frame with port `port`'s buttons; the bits that reach the game for that port.
  uint32_t Frame(uint32_t buttons, uint32_t now, int usable = 1, int port = 0)
  {
    uint32_t b[4] = {0, 0, 0, 0};
    b[port] = buttons;
    chat_qc_pads(&p, &s_st, &m, b, usable, now, mask);
    return buttons & ~mask[port];
  }
};

void Some(ChatQcMessages* m)
{
  std::memset(m, 0, sizeof *m);
  std::strcpy(m->text[chat_qc_index(CHAT_QC_UP, CHAT_QC_UP)], "ggs");
  std::strcpy(m->text[chat_qc_index(CHAT_QC_UP, CHAT_QC_RIGHT)], "one more?");
  std::strcpy(m->text[chat_qc_index(CHAT_QC_LEFT, CHAT_QC_DOWN)], "brb");
}
}  // namespace

static void test_quick_chat_pads()
{
  static Pads t;
  const uint32_t A = 0x100;
  Reset();
  Peer bob(BOB, 2);
  const CC::Key32 my_kx = Join({&bob}, "mode.direct-2026-12-22T10:00:00.000Z-1a2", "match");

  // LeavesTheDpadAloneWhenItCantBeUsed: not usable, the D-pad reaches the game and opens nothing.
  chat_qc_pads_init(&t.p);
  Some(&t.m);
  CHECK(t.Frame(CHAT_PAD_UP | A, 1000, 0) == (CHAT_PAD_UP | A) && !t.p.menu.open);

  // OpensAGroupAndSendsItsMessage
  chat_qc_pads_init(&t.p);
  t.Frame(0, 990);
  CHECK(t.Frame(CHAT_PAD_UP | A, 1000) == A);  // the D-pad never reaches the game; the rest does
  CHECK(t.p.menu.open && t.p.menu.group == CHAT_QC_UP);
  CHECK(t.Frame(CHAT_PAD_UP, 1010) == 0 && t.p.menu.open && t.p.chosen == 0);  // held: one press
  t.Frame(0, 1020);
  t.Frame(CHAT_PAD_RIGHT, 1030);
  CHECK(!t.p.menu.open && t.p.chosen == 1 && t.p.last_index == chat_qc_index(CHAT_QC_UP, CHAT_QC_RIGHT) &&
        t.p.last_result == CHAT_SENT && t.p.notice == 0);
  t.Frame(0, 1040);
  t.Frame(CHAT_PAD_LEFT, 1050);
  CHECK(t.p.menu.open && t.p.menu.group == CHAT_QC_LEFT);
  {
    // What was sent is an ordinary line, as BO's player opens it.
    const auto sends = Pump("chat-send");
    CHECK(sends.size() == 1);
    if (sends.size() == 1)
    {
      const auto p = OpenFor(sends[0], bob, my_kx, "mode.direct-2026-12-22T10:00:00.000Z-1a2");
      CHECK(p && p->text == "one more?");
    }
    CHECK(chat_line_count(&s_st) == 1 && chat_line(&s_st, 0)->kind == CHAT_LINE_OWN &&
          std::string(chat_line(&s_st, 0)->text) == "one more?");
  }

  // ClosesAfterAWhileOrOnB
  chat_qc_pads_init(&t.p);
  t.Frame(CHAT_PAD_UP, 2000);
  CHECK(t.p.menu.open);
  t.Frame(0, 2000 + CHAT_QC_OPEN_MS);
  CHECK(!t.p.menu.open);
  chat_qc_pads_init(&t.p);
  t.Frame(CHAT_PAD_UP, 3000);
  CHECK(t.Frame(CHAT_PAD_B, 3010) == 0 && !t.p.menu.open);  // B closes and is kept from the game
  CHECK(t.Frame(CHAT_PAD_B, 3020) == 0);                    // until it is let go
  CHECK(t.Frame(0, 3030) == 0);
  CHECK(t.Frame(CHAT_PAD_B, 3040) == CHAT_PAD_B && t.p.chosen == 0);
  // B with no group open is the game's (the CSS's hold-B-to-leave).
  CHECK(t.Frame(CHAT_PAD_B, 3050) == CHAT_PAD_B);

  // EmptyGroupsDontOpenAndEmptySlotsClose, through the pad
  chat_qc_pads_init(&t.p);
  t.Frame(CHAT_PAD_RIGHT, 4000);
  CHECK(!t.p.menu.open);
  t.Frame(0, 4010);
  t.Frame(CHAT_PAD_LEFT, 4020);
  t.Frame(0, 4030);
  t.Frame(CHAT_PAD_UP, 4040);  // Left's Up is unset: closes, nothing sent
  CHECK(!t.p.menu.open && t.p.chosen == 0);

  // Two presses in one frame (two controllers): the first opens, the second sends (SameDirectionTwice).
  chat_qc_pads_init(&t.p);
  {
    uint32_t b[4] = {CHAT_PAD_UP, 0, 0, CHAT_PAD_UP};
    chat_qc_pads(&t.p, &s_st, &t.m, b, 1, 5000, t.mask);
    CHECK(t.p.chosen == 1 && t.p.last_index == 0 && t.mask[0] == CHAT_PAD_DPAD && t.mask[3] == CHAT_PAD_DPAD &&
          t.mask[1] == CHAT_PAD_DPAD);
  }
  Pump();

  // AFailedSendStaysOpen: too fast (5 in 5 s), with why under it; sent again later clears it.
  chat_qc_pads_init(&t.p);
  uint32_t now = 10000;
  for (int i = 0; i < 6 && !t.p.menu.open; ++i)
  {
    t.Frame(CHAT_PAD_LEFT, now);
    t.Frame(0, now + 10);
    t.Frame(CHAT_PAD_DOWN, now + 20);
    t.Frame(0, now + 30);
    Pump();
    now += 100;
  }
  CHECK(t.p.chosen == 6 && t.p.last_result == CHAT_TOO_FAST && t.p.menu.open && t.p.notice == CHAT_TOO_FAST &&
        std::string(chat_qc_notice_text(t.p.notice)) == "You're sending messages too fast.");
  t.Frame(0, now + CHAT_QC_OPEN_MS);
  CHECK(!t.p.menu.open && t.p.notice == 0);  // the notice goes with the group
  Pump();

  // Nobody can read chat yet: no other member's key.
  Reset();
  Feed(Group({picojson::value(MyMember())}, "mode.direct-2026-12-22T10:00:00.000Z-1a3", "match"));
  Pump();
  chat_qc_pads_init(&t.p);
  t.Frame(CHAT_PAD_UP, 1000);
  t.Frame(0, 1010);
  t.Frame(CHAT_PAD_UP, 1020);
  CHECK(t.p.menu.open && t.p.notice == CHAT_NO_READERS &&
        std::string(chat_qc_notice_text(t.p.notice)) == "Nobody can read chat yet.");
  // Not usable any more (left the CSS): the group closes and the D-pad is the game's again.
  CHECK(t.Frame(CHAT_PAD_DOWN, 1030, 0) == CHAT_PAD_DOWN && !t.p.menu.open);

  // Each of the 16 defaults goes out as itself.
  Reset();
  Peer bob3(BOB, 2);
  const CC::Key32 kx3 = Join({&bob3}, "mode.direct-2026-12-22T10:00:00.000Z-1a4", "match");
  chat_qc_pads_init(&t.p);
  chat_qc_set_defaults(&t.m);
  int same = 0;
  now = 100000;
  static const uint32_t dirs[4] = {CHAT_PAD_UP, CHAT_PAD_RIGHT, CHAT_PAD_DOWN, CHAT_PAD_LEFT};
  for (int i = 0; i < 16; ++i)
  {
    t.Frame(dirs[i / 4], now);
    t.Frame(0, now + 16);
    t.Frame(dirs[i % 4], now + 32);
    t.Frame(0, now + 48);
    const auto sends = Pump("chat-send");
    if (sends.size() == 1)
    {
      const auto p = OpenFor(sends[0], bob3, kx3, "mode.direct-2026-12-22T10:00:00.000Z-1a4");
      same += p && p->text == chat_qc_defaults[i];
    }
    now += 2100;  // under mm's 30 a minute
  }
  CHECK(same == 16 && t.p.chosen == 16);
}

int main(int argc, char** argv)
{
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2)
  {
    std::printf("usage: chat_tests <upstream/brawlonline.net>\n");
    return 2;
  }
  upstream_dir = argv[1];
  const struct
  {
    const char* name;
    void (*fn)();
  } tests[] = {
      {"crypto: docs/chat-protocol.md section 4 vectors", test_vectors},
      {"crypto: upstream ChatCryptoTest cases", test_crypto_ported},
      {"crypto: against upstream ChatCrypto.cpp on random input; identity file; generator", test_crypto_differential},
      {"text: upstream ChatTextTest cases", test_text_ported},
      {"text: against upstream ChatText.cpp", test_text_differential},
      {"chat: exchange in a room (BO peer)", test_chat_exchange},
      {"chat: forged, replayed, misaddressed", test_chat_refuses},
      {"chat: rate limits", test_chat_rate},
      {"chat: members and keys", test_chat_members_keys},
      {"chat: bad groups", test_chat_bad_groups},
      {"chat: hostile JSON", test_chat_hostile_json},
      {"chat: fuzzed server messages", test_chat_fuzz},
      {"chat: a key put back does not replay", test_chat_key_put_back},
      {"chat: rejoin (match, refused, timeout, room)", test_chat_rejoin},
      {"chat: public-key budget, the match queue", test_chat_budget},
      {"chat: ignore list", test_chat_hidden},
      {"chat: two of ours through a pretend mm", test_chat_two_wiis},
      {"quick chat: file, defaults, presses, sent as chat", test_quick_chat},
      {"quick chat: the controllers (pad filter, B, refusals, all 16 sent)", test_quick_chat_pads},
  };
  for (const auto& t : tests)
  {
    const int before = g_failures;
    std::printf("== %s\n", t.name);
    t.fn();
    std::printf("   %s\n", g_failures == before ? "ok" : "FAILED");
  }
  std::printf("%d checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
