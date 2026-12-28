// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S4 lobby, end to end: our session against an UpPeer (upstream_peer.h) whose lobby is Brawl
// Online's own (LockJson / LockFromJson, SetupJson / SetupFromJson, MaybeDecideSetup,
// NoteGameStage, ReadGameResult, extracted verbatim), in real time over the pretend network with
// real GekkoNet. Each side's "CSS" plays PPOnline's flow for the mode (OnlineMatchEngine.cpp
// tickConnected, OME:2998-3060): lock in for the next game, in Direct pick a stage once the other
// is ready (the stage select), and leave for the match once the game's setup is there (SESSION
// MATCH_READY). Two games per run, with a winner each (fighter stocks and damage in memory), both
// roles, Direct and Unranked. Included by test_start.cpp after upstream_peer.h.
#pragma once

namespace lobbypeer
{
using namespace uppeer;
using namespace Gprb::Session;

constexpr u32 GAMES = 2, RUN_FRAMES = 150;

// The match's two fighters (ReadFighterFields' entries: id, player, stocks, damage), the same on
// both machines for each game: game 1 P1 3 stocks to 1 (P1 wins), game 2 2 to 2 with 100% to 50%
// (P2 wins on damage).
inline void Fighters(TestImage& m, u32 game)
{
  constexpr u32 ENTRIES = 0x80624780, BASE = TestImage::ARENA2 + 0x3E0000;
  const u32 stocks[2][2] = {{3, 1}, {2, 2}}, damage[2][2] = {{0, 0x42C80000}, {0x42C80000, 0x42480000}};
  const u32 k = game >= 2 ? 1 : 0;
  if (!m.Find(ENTRIES, 8))
    m.Add(0x80624000, 0x1000);
  m.Be32(ENTRIES, BASE);
  m.Be32(ENTRIES + 4, 2);
  for (u32 p = 0; p < 2; ++p)
  {
    const u32 entry = BASE + p * 0x244, owner = BASE + 0x1000 + p * 0x100, data = owner + 0x40;
    m.Be32(entry + 0x04, p);
    m.Be32(entry + 0x58, p);
    m.At(entry + 0x0A)[0] = 0xFF;
    m.Be32(entry + 0x28, owner);
    m.Be32(owner, data);
    m.Be32(data + 0x24, damage[k][p]);
    m.Be32(data + 0x34, stocks[k][p]);
  }
}

// One machine's CSS: what it locks in and picks for each game.
struct Css
{
  bool direct = false;
  u8 kind[GAMES] = {};
  u16 pick[GAMES] = {};       // Direct: its stage select's pick; Unranked game 2: its lock-in's
  u16 asl[GAMES] = {};
  int pick_after[GAMES] = {}; // Direct: frames after the other is ready
  int waited = 0;
  // The lock-in for `game` (or the pick added to it): PPOnline lockIn / setLockInStage / lockInPick
  LockIn Lock(u32 game, bool picked) const
  {
    LockIn l;
    l.ready = true;
    l.css = 0x10;
    l.char_kind = kind[game - 1];
    l.costume = static_cast<u8>(game);
    l.game = game;
    l.asl_high = true;
    l.port_values[0x39] = static_cast<u8>(10 * game);  // a handicap-ish value, kept by the sanitizer
    if (direct)
      l.stage_pick = picked ? pick[game - 1] : game == 1 ? NO_STAGE : STAGE_PENDING;
    else
      l.stage_pick = game >= 2 ? pick[game - 1] : NO_STAGE;  // (PPOnline never picks here)
    l.asl = picked ? asl[game - 1] : 0;
    return l;
  }
};

inline BoLock ToBo(const LockIn& l)
{
  return lobbytest::ToBo(l);
}

// swapped: a room game whose host sits in slot 2 (the room's host left and came back): ports by the
// room's slots, the host deciding from P2 (GameplayOnlineBackend's ported session)
inline void Run(bool ours_host, bool direct, bool swapped = false)
{
  const bool ours_p1 = swapped ? !ours_host : ours_host;
  const int before = g_failures;
  constexpr uint32_t OURS_IP = 0x0A000011, UP_IP = 0x0A000022;
  constexpr uint16_t OURS_PORT = 2626, UP_PORT = 2727;
  const uint32_t SEED = direct ? 0x5EED5EED : 0x0DDBA11u;
  static const uint16_t unranked_stages[] = {0x01, 0x02, 0x03, 0x1C, 0x1F, 0x21};
  const char* mode = swapped ? "Room (host in slot 2)" : direct ? "Direct" : "Unranked";
  g_t0 = Clock::now();
  game::Net net;
  net.loss_pct = 3;
  net.delay_us = 12000;
  net.jitter_us = 6000;
  net.r = Rng((ours_host ? 15 : 16) + (direct ? 0 : 2) + (swapped ? 4 : 0));
  game::Side ours;
  auto up = std::make_unique<UpPeer>();
  ours.who = ours_host ? "ours (host)" : "ours (joiner)";
  up->who = ours_host ? "upstream (joiner)" : "upstream (host)";
  ours.net = up->net = &net;
  ours.me = 0;
  up->me = 1;
  ours.ip = OURS_IP;
  ours.port = ours.seen_port = OURS_PORT;
  ours.peer_ip = UP_IP;
  ours.peer_seen_port = UP_PORT;
  up->ip = UP_IP;
  up->seen_port = UP_PORT;
  up->peer_ip = OURS_IP;
  up->peer_port = OURS_PORT;
  up->host = !ours_host;
  up->local_slot = ours_p1 ? 1 : 0;
  up->peer_slot = 1 - up->local_slot;
  up->session_seed = up->host ? SEED : 0;
  up->have_seed = up->host;
  ours.g.Build(ours_host ? 41 : 42, ours_p1 ? 0 : 1);
  up->g.Build(ours_host ? 42 : 41, ours_p1 ? 1 : 0);
  Fighters(*ours.g.img, 1);
  Fighters(*up->g.img, 1);
  ours.g.Hold(ours_p1 ? 0 : 1, 0x0020);
  up->g.Hold(up->local_slot, 0x0108);
  ours.want_match = up->want_match = false;
  ours.menu_frames = ours.menu_left = 20;
  ours.run_frames = RUN_FRAMES;
  up->end_after = RUN_FRAMES;
  // the match options (ConnectOptions: mm engine.rs 3690-3714), the same on both
  up->net_opts.anyone_picks = up->net_opts.alternate_stages = direct;
  if (!direct)
    up->net_opts.stages.assign(std::begin(unranked_stages), std::end(unranked_stages));
  BoSessionConfig c{};
  c.host = (uint8_t)ours_host;
  c.peer_ip = UP_IP;
  c.peer_port = UP_PORT;
  c.name = "Wii";
  c.game_id = "RSBE01";
  c.session_seed = SEED;
  c.control_id = 77;
  c.gekko_magic = 0x2B2B;
  c.input_delay = 2;
  c.local_pad = (uint8_t)(ours_p1 ? 0 : 1);
  if (swapped)
    c.room_slot = (uint8_t)(ours_p1 ? 1 : 2);
  c.anyone_picks = c.alternate_stages = direct;
  if (!direct)
  {
    c.stages = unranked_stages;
    c.num_stages = sizeof(unranked_stages) / sizeof(unranked_stages[0]);
  }
  CHECK(ours.Init(c, NowUs()) == 0);
  up->now = up->next = NowUs();

  // the two CSSes: in Direct ours picks first in game 1, upstream in game 2; in Unranked game 2
  // both lock in with a pick and the loser's is played
  Css oc, uc;
  oc.direct = uc.direct = direct;
  oc.kind[0] = 0x05, oc.kind[1] = 0x15;
  uc.kind[0] = 0x0B, uc.kind[1] = 0x21;
  oc.pick[0] = 0x0C, oc.pick[1] = 0x1C;
  uc.pick[0] = 0x2D, uc.pick[1] = 0x1F;
  oc.asl[0] = 0x0140, oc.asl[1] = 0x0002;
  uc.asl[0] = 0x0010, uc.asl[1] = 0x0220;
  oc.pick_after[0] = 5, oc.pick_after[1] = 60;
  uc.pick_after[0] = 60, uc.pick_after[1] = 5;
  std::vector<BoMatchSetup> our_setups;
  std::vector<MatchSetup> up_setups;
  std::vector<u64> our_hashes, up_hashes;
  ours.on_frame = [&](game::Side& sd) {
    BoSession* s = sd.s.get();
    BoLobby lb;
    bo_session_lobby(s, &lb);
    if (sd.g.scene != game::Game::MENU || s->phase != BO_PH_CONNECTED || s->await_scene_exit || lb.game > GAMES)
    {
      if (sd.g.scene == game::Game::MENU)
        sd.want_match = false;
      return;
    }
    Fighters(*sd.g.img, lb.game);
    if (!(s->lock.ready && s->lock.game == lb.game && s->lock.kind != 0xFF))
    {
      const BoLock l = ToBo(oc.Lock(lb.game, false));
      bo_session_set_lock(s, &l);
      oc.waited = 0;
    }
    else if (direct && s->lock.stage >= BO_STAGE_PENDING && lb.remote_ready && ++oc.waited >= oc.pick_after[lb.game - 1])
    {
      const BoLock l = ToBo(oc.Lock(lb.game, true));
      bo_session_set_lock(s, &l);
    }
    if (!lb.setup)
      sd.want_match = false;
    else if (!sd.want_match)
    {
      sd.want_match = true;
      sd.menu_left = sd.menu_frames;
      our_setups.push_back(*lb.setup);
    }
  };
  up->on_frame = [&](UpPeer& u) {
    const u32 game = u.match_index + 1;
    if (u.g.scene != game::Game::MENU || u.phase != Phase::Connected || u.await_scene_exit || game > GAMES)
    {
      if (u.g.scene == game::Game::MENU)
        u.want_match = false;
      return;
    }
    Fighters(*u.g.img, game);
    if (!LockedFor(u.local_lock, game))
    {
      u.SetLocalLock(uc.Lock(game, false));
      uc.waited = 0;
    }
    else if (direct && u.local_lock.stage_pick >= STAGE_PENDING && (LockedFor(u.p.lock, game) || u.p.left) &&
             ++uc.waited >= uc.pick_after[game - 1])
    {
      u.SetLocalLock(uc.Lock(game, true));
    }
    if (u.setup.game != game)
      u.want_match = false;
    else if (!u.want_match)
    {
      u.want_match = true;
      u.menu_left = 30;
      up_setups.push_back(u.setup);
    }
  };
  int our_running = 0, up_running = 0;
  const uint64_t limit = NowUs() + 30000000;
  while (NowUs() < limit)
  {
    const uint64_t t = NowUs();
    for (int to = 0; to < 2; ++to)
    {
      while (!net.q[to].empty() && net.q[to].front().at <= t)
      {
        game::Datagram d = std::move(net.q[to].front());
        net.q[to].erase(net.q[to].begin());
        if (to == 0)
          ours.Recv(d, t);
        else
          up->OnDatagram(d, t);
      }
    }
    if (t >= ours.next)
      ours.next = t + (ours.Step(t) == BO_WAIT ? game::WAIT_STEP_US : game::FRAME_US);
    if (t >= up->next)
      up->next = t + (up->Step(t) == BO_WAIT ? game::WAIT_STEP_US : game::FRAME_US);
    // each match's setup hash, once both run it
    if (ours.s->phase == BO_PH_RUNNING && our_running == (int)ours.s->match_index)
    {
      ++our_running;
      our_hashes.push_back(ours.s->setup_hash);
    }
    if (up->phase == Phase::Running && up_running == (int)up->match_index)
    {
      ++up_running;
      up_hashes.push_back(up->setup_hash);
    }
    if (ours.s->match_index == GAMES && up->match_index == GAMES && ours.s->phase == BO_PH_CONNECTED &&
        up->phase == Phase::Connected)
      break;
    std::this_thread::yield();
  }
  CHECKF(ours.s->match_index == GAMES && up->match_index == GAMES, "%s %s: games played: ours %u, upstream %u",
         mode, ours_host ? "host" : "joiner", ours.s->match_index, up->match_index);
  CHECKF(up->desyncs == 0 && ours.s->desync_told == 0 && ours.s->error[0] == 0 && up->error.empty(),
         "desyncs %d, ours %d, errors '%s' '%s'", up->desyncs, (int)ours.s->desync_told, ours.s->error,
         up->error.c_str());
  // the same setups, in order, on both
  bool same = our_setups.size() == GAMES && up_setups.size() == GAMES;
  for (u32 i = 0; same && i < GAMES; ++i)
    same = lobbytest::SameSetup(up_setups[i], our_setups[i]) && our_setups[i].game == i + 1;
  CHECKF(same, "%s %s: setups differ (%zu / %zu)", mode, ours_host ? "host" : "joiner", our_setups.size(),
         up_setups.size());
  // the barrier passed with the same setup hash each match
  CHECKF(our_hashes.size() == GAMES && our_hashes == up_hashes && our_hashes[0] != 0, "setup hashes");
  // the winners: P1 then P2; game 2's pickers are P1 (the loser), and both agree
  CHECKF(ours.s->last_winner == 1 && up->last_winner == 1 && ours.s->last_pickers == 0x1 && up->last_pickers == 0x1,
         "winner ours %u upstream %u, pickers %#x %#x", ours.s->last_winner, up->last_winner, ours.s->last_pickers,
         up->last_pickers);
  CHECK(ours.s->peer.lock.game == GAMES && up->p.lock.game == GAMES);
  CHECK(ours.s->last_stage == up->last_stage);
  // the stages each mode should have given
  if (same)
  {
    const u16 s1 = our_setups[0].stage, s2 = our_setups[1].stage;
    if (direct)
    {
      // game 1 ours picked first, game 2 upstream: the first pick the host saw, with its asl
      CHECKF(s1 == oc.pick[0] && our_setups[0].asl == oc.asl[0], "Direct game 1: stage %#x asl %#x", s1,
             our_setups[0].asl);
      CHECKF(s2 == uc.pick[1] && our_setups[1].asl == uc.asl[1], "Direct game 2: stage %#x asl %#x", s2,
             our_setups[1].asl);
    }
    else
    {
      // game 1 drawn from the pool; game 2 the loser's (P2's, game 1's) pick, never an asl
      CHECKF(std::count(std::begin(unranked_stages), std::end(unranked_stages), s1) == 1 &&
                 our_setups[0].asl == 0,
             "Unranked game 1: stage %#x", s1);
      const u16 loser_pick = ours_p1 ? uc.pick[1] : oc.pick[1];
      CHECKF(s2 == loser_pick && our_setups[1].asl == 0, "Unranked game 2: stage %#x (the loser's %#x)", s2,
             loser_pick);
    }
    for (const auto& st : our_setups)
    {
      CHECK(st.players[0].kind == (ours_p1 ? oc.kind : uc.kind)[st.game - 1]);
      CHECK(st.players[1].kind == (ours_p1 ? uc.kind : oc.kind)[st.game - 1]);
      CHECK(st.players[0].pv[0x39] == 10 * st.game && st.players[0].team == BO_NO_TEAM);
    }
    std::printf("   %s, ours as %s: 2 games; setups identical on both (game 1 stage %#x asl %#x, game 2 stage %#x "
                "asl %#x); barrier setup hashes %016llx / %016llx on both; winners P1 then P2, game 2 picked by "
                "%s; %d datagrams, %d lost\n",
                mode, ours_host ? "host" : "joiner", s1, our_setups[0].asl, s2, our_setups[1].asl,
                (unsigned long long)our_hashes[0], (unsigned long long)our_hashes[1],
                direct ? "the first picker the host saw" : "game 1's loser", net.sent, net.lost);
  }
  if (g_failures != before)
  {
    ours.Dump();
    up->Dump();
  }
  up->DestroyGekko();
}
}  // namespace lobbypeer

void test_lobby_peer()
{
  lobbypeer::Run(true, true);
  lobbypeer::Run(false, true);
  lobbypeer::Run(true, false);
  lobbypeer::Run(false, false);
  lobbypeer::Run(true, false, true);
  lobbypeer::Run(false, false, true);
}
