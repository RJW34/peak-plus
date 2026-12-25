// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// The card files (online/card.c): card.json and pplus.json as tools/sign_manifest.py writes them, the
// rule for which paths each group may write, the manifest's "card" reference, and the settings editor
// the launcher saves ppw_net.json with.
#include "test_util.h"
#include <cstring>
#include <string>

extern "C" {
#include "card.h"
}

namespace {

const char* const HASH = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";

std::string entry(const char* group, const char* path, const char* extra = "")
{
  std::string s = "{";
  if (group)
    s += std::string("\"group\": \"") + group + "\", ";
  s += std::string("\"path\": \"") + path + "\", \"size\": 12, \"sha256\": \"" + HASH +
       "\", \"url\": \"f/x.bin\"" + extra + "}";
  return s;
}

int file_of(const std::string& text, uint32_t i, int pplus, CardFile* f)
{
  return card_entry(text.c_str(), (uint32_t)text.size(), i, pplus, f);
}

std::string set(std::string text, const char* key, const char* value)
{
  char buf[512];
  std::memcpy(buf, text.c_str(), text.size() + 1);
  const uint32_t n = card_config_set(buf, (uint32_t)text.size(), sizeof(buf), key, value);
  return n ? std::string(buf, n) : std::string("<fail>");
}

std::string remove_key(std::string text, const char* key)
{
  char buf[512];
  std::memcpy(buf, text.c_str(), text.size() + 1);
  const uint32_t n = card_config_remove(buf, (uint32_t)text.size(), key);
  return n ? std::string(buf, n) : std::string("<fail>");
}

void paths()
{
  CHECK(card_path_ok(CARD_LAUNCHER, "apps/project+online/boot.dol"));
  CHECK(card_path_ok(CARD_LAUNCHER, "apps/Project+Online/meta.xml"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "apps/project+online/"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "apps/project+online/sub/boot.dol"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "apps/project+/boot.dol"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "apps/project+online/../project+/boot.dol"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "/apps/project+online/boot.dol"));
  CHECK(card_path_ok(CARD_PPS1, "Project+/pf/plugins/PPS1.rel"));
  CHECK(!card_path_ok(CARD_PPS1, "Project+/pf/plugins/PPS2.rel"));
  CHECK(!card_path_ok(CARD_LAUNCHER, "Project+/pf/plugins/PPS1.rel"));
  CHECK(card_path_ok(CARD_PPLUS, "Project+/pf/stage/melee/STGFINAL.pac"));
  CHECK(card_path_ok(CARD_PPLUS, "Project+/RSBE01.GCT"));
  CHECK(card_path_ok(CARD_PPLUS, "Project+/info.xml"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/pf/ppwnet/slot1/PPWNET_main.rel"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/pf/ppwnet"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/ppw_net.json"));
  CHECK(!card_path_ok(CARD_PPLUS, "project+/CHAT-IDENTITY.KEY"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/pf/plugins/pps1.rel"));
  CHECK(!card_path_ok(CARD_PPLUS, "apps/homebrew_browser/boot.dol"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/.hidden"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+//x"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/a\\b"));
  CHECK(!card_path_ok(CARD_PPLUS, "Project+/x/"));
  CHECK(!card_path_ok(7, "Project+/x"));
  std::string longp = "Project+/" + std::string(100, 'a');
  CHECK(!card_path_ok(CARD_PPLUS, longp.c_str()));
}

void card_json()
{
  const std::string card = std::string("{\"format\": 1, \"launcher\": \"v0.6.0\", \"news\": \"hello\", \"files\": [") +
                           entry("launcher", "apps/project+online/boot.dol") + ", " +
                           entry("pps1", "Project+/pf/plugins/PPS1.rel", ", \"api\": 6") +
                           "], \"pplus\": {\"version\": \"3.2.1\", \"size\": 40, \"sha256\": \"" + HASH +
                           "\", \"url\": \"f/p.json\"}}";
  CardInfo info;
  CHECK(card_info(card.c_str(), (uint32_t)card.size(), &info) == 0);
  CHECK(std::strcmp(info.launcher, "v0.6.0") == 0 && std::strcmp(info.news, "hello") == 0);
  CHECK(std::strcmp(info.pplus, "3.2.1") == 0 && info.pplus_ref.size == 40 && info.pplus_ref.sha256[1] == 0x11);
  CardFile f;
  CHECK(file_of(card, 0, 0, &f) == 0 && f.group == CARD_LAUNCHER && f.size == 12 && std::strcmp(f.url, "f/x.bin") == 0);
  CHECK(file_of(card, 1, 0, &f) == 0 && f.group == CARD_PPS1 && f.api == 6);
  CHECK(file_of(card, 2, 0, &f) == 1);

  // no pplus: fine; a bad pplus: refused
  const std::string bare = "{\"format\": 1, \"files\": []}";
  CHECK(card_info(bare.c_str(), (uint32_t)bare.size(), &info) == 0 && info.pplus[0] == 0 && info.launcher[0] == 0);
  const std::string badp = "{\"format\": 1, \"files\": [], \"pplus\": {\"version\": \"3.2.1\"}}";
  CHECK(card_info(badp.c_str(), (uint32_t)badp.size(), &info) != 0);
  const std::string f2 = "{\"format\": 2, \"files\": []}";
  CHECK(card_info(f2.c_str(), (uint32_t)f2.size(), &info) != 0);

  // an entry a group may not write, a PPS1 without its api, an unknown group, a bad hash
  auto one = [](const std::string& e) { return "{\"format\": 1, \"files\": [" + e + "]}"; };
  CHECK(file_of(one(entry("launcher", "apps/project+/boot.dol")), 0, 0, &f) == -1);
  CHECK(file_of(one(entry("pps1", "Project+/pf/plugins/PPS1.rel")), 0, 0, &f) == -1);
  CHECK(file_of(one(entry("other", "apps/project+online/x")), 0, 0, &f) == -1);
  CHECK(file_of(one("{\"group\": \"launcher\", \"path\": \"apps/project+online/x\", \"size\": 1, \"sha256\": \"zz\", "
                    "\"url\": \"u\"}"),
                0, 0, &f) == -1);
  CHECK(file_of(one("{\"group\": \"launcher\", \"path\": \"apps/project+online/x\", \"size\": 0, \"sha256\": \"" +
                    std::string(HASH) + "\", \"url\": \"u\"}"),
                0, 0, &f) == -1);
  // pplus.json's lists have no group
  const std::string pl = "{\"format\": 1, \"version\": \"3.2.2\", \"files\": [" +
                         entry(nullptr, "Project+/RSBE01.GCT") + ", " + entry(nullptr, "Project+/ppw_net.json") + "]}";
  CHECK(file_of(pl, 0, 1, &f) == 0 && f.group == CARD_PPLUS);
  CHECK(file_of(pl, 1, 1, &f) == -1);

  // the manifest's reference
  const std::string man = std::string("{\"serial\": 3, \"card\": {\"size\": 9, \"sha256\": \"") + HASH +
                          "\", \"url\": \"f/c.json\"}}";
  CardRef ref;
  CHECK(card_ref(JsonSpan{man.c_str(), (uint32_t)man.size()}, "card", &ref) == 0 && ref.size == 9 &&
        std::strcmp(ref.url, "f/c.json") == 0);
  const std::string noref = "{\"serial\": 3}";
  CHECK(card_ref(JsonSpan{noref.c_str(), (uint32_t)noref.size()}, "card", &ref) != 0);
}

void config()
{
  const std::string base = "{\n  \"server\": \"mm.example\",\n  \"port\": 43113,\n  \"ranked\": true\n}\n";
  CHECK(set(base, "ranked", "false") == "{\n  \"server\": \"mm.example\",\n  \"port\": 43113,\n  \"ranked\": false\n}\n");
  CHECK(set(base, "port", "1") == "{\n  \"server\": \"mm.example\",\n  \"port\": 1,\n  \"ranked\": true\n}\n");
  CHECK(set(base, "lowLatency", "0") ==
        "{\n  \"server\": \"mm.example\",\n  \"port\": 43113,\n  \"ranked\": true,\n  \"lowLatency\": 0\n}\n");
  CHECK(set("{}", "a", "1") == "{\n  \"a\": 1}");
  CHECK(set("{ }", "a", "\"x\"") == "{\n  \"a\": \"x\" }");
  CHECK(set("[1]", "a", "1") == "<fail>");
  CHECK(set("", "a", "1") == "<fail>");
  // a key inside a string value is not a key
  CHECK(set("{\"note\": \"ranked\", \"ranked\": true}", "ranked", "false") == "{\"note\": \"ranked\", \"ranked\": false}");
  // too big for the buffer
  char small[48];
  std::strcpy(small, "{\"a\": 1}");
  CHECK(card_config_set(small, 8, sizeof(small), "longlonglonglonglonglong", "\"valuevaluevaluevalue\"") == 0);

  CHECK(remove_key(base, "port") == "{\n  \"server\": \"mm.example\",\n  \"ranked\": true\n}\n");
  CHECK(remove_key(base, "ranked") == "{\n  \"server\": \"mm.example\",\n  \"port\": 43113\n}\n");
  CHECK(remove_key(base, "server") == "{\n  \"port\": 43113,\n  \"ranked\": true\n}\n");
  CHECK(remove_key(base, "absent") == base);
  CHECK(remove_key("{\"a\": 1}", "a") == "{}");
  // what the settings screen writes stays an object json_get reads
  std::string s = set(remove_key(base, "port"), "chat", "false");
  JsonSpan v;
  int b = 1;
  CHECK(json_get(JsonSpan{s.c_str(), (uint32_t)s.size()}, "chat", &v) == 0 && json_bool(v, &b) == 0 && b == 0);
  CHECK(json_get(JsonSpan{s.c_str(), (uint32_t)s.size()}, "server", &v) == 0);
}

} // namespace

void test_card()
{
  paths();
  card_json();
  config();
}
