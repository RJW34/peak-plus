// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// R2: our Ranked game setup (online/match/ranked_setup.c) against Brawl
// Online's own: core/src/Online/GameSetup.cpp and SetFormat.cpp compiled whole and unedited, over a
// fake session layer (Gprb::Session's GetLobby, GetPlayerExtra, GetPlayerLock, GetLinkRoundTrip,
// SetLocalExtra, SetStageDecider, SetQualityIgnorePing), with GameBridge's GameStepResponse
// extracted verbatim (extract_upstream.py) for PPOnline's GP_FETCH_STEP payload.
//
// Each set is played by two machines, the host (in-game port 0) and the joiner (1). Upstream's
// GameSetup (a singleton) plays one of them and our C the other, over a pretend network: each
// machine's extra (its control messages' "x", as text: upstream's picojson serialization, read back
// with picojson on one side and rs_read_extra on the other), its lock-ins and the host's setups go
// with a random delay, in order. Next to upstream runs a shadow, our C in the same role fed exactly
// what upstream is fed (the same lobby, lock-ins, peer extra, round trip, clock, and the same
// random numbers for a step that runs out): after every call both must give the same GameStep
// bytes, view (line, stage, selectable stages), extra bytes, decisions and answers. Between the
// two machines the host's setup must be the stage the joiner's own decider finds, every game, and
// both must end the set alike.
//
// Players are random: they lock in, strike, ban and pick (now and then a stage that cannot be
// chosen, out of turn, or nothing until the step runs out), answer or ignore the ping popup, and a
// machine may freeze (its game stops asking). Games end with a winner, a draw or a desync (played
// again; the third cancels the set). Round trips, names, stage lists (with repeats, 0, kinds above
// 255, too few) and the MK stage clause vary per set; each machine's clock is its own and ours may
// wrap.
//
// Built as its own executable (rs_tests.exe): GameSetup.cpp defines DecideTeams, DecideOutcome and
// StagePickPort, which s2_tests.exe already has as extracted copies.
//   rs_tests.exe [sets] [seed]     (default 100000 sets)
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "rs_test_hooks.h"

#include <fmt/format.h>
#include <picojson.h>

#include "BrawlOnline/Online/GameSetup.h"
#include "BrawlOnline/Rollback/GameplaySession.h"

extern "C" {
#include "ranked_setup.h"
}
#include "test_util.h"

int g_checks = 0, g_failures = 0;

namespace GS = Online::GameSetup;
namespace Sess = Gprb::Session;

// ---- the test's clock and random numbers for upstream (rs_test_hooks.h)

static int64_t g_up_ms;  // upstream's clock (its machine's)
static uint64_t g_up_stream = 1, g_shadow_stream = 1;
static uint64_t* g_stream = &g_up_stream;

static uint32_t Draw(uint64_t& x)
{
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  return static_cast<uint32_t>(x >> 16);
}

std::chrono::rs_test_clock::time_point std::chrono::rs_test_clock::now()
{
  return time_point(duration(g_up_ms));
}

std::uint32_t std::rs_test_engine::operator()()
{
  return Draw(*g_stream);
}

// The shadow's random stage: what upstream's uniform_int_distribution over the same engine gives,
// drawing from the shadow's copy of upstream's stream.
static uint32_t ShadowRandom(void*, uint32_t n)
{
  g_stream = &g_shadow_stream;
  std::rs_test_engine e(0);
  std::uniform_int_distribution<size_t> pick(0, n - 1);
  const uint32_t r = static_cast<uint32_t>(pick(e));
  g_stream = &g_up_stream;
  return r;
}

// ---- the fake session layer upstream's GameSetup calls

struct Fake
{
  Sess::Lobby lobby;
  std::array<std::optional<Sess::LockIn>, 4> locks;
  picojson::object peer_extra;
  Sess::LinkRoundTrip link;
  std::string extra = "{}";  // SetLocalExtra's, serialized
  uint32_t extra_seq = 0;
  std::function<Sess::StageDecision(u32)> decider;
  int ignore_ping = 0;  // SetQualityIgnorePing(true) calls
  bool peer_answered = false;  // PeerAnswered: a ping was answered in this session
};
static Fake g_fake;

namespace Gprb::Session
{
Lobby GetLobby()
{
  return g_fake.lobby;
}
picojson::object GetPlayerExtra(int port)
{
  if (port < 0 || port > 1 || port == g_fake.lobby.local_port)
    return {};
  return g_fake.peer_extra;
}
std::optional<LockIn> GetPlayerLock(int port)
{
  return port >= 0 && port < 4 ? g_fake.locks[port] : std::nullopt;
}
LinkRoundTrip GetLinkRoundTrip()
{
  return g_fake.link;
}
bool PeerAnswered()
{
  return g_fake.peer_answered;
}
void SetLocalExtra(const picojson::object& extra)
{
  g_fake.extra = picojson::value(extra).serialize();
  ++g_fake.extra_seq;
}
void SetStageDecider(std::function<StageDecision(u32 game)> decider)
{
  g_fake.decider = std::move(decider);
}
void SetQualityIgnorePing(bool ignore)
{
  if (ignore)
    ++g_fake.ignore_ping;
}
}  // namespace Gprb::Session

namespace Online::GameBuild
{
// Project+: P+'s own stage numbers, no BrawlEx character names.
std::string Key()
{
  return "";
}
std::string CharacterName(u8)
{
  return "";
}
}  // namespace Online::GameBuild

static int g_stage_selects = 0;
namespace Online::Ranked
{
void OnStageSelect()
{
  ++g_stage_selects;
}
}  // namespace Online::Ranked

#include "upstream_setup_fns.cpp"

// ---- helpers

static std::string Str(const RsView& v)
{
  return v.text;
}

static double Num(const picojson::object& o, const char* k)
{
  const auto it = o.find(k);
  return it != o.end() && it->second.is<double>() ? it->second.get<double>() : -12345;
}

static bool Bool(const picojson::object& o, const char* k)
{
  const auto it = o.find(k);
  return it != o.end() && it->second.is<bool>() && it->second.get<bool>();
}

static std::string Text(const picojson::object& o, const char* k)
{
  const auto it = o.find(k);
  return it != o.end() && it->second.is<std::string>() ? it->second.get<std::string>() : "?";
}

static std::vector<int> Ints(const picojson::object& o, const char* k)
{
  std::vector<int> out;
  const auto it = o.find(k);
  if (it != o.end() && it->second.is<picojson::array>())
  {
    for (const auto& x : it->second.get<picojson::array>())
      out.push_back(x.is<double>() ? static_cast<int>(x.get<double>()) : -1);
  }
  return out;
}

static Sess::LockIn LockOf(const RsLock& l)
{
  Sess::LockIn o;
  o.ready = l.ready != 0;
  o.css = l.css;
  o.char_kind = l.kind;
  o.costume = l.costume;
  o.game = l.game;
  return o;
}

// The characters players pick: P+'s roster with Meta Knight often (the MK stage clause), and
// RANDOM's resolved kind with css 0x29.
static const uint8_t kChars[] = {0x00, 0x02, 0x07, 0x13, 0x15, 0x18, 0x18, 0x18, 0x1A, 0x29,
                                 0x2A, 0x2B, 0x32, 0x33, 0x35, 0x10, 0x0F, 0x14, 0x24, 0x27};
