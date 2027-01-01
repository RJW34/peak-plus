// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S4 lobby: bo_session's host decision against Brawl Online's own MaybeDecideSetup (with
// StagePickers, DrawRandomStage, NoteGameStage, LockedFor, AllowedStages, StagePickPort,
// DecideTeams), copied verbatim by extract_upstream.py and run on the fixture's session state
// (upstream_start_fixture.h). Each case is a session of several games with random match options,
// lock-ins (the peer's through LockJson and our reader, as on the wire), stage picks, losers and
// seeds; after each game the setup (or none), the last stage and the random stage pool must be the
// same, and our state message's "match_setup" and "lock" must be SetupJson's and LockJson's text.
// Also bo_game_winner (its winner, stocks and damage) against ReadGameResult (test_running.h's images). Included by test_start.cpp.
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
    uint32_t dmg[4], stk[4];
    const uint8_t ours = bo_game_winner(&m, 0x3, 0, dmg, stk);
    CHECKF(res.winner == ours, "seed %u: winner %u vs ours %u", seed, res.winner, ours);
    for (int port = 0; port < 2; ++port)
      CHECKF(res.stocks[port] == (int32_t)stk[port] && std::memcmp(&res.damage[port], &dmg[port], 4) == 0,
             "seed %u: P%d's stocks / damage in the result", seed, port + 1);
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

