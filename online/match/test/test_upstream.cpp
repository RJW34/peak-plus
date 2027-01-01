// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// bo_control, bo_setup_hash and bo_suggest against the functions extract_upstream.py copies
// verbatim out of GameplaySession.cpp / GameSetup.cpp / InputSuggest.cpp (the generated
// upstream_fns.cpp, included here once: its functions are not inline).
//
// What cannot be copied: SendState, SendLeave, SendCountdownInput and HandleControl read and write
// the whole session's state, so the tests rebuild their few lines of picojson object building and
// field reading here, around Brawl Online's own helpers (LockJson, SetupJson, SyncBlockJson,
// CountdownRuns, LockFromJson, SetupFromJson, SyncBlockFromJson, TaskListsFromJson,
// CountdownRunsFrom, CountdownAgreedFrom, PeerData::JsonUInt / ParseHex / TruncateName /
// LeaveReason), and serialize with the real picojson.
#include "upstream_fns.cpp"

#include <cstring>
#include <map>
#include <memory>

extern "C" {
#include "bo_control.h"
#include "bo_frame.h"
#include "bo_session.h"
#include "bo_setup_hash.h"
}
#include "test_util.h"

using namespace Gprb::Session;
namespace PD = Gprb::PeerData;

static u32 g_session_addr = 0;
u32 Online::GameBridge::SessionAddress()
{
  return g_session_addr;
}
void SetTestSessionAddress(uint32_t addr)
{
  g_session_addr = addr;
}