static const char* const kNames[] = {"",          "alice",  "bo",
                                     "Wii-Ryan",  "\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86",  // kana
                                     "0123456789012345678901234567890123456789012345678901234567890123",
                                     "\xF0\x9F\x98\x80x", "a\xC3\xA9"};

// ---- the world: two machines, a pretend network, the session's part

enum
{
  M_EXTRA,
  M_LOCK,
  M_SETUP,
};
struct Msg
{
  uint32_t at;
  int kind;
  std::string extra;
  RsLock lock;
  uint16_t stage;
  uint32_t game;
};

struct Machine
{
  bool up = false;   // upstream's GameSetup plays this machine (and rs is the shadow)
  RankedSetup rs{};  // ours: the machine itself, or upstream's shadow
  RsLock own{}, heard{};
  bool heard_any = false;
  picojson::object heard_obj;
  RsExtra heard_rx{};
  bool setup_ready = false;
  bool disconnected = false;
  bool left = false;  // its session closed (ping check end, stall)
  int32_t link_us = -1;
  uint32_t link_max = 8;
  uint32_t offset = 0;  // this machine's clock: T + offset
  std::deque<Msg> inbox;
  uint32_t inbox_last = 0;
  uint32_t sent_seq = 0;
  // the player
  int act_pct = 50;
  int answer = RS_PING_PLAY;
  int rogue_pm = 0;  // per mille of polls with a stray action
  bool frozen = false;
  uint32_t freeze_at = 0xFFFFFFFF;
  uint8_t chr = 0x07, css = 0x07, costume = 0;
  std::string name;
  RsView view{};
};

struct Stats
{
  uint64_t sets = 0, polls = 0, games = 0, wins = 0, draws = 0, desyncs = 0, cancelled = 0,
           sets_won = 0, ping_clear = 0, ping_play = 0, ping_declined = 0, stalls = 0, capped = 0,
           auto_actions = 0, acts = 0, refused = 0, checks_joiner = 0, mk_free = 0, dsr = 0,
           up_host = 0, extras = 0, page_none = 0, capped_frozen = 0;
};
static Stats g_st;

struct World
{
  Rng rng{1};
  Machine m[2];
  int up_role = 0;
  uint32_t T = 0;
  uint32_t game = 1;
  bool in_match = false;
  uint32_t match_end = 0;
  uint16_t stage = RS_NO_STAGE;  // the host's setup of `game`
  int desyncs = 0;
  uint32_t desync_pct = 5;  // of games
  bool over = false;
  bool cancelled = false;
  uint32_t lat_min = 0, lat_max = 0;
  bool manual = false;  // scripted: no players, the test acts
  std::vector<uint16_t> starters, stages;
  bool mk = false;
  int fails_before = 0;
  std::string what;  // the set's description, printed with its first failure

  uint32_t Now(int i) const { return T + m[i].offset; }

  RsInput Input(int i) const
  {
    const Machine& s = m[i];
    RsInput in{};
    in.lobby.active = 1;
    in.lobby.connected = !s.disconnected;
    in.lobby.in_match = in_match;
    in.lobby.disconnected = s.disconnected;
    in.lobby.setup_ready = s.setup_ready;
    in.lobby.game = game;
    in.locks[i] = s.own;
    in.locks[1 - i] = s.heard;
    in.peer = s.heard_any ? &s.heard_rx : nullptr;
    // the session pings every 200 ms from the set's start; the first link_max pings come back
    const uint32_t n = s.link_us < 0 ? 0 : std::min<uint32_t>(s.link_max, T / 200);
    in.link_samples = n;
    in.link_us = n ? s.link_us : -1;
    in.now_ms = Now(i);
    return in;
  }

  // Upstream's machine's view of the session, for the fake layer.
  void SetFake(int i)
  {
    const Machine& s = m[i];
    const RsInput in = Input(i);
    Sess::Lobby l;
    l.active = true;
    l.connected = in.lobby.connected;
    l.in_match = in.lobby.in_match;
    l.disconnected = in.lobby.disconnected;
    l.setup_ready = in.lobby.setup_ready;
    l.game = game;
    l.local_port = i;
    l.num_players = 2;
    g_fake.lobby = l;
    // upstream's own lock-in is always there (none written: LockIn{}); the peer's is nullopt until heard
    g_fake.locks = {};
    for (int p = 0; p < 2; ++p)
    {
      if (in.locks[p].present)
        g_fake.locks[p] = LockOf(in.locks[p]);
      else if (p == i)
        g_fake.locks[p] = Sess::LockIn{};
    }
    g_fake.peer_extra = s.heard_any ? s.heard_obj : picojson::object{};
    g_fake.link.samples = in.link_samples;
    g_fake.peer_answered |= in.link_samples > 0;
    g_fake.link.median_ms = in.link_us < 0 ? -1.0 : in.link_us / 1000.0;
    g_up_ms = static_cast<int64_t>(T) + s.offset;
    Online::GameBridge::s_port_names = {m[0].name, m[1].name, "", ""};
  }

  void Send(int from, Msg msg)
  {
    Machine& to = m[1 - from];
    const uint32_t lat = lat_min + rng.below(lat_max - lat_min + 1);
    msg.at = std::max(to.inbox_last, T + lat);
    to.inbox_last = msg.at;
    to.inbox.push_back(std::move(msg));
  }

  // Our extra went out if it changed (upstream's machine: the fake's, which the shadow's equals).
  void SendExtra(int i)
  {
    Machine& s = m[i];
    const uint32_t seq = s.up ? g_fake.extra_seq : s.rs.extra_seq;
    if (seq == s.sent_seq)
      return;
    s.sent_seq = seq;
    Msg msg{};
    msg.kind = M_EXTRA;
    msg.extra = s.up ? g_fake.extra : std::string(s.rs.extra, s.rs.extra_len);
    Send(i, msg);
    ++g_st.extras;
  }

  void Lock(int i, uint32_t g, bool change)
  {
    Machine& s = m[i];
    if (change)
    {
      s.chr = kChars[rng.below(sizeof(kChars))];
      s.css = rng.below(6) == 0 ? 0x29 : s.chr;
      s.costume = static_cast<uint8_t>(rng.below(5));
    }
    s.own = {1, 1, s.css, s.chr, s.costume, g};
    Msg msg{};
    msg.kind = M_LOCK;
    msg.lock = s.own;
    Send(i, msg);
  }

