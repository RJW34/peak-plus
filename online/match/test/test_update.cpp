// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// The auto-updater's portable half: the vendored SHA-256 and
// Ed25519 against their published vectors (FIPS 180-2 examples, RFC 8032 section 7.1 tests 1-3), the
// signed manifest and the rule for taking it (online/update.c), the URLs and HTTP pieces the Wii's
// state machine uses, and the slot files PPS1 reads at boot (online/update_slots.c) with the chat
// module's line in installed.txt. The Wii's half
// (the socket, the card, online/wii/update.cpp) is checked in Dolphin.
#include "test_util.h"
#include <algorithm>
#include <cstring>

extern "C" {
#include "update.h"
#include "update_slots.h"
#include "crypto/sha256.h"
#include "crypto/monocypher.h"
#include "update_key.h"
}

namespace {

std::vector<uint8_t> unhex(const char* h)
{
  std::vector<uint8_t> v;
  for (size_t i = 0; h[i] && h[i + 1]; i += 2)
  {
    auto d = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    v.push_back((uint8_t)(d(h[i]) * 16 + d(h[i + 1])));
  }
  return v;
}

// Bytes as plain hex digits (test_util.h's hex spaces them)
std::string hexs(const void* p, size_t n)
{
  std::string s = hex(p, n);
  s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
  return s;
}

std::string sha(const void* p, size_t n)
{
  uint8_t d[32];
  PpwSha256 c;
  ppw_sha256_init(&c);
  ppw_sha256_update(&c, p, n);
  ppw_sha256_final(&c, d);
  return hexs(d, 32);
}

// Made by a one-off script with tools/sign_manifest.py's build_manifest and Python's cryptography:
// the test key's private half is SHA-256("Peak+ updater PC test key, not a release key"). M_NO_CHAT is
// the layout of the releases before the chat module (no "extraFiles").
static const char* TEST_PUBLIC_HEX = "10fa08ee575a78bcd70b50a523c2d2e69c71d1a789a84c4db523808f767ad175";
static const char* M_OK =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_OK = "01a4e919a57e6b7310db2e056b0bd9556c9fa24995bf7c157e8234da34eee0959135dc4904bf42d604df9aecdc40c45af45dcbcf6c0d06f69b6e611cbbc4eb04";
static const char* M_FORMAT2 =
    "{\n"
    " \"format\": 2,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_FORMAT2 = "c975001a1bca66dc2544cc57d481ca5cd86123f1438d1597c7b3204065fb5205a961601be013232b68151540e565fb4e919241071ef1b45373eff8068600b304";
static const char* M_NO_CHAT =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_NO_CHAT = "a07b84ab9174eb4b0ddb6dc3f2e43c7fd81d1c86d743ea6d8f22e60687e8a43ef74e4d6bb141872b6e8b30c4767dd4b0af85ca187c0bca1406b5858ee7f46d0d";
static const char* M_OTHER_FILE =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"Other.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_OTHER_FILE = "e986f8f9505f45dca4a49dd69372b5a329684daec0b17013e19f582f7d9c19e7984819090dd96472a80b22c8d3bd6d9c1daa5c7454a598bc05f7fd69afff6903";
static const char* M_SAME_FILE_TWICE =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_SAME_FILE_TWICE = "ae6928c7712001ce4f06755d33054681567b56ee078c5fea66a1f570d6c39053931c02b887af79eba54d9c5ec5eb4e52d8a68c68831cd346cb5395167f34fc08";
static const char* M_NO_HASH =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"url\": \"f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_NO_HASH = "f950e0cb2187cd7882c91e7099b2a439f14cb5f7dce1672b4ee8c9062e4c17f43282acddf893a179653e1c7c2add8a62034617c4f77bbfbdfecb02d739f96309";
static const char* M_ABS_URL =
    "{\n"
    " \"format\": 1,\n"
    " \"serial\": 38,\n"
    " \"channel\": \"stable\",\n"
    " \"version\": \"v0.4.1\",\n"
    " \"brawlOnline\": \"0.2.64\",\n"
    " \"brawlOnlineCommit\": \"9e3d7a67426a1a33a576bf0405b7124010f249d7\",\n"
    " \"netcode\": 2,\n"
    " \"ppom\": 15,\n"
    " \"api\": 5,\n"
    " \"pps1\": 5,\n"
    " \"notes\": \"Follows Brawl Online 0.2.64\",\n"
    " \"files\": [\n"
    "  {\n"
    "   \"name\": \"PPWNET_main.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549\",\n"
    "   \"url\": \"f/0990e2ee6b40f728d363112e083c1af83dbd0258fee50d8d4a8121f047be3549.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPWUPD.rel\",\n"
    "   \"size\": 13,\n"
    "   \"sha256\": \"97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89\",\n"
    "   \"url\": \"f/97de0b66b6770b4f7566dc287345008756227192672dbcb1eb17bca148b5bc89.rel\"\n"
    "  },\n"
    "  {\n"
    "   \"name\": \"PPOnlineMain.rel\",\n"
    "   \"size\": 9,\n"
    "   \"sha256\": \"a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7\",\n"
    "   \"url\": \"f/a034e5d07cdf605f89d7825b88f2d35e2240493cf59f1c1926935cdc3bdec4d7.rel\"\n"
    "  }\n"
    " ],\n"
    " \"extraFiles\": [\n"
    "  {\n"
    "   \"name\": \"PPWCHAT.rel\",\n"
    "   \"size\": 17,\n"
    "   \"sha256\": \"f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4\",\n"
    "   \"url\": \"http://10.0.0.2:8080/m/f/f5fbda397ce58b8d728b81f62b84ce6b471e16df0b7351987efa17c0f6ab00d4.rel\"\n"
    "  }\n"
    " ]\n"
    "}\n";
static const char* S_ABS_URL = "2607dbdf006a3f4c2af3126b5b25377eee1a4d702535490e236e520141479041ebcb09da5966f92c7387c66afb51b28f7d6303503e0b58d01431dcfb352dec01";

int check(const char* text, const char* sigHex, const uint8_t* key, const char* channel, uint32_t installed,
          uint32_t bad, uint32_t pps1, UpdManifest* m)
{
  const std::vector<uint8_t> sig = unhex(sigHex);
  return upd_manifest_check(text, (uint32_t)std::strlen(text), sig.data(), key, channel, installed, bad, pps1, m);
}

void test_sha256()
{
  CHECK(sha("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(sha("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const char* two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  CHECK(sha(two, std::strlen(two)) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  // A million 'a', fed in uneven pieces as the Wii feeds TCP reads (the 8 KB card chunk, 2 KB reads).
  std::vector<uint8_t> a(1000000, 'a');
  PpwSha256 c;
  uint8_t d[32];
  ppw_sha256_init(&c);
  for (size_t at = 0, step = 1; at < a.size(); at += step, step = step * 7 % 8191 + 1)
    ppw_sha256_update(&c, a.data() + at, std::min(step, a.size() - at));
  ppw_sha256_final(&c, d);
  CHECK(hexs(d, 32) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  CHECK(sha(a.data(), a.size()) == hexs(d, 32));
}

void test_ed25519()
{
  // RFC 8032 section 7.1, tests 1-3 (public key, message, signature).
  const char* v[3][3] = {
      {"d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
       "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
      {"3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
       "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
      {"fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
       "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
  };
  for (auto& t : v)
  {
    std::vector<uint8_t> pk = unhex(t[0]), msg = unhex(t[1]), sig = unhex(t[2]);
    CHECK(crypto_ed25519_check(sig.data(), pk.data(), msg.data(), msg.size()) == 0);
    // Any change is refused: a signature bit, the message, the key, S pushed past the group order.
    sig[5] ^= 0x10;
    CHECK(crypto_ed25519_check(sig.data(), pk.data(), msg.data(), msg.size()) != 0);
    sig[5] ^= 0x10;
    std::vector<uint8_t> longer = msg;
    longer.push_back(0);
    CHECK(crypto_ed25519_check(sig.data(), pk.data(), longer.data(), longer.size()) != 0);
    pk[0] ^= 1;
    CHECK(crypto_ed25519_check(sig.data(), pk.data(), msg.data(), msg.size()) != 0);
    pk[0] ^= 1;
    sig[63] |= 0xf0;
    CHECK(crypto_ed25519_check(sig.data(), pk.data(), msg.data(), msg.size()) != 0);
  }
  // The compiled-in key is the release key, labelled so.
  CHECK(std::strcmp(UPDATE_KEY_NAME, "release key") == 0);
}

void test_manifest()
{
  const std::vector<uint8_t> key = unhex(TEST_PUBLIC_HEX);
  UpdManifest m;
  CHECK(check(M_OK, S_OK, key.data(), "stable", 37, 0, 5, &m) == UPD_TAKE);
  CHECK(m.format == 1 && m.serial == 38 && m.pps1 == 5 && m.api == 5 && m.netcode == 2 && m.ppom == 15);
  CHECK(std::strcmp(m.channel, "stable") == 0 && std::strcmp(m.version, "v0.4.1") == 0);
  CHECK(std::strcmp(m.brawl_online, "0.2.64") == 0 && std::strcmp(m.notes, "Follows Brawl Online 0.2.64") == 0);
  CHECK(m.size[UPD_MAIN] == 17 && m.size[UPD_UPD] == 13 && m.size[UPD_PPO] == 9 && m.size[UPD_CHAT] == 17);
  CHECK(hexs(m.sha256[UPD_MAIN], 32) == sha("main module bytes", 17));
  CHECK(hexs(m.sha256[UPD_UPD], 32) == sha("updater bytes", 13));
  CHECK(hexs(m.sha256[UPD_PPO], 32) == sha("ppo bytes", 9));
  CHECK(hexs(m.sha256[UPD_CHAT], 32) == sha("chat module bytes", 17));
  CHECK(std::strcmp(m.url[UPD_UPD], ("f/" + sha("updater bytes", 13) + ".rel").c_str()) == 0);
  CHECK(std::strcmp(m.url[UPD_MAIN], ("f/" + sha("main module bytes", 17) + ".rel").c_str()) == 0);
  CHECK(std::strcmp(m.url[UPD_CHAT], ("f/" + sha("chat module bytes", 17) + ".rel").c_str()) == 0);
  CHECK(check(M_OK, S_OK, key.data(), "stable", 0, 0, 5, &m) == UPD_TAKE);  // only the factory files

  // Signature: one byte of the manifest, one of the signature, another key (the release key
  // did not sign the fixtures), and a signature for another manifest.
  std::string t = M_OK;
  t[t.find("38")] = '9';  // serial 98
  CHECK(upd_manifest_check(t.c_str(), (uint32_t)t.size(), unhex(S_OK).data(), key.data(), "stable", 37, 0, 5, &m) ==
        UPD_BAD_SIGNATURE);
  CHECK(m.serial == 0);  // nothing unsigned is parsed
  std::vector<uint8_t> sig = unhex(S_OK);
  sig[0] ^= 1;
  CHECK(upd_manifest_check(M_OK, (uint32_t)std::strlen(M_OK), sig.data(), key.data(), "stable", 37, 0, 5, &m) ==
        UPD_BAD_SIGNATURE);
  CHECK(check(M_OK, S_OK, UPDATE_PUBLIC_KEY, "stable", 37, 0, 5, &m) == UPD_BAD_SIGNATURE);
  CHECK(check(M_OK, S_FORMAT2, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_SIGNATURE);
  CHECK(upd_manifest_check(M_OK, 0, unhex(S_OK).data(), key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_SIGNATURE);

  // The rule: the channel, a serial above everything on the card (a replayed manifest is not), the
  // serial two boots failed with, a PPS1 too old for it.
  CHECK(check(M_OK, S_OK, key.data(), "beta", 37, 0, 5, &m) == UPD_OTHER_CHANNEL);
  CHECK(check(M_OK, S_OK, key.data(), "stable", 38, 0, 5, &m) == UPD_NOT_NEWER);
  CHECK(check(M_OK, S_OK, key.data(), "stable", 40, 0, 5, &m) == UPD_NOT_NEWER);
  CHECK(check(M_OK, S_OK, key.data(), "stable", 37, 38, 5, &m) == UPD_MARKED_BAD);
  CHECK(check(M_OK, S_OK, key.data(), "stable", 37, 0, 4, &m) == UPD_NEEDS_PPS1);
  CHECK(std::strcmp(m.version, "v0.4.1") == 0);  // for the "install it by hand" line
  CHECK(check(M_OK, S_OK, key.data(), "stable", 37, 0, 6, &m) == UPD_TAKE);  // a newer PPS1 is fine

  // Signed, but not a manifest this build takes.
  CHECK(check(M_FORMAT2, S_FORMAT2, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_MANIFEST);
  // Exactly the four files: a release without the chat module (the layout before it) or one with a
  // fifth file is refused.
  CHECK(check(M_NO_CHAT, S_NO_CHAT, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_MANIFEST);
  CHECK(check(M_OTHER_FILE, S_OTHER_FILE, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_MANIFEST);
  CHECK(check(M_SAME_FILE_TWICE, S_SAME_FILE_TWICE, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_MANIFEST);
  CHECK(check(M_NO_HASH, S_NO_HASH, key.data(), "stable", 37, 0, 5, &m) == UPD_BAD_MANIFEST);
  CHECK(check(M_ABS_URL, S_ABS_URL, key.data(), "stable", 37, 0, 5, &m) == UPD_TAKE);
  CHECK(std::strncmp(m.url[UPD_CHAT], "http://10.0.0.2:8080/m/f/", 25) == 0);
  CHECK(std::strcmp(upd_result_name(UPD_NEEDS_PPS1), upd_result_name(UPD_TAKE)) != 0);

  // A downloaded file is checked by the hash the manifest signed (update.cpp: as it streams in and
  // again read back from the card): one changed byte is caught.
  CHECK(check(M_OK, S_OK, key.data(), "stable", 37, 0, 5, &m) == UPD_TAKE);
  std::string body = "main module bytes";
  uint8_t d[32];
  PpwSha256 c;
  ppw_sha256_init(&c);
  ppw_sha256_update(&c, body.data(), body.size());
  ppw_sha256_final(&c, d);
  CHECK(upd_same(d, m.sha256[UPD_MAIN], 32));
  body[3] ^= 1;
  ppw_sha256_init(&c);
  ppw_sha256_update(&c, body.data(), body.size());
  ppw_sha256_final(&c, d);
  CHECK(!upd_same(d, m.sha256[UPD_MAIN], 32));
}

void test_url_http()
{
  UpdUrl u;
  CHECK(upd_url("http://192.168.1.5:8000/pplus/", "stable/manifest.json", &u) == 0);
  CHECK(std::strcmp(u.host, "192.168.1.5") == 0 && u.port == 8000 && std::strcmp(u.path, "/pplus/stable/manifest.json") == 0);
  CHECK(upd_url("http://updates.example/pplus", "f/ab.rel", &u) == 0);  // the base is a folder either way
  CHECK(std::strcmp(u.host, "updates.example") == 0 && u.port == 80 && std::strcmp(u.path, "/pplus/f/ab.rel") == 0);
  CHECK(upd_url("http://h", "stable/manifest.json", &u) == 0 && std::strcmp(u.path, "/stable/manifest.json") == 0);
  CHECK(upd_url("http://h/a/", "/root.rel", &u) == 0 && std::strcmp(u.path, "/root.rel") == 0);
  CHECK(upd_url("http://h/a/", "http://10.0.0.2:8080/m/f/x.rel", &u) == 0);
  CHECK(std::strcmp(u.host, "10.0.0.2") == 0 && u.port == 8080 && std::strcmp(u.path, "/m/f/x.rel") == 0);
  CHECK(upd_url("http://h/a/", "https://h/f.rel", &u) != 0);  // no TLS on the Wii
  CHECK(upd_url("https://h/a/", "f.rel", &u) != 0);
  CHECK(upd_url("http://h:0/", "f.rel", &u) != 0);
  CHECK(upd_url("http://h:70000/", "f.rel", &u) != 0);
  CHECK(upd_url("http:///a/", "f.rel", &u) != 0);
  CHECK(upd_url("http://h/a/", "", &u) != 0);
  CHECK(upd_url("", "f.rel", &u) != 0);

  char req[256];
  CHECK(upd_url("http://10.0.0.2:8080/m/", "stable/manifest.json", &u) == 0);
  uint32_t n = upd_http_request(&u, req, sizeof(req));
  CHECK(n == std::strlen(req));
  CHECK(std::string(req) == "GET /m/stable/manifest.json HTTP/1.0\r\nHost: 10.0.0.2:8080\r\nUser-Agent: PeakPlus-Wii\r\n"
                            "Accept: */*\r\nConnection: close\r\n\r\n");
  CHECK(upd_http_request(&u, req, 20) == 0);

  int status = 0;
  int32_t length = 0;
  uint32_t head = 0;
  const char* ok = "HTTP/1.0 200 OK\r\nServer: SimpleHTTP/0.6\r\ncontent-LENGTH: 711\r\n\r\n{";
  CHECK(upd_http_head(ok, (uint32_t)std::strlen(ok), &status, &length, &head) == 1);
  CHECK(status == 200 && length == 711 && head == std::strlen(ok) - 1);
  CHECK(upd_http_head(ok, 20, &status, &length, &head) == 0);  // more is needed
  const char* nf = "HTTP/1.1 404 File not found\r\nConnection: close\r\n\r\n";
  CHECK(upd_http_head(nf, (uint32_t)std::strlen(nf), &status, &length, &head) == 1 && status == 404 && length == -1);
  const char* moved = "HTTP/1.1 301 Moved\r\nLocation: https://x/\r\nContent-Length: 0\r\n\r\n";
  CHECK(upd_http_head(moved, (uint32_t)std::strlen(moved), &status, &length, &head) == 1 && status == 301 && length == 0);
  CHECK(upd_http_head("SSH-2.0-x\r\n\r\n", 13, &status, &length, &head) == -1);
  CHECK(upd_http_head("HTTP/1.0 2x0 OK\r\n\r\n", 19, &status, &length, &head) == -1);
}

void test_slots()
{
  UpdInstalled in, back;
  std::memset(&in, 0, sizeof(in));
  in.serial = 38;
  in.pps1 = 5;
  std::strcpy(in.version, "v0.4.1");
  in.size[UPD_MAIN] = 232016;
  in.size[UPD_UPD] = 60608;
  in.size[UPD_PPO] = 365368;
  for (int i = 0; i < 32; i++)
    in.sha256[0][i] = (uint8_t)i, in.sha256[1][i] = (uint8_t)(0x80 + i), in.sha256[2][i] = (uint8_t)(0xff - i);
  char text[512];
  const uint32_t n = upd_installed_format(&in, text, sizeof(text));
  CHECK(n > 0 && n == std::strlen(text));
  CHECK(upd_installed_parse(text, n, &back) == 0);
  CHECK(std::memcmp(&in, &back, sizeof(in)) == 0);
  CHECK(upd_installed_format(&in, text, 40) == 0);
  // A torn or edited installed.txt is no slot: cut short, a bad hash digit, no serial.
  CHECK(upd_installed_parse(text, n / 2, &back) != 0);
  std::string bad = text;
  bad[bad.rfind(' ') + 5] = 'g';
  CHECK(upd_installed_parse(bad.c_str(), (uint32_t)bad.size(), &back) != 0);
  std::string noSerial = std::string(text).substr(std::string(text).find('\n') + 1);
  CHECK(upd_installed_parse(noSerial.c_str(), (uint32_t)noSerial.size(), &back) != 0);
  CHECK(upd_installed_parse("", 0, &back) != 0);

  // boot.txt round trip, and a missing one.
  UpdBoot b, b2;
  upd_boot_parse("", 0, &b);
  CHECK(!b.present && b.serial == 0 && b.bad == 0);
  std::memset(&b, 0, sizeof(b));
  b.present = 1, b.serial = 38, b.slot = 2, b.confirmed = 0, b.fail_serial = 38, b.fail_count = 1, b.bad = 36;
  const uint32_t bn = upd_boot_format(&b, text, sizeof(text));
  CHECK(std::string(text) == "boot 38 2\nconfirmed 0\nfail 38 1\nbad 36\n");
  upd_boot_parse(text, bn, &b2);
  CHECK(std::memcmp(&b, &b2, sizeof(b)) == 0);
  upd_boot_parse("boot 38 7\n", 10, &b2);  // no slot 7
  CHECK(!b2.present);

  // The tries: a slot boot that never confirmed is left out once, the second marks it bad; a
  // confirmed boot clears its count; the factory files are never counted.
  upd_boot_parse("boot 38 2\nconfirmed 0\n", 22, &b);
  CHECK(upd_boot_count(&b) == 38 && b.fail_serial == 38 && b.fail_count == 1 && b.bad == 0);
  b.serial = 37, b.slot = 1, b.confirmed = 1;  // that boot ran 37 and confirmed it
  CHECK(upd_boot_count(&b) == 0 && b.fail_serial == 38 && b.fail_count == 1);
  b.serial = 38, b.slot = 2, b.confirmed = 0;  // 38 again, and again it never confirmed
  CHECK(upd_boot_count(&b) == 38 && b.fail_count == 2 && b.bad == 38);
  upd_boot_parse("boot 38 2\nconfirmed 1\nfail 38 1\n", 32, &b);
  CHECK(upd_boot_count(&b) == 0 && b.fail_serial == 0 && b.fail_count == 0);
  upd_boot_parse("boot 0 0\nconfirmed 0\n", 21, &b);
  CHECK(upd_boot_count(&b) == 0 && b.fail_serial == 0);

  // A boot whose release reached its main module and was then turned off before its confirmation
  // counts nothing: not a failure, not skipped, and an earlier failure of the same serial stays.
  b.present = 1, b.serial = 38, b.slot = 2, b.confirmed = 0, b.reached = 1, b.fail_serial = 0, b.fail_count = 0, b.bad = 0;
  std::string reachedText(text, upd_boot_format(&b, text, sizeof(text)));
  CHECK(reachedText == "boot 38 2\nconfirmed 0\nreached 1\n");
  upd_boot_parse(reachedText.c_str(), (uint32_t)reachedText.size(), &b2);
  CHECK(b2.present && b2.reached == 1 && b2.serial == 38);
  CHECK(upd_boot_count(&b2) == 0 && b2.fail_serial == 0 && b2.bad == 0);
  upd_boot_parse("boot 38 2\nconfirmed 0\nreached 1\nfail 38 1\n", 42, &b2);
  CHECK(upd_boot_count(&b2) == 0 && b2.fail_serial == 38 && b2.fail_count == 1 && b2.bad == 0);
  upd_boot_parse("boot 38 2\nconfirmed 0\nreached 0\nfail 38 1\n", 42, &b2);  // never reached: the second
  CHECK(upd_boot_count(&b2) == 38 && b2.fail_count == 2 && b2.bad == 38);

  // Which slot: the highest serial first, without the bad one, the skipped one, an invalid slot or
  // one that needs a newer PPS1.
  UpdInstalled s[2];
  std::memset(s, 0, sizeof(s));
  s[0].serial = 38, s[0].pps1 = 4, s[1].serial = 37, s[1].pps1 = 4;
  int valid[2] = {1, 1}, order[2] = {0, 0};
  std::memset(&b, 0, sizeof(b));
  CHECK(upd_boot_order(&b, 0, s, valid, 4, order) == 2 && order[0] == 1 && order[1] == 2);
  s[0].serial = 36;
  CHECK(upd_boot_order(&b, 0, s, valid, 4, order) == 2 && order[0] == 2 && order[1] == 1);
  CHECK(upd_boot_order(&b, 37, s, valid, 4, order) == 1 && order[0] == 1);
  b.bad = 36;
  CHECK(upd_boot_order(&b, 37, s, valid, 4, order) == 0);
  b.bad = 0;
  valid[1] = 0;
  CHECK(upd_boot_order(&b, 0, s, valid, 4, order) == 1 && order[0] == 1);
  s[0].pps1 = 5;
  CHECK(upd_boot_order(&b, 0, s, valid, 4, order) == 0);
}

// installed.txt's chat line: written after the three files' lines, read back, and skipped by the
// reader PPS1 has (so a slot with the chat module stays a valid slot for every PPS1 on the cards).
void test_chat_line()
{
  CHECK(std::strcmp(upd_file_name(UPD_MAIN), "PPWNET_main.rel") == 0 && std::strcmp(upd_file_name(UPD_PPO), "PPOnlineMain.rel") == 0);
  CHECK(std::strcmp(upd_file_name(UPD_CHAT), "PPWCHAT.rel") == 0);
  UpdInstalled in, three, four;
  std::memset(&in, 0, sizeof(in));
  in.serial = 12;
  in.pps1 = 6;
  std::strcpy(in.version, "v0.3.2");
  in.size[UPD_MAIN] = 306904;
  in.size[UPD_UPD] = 67568;
  in.size[UPD_PPO] = 365368;
  for (int i = 0; i < 32; i++)
    in.sha256[0][i] = (uint8_t)i, in.sha256[1][i] = (uint8_t)(0x40 + i), in.sha256[2][i] = (uint8_t)(0x80 + i);
  uint8_t chatSha[32], got[32];
  for (int i = 0; i < 32; i++)
    chatSha[i] = (uint8_t)(0xe0 - i);
  char text[512];
  const uint32_t n3 = upd_installed_format(&in, text, sizeof(text));
  CHECK(n3 > 0);
  uint32_t size = 0;
  CHECK(upd_installed_chat(text, n3, &size, got) != 0);  // a slot an older updater wrote
  CHECK(upd_installed_parse(text, n3, &three) == 0);
  const uint32_t n4 = upd_installed_add_chat(text, n3, sizeof(text), 92048, chatSha);
  CHECK(n4 > n3 && n4 == std::strlen(text));
  CHECK(std::string(text + n3) == "PPWCHAT.rel 92048 " + hexs(chatSha, 32) + "\n");
  CHECK(upd_installed_chat(text, n4, &size, got) == 0 && size == 92048 && std::memcmp(got, chatSha, 32) == 0);
  // PPS1's reader: the same slot with or without the line.
  CHECK(upd_installed_parse(text, n4, &four) == 0);
  CHECK(std::memcmp(&three, &four, sizeof(three)) == 0);
  // The whole file fits the 511 bytes PPS1 and the updater read of it, with the longest version.
  std::strcpy(in.version, "v123456789.12345.123456");
  CHECK(upd_installed_add_chat(text, upd_installed_format(&in, text, sizeof(text)), sizeof(text), 4294967295u, chatSha) < 511);
  // Does not fit: nothing half written is reported as written.
  CHECK(upd_installed_add_chat(text, n3, n3 + 40, 92048, chatSha) == 0);
  // Read back: Windows line ends, the line anywhere, and torn or edited lines refused.
  const std::string line = "PPWCHAT.rel 92048 " + hexs(chatSha, 32);
  std::string t = "serial 12\r\n" + line + "\r\nversion v0.3.2\r\n";
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) == 0 && size == 92048);
  t = "serial 12\n" + line;  // last line, no line end
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) == 0);
  t = "serial 12\n" + line.substr(0, line.size() - 1) + "\n";  // a digit short
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) != 0);
  t = "serial 12\n" + line + "0\n";  // a digit long
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) != 0);
  t = "serial 12\nPPWCHAT.rel  " + hexs(chatSha, 32) + "\n";  // no size
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) != 0);
  t = "serial 12\nXPWCHAT.rel 92048 " + hexs(chatSha, 32) + "\n";
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size(), &size, got) != 0);
  t = "serial 12\n" + line;
  CHECK(upd_installed_chat(t.c_str(), (uint32_t)t.size() - 30, &size, got) != 0);  // cut short
}

}  // namespace

void test_update()
{
  test_sha256();
  test_ed25519();
  test_manifest();
  test_url_http();
  test_slots();
  test_chat_line();
}