namespace
{
// ---------------------------------------------------------------- control: writing

std::string Ser(const picojson::object& o)
{
  return picojson::value(o).serialize();
}

std::string RandomText(Rng& r, size_t max, bool printable_only = false)
{
  std::string s(r.below((uint32_t)max + 1), ' ');
  for (auto& c : s)
  {
    if (printable_only || r.below(3))
      c = static_cast<char>(' ' + r.below(95));
    else
      c = static_cast<char>(1 + r.below(255));  // control bytes, '"', '\\', '/', 0x7f, UTF-8 bytes
  }
  return s;
}

struct StateCase
{
  BoState st{};
  BoLock lock{};
  BoMatchSetup setup{};
  BoSync sync{};
  std::string name, game_id;
  std::vector<u8> key, init;
  std::vector<std::string> names;
  std::vector<const char*> name_ptrs;
  std::vector<uint16_t> counts;
  std::string extra;
  std::vector<u32> crcs;
  picojson::object o;  // what SendState builds for the same values
};

LockIn RandomLock(Rng& r, BoLock* b)
{
  LockIn l;
  l.ready = r.below(2);
  l.css = static_cast<u8>(r.next());
  l.char_kind = static_cast<u8>(r.below(3) ? r.below(0x36) : r.next());
  l.costume = static_cast<u8>(r.below(3) ? r.below(0x20) : r.next());
  const u16 stages[] = {NO_STAGE, STAGE_PENDING, 0x01, 0x25, 0x37, 0x40};
  l.stage_pick = r.below(2) ? stages[r.below(6)] : static_cast<u16>(r.next());
  l.asl_high = r.below(2);
  l.asl = static_cast<u16>(r.below(2) ? r.next() & 0x1FFF : r.next() & 0xFF);
  if (!l.asl_high && (l.asl & 0x80) == 0)
    l.asl &= 0xFF;
  l.game = r.below(2) ? r.below(10) : r.next();
  for (auto& v : l.port_values)
    v = static_cast<u8>(r.next());
  l.team = r.below(2) ? NO_TEAM : static_cast<u8>(r.below(3));
  b->ready = l.ready;
  b->css = l.css;
  b->kind = l.char_kind;
  b->costume = l.costume;
  b->stage = l.stage_pick;
  b->asl = l.asl;
  b->asl_high = l.asl_high;
  b->game = l.game;
  std::memcpy(b->pv, l.port_values.data(), BO_PORT_VALUES_SIZE);
  b->team = l.team;
  return l;
}

MatchSetup RandomSetup(Rng& r, BoMatchSetup* b)
{
  MatchSetup st;
  st.game = 1 + r.below(9);
  st.stage = static_cast<u16>(1 + r.below(0x25));
  st.asl = static_cast<u16>(r.below(2) ? r.next() & 0x1FFF : r.next() & 0xFF);
  st.teams = r.below(3) == 0;
  st.team_colors = st.teams && r.below(2);
  const int n = st.teams ? 3 + (int)r.below(2) : 2 + (int)r.below(3);
  const bool spread = r.below(3) == 0;  // players not on ports 0..n-1
  int placed = 0;
  for (int port = 0; port < 4 && placed < n; ++port)
  {
    if (spread && r.below(2) && 4 - port > n - placed)
      continue;
    auto& pl = st.players[port];
    pl.present = true;
    pl.char_kind = static_cast<u8>(r.below(0x11));
    pl.costume = static_cast<u8>(r.below(0x20));
    for (auto& v : pl.port_values)
      v = static_cast<u8>(r.next());
    pl.team = st.teams ? static_cast<u8>(placed % 2) : NO_TEAM;
    ++placed;
  }
  st.num_players = placed;
  if (r.below(4) == 0)
  {
    // a desynced game restarted (R1): values in Restore's ranges, the edges too
    static const u32 damages[] = {0x00000000u, 0x80000000u, 0x4479C000u, 0x3F800000u, 0x42C80000u};
    Restore& x = st.restore;
    x.valid = true;
    x.frame = r.below(3) ? r.below(10000) : r.next() & 0x7FFFFFFF;
    x.checksum = r.below(8) ? r.next() : 0;
    x.frames_left = r.below(3) ? r.below(30000) : r.below(MAX_RESTORE_FRAMES + 1);
    for (int port = 0; port < 4; ++port)
    {
      x.stocks[port] = static_cast<u8>(r.below(4) ? r.below(5) : r.below(MAX_RESTORE_STOCKS + 1));
      const u32 bits = r.below(3) ? std::bit_cast<u32>(static_cast<float>(r.below(99901)) / 100.0f)
                                  : damages[r.below(5)];
      x.damage[port] = std::bit_cast<float>(bits);
      b->restore.stocks[port] = x.stocks[port];
      b->restore.damage[port] = bits;
    }
    b->restore.valid = 1;
    b->restore.frame = static_cast<uint32_t>(x.frame);
    b->restore.checksum = x.checksum;
    b->restore.frames_left = x.frames_left;
  }
  b->game = st.game;
  b->stage = st.stage;
  b->asl = st.asl;
  b->teams = st.teams;
  b->team_colors = st.team_colors;
  b->num_players = static_cast<uint8_t>(st.num_players);
  for (int port = 0; port < 4; ++port)
  {
    const auto& pl = st.players[port];
    auto& bp = b->players[port];
    bp.present = pl.present;
    bp.kind = pl.char_kind;
    bp.costume = pl.costume;
    bp.team = pl.team;
    std::memcpy(bp.pv, pl.port_values.data(), BO_PORT_VALUES_SIZE);
  }
  return st;
}

picojson::value RandomValue(Rng& r, int depth = 0);

void MakeState(Rng& r, StateCase& c)
{
  BoState& st = c.st;
  st.host = r.below(2);
  st.slot = static_cast<uint8_t>(r.below(4));
  c.name = r.below(4) ? RandomText(r, 20, true) : RandomText(r, 90);
  st.name = c.name.c_str();
  c.game_id = r.below(4) ? "RSBE01" : RandomText(r, 8);
  st.game_id = c.game_id.c_str();
  st.match = r.below(2) ? r.below(20) : r.next();
  st.at_s = r.below(2);
  st.applied = r.below(2);
  st.at_start = r.below(2);
  st.go = r.below(2);
  st.setup_hash = (uint64_t)r.next() << 32 | r.next();
  const LockIn lock = RandomLock(r, &st.lock);
  st.winner = static_cast<uint8_t>(r.next());
  st.behind = r.below(2);
  st.suggestions = r.below(4) == 0;
  st.hold = static_cast<uint16_t>(r.next());
  st.cdl = 1;  // Dolphin always sends it with "hold"
  if (r.below(2))
  {
    c.key.resize(1 + r.below(900));
    for (auto& b : c.key)
      b = static_cast<u8>(r.next());
    st.setup_key = c.key.data();
    st.setup_key_len = (uint32_t)c.key.size();
    st.setup_start = 120;
    st.setup_cv = COUNTDOWN_INPUT_VERSION;
  }
  st.have_seed = r.below(2);
  st.seed = r.next();
  MatchSetup setup;
  if (r.below(2))
  {
    setup = RandomSetup(r, &c.setup);
    st.match_setup = &c.setup;
  }
  if (r.below(2))
  {
    c.init.resize(BO_INIT_BLOCK_SIZE);
    for (auto& b : c.init)
      b = static_cast<u8>(r.next());
    st.init_block = c.init.data();
    st.init_match = r.below(30);
  }
  SyncBlock sync;
  const bool barrier = st.host && st.at_s && r.below(3);
  if (barrier)
  {
    for (auto& b : sync.game_frame)
      b = static_cast<u8>(r.next());
    sync.app_counter = r.next();
    for (auto& v : sync.rng)
      v = r.next();
    sync.serial = r.next();
    sync.has_start_pos = r.below(2);
    for (auto& v : sync.start_pos)
      v = r.next();
    sync.valid = true;
    std::memcpy(c.sync.game_frame, sync.game_frame.data(), BO_GAME_FRAME_SIZE);
    c.sync.app = sync.app_counter;
    std::memcpy(c.sync.rng, sync.rng.data(), sizeof(c.sync.rng));
    c.sync.serial = sync.serial;
    c.sync.has_start_pos = sync.has_start_pos;
    std::memcpy(c.sync.start_pos, sync.start_pos.data(), sizeof(c.sync.start_pos));
    st.sync = &c.sync;
    st.ports = r.below(16);
    const int lists = (int)r.below(4);
    for (int l = 0; l < lists; ++l)
    {
      const int n = (int)r.below(5);
      c.counts.push_back((uint16_t)n);
      for (int k = 0; k < n; ++k)
        c.names.push_back(r.below(4) ? RandomText(r, 30, true) : RandomText(r, 30));
    }
    for (const auto& n : c.names)
      c.name_ptrs.push_back(n.c_str());
    st.task_lists = (uint32_t)lists;
    st.task_counts = c.counts.data();
    st.task_names = c.name_ptrs.data();
    st.holds_valid = r.below(2);
    for (auto& h : st.holds)
      h = static_cast<uint16_t>(r.next());
    st.holds_until = r.below(2) ? 0 : r.below(200);
    st.cd_ahead = r.below(2) ? 0 : 3 + r.below(40);  // cd_on only with a non-zero ahead
  }
  // R1 (Ranked): the GameSetup extra, and the checksums after a desync
  picojson::object extra;
  if (r.below(3) == 0)
  {
    const int keys = 1 + (int)r.below(6);
    for (int k = 0; k < keys; ++k)
      extra[r.below(3) ? std::string(1, static_cast<char>('a' + r.below(26))) : RandomText(r, 8)] =
          r.below(2) ? picojson::value(static_cast<double>(r.below(1000))) : RandomValue(r, 1);
    c.extra = picojson::value(extra).serialize();
    if (c.extra.size() > BO_EXTRA_MAX)
    {
      extra.clear();
      c.extra.clear();
    }
    st.extra = c.extra.c_str();
    st.extra_len = (uint32_t)c.extra.size();
  }
  if (r.below(4) == 0)
  {
    st.dsr = 1;
    st.dsr_match = r.below(2) ? r.below(20) : r.next();
    st.dsr_from = r.below(2) ? r.below(5000) : r.next() & 0x7FFFFFFF;
    c.crcs.resize(r.below(BO_RECOVERY_WINDOW + 1));
    for (auto& x : c.crcs)
      x = r.below(10) ? r.next() : 0;
    st.dsr_n = (uint32_t)c.crcs.size();
    st.dsr_crcs = c.crcs.data();
  }
  if (r.below(2) == 0)
  {
    st.sss_cursor.on = 1;
    st.sss_cursor.page = static_cast<uint8_t>(r.below(BO_SSS_PAGES));
    st.sss_cursor.turns = static_cast<uint8_t>(r.below(256));
    st.sss_cursor.x = static_cast<int16_t>((int)r.below(2 * BO_SSS_CURSOR_RANGE + 1) - BO_SSS_CURSOR_RANGE);
    st.sss_cursor.y = static_cast<int16_t>((int)r.below(2 * BO_SSS_CURSOR_RANGE + 1) - BO_SSS_CURSOR_RANGE);
  }

  // SendState's object, line for line (GameplaySession.cpp), for these values. Fields the Wii
  // never sends are left out: "sel" ({}, its selections), "slow".
  picojson::object& o = c.o;
  const bool host = st.host;
  o["t"] = picojson::value("st");
  o["v"] = picojson::value(1.0);
  o["gb"] = picojson::value(1.0);
  o["sp"] = picojson::value(1.0);
  if (st.suggestions)
    o["sg"] = picojson::value(1.0);
  o["host"] = picojson::value(host);
  o["slot"] = picojson::value(static_cast<double>(st.slot));
  o["name"] = picojson::value(c.name);
  o["game"] = picojson::value(c.game_id);
  o["sel"] = picojson::value(picojson::object{});
  o["match"] = picojson::value(static_cast<double>(st.match));
  if (host && st.have_seed)
    o["seed"] = picojson::value(static_cast<double>(st.seed));
  if (st.sss_cursor.on)
    o["sc"] = picojson::value(picojson::array{
        picojson::value(static_cast<double>(st.sss_cursor.page)),
        picojson::value(static_cast<double>(st.sss_cursor.x)),
        picojson::value(static_cast<double>(st.sss_cursor.y)),
        picojson::value(static_cast<double>(st.sss_cursor.turns))});
  o["at_s"] = picojson::value(static_cast<bool>(st.at_s));
  o["applied"] = picojson::value(static_cast<bool>(st.applied));
  o["at_start"] = picojson::value(static_cast<bool>(st.at_start));
  o["go"] = picojson::value(static_cast<bool>(st.go));
  o["setup"] = picojson::value(fmt::format("{:016x}", st.setup_hash));
  if (st.at_s)
  {
    o["hold"] = picojson::value(static_cast<double>(st.hold));
    o["hold_after"] = picojson::value(true);
    o["cdl"] = picojson::value(1.0);
  }
  if (st.at_s && !c.key.empty())
  {
    o["setup_key"] = picojson::value(Hex(c.key));
    o["setup_start"] = picojson::value(static_cast<double>(st.setup_start));
    o["setup_cv"] = picojson::value(static_cast<double>(COUNTDOWN_INPUT_VERSION));
  }
  o["lock"] = LockJson(lock);
  if (host && st.match_setup && setup.game != 0)
    o["match_setup"] = SetupJson(setup);
  o["winner"] = picojson::value(static_cast<double>(st.winner));
  if (!extra.empty())
    o["x"] = picojson::value(extra);
  if (st.dsr)
  {
    std::string crcs;
    for (const u32 x : c.crcs)
      crcs += fmt::format("{:08x}", x);
    picojson::object dsr;
    dsr["m"] = picojson::value(static_cast<double>(st.dsr_match));
    dsr["from"] = picojson::value(static_cast<double>(st.dsr_from));
    dsr["crc"] = picojson::value(crcs);
    o["dsr"] = picojson::value(dsr);
  }
  o["behind"] = picojson::value(static_cast<bool>(st.behind));
  if (host && !c.init.empty())
  {
    o["init"] = picojson::value(Hex(c.init));
    o["init_match"] = picojson::value(static_cast<double>(st.init_match));
  }
  if (barrier)
  {
    o["sync"] = SyncBlockJson(sync);
    o["ports"] = picojson::value(static_cast<double>(st.ports));
    picojson::array lists;
    size_t at = 0;
    for (uint16_t n : c.counts)
    {
      picojson::array names;
      for (uint16_t k = 0; k < n; ++k)
        names.emplace_back(c.names[at++]);
      lists.emplace_back(names);
    }
    o["tasks"] = picojson::value(lists);
    if (st.holds_valid)
    {
      picojson::array holds;
      for (const u16 h : st.holds)
        holds.emplace_back(static_cast<double>(h));
      o["holds"] = picojson::value(holds);
      if (st.holds_until)
        o["holds_until"] = picojson::value(static_cast<double>(st.holds_until));
      if (st.cd_ahead)  // cd_on
        o["cd_ahead"] = picojson::value(static_cast<double>(st.cd_ahead));
    }
  }
}

// ---------------------------------------------------------------- R1: match quality

// PeerData's QualityDebt, IntervalCause and RunCause (doubles) against bo_session's integers, on
// intervals and round trips crowded around every tier's edge.
void Quality()
{
  const double frame_us = 1e6 * 1001.0 / 60000.0;  // GameplaySession.cpp FRAME_US
  const double ratios[] = {1.1, 1.5, 1.75, 1.115, 1.575, 1.8625, 1.0, 2.5};
  const double pings[] = {180, 220, 300, 207, 253, 345, 0, 100};
  int n = 0, tiers[4] = {}, causes[3] = {};
  for (uint32_t seed = 1; seed <= 400000; ++seed)
  {
    Rng r(seed);
    const uint32_t frames = r.below(8) ? 150 : 1 + r.below(r.below(2) ? 400 : 5000);
    const double target = ratios[r.below(8)] * frames * frame_us;
    const int64_t w = r.below(4) ? (int64_t)target + (int64_t)r.below(7) - 3 : (int64_t)r.below((uint32_t)(3 * target) + 1);
    const uint32_t wall = (uint32_t)std::max<int64_t>(0, w);
    const uint32_t pings_n = r.below(6) == 0 ? 0 : 1 + r.below(r.below(2) ? 150 : 10);
    const double ptarget = pings[r.below(8)] * pings_n;
    const uint32_t ping_sum =
        r.below(4) ? (uint32_t)std::max<int64_t>(0, (int64_t)ptarget + (int64_t)r.below(5) - 2) : r.below(400 * pings_n + 1);
    const bool lenient = r.below(2), own = r.below(2), peer = r.below(2);
    const double ratio = wall / (static_cast<double>(frames) * frame_us);
    const double avg = pings_n ? static_cast<double>(ping_sum) / pings_n : 0.0;
    const int want = PD::QualityDebt(ratio, avg, lenient);
    const int got = bo_quality_debt(wall, frames, ping_sum, pings_n, lenient);
    CHECKF(want == got, "seed %u: QualityDebt(%.9f, %.6f, %d) %d vs ours %d (wall %u frames %u)", seed, ratio, avg,
           (int)lenient, want, got, wall, frames);
    const int wc = static_cast<int>(PD::IntervalCause(ratio, avg, lenient, own, peer));
    const int gc = bo_interval_cause(wall, frames, ping_sum, pings_n, lenient, own, peer);
    CHECKF(wc == gc, "seed %u: IntervalCause %d vs ours %d", seed, wc, gc);
    ++tiers[want < 0 ? 0 : want == 4 ? 1 : want == 8 ? 2 : 3];
    ++causes[gc];
    ++n;
  }
  int run_n = 0;
  for (uint32_t seed = 1; seed <= 100000; ++seed)
  {
    Rng r(seed);
    std::array<int, PD::QUALITY_CAUSES> d{};
    int32_t ours[3];
    for (int i = 0; i < 3; ++i)
      ours[i] = d[i] = r.below(3) ? (int)r.below(40) : (int)r.below(3) * 4;
    CHECK(static_cast<int>(PD::RunCause(d)) == bo_run_cause(ours));
    ++run_n;
  }
  std::printf("   match quality: %d intervals (debt -1 %d, 4 %d, 8 %d, 15 %d; causes link %d, self %d, peer %d) and "
              "%d runs, identical to PeerData's QualityDebt / IntervalCause / RunCause\n",
              n, tiers[0], tiers[1], tiers[2], tiers[3], causes[0], causes[1], causes[2], run_n);
  CHECK(tiers[0] > n / 20 && tiers[1] > n / 20 && tiers[2] > n / 20 && tiers[3] > n / 20 && causes[1] > 0 && causes[2] > 0);
}

// ---------------------------------------------------------------- control: reading

const picojson::value* Field(const picojson::object& o, const char* k)
{
  const auto it = o.find(k);
  return it == o.end() ? nullptr : &it->second;
}

bool SameLock(const LockIn& l, const BoLock& b)
{
  return l.ready == (b.ready != 0) && l.css == b.css && l.char_kind == b.kind && l.costume == b.costume &&
         l.stage_pick == b.stage && l.asl == b.asl && l.asl_high == (b.asl_high != 0) && l.game == b.game &&
         std::memcmp(l.port_values.data(), b.pv, BO_PORT_VALUES_SIZE) == 0 && l.team == b.team;
}

bool SameSetup(const MatchSetup& s, const BoMatchSetup& b)
{
  if (s.game != b.game || s.stage != b.stage || s.asl != b.asl || s.teams != (b.teams != 0) ||
      s.team_colors != (b.team_colors != 0) || s.num_players != b.num_players)
    return false;
  for (int port = 0; port < 4; ++port)
  {
    const auto& p = s.players[port];
    const auto& q = b.players[port];
    if (p.present != (q.present != 0))
      return false;
    if (p.present && (p.char_kind != q.kind || p.costume != q.costume || p.team != q.team ||
                      std::memcmp(p.port_values.data(), q.pv, BO_PORT_VALUES_SIZE) != 0))
      return false;
  }
  const Restore& x = s.restore;
  const BoRestore& y = b.restore;
  if (x.valid != (y.valid != 0))
    return false;
  if (x.valid)
  {
    if (x.frame != static_cast<s64>(y.frame) || x.checksum != y.checksum || x.frames_left != y.frames_left)
      return false;
    for (int port = 0; port < 4; ++port)
      if (x.stocks[port] != y.stocks[port] || std::bit_cast<u32>(x.damage[port]) != y.damage[port])
        return false;
  }
  return true;
}

uint8_t BoolOrAbsent(const picojson::object& o, const char* k)
{
  const auto* x = Field(o, k);
  return x && x->is<bool>() ? (uint8_t)x->get<bool>() : (uint8_t)BO_ABSENT;
}

int g_read_cases = 0, g_read_deviations = 0;

// HandleControl's reading of one message (GameplaySession.cpp, the parts that only read the
// message), against bo_read_control on the same text.
void CompareRead(const std::string& text, const char* what)
{
  ++g_read_cases;
  BoControlIn in;
  const int ours = bo_read_control(text.data(), (uint32_t)text.size(), &in);
  const auto parsed = PD::ParseControl(text);
  CHECKF((ours == 0) == parsed.has_value(), "%s: parse %d vs %d: %.200s", what, ours, (int)parsed.has_value(),
         text.c_str());
  if (!parsed || ours != 0)
    return;
  const picojson::object& o = *parsed;
  const auto* t = Field(o, "t");
  const std::string type = t && t->is<std::string>() ? t->get<std::string>() : "";
  if (type == "leave")
  {
    CHECK(in.type == BO_CT_LEAVE);
    const auto* a = Field(o, "abort");
    CHECK(in.quality_abort == (a && a->is<std::string>() && a->get<std::string>() == "quality"));
    const auto* why = Field(o, "why");
    if (why && why->is<std::string>())
      CHECKF(PD::LeaveReason(why->get<std::string>()) == in.why, "%s: why '%s' vs '%s'", what,
             PD::LeaveReason(why->get<std::string>()).c_str(), in.why);
    return;
  }
  if (type == "desync")
  {
    CHECK(in.type == BO_CT_DESYNC);
    const auto m = PD::JsonUInt(Field(o, "m"), 0xFFFFFFFF);
    CHECK(m.has_value() == ((in.has & BO_HAS_MATCH) != 0) && (!m || *m == in.m));
    // "f": a number 0 <= f < 1e9 (whole: picojson's)
    const auto* f = Field(o, "f");
    const bool fok = f && f->is<double>() && f->get<double>() >= 0 && f->get<double>() < 1e9 &&
                     std::floor(f->get<double>()) == f->get<double>();
    CHECKF(fok == ((in.has & BO_HAS_DESYNC_F) != 0) && (!fok || (uint32_t)f->get<double>() == in.f),
           "%s: desync f", what);
    return;
  }
  if (type == "cd")
  {
    CHECK(in.type == BO_CT_CD);
    const auto m = PD::JsonUInt(Field(o, "m"), 0xFFFFFFFF);
    const auto f = PD::JsonUInt(Field(o, "f"), 0xFFFF);
    CHECK(m.has_value() == ((in.has & BO_HAS_MATCH) != 0) && (!m || *m == in.m));
    CHECK(f.has_value() == ((in.has & BO_HAS_DESYNC_F) != 0) && (!f || *f == in.f));
    const auto own = CountdownRunsFrom(Field(o, "o"), BO_CD_MAX);
    CHECKF(own.has_value() == ((in.has & BO_HAS_CD_OWN) != 0), "%s: cd o", what);
    if (own && (in.has & BO_HAS_CD_OWN))
      CHECK(own->size() == in.n_cd_own && std::equal(own->begin(), own->end(), in.cd_own));
    const auto rows = CountdownAgreedFrom(Field(o, "a"), BO_CD_MAX);
    CHECKF(rows.has_value() == ((in.has & BO_HAS_CD_AGREED) != 0), "%s: cd a", what);
    if (rows && (in.has & BO_HAS_CD_AGREED))
    {
      bool same = rows->size() == in.n_cd_agreed;
      for (size_t i = 0; same && i < rows->size(); ++i)
        for (int port = 0; port < 4; ++port)
          same &= (*rows)[i][port] == in.cd_agreed[i][port];
      CHECK(same);
    }
    return;
  }
  // a state
  CHECK(in.type == (type == "st" ? BO_CT_ST : BO_CT_OTHER));
  if (const auto* x = Field(o, "name"); x && x->is<std::string>())
    CHECKF((in.has & BO_HAS_NAME) && PD::TruncateName(x->get<std::string>()) == in.name, "%s: name", what);
  else
    CHECK(!(in.has & BO_HAS_NAME));
  CHECK(in.host == BoolOrAbsent(o, "host"));
  CHECK(in.behind == BoolOrAbsent(o, "behind"));
  CHECK(in.at_s == BoolOrAbsent(o, "at_s"));
  CHECK(in.applied == BoolOrAbsent(o, "applied"));
  CHECK(in.at_start == BoolOrAbsent(o, "at_start"));
  CHECK(in.go == BoolOrAbsent(o, "go"));
  for (const auto& [k, mine] : {std::pair<const char*, uint8_t>{"gb", in.gb}, {"sp", in.sp}, {"sg", in.sg}})
  {
    // x->is<double>() && >= 1. We take whole numbers (all Dolphin sends) only: a fraction or a
    // negative number counts as absent here.
    const auto* x = Field(o, k);
    if (x && x->is<double>() && !PD::JsonUInt(x, 0xFFFFFFFF))
    {
      ++g_read_deviations;
      continue;
    }
    CHECKF(mine == (x && x->is<double>() ? (uint8_t)(x->get<double>() >= 1) : (uint8_t)BO_ABSENT), "%s: %s", what, k);
  }
  {
    const auto n = PD::JsonUInt(Field(o, "match"), 0xFFFFFFFF);
    CHECK(n.has_value() == ((in.has & BO_HAS_MATCH) != 0) && (!n || *n == in.match));
  }
  {
    const auto n = PD::JsonUInt(Field(o, "seed"), 0xFFFFFFFF);
    CHECK(n.has_value() == ((in.has & BO_HAS_SEED) != 0) && (!n || *n == in.seed));
  }
  if (const auto n = PD::JsonUInt(Field(o, "hold"), 0xFFFF))
  {
    const auto* after = Field(o, "hold_after");
    const auto cdl = PD::JsonUInt(Field(o, "cdl"), 0xFF);
    CHECKF((in.has & BO_HAS_HOLD) && in.hold == *n &&
               in.hold_after == (after && after->is<bool>() && after->get<bool>()) &&
               in.cd_ok == (cdl && *cdl >= 1),
           "%s: hold", what);
  }
  else
    CHECK(!(in.has & BO_HAS_HOLD));
  {
    std::optional<std::vector<u8>> b;
    std::optional<u64> m;
    if (const auto* x = Field(o, "init"); x && x->is<std::string>())
    {
      b = PD::ParseHex(x->get<std::string>(), PD::INIT_BLOCK_SIZE);
      m = PD::JsonUInt(Field(o, "init_match"), 0xFFFFFFFF);
    }
    const bool want = b && m;
    CHECKF(want == ((in.has & BO_HAS_INIT) != 0), "%s: init", what);
    if (want && (in.has & BO_HAS_INIT))
      CHECK(std::memcmp(b->data(), in.init_block, BO_INIT_BLOCK_SIZE) == 0 && *m == in.init_match);
  }
  {
    std::optional<std::vector<u8>> h;
    if (const auto* x = Field(o, "setup"); x && x->is<std::string>())
      h = PD::ParseHex(x->get<std::string>(), 8);
    CHECK(h.has_value() == ((in.has & BO_HAS_SETUP) != 0));
    if (h && (in.has & BO_HAS_SETUP))
    {
      u64 v = 0;
      for (u8 c : *h)
        v = (v << 8) | c;
      CHECK(v == in.setup_hash);
    }
  }
  {
    std::optional<std::vector<u8>> k;
    if (const auto* x = Field(o, "setup_key"); x && x->is<std::string>())
    {
      const std::string& hex = x->get<std::string>();
      k = PD::ParseHex(hex, std::min<size_t>(hex.size() / 2, 4096));
    }
    CHECKF(k.has_value() == ((in.has & BO_HAS_SETUP_KEY) != 0), "%s: setup_key", what);
    if (k && (in.has & BO_HAS_SETUP_KEY))
    {
      std::vector<uint8_t> mine(in.setup_key_len);
      CHECK(in.setup_key_len == k->size() && bo_hex(in.setup_key_hex, in.setup_key_len, mine.data()) == 0 &&
            mine == *k);
      const auto sf = PD::JsonUInt(Field(o, "setup_start"), 0xFFFFFFFF);
      const auto cv = PD::JsonUInt(Field(o, "setup_cv"), 0xFF);
      CHECK(in.setup_start == (sf ? (uint32_t)*sf : 0xFFFFFFFFu));
      CHECK(in.setup_cv == (cv ? (uint32_t)*cv : 0xFFFFFFFFu));
    }
  }
  if (const auto* x = Field(o, "lock"); x && x->is<picojson::object>())
    CHECKF((in.has & BO_HAS_LOCK) && SameLock(LockFromJson(x->get<picojson::object>()), in.lock), "%s: lock",
           what);
  else
    CHECK(!(in.has & BO_HAS_LOCK));
  {
    std::optional<MatchSetup> st;
    bool rs = false;
    if (const auto* x = Field(o, "match_setup"); x && x->is<picojson::object>())
    {
      st = SetupFromJson(x->get<picojson::object>());
      rs = x->get<picojson::object>().count("px") != 0;
    }
    if (rs && st)
    {
      // We refuse a setup with special-mode picks (rooms only; documented): Dolphin takes it.
      CHECK(!(in.has & BO_HAS_MATCH_SETUP));
      ++g_read_deviations;
    }
    else
    {
      CHECKF(st.has_value() == ((in.has & BO_HAS_MATCH_SETUP) != 0), "%s: match_setup %d vs %d", what,
             (int)st.has_value(), (int)((in.has & BO_HAS_MATCH_SETUP) != 0));
      if (st && (in.has & BO_HAS_MATCH_SETUP))
        CHECKF(SameSetup(*st, in.match_setup), "%s: match_setup fields", what);
    }
  }
  {
    const auto n = PD::JsonUInt(Field(o, "winner"), 0xFF);
    CHECK(n.has_value() == ((in.has & BO_HAS_WINNER) != 0) && (!n || *n == in.winner));
  }
  {
    // "x" (GS:3977): an object whose serialization is at most 1,024 bytes; ours is its text
    const auto* x = Field(o, "x");
    const bool want = x && x->is<picojson::object>() && x->serialize().size() <= 1024;
    CHECKF(want == ((in.has & BO_HAS_X) != 0), "%s: x", what);
    if (want && (in.has & BO_HAS_X))
      CHECKF(std::string(in.x, in.x_len) == x->serialize(), "%s: x text", what);
  }
  {
    // "dsr" (GS:3981-4007; the match test is the session's, not the reader's)
    std::optional<std::vector<u8>> bytes;
    std::optional<u64> m, from;
    if (const auto* x = Field(o, "dsr"); x && x->is<picojson::object>())
    {
      const auto& d = x->get<picojson::object>();
      m = PD::JsonUInt(Field(d, "m"), 0xFFFFFFFF);
      from = PD::JsonUInt(Field(d, "from"), 0x7FFFFFFF);
      const auto* crc = Field(d, "crc");
      if (m && from && crc && crc->is<std::string>() && crc->get<std::string>().size() % 8 == 0 &&
          crc->get<std::string>().size() <= 8 * BO_RECOVERY_WINDOW)
        bytes = PD::ParseHex(crc->get<std::string>(), crc->get<std::string>().size() / 2);
    }
    CHECKF(bytes.has_value() == ((in.has & BO_HAS_DSR) != 0), "%s: dsr", what);
    if (bytes && (in.has & BO_HAS_DSR))
    {
      std::vector<u8> mine(in.dsr_n * 4);
      CHECK(in.dsr_m == *m && in.dsr_from == *from && in.dsr_n * 4 == bytes->size() &&
            bo_hex(in.dsr_hex, in.dsr_n * 4, mine.data()) == 0 && mine == *bytes);
    }
  }
  {
    const auto n = PD::JsonUInt(Field(o, "ports"), 0xF);
    CHECK(n.has_value() == ((in.has & BO_HAS_PORTS) != 0) && (!n || *n == in.ports));
  }
  {
    std::optional<SyncBlock> b;
    if (const auto* x = Field(o, "sync"))
      b = SyncBlockFromJson(*x);
    CHECKF(b.has_value() == ((in.has & BO_HAS_SYNC) != 0), "%s: sync", what);
    if (b && (in.has & BO_HAS_SYNC))
    {
      CHECK(std::memcmp(b->game_frame.data(), in.sync.game_frame, BO_GAME_FRAME_SIZE) == 0);
      CHECK(b->app_counter == in.sync.app && b->serial == in.sync.serial);
      CHECK(std::equal(b->rng.begin(), b->rng.end(), in.sync.rng));
      CHECK(b->has_start_pos == (in.sync.has_start_pos != 0));
      if (b->has_start_pos)
        CHECK(std::equal(b->start_pos.begin(), b->start_pos.end(), in.sync.start_pos));
    }
  }
  {
    std::optional<std::vector<std::vector<std::string>>> lists;
    if (const auto* x = Field(o, "tasks"))
      lists = TaskListsFromJson(*x);
    CHECKF(lists.has_value() == ((in.has & BO_HAS_TASKS) != 0), "%s: tasks", what);
    if (lists && (in.has & BO_HAS_TASKS))
    {
      CHECK(lists->size() == in.task_lists);
      std::vector<std::pair<uint32_t, std::string>> want, got;
      for (uint32_t l = 0; l < lists->size(); ++l)
        for (const auto& n : (*lists)[l])
          want.emplace_back(l, n);
      uint32_t pos = 0, list = 0;
      char name[BO_TASK_NAME_MAX + 1];
      while (got.size() < 100000 && bo_tasks_next(&in, &pos, &list, name) == 0)
        got.emplace_back(list, name);
      CHECKF(want == got, "%s: task names", what);
    }
  }
  {
    bool ok = false;
    std::array<u16, 4> holds{};
    if (const auto* x = Field(o, "holds"); x && x->is<picojson::array>())
    {
      const auto& a = x->get<picojson::array>();
      ok = a.size() == holds.size();
      for (size_t i = 0; ok && i < a.size(); ++i)
      {
        const auto n = PD::JsonUInt(&a[i], 0xFFFF);
        ok = n.has_value();
        holds[i] = static_cast<u16>(n.value_or(0));
      }
    }
    CHECKF(ok == ((in.has & BO_HAS_HOLDS) != 0), "%s: holds", what);
    if (ok && (in.has & BO_HAS_HOLDS))
    {
      CHECK(std::equal(holds.begin(), holds.end(), in.holds));
      CHECK(in.holds_until == PD::JsonUInt(Field(o, "holds_until"), 0xFFFF).value_or(0));
      CHECK(in.cd_ahead == PD::JsonUInt(Field(o, "cd_ahead"), 0xFFFF).value_or(0));
    }
  }
  {
    const auto sc = PD::ParseSssCursor(Field(o, "sc"), BO_SSS_PAGES, BO_SSS_CURSOR_RANGE);
    CHECKF(sc.has_value() == ((in.has & BO_HAS_SC) != 0), "%s: sc %d vs %d", what, (int)sc.has_value(),
           (int)((in.has & BO_HAS_SC) != 0));
    if (sc && (in.has & BO_HAS_SC))
    {
      CHECKF(in.sss_cursor.on == 1 && sc->page == in.sss_cursor.page && sc->x == in.sss_cursor.x &&
                 sc->y == in.sss_cursor.y && sc->turns == in.sss_cursor.turns,
             "%s: sc fields", what);
    }
  }
}

// A random JSON value of any type, sometimes a number out of every range.
picojson::value RandomValue(Rng& r, int depth)
{
  switch (r.below(depth > 1 ? 6 : 8))
  {
  case 0:
    return picojson::value(static_cast<double>(r.below(5)));
  case 1:
  {
    const double big[] = {255, 256, 65535, 65536, 4294967295.0, 4294967296.0, 1e15, -1, 0.5, 1.5, 1e300};
    return picojson::value(big[r.below(11)]);
  }
  case 2:
    return picojson::value(static_cast<bool>(r.below(2)));
  case 3:
    return picojson::value();
  case 4:
  {
    static const char* hexes[] = {"00", "0011223344556677", "zz", "", "ABCDEF0123456789"};
    return picojson::value(std::string(hexes[r.below(5)]));
  }
  case 5:
    return picojson::value(RandomText(r, 10));
  case 6:
  {
    picojson::array a;
    const int n = (int)r.below(6);
    for (int i = 0; i < n; ++i)
      a.push_back(RandomValue(r, depth + 1));
    return picojson::value(a);
  }
  default:
  {
    picojson::object o;
    o["x"] = RandomValue(r, depth + 1);
    return picojson::value(o);
  }
  }
}

// Changes one thing somewhere in a state object (nested objects and arrays too).
void Mutate(Rng& r, picojson::value& v, int depth = 0)
{
  if (v.is<picojson::object>() && !v.get<picojson::object>().empty())
  {
    auto& o = v.get<picojson::object>();
    auto it = o.begin();
    std::advance(it, r.below((uint32_t)o.size()));
    switch (r.below(depth == 0 ? 4 : 5))
    {
    case 0:
      o.erase(it);
      return;
    case 1:
      it->second = RandomValue(r);
      return;
    case 2:
      if (it->second.is<double>())  // a nearby number
        it->second = picojson::value(it->second.get<double>() + (double)r.below(3) - 1.0);
      else
        Mutate(r, it->second, depth + 1);
      return;
    default:
      Mutate(r, it->second, depth + 1);
      return;
    }
  }
  if (v.is<picojson::array>() && !v.get<picojson::array>().empty())
  {
    auto& a = v.get<picojson::array>();
    const size_t i = r.below((uint32_t)a.size());
    switch (r.below(4))
    {
    case 0:
      a.erase(a.begin() + i);
      return;
    case 1:
      a.push_back(RandomValue(r));
      return;
    case 2:
      a[i] = RandomValue(r);
      return;
    default:
      Mutate(r, a[i], depth + 1);
      return;
    }
  }
  if (v.is<std::string>() && !v.get<std::string>().empty())
  {
    std::string s = v.get<std::string>();
    s[r.below((uint32_t)s.size())] = static_cast<char>(r.below(2) ? 'g' : '0' + r.below(10));
    if (r.below(4) == 0)
      s.pop_back();
    v = picojson::value(s);
    return;
  }
  v = RandomValue(r);
}

void Control()
{
  // st: our writer against SendState's object through picojson, and both readers on it.
  int states = 0, same = 0;
  std::string example;
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    auto c = std::make_unique<StateCase>();
    MakeState(r, *c);
    const std::string theirs = Ser(c->o);
    std::vector<char> ours(32768);
    const uint32_t n = bo_write_state(&c->st, ours.data(), (uint32_t)ours.size());
    const bool eq = std::string(ours.data(), n) == theirs;
    CHECKF(eq, "seed %u:\n   theirs %s\n   ours   %.*s", seed, theirs.c_str(), (int)n, ours.data());
    same += eq;
    ++states;
    if (seed == 3 || (example.empty() && c->st.host && c->st.sync && c->st.match_setup && theirs.size() < 1200))
      example = theirs;
    CompareRead(theirs, "st");
    // and changed: every field's checks, one change (or a few) at a time
    for (int k = 0; k < 6; ++k)
    {
      picojson::value v(c->o);
      const int changes = 1 + (int)r.below(3);
      for (int i = 0; i < changes; ++i)
        Mutate(r, v);
      CompareRead(v.serialize(), "st mutated");
    }
  }
  std::printf("   %d/%d st messages byte-identical to SendState's picojson\n", same, states);
  std::printf("   e.g. %.600s\n", example.c_str());