  // Upstream's machine's state against its shadow's.
  void CompareState(int i, const char* where, const picojson::object* status = nullptr)
  {
    Machine& s = m[i];
    if (!s.up)
      return;
    CHECKF(g_fake.extra == std::string(s.rs.extra, s.rs.extra_len) && g_fake.extra_seq == s.rs.extra_seq,
           "%s: extra upstream %s (%u) ours %s (%u)", where, g_fake.extra.c_str(), g_fake.extra_seq, s.rs.extra,
           s.rs.extra_seq);
    CHECKF(GS::OpponentStalled() == (rs_opponent_stalled(&s.rs) != 0), "%s: stalled", where);
    CHECKF(GS::LeaveIsFree() == (rs_leave_is_free(&s.rs, Now(i)) != 0), "%s: leave free", where);
    CHECKF(GS::SetDone() == (rs_set_done(&s.rs) != 0), "%s: set done", where);
    CHECKF(GS::IsActive() == (rs_is_active(&s.rs) != 0), "%s: active", where);
    CHECKF(GS::SetGameOf(game) == rs_set_game_of(&s.rs, game), "%s: set game", where);
    const picojson::object st = status ? *status : GS::Status();
    const auto& pc = st.find("ping_check")->second.get<picojson::object>();
    CHECKF(Num(pc, "own_ms") == s.rs.ping.own_ms && Num(pc, "ms") == s.rs.ping.ms &&
               Num(pc, "answer") == s.rs.ping.answer && Num(pc, "result") == s.rs.ping.result &&
               Text(pc, "end_text") == s.rs.ping.end_text,
           "%s: ping check upstream own %g ms %g answer %g result %g '%s', ours %d %d %d %d '%s'", where,
           Num(pc, "own_ms"), Num(pc, "ms"), Num(pc, "answer"), Num(pc, "result"), Text(pc, "end_text").c_str(),
           s.rs.ping.own_ms, s.rs.ping.ms, s.rs.ping.answer, s.rs.ping.result, s.rs.ping.end_text);
    std::vector<int> mine(s.rs.actions, s.rs.actions + s.rs.n_actions);
    CHECKF(Ints(st, "actions") == mine && Num(st, "game") == s.rs.act_game, "%s: actions", where);
    CHECKF(Num(st, "auto_actions") == s.rs.auto_actions, "%s: auto actions", where);
    const std::vector<int> wins = Ints(st, "wins");
    CHECKF(wins.size() == 2 && wins[0] == s.rs.wins[0] && wins[1] == s.rs.wins[1] &&
               Num(st, "last_winner") == s.rs.last_winner,
           "%s: score", where);
  }

  void Poll(int i)
  {
    Machine& s = m[i];
    if (s.frozen || s.left)
      return;
    ++g_st.polls;
    const RsInput in = Input(i);
    if (s.up)
    {
      SetFake(i);
      const int ignore_before = g_fake.ignore_ping;
      const Online::GameBridge::Response resp = Online::GameBridge::GameStepResponse();
      const picojson::object st = GS::Status();
      rs_current(&s.rs, &in, &s.view);
      uint8_t bytes[RS_STEP_SIZE];
      rs_write_step(&s.rs, &s.view, in.locks, bytes);
      const auto& uv = st.find("view")->second.get<picojson::object>();
      const bool same_bytes = std::equal(bytes, bytes + RS_STEP_SIZE, resp.payload.begin()) &&
                              std::all_of(resp.payload.begin() + RS_STEP_SIZE, resp.payload.end(),
                                          [](u8 b) { return b == 0; });
      std::vector<int> sel(s.view.selectable, s.view.selectable + s.view.n_selectable);
      const bool same_view = Text(uv, "text") == Str(s.view) && Num(uv, "stage") == s.view.stage &&
                             Num(uv, "game") == s.view.game && Ints(uv, "selectable") == sel;
      CHECKF(same_bytes && same_view, "GameStep: upstream '%s' [%s] ours '%s' [%s]", Text(uv, "text").c_str(),
             hex(resp.payload.data(), RS_STEP_SIZE).c_str(), s.view.text, hex(bytes, RS_STEP_SIZE).c_str());
      CHECKF((g_fake.ignore_ping != ignore_before) == (s.view.play_at_ping != 0), "play at ping");
      CompareState(i, "Current", &st);
      if (s.view.n_page > 39)
        ++g_st.page_none;
    }
    else
    {
      rs_current(&s.rs, &in, &s.view);
    }
    SendExtra(i);
  }

  // GP_COMPLETE_STEP on machine i.
  bool Act(int i, uint8_t kind, uint16_t asl)
  {
    Machine& s = m[i];
    const RsInput in = Input(i);
    bool ok;
    ++g_st.acts;
    if (s.up)
    {
      SetFake(i);
      ok = GS::Act(kind, asl);
      const bool ours = rs_act(&s.rs, &in, kind, asl) != 0;
      CHECKF(ok == ours, "Act %#x: upstream %d ours %d", kind, ok, ours);
      CompareState(i, "Act");
    }
    else
    {
      ok = rs_act(&s.rs, &in, kind, asl) != 0;
    }
    if (!ok)
      ++g_st.refused;
    SendExtra(i);
    return ok;
  }

  RsDecision Decide(int i, uint32_t g)
  {
    Machine& s = m[i];
    const RsInput in = Input(i);
    const RsDecision d = rs_decide(&s.rs, &in, g);
    if (s.up)
    {
      SetFake(i);
      const Sess::StageDecision u = g_fake.decider ? g_fake.decider(g) : Sess::StageDecision{};
      CHECKF(u.applies == (d.applies != 0) && u.wait == (d.wait != 0) && u.stage == d.stage && u.asl == d.asl,
             "Decide %u: upstream %d %d %#x %#x ours %d %d %#x %#x", g, u.applies, u.wait, u.stage, u.asl,
             d.applies, d.wait, d.stage, d.asl);
      CompareState(i, "Decide");
    }
    return d;
  }

  // The peer's session is gone: whether that ends the set as the ping check's end. Decided at the
  // first call, on both sides at once.
  bool LostLinkEnds(int i)
  {
    Machine& s = m[i];
    const bool ours = rs_lost_link_ends_ping_check(&s.rs, Now(i)) != 0;
    if (s.up)
    {
      g_up_ms = static_cast<int64_t>(T) + s.offset;
      const bool u = GS::LostLinkEndsPingCheck();
      CHECKF(u == ours, "LostLinkEndsPingCheck: upstream %d ours %d", u, ours);
      CompareState(i, "LostLinkEndsPingCheck");
    }
    return ours;
  }

  const char* TakePingEnd(int i)
  {
    Machine& s = m[i];
    const char* ours = rs_take_ping_check_end(&s.rs, s.disconnected, Now(i));
    if (s.up)
    {
      g_up_ms = static_cast<int64_t>(T) + s.offset;
      const std::optional<std::string> u = GS::TakePingCheckEnd(s.disconnected);
      CHECKF(u.has_value() == (ours != nullptr) && (!u || *u == ours), "TakePingCheckEnd: upstream '%s' ours '%s'",
             u ? u->c_str() : "-", ours ? ours : "-");
      CompareState(i, "TakePingCheckEnd");
    }
    return ours;
  }

  void Deliver()
  {
    for (int i = 0; i < 2; ++i)
    {
      Machine& s = m[i];
      while (!s.inbox.empty() && s.inbox.front().at <= T)
      {
        Msg msg = std::move(s.inbox.front());
        s.inbox.pop_front();
        if (s.left)
          continue;
        if (msg.kind == M_EXTRA)
        {
          picojson::value v;
          const std::string err = picojson::parse(v, msg.extra);
          CHECKF(err.empty() && v.is<picojson::object>(), "extra %s", msg.extra.c_str());
          s.heard_obj = v.get<picojson::object>();
          CHECK(rs_read_extra(msg.extra.data(), static_cast<uint32_t>(msg.extra.size()), &s.heard_rx) == 0);
          s.heard_any = true;
        }
        else if (msg.kind == M_LOCK)
        {
          s.heard = msg.lock;
        }
        else if (msg.kind == M_SETUP && msg.game == game && !in_match)
        {
          // The joiner takes the host's setup and checks it against its own decider (GS:4023).
          const RsDecision d = Decide(i, msg.game);
          CHECKF(d.applies && !d.wait && d.stage == msg.stage,
                 "joiner's check of game %u: host %#x, joiner %d %d %#x", msg.game, msg.stage, d.applies, d.wait,
                 d.stage);
          ++g_st.checks_joiner;
          s.setup_ready = true;
        }
      }
    }
  }

