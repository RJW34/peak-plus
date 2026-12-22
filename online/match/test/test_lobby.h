// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S4 lobby: bo_session's host decision against Brawl Online's own MaybeDecideSetup (with
// StagePickers, DrawRandomStage, NoteGameStage, LockedFor, AllowedStages, StagePickPort,
// DecideTeams), copied verbatim by extract_upstream.py and run on the fixture's session state
// (upstream_start_fixture.h). Each case is a session of several games with random match options,
// lock-ins (the peer's through LockJson and our reader, as on the wire), stage picks, losers and
// seeds; after each game the setup (or none), the last stage and the random stage pool must be the
// same, and our state message's "match_setup" and "lock" must be SetupJson's and LockJson's text.
// Also bo_game_winner against ReadGameResult (test_running.h's images). Included by test_start.cpp.
#pragma once
#include "test_game.h"

namespace Gprb::Session
{
// in upstream_fns.cpp (test_upstream.cpp's translation unit)
picojson::value LockJson(const LockIn& l);
LockIn LockFromJson(const picojson::object& o);
picojson::value SetupJson(const MatchSetup& st);
}  // namespace Gprb::Session

namespace lobbytest
{
using namespace Gprb::Session;

struct Sent
{
  std::string last_state;
  static void Send(void* ctx, uint32_t, uint16_t, const uint8_t* d, uint32_t n)
  {
    if (n > 1 && d[0] == 'C')
      static_cast<Sent*>(ctx)->last_state.assign(reinterpret_cast<const char*>(d) + 1, n - 1);
  }
};

inline BoLock ToBo(const LockIn& l)
{
  BoLock b{};
  b.ready = l.ready;
  b.css = l.css;
  b.kind = l.char_kind;
  b.costume = l.costume;
  b.stage = l.stage_pick;
  b.asl = l.asl;
  b.asl_high = l.asl_high;
  b.game = l.game;
  std::memcpy(b.pv, l.port_values.data(), BO_PORT_VALUES_SIZE);
  b.team = l.team;
  return b;
}

inline bool SameSetup(const MatchSetup& u, const BoMatchSetup& o)
{
  if (u.game != o.game || u.stage != o.stage || u.asl != o.asl || u.num_players != o.num_players ||
      u.teams != (o.teams != 0) || u.team_colors != (o.team_colors != 0) || u.restore.valid)
    return false;
  for (int port = 0; port < 4; ++port)
  {
    const auto& a = u.players[port];
    const auto& b = o.players[port];
    if (a.present != (b.present != 0))
      return false;
    if (a.present && (a.char_kind != b.kind || a.costume != b.costume || a.team != b.team ||
                      std::memcmp(a.port_values.data(), b.pv, BO_PORT_VALUES_SIZE) != 0 ||
                      std::any_of(a.port_extra.begin(), a.port_extra.end(), [](u8 x) { return x != 0; })))
      return false;
  }
  return true;
}

// Our pool as upstream keeps it: the allowed list's stages still in it, in order.
inline std::vector<u16> OurPool(const BoSession& s)
{
  std::vector<u16> v;
  const auto& allowed = AllowedStages();
  for (uint32_t i = 0; i < allowed.size(); ++i)
    if ((s.pool[i >> 5] >> (i & 31)) & 1u)
      v.push_back(allowed[i]);
  return v;
}

const u16 kStages[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09, 0x0C, 0x0D, 0x1C, 0x1F, 0x21, 0x23, 0x2D, 0x2E,
                       0x07, 0x0A, 0x25, 0x37, 0x40, 0x52};

inline LockIn RandomLobbyLock(Rng& r, u32 game, const std::vector<u16>& allowed, bool good)
{
  LockIn l;
  l.ready = good || r.below(5);
  l.css = static_cast<u8>(r.below(0x30));
  l.char_kind = static_cast<u8>(good || r.below(6) ? r.below(0x2C) : r.next());
  if (l.char_kind == 0x12)
    l.char_kind = 0x13;
  l.costume = static_cast<u8>(r.below(5) ? r.below(0x20) : r.next());
  l.game = good || r.below(4) ? game : r.below(3) ? game - 1 : game + 1;
  switch (r.below(good ? 4 : 6))
  {
  case 0: l.stage_pick = NO_STAGE; break;
  case 1: l.stage_pick = STAGE_PENDING; break;
  case 2: l.stage_pick = allowed.empty() ? 0x01 : allowed[r.below((uint32_t)allowed.size())]; break;
  case 3: l.stage_pick = kStages[r.below(sizeof(kStages) / sizeof(kStages[0]))]; break;
  case 4: l.stage_pick = static_cast<u16>(r.next()); break;
  default: l.stage_pick = 0x26; break;  // never a versus stage: the peer's is refused
  }
  l.asl_high = r.below(2);
  l.asl = static_cast<u16>(r.below(3) == 0 ? 0 : r.below(2) ? r.next() & 0x1FFF : r.next() & 0xFF);
  for (auto& v : l.port_values)
    v = static_cast<u8>(r.below(3) ? 0 : r.next());
  l.team = r.below(3) ? NO_TEAM : static_cast<u8>(r.below(3));
  return l;
}

inline void Decisions()
{
  int cases = 0, games = 0, decided = 0, picked = 0, drawn = 0, waited = 0, empty_pools = 0, high_cut = 0,
      json_same = 0;
  TestImage img;
  img.GameLayout();
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    // the match options (ConnectOptions), the same on both
    s = TestSessionState{};
    s.mode = Mode::Network;
    s.phase = Phase::Connected;
    s.host = true;
    s.local_slot = 0;
    s.peers[1].expected = true;
    s.peers[1].seen = true;
    s.session_seed = r.next();
    std::vector<u16> list;
    if (r.below(3))
    {
      const uint32_t n = seed == 7 ? 256 : 1 + r.below(r.below(4) ? 6 : 20);
      for (uint32_t i = 0; i < n; ++i)
        list.push_back(!list.empty() && r.below(6) == 0 ? list[r.below((uint32_t)list.size())] :
                                                         kStages[r.below(sizeof(kStages) / sizeof(kStages[0]))]);
    }
    s.net_opts.stages = list;
    s.net_opts.anyone_picks = r.below(2);
    s.net_opts.alternate_stages = r.below(2);
    s.net_opts.pick_from_stages = r.below(4) == 0;

    auto ours = std::make_unique<BoSession>();
    Sent sent;
    BoSessionConfig c{};
    c.host = 1;
    c.peer_ip = 0x0A000022;
    c.peer_port = 2727;
    c.name = "Wii";
    c.game_id = "RSBE01";
    c.session_seed = s.session_seed;
    c.gekko_magic = 0x2B2B;
    c.input_delay = 2;
    c.stages = list.empty() ? nullptr : list.data();
    c.num_stages = (uint32_t)list.size();
    c.anyone_picks = s.net_opts.anyone_picks;
    c.pick_from_stages = s.net_opts.pick_from_stages;
    c.alternate_stages = s.net_opts.alternate_stages;
    BoSessionEnv env{};
    env.send = Sent::Send;
    env.ctx = &sent;
    env.mem = MemOf(img);
    uint64_t now = 1000000;
    CHECK(bo_session_init(ours.get(), &c, &env, now) == 0);
    ++cases;
    const uint32_t n_games = 1 + r.below(8);
    for (uint32_t gi = 0; gi < n_games; ++gi)
    {
      const u32 game = NextGame();
      CHECK(game == ours->match_index + 1);
      const bool good = r.below(10) < 7;
      // 1. both unlocked (a new game's CSS)
      BoLock none{};
      none.css = none.kind = 0xFF;
      none.stage = BO_NO_STAGE;
      none.team = BO_NO_TEAM;
      bo_session_set_lock(ours.get(), &none);
      s.local_lock = LockIn{};
      // 2. the peer's lock-in, through the wire
      const LockIn peer = RandomLobbyLock(r, game, AllowedStages(), good);
      picojson::object st;
      st["t"] = picojson::value("st");
      st["host"] = picojson::value(false);
      st["slot"] = picojson::value(1.0);
      st["lock"] = LockJson(peer);
      const std::string text = "C" + picojson::value(st).serialize();
      now += 1000;
      bo_session_recv(ours.get(), c.peer_ip, c.peer_port, reinterpret_cast<const uint8_t*>(text.data()),
                      (uint32_t)text.size(), now);
      s.peers[1].lock = LockFromJson(st["lock"].get<picojson::object>());
      // 3. ours (SetLocalLock: the port values cut as the peer's are)
      LockIn mine = RandomLobbyLock(r, game, AllowedStages(), good);
      const BoLock mine_bo = ToBo(mine);
      bo_session_set_lock(ours.get(), &mine_bo);
      PD::SanitizePortValues(mine.port_values);
      s.local_lock = mine;
      const u16 last_before = s.last_stage;
      const auto pool_before = s.stage_pool;
      MaybeDecideSetup();
      ++games;

      // the same lobby view
      BoLobby view;
      bo_session_lobby(ours.get(), &view);
      CHECKF(view.game == game && view.pickers == StagePickers() &&
                 (view.remote_ready != 0) == LockedFor(s.peers[1].lock, game),
             "seed %u game %u: lobby view", seed, game);
      const bool up_decided = s.setup.game == game;
      CHECKF(up_decided == (view.setup != nullptr), "seed %u game %u: decided %d vs ours %d", seed, game,
             (int)up_decided, (int)(view.setup != nullptr));
      if (up_decided && view.setup)
      {
        CHECKF(SameSetup(s.setup, *view.setup), "seed %u game %u: setup stage %#x/%#x asl %#x/%#x", seed, game,
               s.setup.stage, view.setup->stage, s.setup.asl, view.setup->asl);
        ++decided;
        const bool was_pick = s.setup.stage == s.local_lock.stage_pick || s.setup.stage == s.peers[1].lock.stage_pick;
        picked += was_pick;
        drawn += !was_pick;
        empty_pools += pool_before.empty();
        const LockIn& pl = s.local_lock.stage_pick == s.setup.stage ? s.local_lock : s.peers[1].lock;
        high_cut += was_pick && s.net_opts.alternate_stages && AslHigh(pl.asl) && s.setup.asl == AslLow(pl.asl);
      }
      else if (!up_decided)
      {
        waited += LockedFor(s.local_lock, game) && LockedFor(s.peers[1].lock, game);
      }
      CHECKF(ours->last_stage == s.last_stage && OurPool(*ours) == s.stage_pool,
             "seed %u game %u: last stage %#x/%#x (before %#x), pool %zu/%zu", seed, game, ours->last_stage,
             s.last_stage, last_before, OurPool(*ours).size(), s.stage_pool.size());
      // our state message: the lock-in and the setup as LockJson and SetupJson write them
      now += 60000;
      bo_session_poll(ours.get(), now);
      picojson::value v;
      const std::string err = picojson::parse(v, sent.last_state);
      bool same = err.empty() && v.is<picojson::object>();
      if (same)
      {
        const auto& o = v.get<picojson::object>();
        const auto lk = o.find("lock"), ms = o.find("match_setup"), w = o.find("winner");
        same = lk != o.end() && lk->second.serialize() == LockJson(s.local_lock).serialize() &&
               (s.setup.game != 0) == (ms != o.end()) &&
               (ms == o.end() || ms->second.serialize() == SetupJson(s.setup).serialize()) && w != o.end() &&
               w->second.serialize() == "255";
      }
      CHECKF(same, "seed %u game %u: our state message's lock / match_setup differ from LockJson / SetupJson",
             seed, game);
      json_same += same;
      // the game is played (or not): the next one, with a loser (a draw: both) as EndRunning leaves it
      const u8 pickers = static_cast<u8>(1 + r.below(3));
      ++s.match_index;
      ++ours->match_index;
      s.last_pickers = pickers;
      ours->last_pickers = pickers;
    }
  }
  std::printf("   lobby decision: %d sessions, %d games: %d set up (%d picks, %d random draws, %d from a refilled "
              "pool, %d with the high asl buttons cut), %d waited for a pick; setups, last stage and pool identical "
              "to upstream MaybeDecideSetup; our lock and match_setup JSON identical %d times\n",
              cases, games, decided, picked, drawn, empty_pools, high_cut, waited, json_same);
  CHECK(decided > games / 3 && picked > games / 10 && drawn > games / 10 && waited > games / 50 &&
        empty_pools > 0 && high_cut > 0);
}