  // Stage-select cursor ("sc"): 3-element older form, extremes, and invalid values against ParseSssCursor.
  for (const char* sc : {
           R"({"t":"st","v":1,"sc":[0,-4096,4096]})",
           R"({"t":"st","v":1,"sc":[7,0,-0,255]})",
           R"({"t":"st","v":1,"sc":[8,0,0,0]})",
           R"({"t":"st","v":1,"sc":[0,-4097,0,0]})",
           R"({"t":"st","v":1,"sc":[0,0,4097,0]})",
           R"({"t":"st","v":1,"sc":[0,1,2,256]})",
           R"({"t":"st","v":1,"sc":[0,1]})",
           R"({"t":"st","v":1,"sc":[0,1,2,3,4]})",
           R"({"t":"st","v":1,"sc":[0,1.5,2,0]})",
       })
    CompareRead(sc, "sc edge");

  // leave, desync, cd
  int others = 0;
  for (uint32_t seed = 1; seed <= 2000; ++seed)
  {
    Rng r(seed);
    {
      const uint8_t slot = static_cast<uint8_t>(r.below(4));
      const std::string why = r.below(4) ? RandomText(r, 200) : "";
      const bool qa = r.below(3) == 0;
      picojson::object o;  // SendLeave
      o["t"] = picojson::value("leave");
      o["v"] = picojson::value(1.0);
      o["slot"] = picojson::value(static_cast<double>(slot));
      if (!why.empty())
        o["why"] = picojson::value(PD::LeaveReason(why));
      if (qa)
        o["abort"] = picojson::value("quality");
      char out[1024];
      const uint32_t n = bo_write_leave(slot, why.c_str(), qa, out, sizeof(out));
      CHECKF(std::string(out, n) == Ser(o), "leave seed %u: %s vs %.*s", seed, Ser(o).c_str(), (int)n, out);
      CompareRead(Ser(o), "leave");
      picojson::value v(o);
      Mutate(r, v);
      CompareRead(v.serialize(), "leave mutated");
    }
    {
      const uint32_t m = r.below(2) ? r.below(50) : r.next(), f = r.below(1000000000);
      char out[128];
      const uint32_t n = bo_write_desync(m, f, out, sizeof(out));
      const std::string theirs = fmt::format(R"({{"t":"desync","v":1,"m":{},"f":{}}})", m, f);  // SendDesync
      CHECK(std::string(out, n) == theirs);
      CompareRead(theirs, "desync");
      picojson::value v;
      picojson::parse(v, theirs);
      Mutate(r, v);
      CompareRead(v.serialize(), "desync mutated");
    }
    {
      const uint32_t m = r.below(9), from = 2 + r.below(60);
      const bool host = r.below(2);
      std::vector<u16> own(r.below(BO_CD_MAX + 1));
      for (auto& b : own)
        b = static_cast<u16>(r.below(3) ? 0 : r.next() & HOLD_BUTTONS);
      for (size_t i = 1; i < own.size(); ++i)
        if (r.below(4))
          own[i] = own[i - 1];
      std::vector<std::array<u16, 4>> rows(host ? r.below(BO_CD_MAX + 1) : 0);
      for (size_t i = 0; i < rows.size(); ++i)
        for (int port = 0; port < 4; ++port)
          rows[i][port] = i && r.below(4) ? rows[i - 1][port] : static_cast<u16>(r.next() & HOLD_BUTTONS);
      picojson::object o;  // SendCountdownInput
      o["t"] = picojson::value("cd");
      o["v"] = picojson::value(1.0);
      o["m"] = picojson::value(static_cast<double>(m));
      o["f"] = picojson::value(static_cast<double>(from));
      o["o"] = picojson::value(CountdownRuns(own.size(), [&](size_t i) { return own[i]; }));
      if (host)
        o["a"] = picojson::value(CountdownAgreedJson(rows));
      std::vector<char> out(16384);
      std::vector<uint16_t> agreed(rows.size() * 4);
      for (size_t i = 0; i < rows.size(); ++i)
        for (int port = 0; port < 4; ++port)
          agreed[i * 4 + port] = rows[i][port];
      const uint32_t n = bo_write_cd(m, from, own.data(), (uint32_t)own.size(),
                                     reinterpret_cast<const uint16_t(*)[4]>(agreed.data()),
                                     (uint32_t)rows.size(), host, out.data(), (uint32_t)out.size());
      CHECKF(std::string(out.data(), n) == Ser(o), "cd seed %u", seed);
      CompareRead(Ser(o), "cd");
      picojson::value v(o);
      for (int k = 0; k < 3; ++k)
      {
        picojson::value w = v;
        Mutate(r, w);
        CompareRead(w.serialize(), "cd mutated");
      }
    }
    others += 3;
  }
  // A few by hand: names at the 64-byte cut with UTF-8, escapes, not-objects.
  const std::string hand[] = {
      R"({"t":"st","name":"abcdefghijabcdefghijabcdefghijabcdefghijabcdefghijabcdefghijabc\u3042xyz"})",
      std::string(R"({"t":"st","name":")") + std::string(63, 'a') + "\xE3\x81\x82" + R"("})",
      std::string(R"({"t":"st","name":")") + std::string(300, 'b') + R"("})",
      R"({"t":"st","name":"a\"b\\c\/d\n\u0001"})",
      R"([1,2,3])",
      R"({"t":"st",)",
      R"({"t":"leave","why":"\u00e9t\u00e9 \t gone","abort":"quality"})",
      R"({"t":"st","tasks":[[],["a","b"],[],[1,"c",null]]})",
      R"({"t":"st","tasks":[["x"],"y"]})",
      R"({"t":"st","holds":[1,2,3,65536]})",
      R"({"t":"st","holds":[1,2,3,4],"holds_until":70000,"cd_ahead":12})",
      R"({"t":"st","lock":{"kind":45,"costume":3,"ready":true,"stage":38,"asl":1,"aslh":3}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"00000000000000000000000000000000","t":0}}})",
      // "rs" at and past each of Restore's limits (RestoreFromJson): the setup refused past them
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":2147483647,"c":4294967295,"s":[99,0,0,0],"d":"4479c00080000000000000003f800000","t":356400}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":2147483648,"c":2,"s":[1,1,1,1],"d":"00000000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[100,1,1,1],"d":"00000000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1],"d":"00000000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1,1],"d":"00000000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"4479c001000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"7fc00000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"80000001000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"0000000000000000000000000000000","t":0}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":{"f":1,"c":2,"s":[1,1,1,1],"d":"00000000000000000000000000000000","t":356401}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"rs":[1]}})",
      R"({"t":"st","x":{"a":[1,2],"b":"c"},"dsr":{"m":3,"from":0,"crc":"0123abcdDEADBEEF"}})",
      R"({"t":"st","x":[1],"dsr":{"m":3,"from":0,"crc":"0123abcdDEADBEE"}})",
      R"({"t":"st","x":"y","dsr":{"m":3,"from":2147483648,"crc":""}})",
      R"({"t":"st","dsr":{"m":4294967296,"from":0,"crc":""}})",
      R"({"t":"st","dsr":{"m":1,"from":0,"crc":"0123abcg"}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00"],[1,0,"00"]],"px":{"1":"0100"}}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"teams":true,"players":[[0,0,"00",0,0],[1,0,"00",1,1],[2,0,"00",1,2]]}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"teams":true,"players":[[0,0,"00",0,0],[1,0,"00",0,1],[2,0,"00",0,2]]}})",
      R"({"t":"st","match_setup":{"game":1,"stage":1,"players":[[0,0,"00",255,3],[1,0,"00",255,3]]}})",
      R"({"t":"cd","m":1,"f":7,"o":[1,2,4,0],"a":[[1,1],[1,1],[1,1],[1,1]]})",
      R"({"t":"cd","m":1,"f":7,"o":[1,121],"a":[[1,1],[1,1],[1,1],[1,2]]})",
  };
  for (const auto& h : hand)
    CompareRead(h, "by hand");
  // "x" at 1,024 bytes and one past; "dsr" with RECOVERY_WINDOW checksums and one more
  for (const size_t len : {size_t{1024}, size_t{1025}})
    CompareRead(R"({"t":"st","x":{"a":")" + std::string(len - 8, 'z') + R"("}})", "x at the cap");
  for (const uint32_t k : {uint32_t{BO_RECOVERY_WINDOW}, uint32_t{BO_RECOVERY_WINDOW + 1}})
    CompareRead(R"({"t":"st","dsr":{"m":0,"from":5,"crc":")" + std::string(8 * k, 'a') + R"("}})", "dsr at the cap");
  std::printf("   %d leave/desync/cd messages byte-identical; %d messages read by both (%d known deviations)\n",
              others, g_read_cases, g_read_deviations);
}