  void Begin(int up, uint64_t seed)
  {
    up_role = up;
    g_fake = Fake{};
    g_up_stream = g_shadow_stream = seed | 1;
    for (int i = 0; i < 2; ++i)
    {
      Machine& s = m[i];
      s.up = i == up;
      if (s.up)
      {
        g_up_ms = static_cast<int64_t>(T) + s.offset;
        GS::Begin(i, starters, stages, mk);
        std::array<std::string, GS::MAX_PORTS> names{m[0].name, m[1].name};
        GS::SetPortNames(names);
      }
      rs_begin(&s.rs, i, starters.data(), static_cast<uint32_t>(starters.size()), stages.data(),
               static_cast<uint32_t>(stages.size()), mk, static_cast<uint32_t>(rng.next()), Now(i));
      rs_set_names(&s.rs, m[0].name.c_str(), m[1].name.c_str());
      if (s.up)
      {
        s.rs.random_below = ShadowRandom;
        CompareState(i, "Begin");
      }
      s.sent_seq = 0;
      SendExtra(i);
    }
  }

  void End()
  {
    for (int i = 0; i < 2; ++i)
    {
      Machine& s = m[i];
      rs_end(&s.rs);
      if (s.up)
      {
        GS::End();
        CompareState(i, "End");
      }
    }
  }

  void StartMatchIfReady()
  {
    if (!in_match && m[0].setup_ready && m[1].setup_ready)
    {
      in_match = true;
      match_end = T + 1000 + rng.below(manual ? 1 : 30000);
    }
  }

  // The game ends: a winner (0, 1), a draw (0xFE), or a desync (0xFD: played again; the third
  // cancels the set).
  void EndGame(uint8_t how)
  {
    ++g_st.games;
    if (how == 0xFD && ++desyncs >= 3)
    {
      ++g_st.cancelled;
      cancelled = true;
      over = true;
      in_match = false;
      return;
    }
    for (int i = 0; i < 2; ++i)
    {
      Machine& s = m[i];
      if (how == 0xFD)
      {
        rs_on_game_restarting(&s.rs, game, stage, 0);
        if (s.up)
          GS::OnGameRestarting(game, stage, 0);
      }
      else
      {
        rs_on_game_result(&s.rs, how, stage);
        if (s.up)
          GS::OnGameResult(how, stage);
      }
      if (s.up)
        CompareState(i, "game end");
      s.setup_ready = false;
    }
    g_st.desyncs += how == 0xFD;
    g_st.draws += how == 0xFE;
    g_st.wins += how < 2;
    in_match = false;
    ++game;
    stage = RS_NO_STAGE;
  }

  // The session: the host sets the game up once both are locked in for it and its decider has the
  // stage; the joiner takes it (Deliver); the match runs once both have it.
  void Session()
  {
    if (over)
      return;
    if (in_match)
    {
      if (!manual && T >= match_end)
      {
        const uint32_t r = rng.below(100);
        EndGame(r < desync_pct ? 0xFD : r < desync_pct + 6 ? 0xFE : static_cast<uint8_t>(r & 1));
      }
      return;
    }
    Machine& h = m[0];
    if (!h.setup_ready && !h.left && !m[1].left && h.own.ready && h.own.game == game && h.heard.present &&
        h.heard.ready && h.heard.game == game)
    {
      const RsDecision d = Decide(0, game);
      if (d.applies && !d.wait)
      {
        h.setup_ready = true;
        stage = d.stage;
        Msg msg{};
        msg.kind = M_SETUP;
        msg.stage = d.stage;
        msg.game = game;
        Send(0, msg);
      }
    }
    StartMatchIfReady();
  }

  // A random player's move on machine i, after its poll.
  void Play(int i)
  {
    Machine& s = m[i];
    const RsView& v = s.view;
    if (s.frozen || s.left || !v.active)
      return;
    if (s.rogue_pm && rng.below(1000) < static_cast<uint32_t>(s.rogue_pm))
    {
      // a stray press: any kind (the ping answers too), or a lock-in not asked for (only before
      // this game's: a lock-in never changes once made for the game)
      if (rng.below(3) || (s.own.ready && s.own.game == v.game))
        Act(i, static_cast<uint8_t>(rng.below(4) ? rng.below(256) : 0xF1 + rng.below(2)),
            static_cast<uint16_t>(rng.below(4) ? 0 : rng.below(0x2000)));
      else
        Lock(i, v.game, true);
      return;
    }
    // the CSS locks in by itself once the step's time is up
    if (v.time_up && !(s.own.ready && s.own.game == v.game))
    {
      Lock(i, v.game, false);
      return;
    }
    // the popup is answered (or not) whatever the player's pace; the rest at its pace (0: never by
    // itself, every step runs out)
    if (rng.below(100) >= (v.type == RS_STEP_PING ? 30u : static_cast<uint32_t>(s.act_pct)))
      return;
    switch (v.type)
    {
    case RS_STEP_PING:
      if (v.my_turn && v.ping_ms && s.answer != RS_PING_NONE)
        Act(i, s.answer == RS_PING_PLAY ? RS_PING_ACT_PLAY : RS_PING_ACT_CANCEL, 0);
      break;
    case RS_STEP_CHAR:
    case RS_STEP_RESUME:
      if (v.may_lock && !(s.own.ready && s.own.game == v.game))
        Lock(i, v.game, v.type == RS_STEP_CHAR && rng.below(3) != 0);
      break;
    case RS_STEP_STRIKE:
    case RS_STEP_PICK:
      if (v.my_turn || rng.below(20) == 0)
      {
        const uint8_t k = v.n_selectable && rng.below(10) ? v.selectable[rng.below(v.n_selectable)] :
                                                           static_cast<uint8_t>(rng.below(256));
        Act(i, k, static_cast<uint16_t>(v.type == RS_STEP_PICK && rng.below(3) == 0 ? rng.below(0x2000) : 0));
      }
      break;
    default:
      break;
    }
  }

  // Properties of the steps any Ranked set must keep (besides matching upstream).
  void Properties(int i)
  {
    const RsView& v = m[i].view;
    const RankedSetup& r = m[i].rs;
    if (!v.active)
      return;
    if ((v.type == RS_STEP_STRIKE || v.type == RS_STEP_PICK) && v.n_selectable && r.mk_clause &&
        v.type == RS_STEP_PICK && v.n_selectable == v.n_page)
      ++g_st.mk_free;
    if (v.type == RS_STEP_PICK && r.last_winner <= 1 && r.wins[1 - r.last_winner] > 0 &&
        r.last_win_stage[1 - r.last_winner] != RS_NO_STAGE && v.n_selectable < v.n_page)
    {
      const uint8_t k = static_cast<uint8_t>(r.last_win_stage[1 - r.last_winner]);
      bool listed = false;
      for (int j = 0; j < v.n_selectable; ++j)
        listed = listed || v.selectable[j] == k;
      ++g_st.dsr;
      CHECKF(!listed || r.mk_clause, "Dave's stupid rule: %#x selectable", k);
    }
  }