// bo_game_winner against ReadGameResult (a 1v1 on ports 0 and 1) on test_running.h's images
inline void Winners()
{
  auto img = std::make_unique<TestImage>();
  int n = 0, wins[2] = {0, 0}, draws = 0, by_score = 0;
  for (uint32_t seed = 1; seed <= 20000; ++seed)
  {
    Rng r(seed);
    BuildRunning(*img, r);
    Up up(*img);
    BoMem m = MemOf(*img);
    s = TestSessionState{};
    s.match_ports = 0x3;
    const GameResult res = ReadGameResult(up.sys);
    const uint8_t ours = bo_game_winner(&m, 0x3);
    CHECKF(res.winner == ours, "seed %u: winner %u vs ours %u", seed, res.winner, ours);
    const u8 pickers = res.winner == 0xFE ? 0x3 : static_cast<u8>(0x3 & ~(1u << res.winner));
    CHECK(res.pickers == pickers);
    if (res.winner < 2)
      ++wins[res.winner];
    else
      ++draws;
    by_score += res.winner < 2 && res.stocks[res.winner] < res.stocks[1 - res.winner];
    ++n;
  }
  std::printf("   game winner: %d images: P1 %d, P2 %d, draws %d (%d decided by the score on the clock), all "
              "identical to ReadGameResult\n",
              n, wins[0], wins[1], draws, by_score);
  CHECK(wins[0] > n / 10 && wins[1] > n / 10 && draws > n / 20 && by_score > 0);
}
}  // namespace lobbytest

void test_lobby()
{
  lobbytest::Decisions();
  lobbytest::Winners();
}