// ---------------------------------------------------------------- setup key

constexpr u32 MEM1_SIZE = 0x01800000, MEM2_SIZE = 0x04000000;

struct Mem
{
  std::vector<u8> mem1 = std::vector<u8>(MEM1_SIZE), mem2 = std::vector<u8>(MEM2_SIZE);
  u8* at(u32 addr) { return addr < 0x90000000u ? &mem1[addr - 0x80000000u] : &mem2[addr - 0x90000000u]; }
  void be32(u32 addr, u32 v)
  {
    u8* p = at(addr);
    p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v;
  }
  void be16(u32 addr, u32 v)
  {
    u8* p = at(addr);
    p[0] = (u8)(v >> 8), p[1] = (u8)v;
  }
  void fill(Rng& r, u32 addr, u32 n)
  {
    u8* p = at(addr);
    for (u32 i = 0; i < n; ++i)
      p[i] = static_cast<u8>(r.below(3) ? r.below(4) : r.next());
  }
};

const uint8_t* MemPtr(void* ctx, uint32_t addr, uint32_t size)
{
  Mem* m = static_cast<Mem*>(ctx);
  if (!Gprb::IsMemAddr(addr, size))
    return nullptr;
  return m->at(addr);
}

constexpr u32 GG = 0x80700000, MM = 0x80710000, RULE = 0x80720000, SESSION = 0x90100000;