  // One step of time: deliveries, each machine's poll and move (in a random order), the session,
  // the ends of the set.
  void Tick(uint32_t dt)
  {
    T += dt;
    Deliver();
    const int first = static_cast<int>(rng.below(2));
    for (int k = 0; k < 2; ++k)
    {
      const int i = k ? 1 - first : first;
      Machine& s = m[i];
      if (!s.frozen && T >= s.freeze_at)
        s.frozen = true;
      if (s.frozen || s.left)
        continue;  // its view is the last one it had
      Poll(i);
      Properties(i);
      if (!manual)
        Play(i);
    }
    Session();
    for (int i = 0; i < 2; ++i)
    {
      Machine& s = m[i];
      if (s.frozen || s.left)
        continue;
      // GET_MATCH_STATE: the ping check's end (GB:1525-1548), then the opponent's stall (GB:1607-1615)
      if (TakePingEnd(i))
      {
        s.left = true;
        m[1 - i].disconnected = true;
        ++g_st.ping_declined;
      }
      else if (rs_opponent_stalled(&s.rs))
      {
        s.left = true;
        m[1 - i].disconnected = true;
        ++g_st.stalls;
        over = true;
      }
    }
    if (m[0].left && m[1].left)
      over = true;
    // a machine whose peer left in the ping check while leaving was free takes its end at once; one
    // whose peer is gone otherwise (stall) ends the set
    for (int i = 0; i < 2; ++i)
    {
      if (m[i].left && !m[1 - i].left && !m[1 - i].frozen && !LostLinkEnds(1 - i))
        over = true;
      if (m[i].left && m[1 - i].frozen)
        over = true;
    }
    if (rs_set_done(&m[0].rs) && rs_set_done(&m[1].rs))
      over = true;
  }
};

// ---- the random sets

static std::vector<uint16_t> RandomList(Rng& r, bool starters)
{
  std::vector<uint16_t> out;
  const uint32_t kind = r.below(10);
  if (kind == 0)
    return out;  // none: P+'s
  if (starters)
  {
    static const uint16_t pool[] = {0x01, 0x02, 0x21, 0x2D, 0x2E, 0x0C, 0x1F, 0x09, 0x23, 0x03};
    const uint32_t n = kind == 1 ? 1 + r.below(7) : 5;  // sometimes not five
    for (uint32_t i = 0; i < n; ++i)
      out.push_back(pool[r.below(sizeof(pool) / sizeof(pool[0]))]);
    if (kind == 2)
      out[r.below(n)] = static_cast<uint16_t>(r.below(3) == 0 ? 0 : 0x100 + r.below(50));
    if (kind > 2)
    {
      // five different (production's: 9, 33, 1, 46, 4 in mm's order)
      out = {0x09, 0x21, 0x01, 0x2E, 0x04};
      if (r.below(2))
      {
        out.clear();
        while (out.size() < 5)
        {
          const uint16_t k = static_cast<uint16_t>(1 + r.below(60));
          if (std::find(out.begin(), out.end(), k) == out.end())
            out.push_back(k);
        }
      }
    }
    return out;
  }
  if (kind == 1)
  {
    out = {0x23, 0x1F, 0x0C, 0x2D, 0x09, 0x21, 0x01, 0x2E, 0x04};  // production's Ranked list
    return out;
  }
  if (kind == 4)
  {
    // exactly 39 or 40 different stages with the starters (the most a page holds is 39)
    const uint32_t n = 34 + r.below(6);
    for (uint32_t k = 0x30; out.size() < n; ++k)
      out.push_back(static_cast<uint16_t>(k));
    return out;
  }
  const uint32_t n = kind == 2 ? r.below(5) : kind == 3 ? 40 + r.below(30) : 4 + r.below(16);
  for (uint32_t i = 0; i < n; ++i)
  {
    const uint32_t x = r.below(40);
    out.push_back(static_cast<uint16_t>(x == 0 ? 0 : x == 1 ? 0x100 + r.below(300) : x < 6 ? 1 + r.below(255) :
                                                                                     1 + r.below(64)));
  }
  return out;
}

static void RandomSet(uint64_t seed)
{
  World w;
  w.rng = Rng(seed);
  Rng& r = w.rng;
  const int up = static_cast<int>(r.below(2));
  g_st.up_host += up == 0;
  w.starters = RandomList(r, true);
  w.stages = RandomList(r, false);
  w.mk = r.below(4) == 0;
  w.desync_pct = r.below(4) == 0 ? 25 + r.below(30) : 3;
  w.lat_min = r.below(80);
  w.lat_max = w.lat_min + r.below(400);
  w.T = 0;
  for (int i = 0; i < 2; ++i)
  {
    Machine& s = w.m[i];
    s.name = kNames[r.below(sizeof(kNames) / sizeof(kNames[0]))];
    // our clock may wrap during the set; upstream's never does (a steady clock)
    s.offset = r.below(3) == 0 ? 0xFFFFFFFFu - r.below(200000) : r.below(1u << 30);
    // round trips: none, low, high, or one whose game round trip (+16.68 ms, rounded) is 178-182 ms
    // (now and then about 10 s, where the published round trip stops at 9999 ms)
    const uint32_t lk = r.below(12);
    s.link_us = lk == 0  ? -1 :
                lk < 7   ? static_cast<int32_t>(5000 + r.below(150000)) :
                lk < 10  ? static_cast<int32_t>(150000 + r.below(150000)) :
                lk == 10 ? static_cast<int32_t>(161317 + r.below(4000)) :
                r.below(8) ? static_cast<int32_t>(200000 + r.below(300000)) :
                             static_cast<int32_t>(9000000 + r.below(2000000));
    s.link_max = r.below(4) == 0 ? 1 + r.below(8) : 8;
    s.act_pct = r.below(8) == 0 ? 0 : 5 + static_cast<int>(r.below(95));
    const uint32_t a = r.below(20);
    s.answer = a < 15 ? RS_PING_PLAY : a < 18 ? RS_PING_CANCEL : RS_PING_NONE;
    s.rogue_pm = r.below(3) == 0 ? static_cast<int>(r.below(60)) : 0;
    s.freeze_at = r.below(40) == 0 ? r.below(200000) : 0xFFFFFFFFu;
    s.chr = kChars[r.below(sizeof(kChars))];
    s.css = s.chr;
  }
  w.what = fmt::format("seed {} upstream {} mk {} starters {} stages {}", seed, up ? "joiner" : "host", w.mk,
                       w.starters.size(), w.stages.size());
  const int fails = g_failures;
  w.Begin(up, seed);
  int ticks = 0;
  for (; !w.over && ticks < 4000; ++ticks)
  {
    const uint32_t x = r.below(100);
    // a poll at least every 14 s: the step's own end comes 15 s before the opponent counts as stalled
    w.Tick(x < 70 ? 16 + r.below(400) : x < 97 ? 500 + r.below(4500) : 5000 + r.below(9000));
    if (g_failures != fails)
      break;
  }
  // (a machine that froze where upstream has no stall check: before its ping is heard, or in a
  // desync's resume, GS:1252; the other waits on)
  if (!w.over && g_failures == fails && (w.m[0].frozen || w.m[1].frozen))
    ++g_st.capped_frozen;
  if (!w.over && g_failures == fails && ++g_st.capped <= 3)
    std::printf("   (cut at the tick cap: %s; views '%s' / '%s')\n", w.what.c_str(), w.m[0].view.text,
                w.m[1].view.text);
  // the last view of a won set, then the end
  if (g_failures == fails)
  {
    w.Tick(20);
    for (int i = 0; i < 2; ++i)
    {
      g_st.auto_actions += w.m[i].rs.auto_actions;
      if (w.m[i].rs.ping.result == 1)
        ++g_st.ping_clear;
      if (w.m[i].rs.ping.result == 2)
        ++g_st.ping_play;
    }
    if (rs_set_done(&w.m[0].rs) && rs_set_done(&w.m[1].rs))
    {
      ++g_st.sets_won;
      CHECKF(w.m[0].rs.wins[0] == w.m[1].rs.wins[0] && w.m[0].rs.wins[1] == w.m[1].rs.wins[1],
             "the two machines' scores differ");
    }
  }
  w.End();
  ++g_st.sets;
  if (g_failures != fails)
    std::printf("  (in the set: %s)\n", w.what.c_str());
}