// Stock time-out ledge grab limit: bo_stock_timeout, bo_game_winner, bo_clear_sudden_death_tie and
// bo_session's game_set_check (incl. rerun guard on END_AFTER_GAME_SET transitions) against upstream
// StockTimeOut, ReadGameResult and RankedFirstAddr.
inline void LedgeGrabLimit()
{
  constexpr u32 SESS = 0x805BE000u, DATA_REGION = 0x80700000u;
  auto img = std::make_unique<TestImage>();
  int n = 0, over_decided = 0, both_over = 0, at_limit_safe = 0, sd_ignored = 0, non_to_ignored = 0;
  for (uint32_t seed = 1; seed <= 70000; ++seed)
  {
    Rng r(seed);
    BuildRunning(*img, r);
    img->Add(DATA_REGION, 0x10000);
    const u32 sess = r.below(8) ? SESS : 0;
    SetTestSessionAddress(sess);
    static const u8 limits[] = {0, 1, 10, 45, 60, 255};
    const u8 limit = limits[r.below(sizeof(limits))];
    if (sess)
      img->At(sess + Online::GameBridge::SESSION_LEDGE_GRAB_LIMIT)[0] = limit;
    const u32 gg = img->Rd32(Gprb::Addr::GAME_GLOBAL_PTR);
    const u32 mm = img->Find(gg + 8, 4) ? img->Rd32(gg + 8) : 0;
    const u32 mgr = img->Rd32(Gprb::Addr::SCENE_MANAGER_PTR);
    const u32 sc = img->Find(mgr + 4, 4) ? img->Rd32(mgr + 4) : 0;
    const u32 rule = sc && img->Find(sc + 0x54, 4) ? img->Rd32(sc + 0x54) : 0;
    if (mm && img->Find(mm, 0x320) && r.below(5))
    {
      img->At(mm + 9)[0] = static_cast<u8>((r.below(5) ? 1 : r.below(3)) << 5);
      img->Be32(mm + 0x20, r.below(5) ? 28800u : 0u);
      if (r.below(2))
      {
        img->Be16(mm + 0x1A, 0x02);
        img->At(mm + 0x98 + 1)[0] = 0;
        img->At(mm + 0x98 + 0x5C + 1)[0] = 0;
        img->Be32(0x80624784u, 2);
      }
    }
    if (rule && img->Find(rule + 0xE0, 4) && r.below(5))
      img->Be32(rule + 0xE0, r.below(4) ? 0u : r.below(3));
    const u32 entries = img->Rd32(0x80624780u);
    u32 g0 = 0, g1 = 0;
    if (entries && img->Find(entries, 2 * 0x244) && r.below(5))
    {
      for (u32 p = 0; p < 2; ++p)
      {
        const u32 e = entries + p * 0x244u;
        const u32 owner = DATA_REGION + p * 0x1000u;
        const u32 data = r.below(10) ? owner + 0x40u : 0x817FF800u;
        img->Be32(e + 0x04, p);
        img->Be32(e + 0x58, p);
        img->Be32(e + 0x28, owner);
        img->Be32(owner, data);
        const u32 grabs = r.below(3) ? limit : r.below(2) ? static_cast<u32>(limit) + 1 + r.below(20)
                                                          : (limit ? r.below(limit) : 0);
        if (p == 0)
          g0 = grabs;
        else
          g1 = grabs;
        if (img->Find(data + 0x8F4, 1))
        {
          img->Be32(data + 0x24, r.below(2) ? 0x42480000u : 0x42C80000u);
          img->Be32(data + 0x34, r.below(3) ? 2u : 1u + r.below(3));
          img->Be32(data + Gprb::Addr::OWNER_LEDGE_GRABS, grabs);
        }
      }
    }
    Up up(*img);
    BoMem m = MemOf(*img);
    m.r.session = sess;
    s = TestSessionState{};
    s.match_ports = 0x3;
    s.session_addr = sess;
    s.sd_stage = r.below(5) ? 0 : 1 + r.below(2);
    const bool up_to = Gprb::StockTimeOut(up.g());
    const bool our_to = bo_stock_timeout(&m) != 0;
    CHECKF(up_to == our_to, "seed %u: StockTimeOut %d vs %d", seed, (int)up_to, (int)our_to);
    const GameResult res = ReadGameResult(up.sys);
    uint32_t dmg[4], stk[4];
    const uint8_t ours = bo_game_winner(&m, 0x3, s.sd_stage, dmg, stk);
    CHECKF(res.winner == ours, "seed %u: LGL winner %u vs %u (limit %u sd %d to %d grabs %u/%u)", seed, res.winner,
           ours, limit, s.sd_stage, (int)up_to, g0, g1);
    over_decided += res.ledge_grab_over == 1 || res.ledge_grab_over == 2;
    both_over += res.ledge_grab_over == 3;
    at_limit_safe += up_to && !s.sd_stage && sess && limit > 0 && res.ledge_grab_over == 0 && (g0 == limit || g1 == limit);
    sd_ignored += up_to && s.sd_stage != 0 && sess && limit > 0 && (g0 > limit || g1 > limit) && res.ledge_grab_over == 0;
    non_to_ignored += !up_to && sess && limit > 0 && (g0 > limit || g1 > limit) && res.ledge_grab_over == 0;
    ++n;
  }

  // Live BoSession game_set_check on a tied stock time-out (2-2 stocks, 0%-0% damage, rankedFirst=2):
  // (a) P1 over limit -> clears tie byte to 1 (matching RankedFirstAddr), ignores rerun pass at F+19,
  //     and ends as game set on the new frame with P2 winning;
  // (b) both over limit -> leaves tie byte at 2, ignores rerun pass at F+19, and enters SD on the new frame.
  for (int both = 0; both < 2; ++both)
  {
    TestImage tie_img;
    RunningLayout(tie_img);
    tie_img.Add(DATA_REGION, 0x10000);
    const u32 mgr = 0x805AF000u, sc = 0x805AF100u, sc_name = 0x805AF300u, rule = 0x805AF400u, cond = 0x805AF600u,
              rinfo = 0x805AF700u, gg = 0x805AC000u, mm = 0x805AD000u, entries = DATA_REGION;
    tie_img.Str(sc_name, "scMelee");
    tie_img.Be32(Gprb::Addr::SCENE_MANAGER_PTR, mgr);
    tie_img.Be32(mgr + 4, sc);
    tie_img.Be32(sc, sc_name);
    tie_img.Be32(sc + 0x54, rule);
    tie_img.At(rule + 0x74)[0] = 1;  // IsGameSet
    tie_img.Be32(rule + 0x44, cond);
    tie_img.Be32(rule + 0xCC, rinfo);
    tie_img.Be32(rule + 0xE0, 0);    // remaining frames == 0
    tie_img.At(cond + 8)[0] = 0;     // Versus kind
    tie_img.At(cond + 0x14)[0] = 0;
    tie_img.At(rinfo + 2)[0] = 0;
    tie_img.At(rinfo + 0x0F)[0] = 2;  // 2 players ranked first (tie)
    tie_img.Be32(Gprb::Addr::GAME_GLOBAL_PTR, gg);
    tie_img.Be32(gg + 8, mm);
    tie_img.At(mm + 9)[0] = 1 << 5;  // stock mode
    tie_img.Be32(mm + 0x20, 28800);  // 8 min limit
    for (u32 p = 0; p < 2; ++p)
      tie_img.At(mm + 0x98 + p * 0x5C + 1)[0] = 0;
    tie_img.Be32(0x80624780u, entries);
    tie_img.Be32(0x80624784u, 2);
    for (u32 p = 0; p < 2; ++p)
    {
      const u32 e = entries + p * 0x244u, owner = DATA_REGION + 0x2000u + p * 0x1000u, data = owner + 0x40u;
      tie_img.Be32(e + 0x04, p);
      tie_img.Be32(e + 0x58, p);
      tie_img.At(e + 0x0A)[0] = 0xFF;
      tie_img.Be32(e + 0x28, owner);
      tie_img.Be32(owner, data);
      tie_img.Be32(data + 0x24, 0);    // 0% damage
      tie_img.Be32(data + 0x34, 2);    // 2 stocks
      tie_img.Be32(data + Gprb::Addr::OWNER_LEDGE_GRABS, p == 0 ? 46u : both ? 50u : 10u);
    }
    tie_img.At(SESS + Online::GameBridge::SESSION_LEDGE_GRAB_LIMIT)[0] = 45;
    Up up(tie_img);
    const auto rf = Gprb::RankedFirstAddr(up.g());
    CHECK(rf.has_value() && *rf == rinfo + 0x0Fu);
    auto ours = std::make_unique<BoSession>();
    Sent sent;
    BoSessionConfig c{};
    c.host = 1;
    c.peer_ip = 0x0A000022;
    c.peer_port = 2727;
    c.name = "Wii";
    c.game_id = "RSBE01";
    c.gekko_magic = 0x2B2B;
    c.input_delay = 2;
    BoSessionEnv env{};
    env.send = Sent::Send;
    env.ctx = &sent;
    env.mem = MemOf(tie_img);
    env.mem.r.session = SESS;
    uint64_t now = 1000000;
    CHECK(bo_session_init(ours.get(), &c, &env, now) == 0);
    bo_ls_init(&ours->run, 0x2B2B, 2, 7000);
    bo_ls_start(&ours->run, 0);
    ours->phase = BO_PH_RUNNING;
    ours->match_ports = 0x3;
    ours->peer.seen = ours->peer.confirmed = 1;
    ours->peer.last_heard = now;
    ours->state_sent_at = now;
    ours->run.frame = ours->run.head = ours->run.sure = 10;
    ours->run.remote_have = ours->run.local_last = ours->run.acked = 100;
    ours->run.health_sent = 100;
    ours->crc_done = 9;
    ours->final_n = 10;
    ours->game_set_frame = ours->sd_tie_frame = ours->sd_clear_frame = ours->timeout_decided_frame = -1;
    for (int step = 0; step < 25 && ours->phase == BO_PH_RUNNING; ++step)
    {
      // At F + 19 (frame 28 = 9 + 19), simulate a rerun pass (frame < head): neither end_running nor sd_stage = 1 may fire yet
      if (ours->run.frame == 28 && ours->run.head == 28)
      {
        ours->run.head = 29;
        now += 16683;
        ours->peer.last_heard = now;
        CHECK(bo_session_loop_top(ours.get(), now) == BO_RUN);
        CHECKF(ours->phase == BO_PH_RUNNING && ours->sd_stage == 0 && ours->run.frame == 29,
               "rerun pass at F+19 must not transition: phase %d sd %u frame %d", ours->phase, ours->sd_stage,
               ours->run.frame);
        continue;
      }
      now += 16683;
      ours->peer.last_heard = now;
      CHECK(bo_session_loop_top(ours.get(), now) == BO_RUN);
    }
    if (!both)
    {
      CHECKF(tie_img.At(rinfo + 0x0F)[0] == 1 && ours->phase == BO_PH_CONNECTED && ours->sd_stage == 0 &&
                 ours->last_winner == 1 && ours->last_pickers == 0x1,
             "LGL tie break: rf %u phase %d sd %u winner %u pickers %#x", tie_img.At(rinfo + 0x0F)[0], ours->phase,
             ours->sd_stage, ours->last_winner, ours->last_pickers);
    }
    else
    {
      CHECKF(tie_img.At(rinfo + 0x0F)[0] == 2 && ours->phase == BO_PH_RUNNING && ours->sd_stage == 1,
             "LGL both over -> SD: rf %u phase %d sd %u", tie_img.At(rinfo + 0x0F)[0], ours->phase, ours->sd_stage);
    }
  }
  SetTestSessionAddress(0);
  std::printf("   ledge grab limit: %d images (%d one over, %d both over, %d at limit, %d SD ignored, %d non-timeout "
              "ignored) + 2 tied time-out sessions (incl. rerun guard), all identical to upstream\n",
              n, over_decided, both_over, at_limit_safe, sd_ignored, non_to_ignored);
  CHECK(over_decided > 200 && both_over > 50 && at_limit_safe > 50 && sd_ignored > 50 && non_to_ignored > 50);
}
// R1: a frame record's damage as the game has it: any float, sometimes one out of Restore's range
inline u32 RandomDamage(Rng& r)
{
  static const u32 edges[] = {0x00000000u, 0x80000000u, 0x4479C000u, 0x4479C001u, 0x7F800000u, 0xFF800000u,
                              0x7FC00000u, 0xFFC00000u, 0x00000001u, 0x80000001u, 0xBF800000u, 0x7F800001u};
  if (r.below(4) == 0)
    return edges[r.below(sizeof(edges) / sizeof(edges[0]))];
  const float d = static_cast<float>(static_cast<int>(r.below(120000)) - 5000) / 100.0f;
  return std::bit_cast<u32>(d);
}