// A code menu page: lines of each kind the walk handles.
void CodeMenu(Mem& m, Rng& r, bool broken)
{
  const u32 base = CODE_MENU;
  m.be32(base + 4, base + 0x100);  // main page
  u32 o = 0x100;
  m.be16(base + o, 0);  // page header
  o += CODE_MENU_PAGE_HEADER;
  struct L
  {
    u32 type;
    const char* text;
    bool options_ok;
  };
  const L lines[] = {
      {0, "Stage Hazards %s", true},
      {1, "Tripping Rate %d", true},
      {0, "Volume Ratio: %d", true},
      {0, "Autoskip Results Screen: %s", true},
      {0, "P1 Character Select %s", true},
      {0, "1st char not alpha %s", true},
      {0, "No percent sign here", true},
      {0, "Bad\x01" "byte %s", true},
      {0, "Options out of range %s", false},
      {3, "Type three %s", true},
      {2, "Type two text not at 0x20 %s", true},
      {0, "Crowd Cheers %s", true},
  };
  for (const auto& l : lines)
  {
    const u32 text_at = l.type == 1 || (l.type == 2 && !broken) ? 0x20 : 0x24;
    const u32 len = (u32)std::strlen(l.text) + 1;
    u32 size = (text_at + len + 3) & ~3u;
    if (size < 0x20)
      size = 0x20;
    m.be16(base + o, size);
    m.at(base + o)[2] = static_cast<u8>(l.type);
    m.be16(base + o + 5, text_at);
    m.fill(r, base + o + 8, 4);                      // value
    m.fill(r, base + o + CODE_MENU_DEFAULT, 4);      // default
    m.be32(base + o + 0x18, l.options_ok ? base + 0x8000 : 0x80001000);
    std::memcpy(m.at(base + o + text_at), l.text, len);
    if (std::strncmp(l.text, "1st", 3) == 0)
      m.at(base + o + text_at)[0] = '1';
    o += size;
    if (r.below(4) == 0)
    {
      m.be16(base + o, 0);  // another page
      o += CODE_MENU_PAGE_HEADER;
    }
  }
  // the end: a line whose size breaks the walk
  m.be16(base + o, broken ? 6 : 0x22);
}