// ---- targeted cases

// A scripted world: upstream plays `up`, no latency, no players.
static World Scripted(int up, const char* host, const char* joiner, std::vector<uint16_t> starters = {},
                      std::vector<uint16_t> stages = {}, bool mk = false, int32_t link_host = 20000,
                      int32_t link_joiner = 20000)
{
  World w;
  w.manual = true;
  w.starters = std::move(starters);
  w.stages = std::move(stages);
  w.mk = mk;
  w.m[0].name = host;
  w.m[1].name = joiner;
  w.m[0].link_us = link_host;
  w.m[1].link_us = link_joiner;
  w.m[0].offset = 1000;
  w.m[1].offset = 0xFFFFF000u;  // ours wraps a few seconds in
  w.Begin(up, 7);
  return w;
}

static void Expect(World& w, int i, int type, bool my_turn, const char* text)
{
  const RsView& v = w.m[i].view;
  CHECKF(v.active && v.type == type && (v.my_turn != 0) == my_turn && std::string(v.text) == text,
         "P%d: type %d turn %d '%s', expected %d %d '%s'", i + 1, v.type, v.my_turn, v.text, type, my_turn, text);
}

// Both lock in for the game and the match is played to `winner`.
static void PlayGame(World& w, uint8_t winner)
{
  for (int k = 0; k < 4 && !w.in_match; ++k)
    w.Tick(10);
  CHECKF(w.in_match, "game %u did not start", w.game);
  w.EndGame(winner);
  w.Tick(10);
}

static void TestScriptedSet(int up)
{
  World w = Scripted(up, "alice", "bo");
  // the ping check: measuring, then clear (both about 37 ms)
  w.Tick(10);
  Expect(w, 0, RS_STEP_PING, false, "Checking the connection...");
  w.Tick(2000);  // 8 pings: each machine has its own, the other's comes with its next extra
  Expect(w, 0, RS_STEP_PING, false, "Checking the connection...");
  w.Tick(10);
  Expect(w, 0, RS_STEP_CHAR, true, "Opponent: bo - Press START (45)");
  Expect(w, 1, RS_STEP_CHAR, true, "Opponent: alice - Press START (45)");
  CHECK(w.m[0].rs.ping.ms == 37 && w.m[0].rs.ping.result == 1);
  w.Lock(0, 1, true);
  w.Tick(5000);
  Expect(w, 0, RS_STEP_CHAR, false, "Opponent: bo - Waiting (40)");
  w.m[1].chr = w.m[1].css = 0x13;
  w.Lock(1, 1, false);
  w.Tick(10);
  // strikes 1-2-1 over P+'s five: the host strikes first
  Expect(w, 0, RS_STEP_STRIKE, true, "Strike 1 stage (30)");
  Expect(w, 1, RS_STEP_STRIKE, false, "Opponent is striking (30)");
  CHECK(w.m[0].view.to_sss && w.m[0].view.n_selectable == 5 && w.m[0].view.n_page == 15);
  CHECK(!w.Act(1, 0x01, 0));  // not the joiner's turn
  CHECK(!w.Act(0, 0x03, 0));  // not a starter
  CHECK(w.Act(0, 0x01, 0));
  w.Tick(10);
  Expect(w, 1, RS_STEP_STRIKE, true, "Strike 2 stages (30)");
  CHECK(w.Act(1, 0x02, 0));
  w.Tick(10);
  Expect(w, 1, RS_STEP_STRIKE, true, "Strike 1 stage (30)");
  CHECK(!w.Act(1, 0x02, 0));  // already struck
  CHECK(w.Act(1, 0x21, 0));
  w.Tick(3000);
  Expect(w, 0, RS_STEP_STRIKE, true, "Strike 1 stage (10)");  // the last single strike has 10 s
  CHECK(w.Act(0, 0x2D, 0));
  w.Tick(10);
  // Pokemon Stadium 2 is left
  CHECK(w.stage == 0x2E && w.m[0].setup_ready && !w.m[1].setup_ready);  // the joiner's comes next
  PlayGame(w, 0);  // alice wins on PS2
  // game 2: alice (the winner) chooses first, bo sees her character, then alice bans two and bo picks
  Expect(w, 0, RS_STEP_CHAR, true, "Press START to lock in (45)");
  Expect(w, 1, RS_STEP_CHAR, false, "alice is picking, then you (45)");
  w.m[0].chr = 0x18;
  w.m[0].css = 0x29;  // on RANDOM: bo sees "Random"
  w.Lock(0, 2, false);
  w.Tick(1000);
  Expect(w, 0, RS_STEP_CHAR, false, "bo is picking (45)");  // the loser's timer starts now
  Expect(w, 1, RS_STEP_CHAR, true, "Your turn: alice picked Random (45)");
  w.Lock(1, 2, false);
  w.Tick(10);
  Expect(w, 0, RS_STEP_STRIKE, true, "Ban 2 stages (30)");
  Expect(w, 1, RS_STEP_STRIKE, false, "Opponent is banning (30)");
  CHECK(w.Act(0, 0x09, 0) && w.Act(0, 0x2E, 0));
  w.Tick(10);
  Expect(w, 1, RS_STEP_PICK, true, "Pick a stage (30)");
  Expect(w, 0, RS_STEP_PICK, false, "Opponent is picking (30)");
  CHECK(!w.Act(1, 0x09, 0));         // banned
  CHECK(w.Act(1, 0x0D, 0x0140));     // Yoshi's Island with L and the A button (published as l/lh)
  w.Tick(10);
  CHECK(w.stage == 0x0D);
  PlayGame(w, 1);  // bo wins on Yoshi's
  // game 3: bo chose... bo (winner) first; alice (loser, 1 win on PS2) may not pick PS2
  Expect(w, 1, RS_STEP_CHAR, true, "Press START to lock in (45)");
  w.Lock(1, 3, false);
  w.Tick(10);
  w.Lock(0, 3, false);
  w.Tick(10);
  CHECK(w.Act(1, 0x01, 0) && w.Act(1, 0x02, 0));
  w.Tick(10);
  {
    const RsView& v = w.m[0].view;
    bool ps2 = false;
    for (int j = 0; j < v.n_selectable; ++j)
      ps2 = ps2 || v.selectable[j] == 0x2E;
    CHECKF(!ps2 && v.n_selectable == 12, "game 3: %d selectable", v.n_selectable);
    CHECK(!w.Act(0, 0x2E, 0));  // Dave's stupid rule
  }
  // alice lets the pick run out: a random stage is picked for her after 33 s
  w.Tick(32000);
  CHECK(w.m[0].rs.auto_actions == 0);
  w.Tick(1500);
  CHECK(w.m[0].rs.auto_actions == 1 && w.stage != RS_NO_STAGE && w.stage != 0x2E);
  PlayGame(w, 0);
  CHECK(rs_set_done(&w.m[0].rs) && rs_set_done(&w.m[1].rs));
  Expect(w, 0, RS_STEP_DONE, false, "Set complete");
  CHECK(w.m[0].view.may_lock == 0);
  w.End();
}