inline u32 RandomStocks(Rng& r)
{
  static const u32 edges[] = {0, 99, 100, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 255, 256};
  return r.below(4) == 0 ? edges[r.below(8)] : r.below(6);
}

inline FrameRecord RandomRecord(Rng& r, s64 frame, BoFrameRec* ours)
{
  FrameRecord rec;
  rec.frame = frame;
  rec.checksum = r.next();
  for (int port = 0; port < 2; ++port)
  {
    rec.stocks[port] = RandomStocks(r);
    rec.damage[port] = RandomDamage(r);
    ours->stocks[port] = rec.stocks[port];
    ours->damage[port] = rec.damage[port];
  }
  rec.frames_left = r.below(5) == 0 ? (r.below(2) ? 0xFFFFFFFFu : MAX_RESTORE_FRAMES + r.below(3) - 1) : r.below(30000);
  ours->frame = static_cast<int32_t>(frame);
  ours->checksum = rec.checksum;
  ours->frames_left = rec.frames_left;
  return rec;
}

inline bool SameRestore(const Restore& u, const BoRestore& o)
{
  if (u.valid != (o.valid != 0))
    return false;
  if (!u.valid)
    return true;
  if (u.frame != static_cast<s64>(o.frame) || u.checksum != o.checksum || u.frames_left != o.frames_left)
    return false;
  for (int port = 0; port < 4; ++port)
    if (u.stocks[port] != o.stocks[port] || std::bit_cast<u32>(u.damage[port]) != o.damage[port])
      return false;
  return true;
}

