// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// test_online: online.c's messages and game-alive schedule against Brawl Online's own code, compiled
// unedited from upstream (RoomMessages.cpp's HelloJson, GameAlive.cpp's Service), and its
// spectate-end against picojson built the way Spectate.cpp's Uploader::ReportEnd builds it.
// Built and run by online/tools/build_online_test.cmd.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

#include <picojson.h>

#include "BrawlOnline/Engine.h"
#include "BrawlOnline/Online/GameAlive.h"
#include "BrawlOnline/Online/RoomMessages.h"

extern "C" {
#include "online.h"
}

static long checks, failures;
#define CHECK(c, ...)                         \
  do {                                        \
    ++checks;                                 \
    if (!(c)) {                               \
      if (++failures <= 20) {                 \
        std::printf("FAIL %s:%d ", __FILE__, __LINE__); \
        std::printf(__VA_ARGS__);             \
        std::printf("\n");                    \
      }                                       \
    }                                         \
  } while (0)

static std::mt19937 rng(20261222);

static std::string word(bool any)
{
  static const char plain[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789#.-_";
  std::string s;
  const int n = rng() % 40;
  for (int i = 0; i < n; ++i)
  {
    if (any && rng() % 6 == 0)
      s += static_cast<char>(1 + rng() % 255);  // escapes, '/', UTF-8 bytes
    else
      s += plain[rng() % (sizeof(plain) - 1)];
  }
  return s;
}

static bool parse(const std::string& text, picojson::value* v)
{
  return picojson::parse(*v, text).empty();
}

static void test_hello()
{
  char out[2048];
  for (int i = 0; i < 20000; ++i)
  {
    const bool any = i % 2;
    const std::string uid = word(any), key = word(any), app = word(any), ev = word(any);
    const std::string chat = rng() % 3 ? std::string() : word(any);
    OnlineConfig c{};
    c.uid = uid.c_str();
    c.play_key = key.c_str();
    c.app_version = app.c_str();
    c.engine_version = ev.c_str();
    c.chat_key = chat.c_str();
    c.netcode = BrawlOnline::NETCODE_VERSION;
    const int n = online_build_hello(out, sizeof(out), &c);
    CHECK(n > 0, "hello did not fit");
    // Upstream's, less the field we leave out on purpose (no 2v2 parties).
    picojson::value up, ours;
    CHECK(parse(Online::Rooms::HelloJson(uid, key, app, "wii", chat, "wii", ev, ""), &up), "upstream hello");
    up.get<picojson::object>().erase("pairRoom");
    CHECK(parse(std::string(out, n), &ours), "our hello does not parse: %.*s", n, out);
    CHECK(ours == up, "hello differs: ours %.*s upstream %s", n, out, up.serialize().c_str());
    if (!any)
      CHECK(std::string(out, n) == up.serialize(), "hello bytes differ: ours %.*s upstream %s", n, out,
            up.serialize().c_str());
  }
}

static void test_game_end()
{
  char out[1024];
  for (int i = 0; i < 20000; ++i)
  {
    const bool any = i % 2;
    const std::string match = word(any), method = rng() % 2 ? "game" : "quit", u1 = word(any), u2 = word(any);
    OnlineGameEnd e{};
    e.match_id = match.c_str();
    for (auto& b : e.game_uid)
      b = static_cast<uint8_t>(rng());
    e.end_method = method.c_str();
    e.winner_port = static_cast<uint8_t>(rng() % 3);
    e.quitter_port = static_cast<uint8_t>(rng() % 4 == 0 ? 1 + rng() % 2 : 0);
    e.set_game = static_cast<uint8_t>(rng() % 3 ? rng() % 100 : 0);
    e.player_count = 2;
    e.players[0] = {1, u1.c_str()};
    e.players[1] = {2, u2.c_str()};
    const std::string perf = R"({"fps":59.94,"frames":7020,"ownLate":0.01})";
    e.perf = rng() % 2 ? perf.c_str() : nullptr;
    const int n = online_build_game_end(out, sizeof(out), &e);
    CHECK(n > 0, "spectate-end did not fit");

    // ReportEnd's object, from the same inputs.
    static const char hex[] = "0123456789abcdef";
    std::string uid;
    for (auto b : e.game_uid)
      uid += hex[b >> 4], uid += hex[b & 15];
    picojson::array players;
    for (int p = 0; p < 2; ++p)
      players.emplace_back(picojson::object{{"port", picojson::value(static_cast<double>(e.players[p].port))},
                                            {"uid", picojson::value(std::string(e.players[p].uid))}});
    picojson::object o{{"type", picojson::value("spectate-end")}, {"matchId", picojson::value(match)},
                       {"gameUid", picojson::value(uid)},     {"endMethod", picojson::value(method)},
                       {"isTeams", picojson::value(false)},   {"players", picojson::value(players)}};
    if (e.winner_port)
      o["winnerPort"] = picojson::value(static_cast<double>(e.winner_port));
    if (e.quitter_port)
      o["quitterPort"] = picojson::value(static_cast<double>(e.quitter_port));
    if (e.set_game)
      o["setGame"] = picojson::value(static_cast<double>(e.set_game));
    if (e.perf)
    {
      picojson::value pv;
      parse(perf, &pv);
      o["perf"] = pv;
    }
    picojson::value ours;
    CHECK(parse(std::string(out, n), &ours), "our spectate-end does not parse: %.*s", n, out);
    CHECK(ours == picojson::value(o), "spectate-end differs: %.*s", n, out);
    // Bytes too, without perf: picojson writes its doubles with 17 digits (59.94 as 59.939999999999998),
    // where ours passes the game's own text; mm reads both as the same number.
    if (!any && !e.perf)
      CHECK(std::string(out, n) == picojson::value(o).serialize(), "spectate-end bytes differ: %.*s vs %s", n,
            out, picojson::value(o).serialize().c_str());
  }
}

// Ours and upstream's Service driven side by side: the same times, beats, connections and sets.
static void test_game_alive()
{
  using Clock = std::chrono::steady_clock;
  long sent = 0, ranked_sent = 0;
  uint32_t now = 1000 + rng() % 100000, connection = 1;
  int online = 1, ranked = 0;
  for (int i = 0; i < 2000000; ++i)
  {
    switch (rng() % 1000)
    {
    case 0: ++connection; break;
    case 1: online = !online; break;
    case 2: case 3: ranked = !ranked; break;
    default: break;
    }
    if (rng() % 50)  // the game runs (a few polls without a beat: frozen or paused)
    {
      Online::GameAlive::Beat();
      online_beat();
    }
    now += rng() % 4 == 0 ? rng() % 700 : 16 + rng() % 2;
    const auto up = Online::GameAlive::Service(Clock::time_point(std::chrono::milliseconds(now)), online != 0,
                                               connection, ranked != 0);
    const char* ours = online_game_alive(now, online, connection, ranked);
    CHECK((ours != nullptr) == up.has_value(), "game-alive due differs at %u (ours %d, upstream %d)", now,
          ours != nullptr, (int)up.has_value());
    if (ours && up)
    {
      CHECK(*up == ours, "game-alive text differs: %s vs %s", ours, up->c_str());
      ++sent;
      ranked_sent += ranked;
    }
  }
  std::printf("game-alive: %ld sent (%ld in a set) over 2,000,000 polls\n", sent, ranked_sent);
}

static void test_backoff()
{
  const uint32_t want[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000};
  for (uint32_t i = 0; i < 8; ++i)
    CHECK(online_backoff_ms(i) == want[i], "backoff %u: %u", i, online_backoff_ms(i));
}

int main()
{
  test_hello();
  test_game_end();
  test_game_alive();
  test_backoff();
  std::printf("%ld checks, %ld failed\n", checks, failures);
  return failures ? 1 : 0;
}