static void TestPingDecline(int up, bool joiner_cancels)
{
  // 200 ms and 150 ms: the set's round trip is the higher one, 217 ms
  World w = Scripted(up, "alice", "", {}, {}, false, 200000, 150000);
  w.Tick(1700);  // 8 pings
  w.Tick(10);    // the other's round trip
  Expect(w, 0, RS_STEP_PING, true, "High ping: 217 ms - Play anyway? (15)");
  Expect(w, 1, RS_STEP_PING, true, "High ping: 217 ms - Play anyway? (15)");
  CHECK(w.m[0].view.ping_ms == 217 && w.m[0].view.may_lock == 0);
  CHECK(w.Act(0, RS_PING_ACT_PLAY, 0));
  CHECK(!w.Act(0, RS_PING_ACT_CANCEL, 0));  // answered once
  w.Tick(2000);
  Expect(w, 0, RS_STEP_PING, false, "Waiting for opponent (13)");
  if (joiner_cancels)
  {
    CHECK(w.Act(1, RS_PING_ACT_CANCEL, 0));
    w.Tick(10);
    Expect(w, 1, RS_STEP_PING, false, "You cancelled (217 ms ping)");
    Expect(w, 0, RS_STEP_PING, false, "Opponent chose not to play at 217 ms");
    CHECK(!w.m[0].left && !w.m[1].left);  // taken 1.5 s later
    w.Tick(1600);
    CHECK(w.m[0].left || w.m[1].left);
  }
  else
  {
    // no answer from the joiner: CANCEL for it after 15 s
    w.Tick(13500);
    Expect(w, 1, RS_STEP_PING, false, "No answer: not played at 217 ms");
    w.Tick(10);
    Expect(w, 0, RS_STEP_PING, false, "Opponent chose not to play at 217 ms");
  }
  w.End();
}

static void TestPingNoAnswer(int up)
{
  // the joiner's game stops asking while the popup is open: the host waits 15 s + 15 s for it
  World w = Scripted(up, "alice", "bo", {}, {}, false, 200000, 200000);
  w.Tick(1700);
  w.Tick(10);
  Expect(w, 0, RS_STEP_PING, true, "High ping: 217 ms - Play anyway? (15)");
  w.m[1].frozen = true;
  CHECK(w.Act(0, RS_PING_ACT_PLAY, 0));
  w.Tick(29980);
  Expect(w, 0, RS_STEP_PING, false, "Waiting for bo (0)");
  w.Tick(20);
  Expect(w, 0, RS_STEP_PING, false, "bo did not answer");
  CHECK(!w.m[0].left);
  w.Tick(1500);
  CHECK(w.m[0].left);
  w.End();
}

static void TestPingCap(int up)
{
  // lround(9983.317 + 16.683) is 10000: published as 9999; 9983.316 gives 9999 too, 9982.816 9999,
  // 9982.8 9999.48 -> 9999, 9982.0 9998.68 -> 9999 ... the round trips either side of each rounding
  for (const int32_t link : {9983317, 9983316, 9982817, 9982816, 9981817, 12000000, 9500000, 163317, 163316, 162817})
  {
    World w = Scripted(up, "alice", "bo", {}, {}, false, link, 20000);
    w.Tick(1700);
    w.Tick(10);
    CHECKF(w.m[0].rs.ping.own_ms >= 0, "link %d", link);
    w.End();
  }
}

static void TestPingPlay(int up)
{
  World w = Scripted(up, "alice", "bo", {}, {}, false, 300000, -1);  // the joiner measures nothing
  w.Tick(10);
  w.Tick(8000);  // the joiner gives up after 8 s (0 ms), the host has 317
  w.Tick(10);
  Expect(w, 1, RS_STEP_PING, true, "High ping: 317 ms - Play anyway? (15)");
  CHECK(w.m[1].rs.ping.own_ms == 0);
  CHECK(w.Act(0, RS_PING_ACT_PLAY, 0) && w.Act(1, RS_PING_ACT_PLAY, 0));
  w.Tick(10);
  CHECK(w.m[0].rs.ping.result == 2 && w.m[1].rs.ping.result == 2);
  Expect(w, 0, RS_STEP_CHAR, true, "Opponent: bo - Press START (45)");
  w.End();
}

static void TestStallAndResume(int up)
{
  World w = Scripted(up, "alice", "bo");
  w.Tick(2000);
  w.Lock(0, 1, true);
  w.Lock(1, 1, true);
  w.Tick(10);
  // the host lets its strike run out: done for it after 33 s
  w.Tick(33000);
  CHECK(w.m[0].rs.auto_actions == 1);
  // the joiner's two strikes: its game stops asking; the host sees it stalled once the step has run
  // 30 s + 3 s of grace + 15 s of wait
  w.m[1].frozen = true;
  w.Tick(48000);
  CHECK(!rs_opponent_stalled(&w.m[0].rs) && !w.m[0].left);
  w.Tick(1000);
  CHECK(w.m[0].left);  // stalled: the host's session closed
  w.End();

  // a desync: the same set game again, on its stage, after both ready up
  World d = Scripted(up, "alice", "bo");
  d.Tick(2000);
  d.Lock(0, 1, true);
  d.Lock(1, 1, true);
  d.Tick(10);
  CHECK(d.Act(0, 0x01, 0));
  d.Tick(10);
  CHECK(d.Act(1, 0x02, 0) && d.Act(1, 0x21, 0));
  d.Tick(10);
  CHECK(d.Act(0, 0x2E, 0));
  d.Tick(10);
  CHECK(d.stage == 0x2D);
  PlayGame(d, 0xFD);
  CHECK(rs_set_game_of(&d.m[0].rs, 2) == 1 && rs_set_game_of(&d.m[1].rs, 2) == 1);
  Expect(d, 0, RS_STEP_RESUME, true, "Desync: press START (45)");
  CHECK(d.m[0].view.stage == 0x2D);
  d.Lock(1, 2, false);
  d.Tick(10);
  Expect(d, 0, RS_STEP_RESUME, true, "Desync: press START (45)");
  Expect(d, 1, RS_STEP_RESUME, false, "Waiting on alice (45)");
  d.Tick(46000);  // the host's game readies it itself
  CHECK(d.m[0].view.time_up);
  d.Lock(0, 2, false);
  PlayGame(d, 1);
  CHECK(d.stage == RS_NO_STAGE && d.game == 3);
  // set game 2 is session game 3: the joiner won game 1, so it chooses first
  Expect(d, 1, RS_STEP_CHAR, true, "Press START to lock in (45)");
  CHECK(rs_set_game_of(&d.m[1].rs, 3) == 2);
  d.End();
}