void SetupKeys()
{
  auto mem = std::make_unique<Mem>();
  Mem& m = *mem;
  int cases = 0, nonempty = 0;
  for (uint32_t seed = 1; seed <= 400; ++seed)
  {
    Rng r(seed);
    std::fill(m.mem1.begin(), m.mem1.end(), 0);
    std::fill(m.mem2.begin(), m.mem2.end(), 0);
    const u32 sel = seed % 8;
    // pointers (a broken one now and then)
    m.be32(Gprb::Addr::GAME_GLOBAL_PTR, sel == 7 && r.below(2) ? 0x12345678 : GG);
    m.be32(GG + Gprb::Addr::GG_MODE_MELEE, sel == 7 && r.below(2) ? 0x817FFF00 : MM);
    m.be32(GG + GG_SET_RULE, r.below(8) ? RULE : 0);
    m.fill(r, MM, Gprb::Addr::MODE_MELEE_SIZE);
    m.at(MM + 0x08 + 0x0B)[0] = r.below(2) ? 0 : static_cast<u8>(1 + r.below(3));  // teams
    m.fill(r, RULE, 0x20);
    m.at(RULE + SET_RULE_HANDICAP)[0] = r.below(2) ? HANDICAP_STOCK_CONTROL : static_cast<u8>(r.below(4));
    if (r.below(2))
      std::memset(m.at(RULE + SPECIAL_ROWS_AT), 0, SPECIAL_ROWS);
    else if (r.below(2))
      m.at(RULE + SPECIAL_ROWS_AT + SPECIAL_OTHER)[0] = OTHER_ALL_STAR;
    m.fill(r, ALL_STAR_TABLE, ALL_STAR_SIZE);
    m.fill(r, ALL_STAR_TABLE2, ALL_STAR_SIZE2);
    // P+'s special hook: an instruction (b ...) or, to be sure what Ptr32 does with it, an address
    m.be32(PPLUS_SPECIAL_HOOK, r.below(2) ? 0x48000123u : 0x80001234u);
    if (r.below(6))
    {
      m.fill(r, Gprb::Addr::PAD_CONFIG, PAD_CONFIG_KEY_SIZE);
      for (u32 p = 0; p < 4; ++p)  // player -> pad: GameCube 0-3, Wii Remote 4-7
        m.at(Gprb::Addr::PAD_CONFIG + 0xB5 + p)[0] = static_cast<u8>(r.below(3) ? p : 4 + r.below(4));
    }
    if (sel >= 2)
      CodeMenu(m, r, sel == 3);
    g_session_addr = r.below(3) ? SESSION : 0;
    m.at(SESSION + Online::GameBridge::SESSION_RESTORE)[0] = r.below(2) ? 0 : 1;
    m.fill(r, SESSION, 0x240);
    if (r.below(2))
      m.at(SESSION + Online::GameBridge::SESSION_RESTORE)[0] = 0;

    const Gprb::Guest g(m.mem1.data(), m.mem2.data());
    const std::vector<u8> theirs = SetupKey(g);
    BoGuest bg{MemPtr, &m, g_session_addr};
    std::vector<uint8_t> ours(BO_SETUP_KEY_MAX + 8);
    const uint32_t n = bo_setup_key(&bg, ours.data(), BO_SETUP_KEY_MAX);
    CHECKF(n == theirs.size() && std::memcmp(ours.data(), theirs.data(), n) == 0,
           "seed %u: key %u bytes, theirs %zu", seed, n, theirs.size());
    const u64 th = HashSetupKey(theirs, 120, COUNTDOWN_INPUT_VERSION);
    const uint64_t oh = bo_setup_hash(ours.data(), n, BO_SETUP_START_FRAME, BO_SETUP_COUNTDOWN_VERSION);
    CHECKF(th == oh, "seed %u: hash %016llx vs %016llx", seed, (unsigned long long)th, (unsigned long long)oh);
    if (seed == 2)
      std::printf("   seed 2: key %u bytes, hash %016llx (theirs %016llx)\n", n, (unsigned long long)oh,
                  (unsigned long long)th);
    ++cases;
    nonempty += !theirs.empty();
  }
  std::printf("   %d synthetic memory images (%d with a key): keys and hashes identical to SetupKey/HashSetupKey\n",
              cases, nonempty);
  // The vendored xxHash against XXH3's published values for empty input.
  CHECK(XXH3_64bits(nullptr, 0) == 0x2D06800538D394C2ull);
  const XXH128_hash_t e = XXH3_128bits(nullptr, 0);
  CHECK(e.high64 == 0x99AA06D3014798D8ull && e.low64 == 0x6001C324468D497Full);
  CHECK(bo_setup_hash(nullptr, 0, 120, 2) == 0);
}

