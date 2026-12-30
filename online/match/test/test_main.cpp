// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S2 and S3 tests: online/match's C against Brawl Online's own code (see build_tests.cmd).
#include <cstring>

#include "test_util.h"

int g_checks = 0, g_failures = 0;

int main(int argc, char** argv)
{
  // unbuffered, so a crash still shows how far it got; an argument runs only the tests whose name
  // contains it
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const char* only = argc > 1 ? argv[1] : nullptr;
  struct
  {
    const char* name;
    void (*fn)();
  } tests[] = {
      {"gekko wire (zpp_bits, compression)", test_gekko},
      {"frame (C/F/B/P/S datagrams, reassembly)", test_frame},
      {"control JSON", test_control},
      {"setup key and hash", test_setup_hash},
      {"GekkoNet session against our C peer", test_session},
      {"S3 match start functions (bo_start) against upstream", test_start},
      {"S4 running-match functions (bo_start) against upstream", test_running},
      {"S3 session (bo_session): host and joiner over a pretend network", test_bo_session},
      {"S3 session (bo_session) against upstream's own session logic and real GekkoNet", test_upstream_peer},
      {"S4 lockstep peer (bo_lockstep) against real GekkoNet", test_lockstep},
      {"rollback between two Wiis (bo_session) with a Wii's timing over a pretend network", test_rollback},
      {"S4 lobby: decisions and game winner against upstream", test_lobby},
      {"S4 lobby: our session against upstream's, both roles, Direct and Unranked", test_lobby_peer},
      {"auto-update: SHA-256, Ed25519, the signed manifest, HTTP, the SD slots", test_update},
      {"card files: card.json, the paths each group may write, the settings editor", test_card},
  };
  for (const auto& t : tests)
  {
    if (only && !std::strstr(t.name, only))
      continue;
    const int before = g_failures;
    std::printf("== %s\n", t.name);
    t.fn();
    std::printf("   %s\n", g_failures == before ? "ok" : "FAILED");
  }
  std::printf("%d checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