static void TestMkClause(int up)
{
  World w = Scripted(up, "alice", "bo", {}, {0x23, 0x1F, 0x0C, 0x2D, 0x09}, true);
  w.Tick(2000);
  w.m[0].chr = w.m[0].css = 0x18;  // Meta Knight against Fox: bo picks from every stage
  w.Lock(0, 1, false);
  w.m[1].chr = w.m[1].css = 0x07;
  w.Lock(1, 1, false);
  w.Tick(10);
  Expect(w, 1, RS_STEP_PICK, true, "Pick a stage (30)");
  CHECK(w.m[1].view.n_selectable == 9 && w.m[1].view.n_page == 9);
  CHECK(w.Act(1, 0x0C, 0));
  w.Tick(10);
  CHECK(w.stage == 0x0C);
  w.End();
}

static void TestExtraReader()
{
  // rs_read_extra against what upstream takes of a peer's extra (GsOf / KindsFrom / PeerPingFrom)
  const char* cases[] = {
      "{}",
      R"({"gs":{"a":[1,2,3],"g":1}})",
      R"({"gs":{"a":[1,0,3],"g":2}})",
      R"({"gs":{"a":[1,256,3],"g":2},"pg":{"a":1,"r":45}})",
      R"({"gs":{"a":[1,2.5,3],"g":1}})",
      R"({"gs":{"a":"x","g":1},"pg":{"a":3,"r":10000}})",
      R"({"gs":[1],"pg":{"a":2,"r":0}})",
      R"({"gs":{"a":[5],"g":"1"},"pg":[1]})",
      R"({"gs":{"a":[5]},"pg":{"r":-1,"a":1}})",
      R"({"gs":{"a":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66],"g":3}})",
      R"({"gs":{"a":[7],"g":4294967295,"l":64,"lh":1},"pg":{"a":2,"r":9999}})",
  };
  for (const char* c : cases)
  {
    RsExtra x;
    CHECK(rs_read_extra(c, static_cast<uint32_t>(std::strlen(c)), &x) == 0);
    picojson::value v;
    picojson::parse(v, c);
    const picojson::object& o = v.get<picojson::object>();
    // the peer's actions upstream finds for each game it could be asked about
    for (const u32 g : {1u, 2u, 3u, 4u, 4294967295u})
    {
      // GsOf + KindsFrom, as GameSetup.cpp reads them
      std::vector<u8> want;
      const auto gs = o.find("gs");
      if (gs != o.end() && gs->second.is<picojson::object>())
      {
        const auto& go = gs->second.get<picojson::object>();
        const auto gg = go.find("g");
        if (gg != go.end() && gg->second.is<double>() && gg->second.get<double>() == static_cast<double>(g))
        {
          const auto a = go.find("a");
          if (a != go.end() && a->second.is<picojson::array>())
          {
            for (const auto& e : a->second.get<picojson::array>())
            {
              if (want.size() >= 64 || !e.is<double>())
                break;
              const double d = e.get<double>();
              if (!(d >= 1 && d <= 0xFF && d == static_cast<double>(static_cast<int>(d))))
                break;
              want.push_back(static_cast<u8>(d));
            }
          }
        }
      }
      std::vector<u8> got;
      if (x.gs && x.g == g)
        got.assign(x.a, x.a + x.n_a);
      CHECKF(got == want, "%s game %u", c, g);
    }
    int ms = -1, ans = 0;
    const auto pg = o.find("pg");
    if (pg != o.end() && pg->second.is<picojson::object>())
    {
      const auto& po = pg->second.get<picojson::object>();
      const auto r = po.find("r"), a = po.find("a");
      if (r != po.end() && r->second.is<double>() && r->second.get<double>() >= 0 && r->second.get<double>() <= 9999)
        ms = static_cast<int>(r->second.get<double>());
      if (a != po.end() && a->second.is<double>() && (a->second.get<double>() == 1 || a->second.get<double>() == 2))
        ans = static_cast<int>(a->second.get<double>());
    }
    CHECKF(x.ping_ms == ms && x.ping_answer == ans, "%s ping", c);
  }
  RsExtra x;
  CHECK(rs_read_extra("[1]", 3, &x) != 0 && !x.gs && x.ping_ms == -1);
}

static void TestTables()
{
  for (int k = 0; k < 256; ++k)
    CHECKF(GS::CharacterName(static_cast<u8>(k)) == rs_character_name(static_cast<uint8_t>(k)), "kind %#x", k);
  const auto& st = GS::DefaultStarters();
  CHECK(st.size() == 5 && std::equal(st.begin(), st.end(), rs_default_starters));
  const auto& ds = Sess::DefaultStages();
  CHECK(ds.size() == 15 && std::equal(ds.begin(), ds.end(), rs_default_stages));
}

int main(int argc, char** argv)
{
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const uint64_t sets = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 100000;
  const uint64_t seed0 = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1;
  std::printf("== R2 Ranked setup (ranked_setup) against upstream's GameSetup\n");
  TestTables();
  TestExtraReader();
  for (int up = 0; up < 2; ++up)
  {
    TestScriptedSet(up);
    TestPingDecline(up, true);
    TestPingDecline(up, false);
    TestPingPlay(up);
    TestPingNoAnswer(up);
    TestPingCap(up);
    TestStallAndResume(up);
    TestMkClause(up);
  }
  const int targeted = g_failures;
  std::printf("   targeted cases: %d checks, %d failed\n", g_checks, g_failures);
  for (uint64_t k = 0; k < sets && g_failures - targeted < 20; ++k)
    RandomSet(seed0 + k);
  std::printf("   %llu random sets (upstream as host in %llu): %llu polls, %llu games (%llu won, %llu drawn, %llu "
              "desynced), %llu sets won, %llu cancelled at the third desync\n",
              (unsigned long long)g_st.sets, (unsigned long long)g_st.up_host, (unsigned long long)g_st.polls,
              (unsigned long long)g_st.games, (unsigned long long)g_st.wins, (unsigned long long)g_st.draws,
              (unsigned long long)g_st.desyncs, (unsigned long long)g_st.sets_won, (unsigned long long)g_st.cancelled);
  std::printf("   ping check per machine: %llu clear, %llu played at a high ping; %llu ended in it; %llu stalls; "
              "%llu steps ran out; %llu presses (%llu refused); %llu joiner checks; %llu extras sent; "
              "%llu MK free picks seen; %llu Dave's-rule picks; %llu views with no page; %llu sets cut at "
              "the tick cap (%llu with a frozen machine)\n",
              (unsigned long long)g_st.ping_clear, (unsigned long long)g_st.ping_play,
              (unsigned long long)g_st.ping_declined, (unsigned long long)g_st.stalls,
              (unsigned long long)g_st.auto_actions, (unsigned long long)g_st.acts, (unsigned long long)g_st.refused,
              (unsigned long long)g_st.checks_joiner, (unsigned long long)g_st.extras,
              (unsigned long long)g_st.mk_free, (unsigned long long)g_st.dsr, (unsigned long long)g_st.page_none,
              (unsigned long long)g_st.capped, (unsigned long long)g_st.capped_frozen);
  std::printf("   %s\n%d checks, %d failed\n", g_failures ? "FAILED" : "ok", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