// The game's uid (spectate-end's gameUid, R3): bo_game_uid against GameplaySession.cpp 11905-11919,
// copied verbatim (a match's game: not a room's).
void GameUids()
{
  int n = 0;
  for (uint32_t seed = 1; seed <= 300; ++seed)
  {
    Rng r(seed);
    std::string match_id = "mode.ranked-2026-12-22T16:00:10.931Z-" + std::to_string(r.next() % 1000);
    if (seed % 7 == 0)
      match_id.assign(128, 'm');
    std::vector<u8> setup_key(r.next() % (BO_SETUP_KEY_MAX + 1));
    for (auto& b : setup_key)
      b = static_cast<u8>(r.next());
    const u32 game = r.next() % 9 + 1, session_seed = r.next(), match_index = r.next() % 12;
    u8 uid[16];
    {
      std::vector<u8> id(match_id.begin(), match_id.end());
      const u32 id_game = game;
      for (u32 v : {id_game, session_seed, match_index})
      {
        for (int shift = 0; shift < 32; shift += 8)
          id.push_back(static_cast<u8>(v >> shift));
      }
      id.insert(id.end(), setup_key.begin(), setup_key.end());
      const XXH128_hash_t h = XXH3_128bits(id.data(), id.size());
      for (int k = 0; k < 8; ++k)
      {
        uid[k] = static_cast<u8>(h.high64 >> (56 - 8 * k));
        uid[8 + k] = static_cast<u8>(h.low64 >> (56 - 8 * k));
      }
    }
    uint8_t ours[16];
    bo_game_uid(match_id.c_str(), game, session_seed, match_index, setup_key.data(), (uint32_t)setup_key.size(), ours);
    CHECKF(std::memcmp(uid, ours, 16) == 0, "seed %u: game uid differs", seed);
    ++n;
  }
  std::printf("   %d game uids identical to GameplaySession's (match id, game, seed, match index, setup key)\n", n);
}