// RestoreOf against bo_restore_of: the values a restarted game takes from a frame record
inline void Restores()
{
  int n = 0, clamped = 0;
  for (uint32_t seed = 1; seed <= 200000; ++seed)
  {
    Rng r(seed);
    BoFrameRec ours{};
    const FrameRecord rec = RandomRecord(r, r.below(1000000), &ours);
    MatchSetup st;
    BoMatchSetup ost{};
    for (int port = 0; port < 2; ++port)
      st.players[port].present = ost.players[port].present = r.below(5) != 0;
    const Restore u = RestoreOf(rec, st);
    BoRestore o;
    bo_restore_of(&ours, &ost, &o);
    CHECKF(SameRestore(u, o), "seed %u: RestoreOf differs", seed);
    for (int port = 0; port < 2; ++port)
      clamped += st.players[port].present &&
                 (rec.stocks[port] != u.stocks[port] || rec.damage[port] != std::bit_cast<u32>(u.damage[port]));
    ++n;
  }
  std::printf("   restore values: %d frame records (%d ports' values clamped), identical to RestoreOf\n", n, clamped);
  CHECK(clamped > n / 10);
}

// DecideRestart against our host's restart: after a desync the same game again, from the last
// frame both lists of checksums agree on (ours as the session keeps it, the peer's "dsr" through the
// wire), with that frame's record. Then our state's "match_setup" (with its "rs") is SetupJson's.
inline void Restarts()
{
  int cases = 0, from_frame = 0, from_start = 0, waited = 0, changed = 0, normal = 0, json_same = 0;
  std::vector<FrameRecord> hist(CHECKSUM_HISTORY);
  TestImage img;
  img.GameLayout();
  for (uint32_t seed = 1; seed <= 4000; ++seed)
  {
    Rng r(seed);
    s = TestSessionState{};
    s.history.swap(hist);
    s.mode = Mode::Network;
    s.phase = Phase::Connected;
    s.host = true;
    s.local_slot = 0;
    s.peers[1].expected = true;
    s.peers[1].seen = true;
    s.session_seed = r.next();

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
    c.ranked = 1;
    BoSessionEnv env{};
    env.send = Sent::Send;
    env.ctx = &sent;
    env.mem = MemOf(img);
    uint64_t now = 1000000;
    CHECK(bo_session_init(ours.get(), &c, &env, now) == 0);
    ++cases;

    // the desynced game: match m, its setup (sometimes itself a restarted game's, or one of three)
    const u32 m = r.below(4);
    s.match_index = ours->match_index = m + (r.below(10) ? 1 : 2);
    MatchSetup prev;
    BoMatchSetup oprev{};
    prev.game = oprev.game = m + 1;
    prev.stage = oprev.stage = kStages[r.below(sizeof(kStages) / sizeof(kStages[0]))];
    prev.asl = oprev.asl = static_cast<u16>(r.below(3) ? 0 : r.next() & 0x1FFF);
    const int players = r.below(12) ? 2 : 3;
    prev.num_players = oprev.num_players = static_cast<u8>(players);
    for (int port = 0; port < players; ++port)
    {
      prev.players[port].present = oprev.players[port].present = 1;
      prev.players[port].char_kind = oprev.players[port].kind = static_cast<u8>(r.below(0x2C));
      prev.players[port].costume = oprev.players[port].costume = static_cast<u8>(r.below(5));
      oprev.players[port].team = BO_NO_TEAM;
    }
    if (r.below(4) == 0)
    {
      prev.restore.valid = oprev.restore.valid = 1;
      prev.restore.frame = oprev.restore.frame = r.below(5000);
      prev.restore.checksum = oprev.restore.checksum = r.next();
      prev.restore.frames_left = oprev.restore.frames_left = r.below(20000);
      for (int port = 0; port < 2; ++port)
      {
        prev.restore.stocks[port] = oprev.restore.stocks[port] = static_cast<u8>(1 + r.below(4));
        oprev.restore.damage[port] = 0x42000000u + (r.next() & 0xFFFF);
        prev.restore.damage[port] = std::bit_cast<float>(oprev.restore.damage[port]);
      }
    }
    s.recovery.pending = ours->recovery_pending = r.below(12) != 0;
    s.recovery.setup = prev;
    ours->recovery_setup = oprev;

    // the checksums: ours of frames from..from+n-1, the peer's from a nearby frame, the same up to a
    // frame where they part; a frame without a record (0) here and there
    const auto crc_of = [&](s64 f, bool parted) {
      return (static_cast<u32>(f) * 2654435761u ^ (parted ? 0x5BD1E995u : seed * 0x9E3779B1u)) | 1u;
    };
    for (auto& x : ours->rec)
      x.frame = -1;  // as at a match's start
    RecoveryList own;
    own.match = m;
    own.from = r.below(3) ? r.below(300) : r.below(100000);
    const u32 n = r.below(5) == 0 ? r.below(10) : 150 + r.below(BO_RECOVERY_WINDOW - 149);
    const s64 parts_at = own.from + r.below(n + 20);
    for (u32 i = 0; i < n; ++i)
    {
      const s64 f = own.from + i;
      own.crcs.push_back(r.below(60) == 0 ? 0 : crc_of(f, false));
      // its frame record (not always: an overwritten one is no record)
      if (r.below(15) != 0)
      {
        BoFrameRec& orec = ours->rec[static_cast<uint32_t>(f) % BO_REC_RING];
        s.history[static_cast<size_t>(f) % s.history.size()] = RandomRecord(r, f, &orec);
        orec.checksum = s.history[static_cast<size_t>(f) % s.history.size()].checksum = own.crcs.back();
      }
    }
    s.recovery.list = own;
    ours->recovery.valid = 1;
    ours->recovery.match = own.match;
    ours->recovery.from = static_cast<uint32_t>(own.from);
    ours->recovery.n = n;
    std::copy(own.crcs.begin(), own.crcs.end(), ours->recovery.crcs);

    const bool peer_list = r.below(10) != 0;
    RecoveryList theirs;
    theirs.match = r.below(12) ? m : m + 5;
    theirs.from = std::max<s64>(0, own.from + static_cast<int>(r.below(41)) - 20);
    const u32 pn = r.below(BO_RECOVERY_WINDOW + 1);
    for (u32 i = 0; i < pn; ++i)
    {
      const s64 f = theirs.from + i;
      theirs.crcs.push_back(r.below(80) == 0 ? 0 : crc_of(f, f >= parts_at));
    }

    const u32 game = NextGame();
    BoLock none{};
    none.css = none.kind = 0xFF;
    none.stage = BO_NO_STAGE;
    none.team = BO_NO_TEAM;
    bo_session_set_lock(ours.get(), &none);
    s.local_lock = LockIn{};
    // the peer's lock-in and its "dsr", through the wire
    const LockIn peer = RandomLobbyLock(r, game, AllowedStages(), true);
    picojson::object st;
    st["t"] = picojson::value("st");
    st["host"] = picojson::value(false);
    st["slot"] = picojson::value(1.0);
    st["lock"] = LockJson(peer);
    if (peer_list)
    {
      std::string crcs;
      for (const u32 x : theirs.crcs)
        crcs += fmt::format("{:08x}", x);
      picojson::object dsr;
      dsr["m"] = picojson::value(static_cast<double>(theirs.match));
      dsr["from"] = picojson::value(static_cast<double>(theirs.from));
      dsr["crc"] = picojson::value(crcs);
      st["dsr"] = picojson::value(dsr);
      if (theirs.match == s.match_index || theirs.match + 1 == s.match_index)  // HandleControl's test
        s.peers[1].recovery = theirs;
    }
    const std::string text = "C" + picojson::value(st).serialize();
    now += 1000;
    bo_session_recv(ours.get(), c.peer_ip, c.peer_port, reinterpret_cast<const uint8_t*>(text.data()),
                    (uint32_t)text.size(), now);
    s.peers[1].lock = LockFromJson(st["lock"].get<picojson::object>());
    LockIn mine = RandomLobbyLock(r, game, AllowedStages(), true);
    const BoLock mine_bo = ToBo(mine);
    bo_session_set_lock(ours.get(), &mine_bo);
    PD::SanitizePortValues(mine.port_values);
    s.local_lock = mine;
    MaybeDecideSetup();

    BoLobby view;
    bo_session_lobby(ours.get(), &view);
    const bool up_decided = s.setup.game == game;
    CHECKF(up_decided == (view.setup != nullptr), "seed %u: decided %d vs ours %d", seed, (int)up_decided,
           (int)(view.setup != nullptr));
    CHECKF(s.recovery.pending == (ours->recovery_pending != 0), "seed %u: pending %d vs ours %d", seed,
           (int)s.recovery.pending, (int)ours->recovery_pending);
    const bool restart = s.recovery.pending && own.match + 1 == s.match_index;
    if (up_decided && view.setup)
    {
      const MatchSetup& u = s.setup;
      const BoMatchSetup& o = *view.setup;
      bool same = u.game == o.game && u.stage == o.stage && u.asl == o.asl && u.num_players == o.num_players &&
                  SameRestore(u.restore, o.restore);
      for (int port = 0; port < 4; ++port)
        same = same && u.players[port].present == (o.players[port].present != 0) &&
               (!u.players[port].present ||
                (u.players[port].char_kind == o.players[port].kind && u.players[port].costume == o.players[port].costume));
      CHECKF(same, "seed %u: setup stage %#x/%#x, restore valid %d/%d frame %lld/%u", seed, u.stage, o.stage,
             (int)u.restore.valid, o.restore.valid, (long long)u.restore.frame, o.restore.frame);
      if (!restart)
        ++normal;
      else if (u.restore.valid && u.restore.checksum != 0)
        ++from_frame;
      else
        ++from_start;
      // (our own "dsr" off, so the state fits the one datagram Sent reads)
      ours->recovery_pending = 0;
      now += 60000;
      bo_session_poll(ours.get(), now);
      picojson::value v;
      std::string mine;
      if (picojson::parse(v, sent.last_state).empty() && v.is<picojson::object>())
      {
        const auto& so = v.get<picojson::object>();
        const auto ms = so.find("match_setup");
        if (ms != so.end())
          mine = ms->second.serialize();
      }
      const bool js = mine == SetupJson(s.setup).serialize();
      CHECKF(js, "seed %u: our match_setup differs from SetupJson:\n   ours   %s\n   theirs %s", seed, mine.c_str(),
             SetupJson(s.setup).serialize().c_str());
      json_same += js;
    }
    else if (!up_decided)
    {
      ++waited;
    }
    changed += players == 3 && !s.recovery.pending && own.match + 1 == s.match_index;
    // the records back to none for the next case
    for (u32 i = 0; i < n; ++i)
      s.history[static_cast<size_t>(own.from + i) % s.history.size()] = FrameRecord{};
    s.history.swap(hist);
  }
  std::printf("   desync restart: %d cases: %d from an agreed frame, %d from the game's start, %d waited for the "
              "peer's checksums, %d with other players (a new game), %d not a restart; setups identical to "
              "upstream DecideRestart; match_setup (\"rs\") JSON identical %d times\n",
              cases, from_frame, from_start, waited, changed, normal, json_same);
  CHECK(from_frame > cases / 3 && from_start > cases / 50 && waited > cases / 50 && changed > 0 && normal > 0);
}
}  // namespace lobbytest

void test_lobby()
{
  lobbytest::Decisions();
  lobbytest::Winners();
  lobbytest::LedgeGrabLimit();
  lobbytest::Restores();
  lobbytest::Restarts();
}