void Suggestions()
{
  int n = 0;
  for (uint32_t seed = 1; seed <= 500; ++seed)
  {
    Rng r(seed);
    u8 input[0x40];
    for (auto& b : input)
      b = static_cast<u8>(r.next());
    const s32 frame = static_cast<s32>(r.next());
    const u32 seq = r.next();
    u8 theirs[Gprb::Suggest::HEADER_SIZE + 0x40];
    Gprb::Suggest::Encode(frame, seq, input, 0x40, theirs);
    uint8_t ours[BO_SUGGEST_SIZE];
    bo_suggest_encode(frame, seq, input, ours);
    CHECK(std::memcmp(theirs, ours, sizeof(ours)) == 0);
    // both decoders on it, changed, cut or grown
    std::vector<uint8_t> b(theirs, theirs + sizeof(theirs));
    switch (r.below(4))
    {
    case 0:
      b[r.below((uint32_t)b.size())] ^= static_cast<uint8_t>(1 + r.below(255));
      break;
    case 1:
      b.resize(r.below((uint32_t)b.size() + 2));
      break;
    default:
      break;
    }
    s32 tf = 0, of = 0;
    u32 ts = 0, os = 0;
    const u8* ti = nullptr;
    const uint8_t* oi = nullptr;
    const bool t = Gprb::Suggest::Decode(b.data(), b.size(), 0x40, &tf, &ts, &ti);
    const bool o = bo_suggest_decode(b.data(), (uint32_t)b.size(), &of, &os, &oi) == 0;
    CHECKF(t == o, "seed %u: decode %d vs %d", seed, t, o);
    if (t && o)
      CHECK(tf == of && ts == os && ti == oi);
    ++n;
  }
  std::printf("   %d 'S' datagrams identical to InputSuggest's Encode, decoders agree\n", n);
}
}  // namespace

void test_control()
{
  Quality();
  Control();
  Suggestions();
}

void test_setup_hash()
{
  SetupKeys();
  GameUids();
}
