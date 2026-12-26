// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S3 step 2 (b): our session against a peer built from Brawl Online's own code, in real time.
//
// The peer ("UpPeer") is GameplaySession's 1v1 path with the functions copied verbatim
// (upstream_start_fns.cpp: InitBlock, PinSubstage, PinScreenSetting, MatchSeeds, MoveTaskIdsOutOf,
// TaskOrderNames, ReadSyncBlock, WriteSyncBlock, ApplyTaskOrder, SampleHold, CountdownSlots;
// upstream_fns.cpp: SetupKey, HashSetupKey, SyncBlockJson, SyncBlockFromJson, TaskListsFromJson),
// PeerData.cpp itself (ParseControl, ParseHex, JsonUInt, MergeInitBlock, ControlDatagrams,
// ControlReassembler, PongFilter, Append/SplitGekkoBundle) and Brawl Online's real GekkoNet,
// created at the barrier's end as CreateGekko creates it and driven as PumpGekkoInCountdown and
// the start barrier drive it. What glues them (HandleControl's field reading, SendState's message,
// OnLoopTop's barrier steps) is copied from GameplaySession.cpp, trimmed to a 1v1.
//
// Included once by test_start.cpp (which includes the generated upstream functions).
#pragma once
#include <chrono>
#include <deque>
#include <thread>

#include "gekkonet.h"
#include "test_game.h"

namespace Gprb::Session
{
// in upstream_fns.cpp (test_upstream.cpp's translation unit)
picojson::value SyncBlockJson(const SyncBlock& b);
std::optional<SyncBlock> SyncBlockFromJson(const picojson::value& v);
std::optional<std::vector<std::vector<std::string>>> TaskListsFromJson(const picojson::value& v);
std::vector<u8> SetupKey(const Guest& g);
u64 HashSetupKey(std::vector<u8> key, u32 start_frame, u8 countdown_version);
std::string Hex(const std::vector<u8>& v);
// S4 lobby
picojson::value LockJson(const LockIn& l);
LockIn LockFromJson(const picojson::object& o);
picojson::value SetupJson(const MatchSetup& st);
std::optional<MatchSetup> SetupFromJson(const picojson::object& o);
}  // namespace Gprb::Session

namespace uppeer
{
using namespace Gprb::Session;
namespace PD = Gprb::PeerData;
using Clock = std::chrono::steady_clock;
using Gprb::Guest;
constexpr u32 HOLDS_AFTER_UNTIL = 140;  // GS:8243
constexpr u32 HOLDS_AFTER_MAX = 180;    // GS:8244

constexpr uint64_t T0 = 1000000000ull;
inline Clock::time_point g_t0;
inline uint64_t NowUs()
{
  return T0 + (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - g_t0).count();
}

struct UpPeer;
inline UpPeer* g_up = nullptr;  // GekkoNet's adapter has no context pointer

struct UpPeer
{
  const char* who = "upstream";
  game::Game g;
  Memory::MemoryManager mem{g.img.get()};
  Core::System sys{mem};
  bool host = true;
  int local_slot = 0, peer_slot = 1;
  game::Net* net = nullptr;
  int me = 0;
  uint32_t ip = 0, peer_ip = 0;
  uint16_t seen_port = 0, peer_port = 0;
  uint64_t now = 0, next = 0;
  // GameplaySession's state `s` (the members this path uses)
  Phase phase = Phase::Connecting;
  u32 match_index = 0, session_seed = 0;
  bool have_seed = false, did_frame0 = false, await_scene_exit = false;
  std::vector<u8> init_block;
  u32 init_match = 0;
  bool at_s = false, applied = false, at_start = false, go = false;
  u64 setup_hash = 0;
  std::vector<u8> setup_key;
  u16 hold = 0;
  bool holds_valid = false;
  std::array<u16, 4> holds{};
  u32 holds_until = 0, match_ports = 0;
  SyncBlock sync{};
  std::vector<std::vector<std::string>> task_order;
  int barrier_host = -1;
  uint64_t barrier_since = 0, countdown_at = 0, start_at = 0;
  bool has_countdown_at = false, has_start_at = false;
  bool peer_left = false;
  std::string error, peer_left_reason;
  // S4 lobby (s.local_lock, s.setup, ...; ConnectOptions): run through the extracted functions on
  // the fixture `s` (Fix / Unfix)
  LockIn local_lock;
  MatchSetup setup;
  u8 last_winner = 0xFF, last_pickers = 0, setup_error = 0;
  u16 last_stage = NO_STAGE;
  std::vector<u16> stage_pool;
  TestNetOptions net_opts;
  int end_after = 0, played = 0;  // the game set after this many frames (0: never)
  // its view of the peer (PeerView)
  struct
  {
    bool seen = false, left = false, at_s = false, applied = false, at_start = false, go = false;
    bool hold_valid = false, hold_after = false, cd_ok = false, task_order_valid = false, holds_valid = false;
    bool small_pieces = false, gekko_bundles = false;
    u32 match_index = 0, match_ports = 0, holds_until = 0, cd_ahead = 0;
    u16 hold = 0;
    std::vector<u8> init_block;
    s64 init_match = -1;
    u64 setup_hash = 0;
    SyncBlock sync{};
    std::vector<std::vector<std::string>> task_order;
    std::array<u16, 4> holds{};
    double rtt_ms = -1;
    PD::PongFilter pongs;
    LockIn lock;
  } p;
  // control messages
  PD::ControlReassembler reasm;
  u32 control_id = 0x51000;
  std::string state_sent;
  u32 state_id = 0;
  size_t state_first = 0;
  int state_repeats = 0;
  uint64_t state_sent_at = 0, last_state = 0, last_ping = 0;
  bool leave_sent = false;
  int pieces_in = 0, small_pieces_in = 0;
  // GekkoNet
  GekkoSession* gk = nullptr;
  bool gekko_started = false;
  int run_frames = 0, desyncs = 0;  // S4: GekkoNet frames advanced in Running, desyncs it saw
  std::deque<std::vector<u8>> gekko_rx;
  std::vector<u8> bundle;
  std::vector<GekkoNetResult*> rx_ptrs;
  int gekko_msgs_in = 0, gekko_msgs_out = 0;
  // the game script and what the test looks at
  int menu_left = 45;
  bool want_match = true;
  std::vector<u8> countdown_pads;
  std::vector<std::string> log;
  int relinked = -100;
  std::function<void(UpPeer&)> on_barrier, on_frame;
  uint64_t wait_since = 0;
  bool waiting = false, in_stage = false;

  void Log(const std::string& l)
  {
    char t[32];
    std::snprintf(t, sizeof(t), "[%s %8.3f] ", who, now / 1e6);
    log.push_back(t + l);
    if (std::getenv("S3_LOG"))
      std::printf("    %s%s\n", t, l.c_str());
  }
  Guest G() const { return Guest(mem); }
  // HostSlot / IsHost (GS:1939-1955) for a 1v1
  bool IsHostHere() const { return host || p.left; }
  bool HostPeerKnown() const { return !host && !p.left; }
  // The fixture `s` the extracted functions read (upstream_start_fixture.h), from this peer.
  void Fix() const
  {
    s = TestSessionState{};
    s.mode = Mode::Network;
    s.phase = phase;
    s.host = IsHostHere();
    s.have_seed = have_seed;
    s.session_seed = session_seed;
    s.match_index = match_index;
    s.await_scene_exit = await_scene_exit;
    s.match_ports = match_ports;
    s.holds_valid = holds_valid;
    s.holds = holds;
    s.local_slot = local_slot;
    s.peers[peer_slot] = {true, p.seen, p.left, p.lock};
    s.local_lock = local_lock;
    s.setup = setup;
    s.setup_error = setup_error;
    s.last_pickers = last_pickers;
    s.last_stage = last_stage;
    s.stage_pool = stage_pool;
    s.net_opts = net_opts;
  }
  // What the lobby's functions change of `s`, back
  void Unfix()
  {
    setup = s.setup;
    setup_error = s.setup_error;
    last_stage = s.last_stage;
    stage_pool = s.stage_pool;
  }
  void MaybeDecide()
  {
    Fix();
    MaybeDecideSetup();
    Unfix();
  }
  // SetLocalLock GS:10283-10306
  void SetLocalLock(const LockIn& lock_in)
  {
    LockIn lock = lock_in;
    PD::SanitizePortValues(lock.port_values);
    PD::SanitizePortExtra(lock.port_extra);
    local_lock = lock;
    MaybeDecide();
  }
  void SendRaw(const std::vector<u8>& d) { net->Send(1 - me, now, ip, seen_port, d.data(), (uint32_t)d.size()); }
  // SendControlCopy GS:2150-2169
  size_t SendControlCopy(std::string_view text, u32 id, size_t first = 0)
  {
    if (p.left)
      return 0;
    const auto d = PD::ControlDatagrams(text, id, first, p.small_pieces ? PD::SMALL_DATAGRAM : PD::MAX_DATAGRAM);
    for (const auto& pkt : d)
      SendRaw(pkt);
    return d.size();
  }
  // SendLeave GS:2188-2205
  void SendLeave(std::string_view why)
  {
    picojson::object o;
    o["t"] = picojson::value("leave");
    o["v"] = picojson::value(1.0);
    o["slot"] = picojson::value(static_cast<double>(local_slot));
    if (!why.empty())
      o["why"] = picojson::value(PD::LeaveReason(why));
    const std::string text = picojson::value(o).serialize();
    for (int i = 0; i < 3; ++i)
      SendControlCopy(text, control_id++);
    leave_sent = true;
  }
  // SendState GS:3230-3392 (without the lobby's, rooms' and suggestions' fields)
  void SendState(bool tick = false)
  {
    picojson::object o;
    const bool h = IsHostHere();
    o["t"] = picojson::value("st");
    o["v"] = picojson::value(1.0);
    o["gb"] = picojson::value(1.0);
    o["sp"] = picojson::value(1.0);
    o["host"] = picojson::value(h);
    o["slot"] = picojson::value(static_cast<double>(local_slot));
    o["name"] = picojson::value(std::string("Dolphin"));
    o["game"] = picojson::value(std::string("RSBE01"));
    o["sel"] = picojson::value(picojson::object{});
    o["match"] = picojson::value(static_cast<double>(match_index));
    if (h && have_seed)
      o["seed"] = picojson::value(static_cast<double>(session_seed));
    o["at_s"] = picojson::value(at_s);
    o["applied"] = picojson::value(applied);
    o["at_start"] = picojson::value(at_start);
    o["go"] = picojson::value(go);
    char hx[17];
    std::snprintf(hx, sizeof(hx), "%016llx", (unsigned long long)setup_hash);
    o["setup"] = picojson::value(std::string(hx));
    if (at_s)
    {
      o["hold"] = picojson::value(static_cast<double>(hold));
      o["hold_after"] = picojson::value(true);
      o["cdl"] = picojson::value(1.0);
    }
    if (at_s && phase == Phase::Barrier && !setup_key.empty())
    {
      o["setup_key"] = picojson::value(Hex(setup_key));
      o["setup_start"] = picojson::value(120.0);
      o["setup_cv"] = picojson::value(2.0);
    }
    o["lock"] = LockJson(local_lock);
    if (h && setup.game != 0)
      o["match_setup"] = SetupJson(setup);
    o["winner"] = picojson::value(static_cast<double>(last_winner));
    o["behind"] = picojson::value(false);
    if (h && !init_block.empty())
    {
      o["init"] = picojson::value(Hex(init_block));
      o["init_match"] = picojson::value(static_cast<double>(init_match));
    }
    const bool past_barrier = phase == Phase::Countdown || phase == Phase::StartBarrier || phase == Phase::Running;
    if (h && at_s && sync.valid && !past_barrier)
    {
      o["sync"] = SyncBlockJson(sync);
      o["ports"] = picojson::value(static_cast<double>(match_ports));
      picojson::array lists;
      for (const auto& l : task_order)
      {
        picojson::array names;
        for (const auto& n : l)
          names.emplace_back(n);
        lists.emplace_back(names);
      }
      o["tasks"] = picojson::value(lists);
      if (holds_valid)
      {
        picojson::array hs;
        for (const u16 x : holds)
          hs.emplace_back(static_cast<double>(x));
        o["holds"] = picojson::value(hs);
        if (holds_until)
          o["holds_until"] = picojson::value(static_cast<double>(holds_until));
      }
    }
    std::string text = picojson::value(o).serialize();
    if (text != state_sent)
      state_repeats = 2;
    else if (tick && (phase == Phase::Running || phase == Phase::Countdown || phase == Phase::StartBarrier) &&
             state_repeats <= 0 && now - state_sent_at < 500000)
      return;
    else if (tick && state_repeats > 0)
      --state_repeats;
    state_sent_at = now;
    if (text != state_sent)
    {
      state_id = control_id++;
      state_first = 0;
    }
    else
    {
      ++state_first;
    }
    SendControlCopy(text, state_id, state_first);
    state_sent = std::move(text);
  }
  void OnPeerLeft(const std::string& reason)
  {
    if (p.left)
      return;
    p.left = true;
    peer_left = true;
    peer_left_reason = reason;
    Log("peer left: " + reason);
  }
  // HandleControl GS:3772-4137 (a 1v1's fields)
  void HandleControl(std::string_view text)
  {
    const auto parsed = PD::ParseControl(text);
    if (!parsed)
      return;
    const auto& o = *parsed;
    auto get = [&](const char* k) -> const picojson::value* {
      const auto it = o.find(k);
      return it == o.end() ? nullptr : &it->second;
    };
    const auto* t = get("t");
    const std::string type = t && t->is<std::string>() ? t->get<std::string>() : "";
    if (type == "leave")
    {
      const auto* why = get("why");
      OnPeerLeft(why && why->is<std::string>() ? "peer gave up: " + PD::LeaveReason(why->get<std::string>())
                                               : std::string("peer left"));
      return;
    }
    if (type == "desync" || type == "cd")
      return;
    if (p.left)
      return;
    p.seen = true;
    if (const auto* x = get("gb"); x && x->is<double>())
      p.gekko_bundles = x->get<double>() >= 1;
    if (const auto* x = get("sp"); x && x->is<double>())
      p.small_pieces = x->get<double>() >= 1;
    const bool from_host = HostPeerKnown();
    if (const auto* x = get("at_s"); x && x->is<bool>())
      p.at_s = x->get<bool>();
    if (const auto* x = get("applied"); x && x->is<bool>())
      p.applied = x->get<bool>();
    if (const auto* x = get("at_start"); x && x->is<bool>())
      p.at_start = x->get<bool>();
    if (const auto* x = get("go"); x && x->is<bool>())
      p.go = x->get<bool>();
    if (const auto n = PD::JsonUInt(get("match"), 0xFFFFFFFF))
      p.match_index = static_cast<u32>(*n);
    if (const auto n = PD::JsonUInt(get("hold"), 0xFFFF); n && p.at_s && p.match_index == match_index)
    {
      p.hold = static_cast<u16>(*n);
      p.hold_valid = true;
      const auto* after = get("hold_after");
      p.hold_after = after && after->is<bool>() && after->get<bool>();
      const auto cdl = PD::JsonUInt(get("cdl"), 0xFF);
      p.cd_ok = cdl && *cdl >= 1;
    }
    if (const auto* x = get("init"); x && x->is<std::string>())
    {
      const auto b = PD::ParseHex(x->get<std::string>(), PD::INIT_BLOCK_SIZE);
      const auto m = PD::JsonUInt(get("init_match"), 0xFFFFFFFF);
      if (b && m)
      {
        p.init_block = *b;
        p.init_match = static_cast<s64>(*m);
      }
    }
    if (const auto* x = get("setup"); x && x->is<std::string>())
    {
      if (const auto hh = PD::ParseHex(x->get<std::string>(), 8))
      {
        u64 v = 0;
        for (u8 c : *hh)
          v = (v << 8) | c;
        p.setup_hash = v;
      }
    }
    if (const auto* x = get("lock"); x && x->is<picojson::object>())
      p.lock = LockFromJson(x->get<picojson::object>());
    if (const auto* x = get("match_setup"); x && x->is<picojson::object>() && from_host)
    {
      auto st = SetupFromJson(x->get<picojson::object>());
      if (st && !st->players[local_slot].present)
        st.reset();
      if (st && st->game == match_index + 1 && setup.game != st->game)
      {
        setup = *st;
        Fix();
        NoteGameStage(st->stage);
        Unfix();
        Log("game " + std::to_string(st->game) + " setup from the host: stage " + std::to_string(st->stage));
      }
    }
    if (const auto n = PD::JsonUInt(get("seed"), 0xFFFFFFFF); n && from_host)
    {
      session_seed = static_cast<u32>(*n);
      have_seed = true;
    }
    if (const auto n = PD::JsonUInt(get("ports"), 0xF))
      p.match_ports = static_cast<u32>(*n);
    if (const auto* x = get("sync"))
    {
      if (auto b = SyncBlockFromJson(*x))
        p.sync = *b;
    }
    if (const auto* x = get("tasks"))
    {
      if (auto lists = TaskListsFromJson(*x))
      {
        p.task_order = std::move(*lists);
        p.task_order_valid = true;
      }
    }
    if (const auto* x = get("holds"); x && x->is<picojson::array>() && p.at_s && p.match_index == match_index)
    {
      const auto& a = x->get<picojson::array>();
      std::array<u16, 4> hs{};
      bool ok = a.size() == hs.size();
      for (size_t i = 0; ok && i < a.size(); ++i)
      {
        const auto n = PD::JsonUInt(&a[i], 0xFFFF);
        ok = n.has_value();
        hs[i] = static_cast<u16>(n.value_or(0));
      }
      if (ok)
      {
        p.holds = hs;
        p.holds_valid = true;
        p.holds_until = static_cast<u32>(PD::JsonUInt(get("holds_until"), 0xFFFF).value_or(0));
        p.cd_ahead = static_cast<u32>(PD::JsonUInt(get("cd_ahead"), 0xFFFF).value_or(0));
      }
    }
    if (phase == Phase::Connecting)
      phase = Phase::Connected;
    MaybeDecide();
  }
  // NetThread's receive (GS:4420-4545)
  void OnDatagram(const game::Datagram& d, uint64_t t)
  {
    now = t;
    const u8* b = d.d.data();
    const size_t n = d.d.size();
    if (n == 0 || d.ip != peer_ip || d.port != peer_port)
      return;
    if (b[0] == 'C' && n - 1 <= PD::MAX_CONTROL_SIZE)
      HandleControl(std::string_view(reinterpret_cast<const char*>(b) + 1, n - 1));
    else if (b[0] == 'F')
    {
      ++pieces_in;
      small_pieces_in += n < PD::MAX_DATAGRAM && b[5] + 1 < b[6];  // a full piece shorter than 1200
      if (auto text = reasm.Add((u64(d.ip) << 16) | d.port, b, n))
        HandleControl(*text);
    }
    else if (b[0] == 'G')
    {
      gekko_rx.emplace_back(b + 1, b + n);
      ++gekko_msgs_in;
    }
    else if (b[0] == 'B')
    {
      if (auto msgs = PD::SplitGekkoBundle(b, n))
        for (auto& m : *msgs)
        {
          gekko_rx.push_back(std::move(m));
          ++gekko_msgs_in;
        }
    }
    else if (b[0] == 'P' && n == 9)
    {
      std::vector<u8> q(b, b + n);
      q[0] = 'Q';
      SendRaw(q);
    }
    else if (b[0] == 'Q' && n == 9)
    {
      u64 sent_us;
      std::memcpy(&sent_us, b + 1, 8);
      if (sent_us <= t && (t - sent_us) / 1000.0 <= PD::MAX_RTT_MS)
        if (const auto rtt = p.pongs.Add((t - sent_us) / 1000.0, t / 1000.0))
          p.rtt_ms = p.rtt_ms < 0 ? *rtt : 0.8 * p.rtt_ms + 0.2 * *rtt;
    }
  }
  // NetThread's timers (GS:4661-4702)
  void NetTick()
  {
    if (now - last_state >= 50000)
    {
      last_state = now;
      SendState(true);
      if (phase == Phase::Error && !leave_sent)
        SendLeave(error);
    }
    if (now - last_ping >= (phase == Phase::Running ? 1000000u : 200000u))
    {
      last_ping = now;
      std::vector<u8> ping(9);
      ping[0] = 'P';
      std::memcpy(ping.data() + 1, &now, 8);
      if (!p.left)
        SendRaw(ping);
    }
  }
  // ---- GekkoNet (CreateGekko; GekkoSend / GekkoReceive with GekkoBatch's bundling)
  static void GkSend(GekkoNetAddress*, const char* data, int length)
  {
    UpPeer& u = *g_up;
    ++u.gekko_msgs_out;
    const auto* msg = reinterpret_cast<const u8*>(data);
    if (PD::AppendGekkoBundle(u.bundle, msg, (size_t)length))
      return;
    u.FlushBundle();
    if (PD::AppendGekkoBundle(u.bundle, msg, (size_t)length))
      return;
    std::vector<u8> pkt((size_t)length + 1);
    pkt[0] = 'G';
    std::memcpy(pkt.data() + 1, data, (size_t)length);
    u.SendRaw(pkt);
  }
  static GekkoNetResult** GkReceive(int* length)
  {
    UpPeer& u = *g_up;
    u.rx_ptrs.clear();
    while (!u.gekko_rx.empty())
    {
      const auto& pkt = u.gekko_rx.front();
      auto* r = static_cast<GekkoNetResult*>(std::malloc(sizeof(GekkoNetResult)));
      r->data_len = (unsigned)pkt.size();
      r->data = std::malloc(pkt.size() ? pkt.size() : 1);
      std::memcpy(r->data, pkt.data(), pkt.size());
      r->addr.data = std::malloc(2);
      const char a[2] = {'p', (char)('0' + u.peer_slot)};
      std::memcpy(r->addr.data, a, 2);
      r->addr.size = 2;
      u.rx_ptrs.push_back(r);
      u.gekko_rx.pop_front();
    }
    *length = (int)u.rx_ptrs.size();
    return u.rx_ptrs.data();
  }
  static void GkFree(void* x) { std::free(x); }
  void FlushBundle()
  {
    if (bundle.empty())
      return;
    const auto msgs = PD::SplitGekkoBundle(bundle.data(), bundle.size());
    if (msgs && msgs->size() == 1)
    {
      std::vector<u8> pkt((*msgs)[0].size() + 1);
      pkt[0] = 'G';
      std::memcpy(pkt.data() + 1, (*msgs)[0].data(), (*msgs)[0].size());
      SendRaw(pkt);
    }
    else
    {
      SendRaw(bundle);
    }
    bundle.clear();
  }
  void CreateGekko()
  {
    CHECK(gekko_create(&gk, GekkoGameSession));
    GekkoConfig cfg{};
    cfg.num_players = 2;
    cfg.max_spectators = 0;
    cfg.input_prediction_window = 7;
    cfg.input_size = 0x40;
    cfg.state_size = sizeof(uint32_t);
    cfg.limited_saving = false;
    cfg.desync_detection = true;
    gekko_start(gk, &cfg);
    static GekkoNetAdapter adapter{GkSend, GkReceive, GkFree};
    gekko_net_adapter_set(gk, &adapter);
    static char addr0[2] = {'p', '0'}, addr1[2] = {'p', '1'};
    for (int port = 0; port < 2; ++port)
    {
      if (port == local_slot)
        gekko_add_actor(gk, GekkoLocalPlayer, nullptr);
      else
      {
        GekkoNetAddress a{port == 0 ? addr0 : addr1, 2};
        gekko_add_actor(gk, GekkoRemotePlayer, &a);
      }
    }
    gekko_set_local_delay(gk, local_slot, 2);
    gekko_set_disconnect_timeout(gk, 7191);
  }
  // gekko_update_session until it has started, then the network poll (GS:8158-8184, 12703-12730)
  void PumpGekko()
  {
    if (!gk)
      return;
    if (gekko_started)
    {
      gekko_network_poll(gk);
    }
    else
    {
      int n = 0;
      gekko_update_session(gk, &n);
      GekkoSessionEvent** se = gekko_session_events(gk, &n);
      for (int i = 0; i < n; ++i)
        if (se[i]->type == GekkoSessionStarted)
        {
          gekko_started = true;
          Log("GekkoNet session started");
        }
    }
    FlushBundle();
  }
  void DestroyGekko()
  {
    if (gk)
      gekko_destroy(&gk);
    gk = nullptr;
    gekko_started = false;
  }
  // ---- EndRunning GS:5566-5837 (the resets)
  void EndRunning(const std::string& reason)
  {
    Log("session ended (" + reason + ")");
    if (reason == "game set")
    {
      // GS:5704-5710
      Fix();
      const GameResult r = ReadGameResult(sys);
      last_winner = r.winner;
      last_pickers = r.pickers;
      Log("game " + std::to_string(r.game) + " winner " + std::to_string(r.winner));
    }
    DestroyGekko();
    const bool seen = p.seen && !p.left;
    p.at_s = p.applied = p.at_start = p.go = false;
    p.sync = {};
    p.task_order_valid = false;
    p.match_ports = 0;
    p.hold_valid = p.holds_valid = false;
    p.hold_after = false;
    p.holds_until = 0;
    p.cd_ok = false;
    p.cd_ahead = 0;
    phase = seen && !peer_left ? Phase::Connected : Phase::Ended;
    at_s = applied = at_start = go = false;
    holds_valid = false;
    holds_until = 0;
    did_frame0 = false;
    sync = {};
    has_start_at = has_countdown_at = false;
    ++match_index;
    await_scene_exit = true;
    match_ports = 0;
  }
  void Fail(const std::string& why)
  {
    error = why;
    Log(why);
    EndRunning(why);
    phase = Phase::Error;
  }
  // ---- ApplyMatchStart GS:11682-11797: 0 done, 1 wait, -1 error
  int ApplyMatchStart()
  {
    const Guest gg = G();
    if (!IsHostHere())
    {
      if (!(p.init_match == static_cast<s64>(match_index) && !p.init_block.empty()))
      {
        if (!waiting)
        {
          waiting = true;
          wait_since = now;
        }
        if (now - wait_since > 60000000)
        {
          error = "the host's match setup never arrived";
          phase = Phase::Error;
          return -1;
        }
        return 1;
      }
    }
    waiting = false;
    Fix();
    if (IsHostHere())
    {
      PinSubstage(sys, false, "at the match start");
      init_block = InitBlock(gg);
      init_match = match_index;
    }
    else
    {
      const auto mine = InitBlock(gg);
      const auto mm = ModeMeleeAddr(gg);
      bool rejected = false;
      const auto merged = PD::MergeInitBlock(mine, p.init_block, &rejected);
      if (mm && merged != mine)
        sys.GetMemory().CopyToEmu(*mm + INIT_BLOCK_OFFSET, merged.data(), merged.size());
      PinSubstage(sys, false, "at the match start");
    }
    PinScreenSetting(sys);
    const auto seeds = MatchSeeds(session_seed, match_index);
    WriteU32(sys, Gprb::Addr::MTRAND_DEFAULT_SEED, seeds[0]);
    WriteU32(sys, Gprb::Addr::MTRAND_OTHER_SEED, seeds[1]);
    WriteU32(sys, Gprb::Addr::LIBC_RAND_NEXT, seeds[2]);
    WriteU32(sys, Gprb::Addr::OBJECT_SERIAL_COUNTER, SERIAL_COUNTER_START);
    MoveTaskIdsOutOf(sys, SERIAL_COUNTER_START, "at the match start");
    did_frame0 = true;
    Log("match " + std::to_string(match_index) + " seeded");
    return 0;
  }
  // ---- OnLoopTop's network part (GS:12521-13110): BO_RUN or BO_WAIT
  int LoopTop()
  {
    const Guest gg = G();
    NetTick();
    if (peer_left && (phase == Phase::Countdown || phase == Phase::Running))
    {
      EndRunning(peer_left_reason);
      phase = Phase::Ended;
      error = peer_left_reason;
      return BO_RUN;
    }
    if (phase == Phase::Running)
    {
      // S4: GekkoNet's frames as ProcessGekkoUpdate runs them (rollback, prediction 7), our pretend
      // game's state being its FrameChecksum; a pass with no new frame waits (Dolphin would stall)
      gekko_network_poll(gk);
      uint8_t pad[0x40] = {};
      gekko_add_local_input(gk, local_slot, pad);
      int n = 0;
      GekkoGameEvent** ev = gekko_update_session(gk, &n);
      bool advanced = false;
      const BoMem m = MemOf(*g.img);
      for (int i = 0; i < n; ++i)
      {
        if (ev[i]->type == GekkoAdvanceEvent)
        {
          advanced |= !ev[i]->data.adv.rolling_back;
          played += !ev[i]->data.adv.rolling_back;
          ++run_frames;
        }
        else if (ev[i]->type == GekkoSaveEvent)
        {
          const uint32_t c = bo_frame_checksum(&m, nullptr);
          *ev[i]->data.save.checksum = c;
          *ev[i]->data.save.state_len = sizeof(c);
          std::memcpy(ev[i]->data.save.state, &c, sizeof(c));
        }
      }
      GekkoSessionEvent** se = gekko_session_events(gk, &n);
      for (int i = 0; i < n; ++i)
        if (se[i]->type == GekkoDesyncDetected)
          ++desyncs;
      FlushBundle();
      if (end_after && played >= end_after)
      {
        // S4 lobby: the game set (the pretend game has no rules), back to the CSS
        played = 0;
        EndRunning("game set");
        g.SetScene(game::Game::MENU);
        g.fc = 0;
        g.Counters();
        want_match = false;  // (until the test's CSS has the next game's setup)
        return BO_RUN;
      }
      return advanced ? BO_RUN : BO_WAIT;
    }
    if (phase == Phase::Countdown || phase == Phase::StartBarrier)
    {
      if (!IsSceneMelee(gg))
      {
        EndRunning("left the match scene during the countdown");
        return BO_RUN;
      }
      const u32 fc = gg.U32(Gprb::Addr::GAME_FRAME + 4).value_or(0);
      Fix();
      const auto slots = CountdownSlots(fc + 1);
      if (countdown_pads.empty())
        countdown_pads.assign(slots.begin(), slots.end());
      if (phase == Phase::Countdown)
        PumpGekko();
      if (phase == Phase::Countdown && fc + 1 < 120)
        return BO_RUN;
      if (phase == Phase::Countdown)
      {
        at_start = true;
        barrier_since = now;
        phase = Phase::StartBarrier;
        SendState();
        Log("at the start barrier");
      }
      PumpGekko();
      const bool all_at_start = p.left || p.at_start;
      const double rtt = p.left ? 0 : std::clamp(p.rtt_ms, 0.0, PD::MAX_RTT_MS);
      const bool h = IsHostHere();
      if (h && !go && all_at_start && gekko_started)
      {
        go = true;
        SendState();
        start_at = now + static_cast<uint64_t>(rtt * 500.0);
        has_start_at = true;
      }
      const bool start = h ? (go && has_start_at && now >= start_at) : (HostPeerKnown() && p.go && gekko_started);
      if (start)
      {
        phase = Phase::Running;
        Log("start barrier passed");
        return BO_RUN;
      }
      if (peer_left)
      {
        EndRunning(peer_left_reason);
        phase = Phase::Ended;
        return BO_RUN;
      }
      if (now - barrier_since > 60000000)
      {
        Fail("start barrier timed out");
        return BO_RUN;
      }
      return BO_WAIT;
    }
    if (phase == Phase::Connected || phase == Phase::Connecting)
    {
      const bool melee_pending = !IsSceneMelee(gg) && IsNextSceneMelee(gg) && !await_scene_exit;
      if (!IsSceneMelee(gg) && !melee_pending)
      {
        did_frame0 = false;
        await_scene_exit = false;
        return BO_RUN;
      }
      if (await_scene_exit)
        return BO_RUN;
      if (!did_frame0 && phase == Phase::Connected && (IsHostHere() || have_seed))
      {
        const int r = ApplyMatchStart();
        if (r < 0)
          return BO_RUN;
        if (r > 0)
          return BO_WAIT;
      }
      if (melee_pending)
        return BO_RUN;
      u32 fc;
      if (phase != Phase::Connected || !IsSimStart(gg, &fc))
        return BO_RUN;
      // the barrier's entry (GS:12850-12940)
      setup_hash = HashSetupKey(SetupKey(gg), 120, 2);
      setup_key = SetupKey(gg);
      task_order = TaskOrderNames(gg);
      match_ports = 0x3;
      if (IsHostHere())
        sync = ReadSyncBlock(sys);
      {
        // SampleHold of the newest raw pads (here: the game's own pad slots)
        const u8* raw = g.img->Find(game::PADS, 8 * 0x40);
        std::memcpy(g_test_raw_pads.data(), raw, 8 * 0x40);
        g_test_local_pad = local_slot;
        hold = SampleHold();
      }
      holds_valid = false;
      holds_until = 0;
      at_s = true;
      applied = IsHostHere();
      barrier_host = IsHostHere() ? local_slot : peer_slot;
      barrier_since = now;
      phase = Phase::Barrier;
      if (on_barrier)
        on_barrier(*this);
      SendState();
      Log("at the barrier");
    }
    if (phase != Phase::Barrier)
      return BO_RUN;
    // the barrier's pass (GS:12946-13110)
    std::string differs;
    bool all_applied = true;
    if (!p.left)
    {
      if (p.at_s && p.setup_hash != 0 && setup_hash != 0 && p.setup_hash != setup_hash)
        differs = "match setup differs";
      all_applied = p.at_s && p.applied;
    }
    if (differs.empty() && (IsHostHere() ? local_slot : peer_slot) != barrier_host)
      differs = "the host left before the match started";
    if (differs.empty() && HostPeerKnown() && !applied && p.at_s && p.sync.valid && p.match_ports != match_ports)
      differs = "the match's ports differ";
    if (!differs.empty())
    {
      Fail(differs);
      return BO_RUN;
    }
    if (IsHostHere() && !holds_valid)
    {
      const bool all_holds = p.left || (p.at_s && p.hold_valid);
      const bool all_after = p.left || p.hold_after;
      std::array<u16, 4> hs{};
      hs[local_slot] = hold;
      if (!p.left)
        hs[peer_slot] = p.hold;
      if (all_holds)
      {
        for (int port = 0; port < 4; ++port)
          holds[port] = (match_ports >> port) & 1 ? hs[port] & HOLD_MASK : 0;
        holds_valid = true;
        holds_until = all_after ? HOLDS_AFTER_UNTIL : 0;
        // CountdownInputStart(all_cd && all_after ? ...): our peer sends no "cdl", so it stays off
        CHECK(!p.cd_ok);
        SendState();
      }
    }
    if (HostPeerKnown() && !applied && p.at_s && p.sync.valid && p.holds_valid && p.task_order_valid)
    {
      holds = p.holds;
      for (u16& x : holds)
        x &= HOLD_MASK;
      holds_valid = true;
      holds_until = std::min(p.holds_until, HOLDS_AFTER_MAX);
      WriteSyncBlock(sys, p.sync);
      relinked = ApplyTaskOrder(sys, p.task_order);
      Log("joiner applied the host's sync block (relinked " + std::to_string(relinked) + ")");
      applied = true;
      SendState();
      const double rtt = p.left ? 0 : std::clamp(p.rtt_ms, 0.0, PD::MAX_RTT_MS);
      countdown_at = now + static_cast<uint64_t>(rtt * 500.0);
      has_countdown_at = true;
    }
    if (peer_left)
    {
      EndRunning(peer_left_reason);
      phase = Phase::Ended;
      return BO_RUN;
    }
    const bool proceed = IsHostHere() ? all_applied : (applied && all_applied && has_countdown_at && now >= countdown_at);
    if (proceed)
    {
      phase = Phase::Countdown;
      CreateGekko();
      Log("barrier passed");
      return BO_WAIT;
    }
    if (now - barrier_since > 60000000)
    {
      Fail("barrier timed out");
      return BO_RUN;
    }
    return BO_WAIT;
  }
  // OnStageCreate GS:13159-13216
  int StageCreate()
  {
    if (IsWaitingRoom(G()))
      return BO_RUN;
    if (phase != Phase::Connected || await_scene_exit || !(IsHostHere() || have_seed))
      return BO_RUN;
    if (!did_frame0)
      return ApplyMatchStart() > 0 ? BO_WAIT : BO_RUN;
    const auto seeds = MatchSeeds(session_seed, match_index);
    WriteU32(sys, Gprb::Addr::MTRAND_DEFAULT_SEED, seeds[0]);
    WriteU32(sys, Gprb::Addr::MTRAND_OTHER_SEED, seeds[1]);
    WriteU32(sys, Gprb::Addr::LIBC_RAND_NEXT, seeds[2]);
    Fix();
    PinSubstage(sys, false, "at the stage's construction");
    return BO_RUN;
  }
  // The game: one loop-top pass, as game::Side::Step
  int Step(uint64_t t)
  {
    now = t;
    g_up = this;
    if (in_stage)
    {
      if (StageCreate() == BO_WAIT)
        return BO_WAIT;
      in_stage = false;
      return BO_RUN;
    }
    if (LoopTop() == BO_WAIT)
      return BO_WAIT;
    switch (g.scene)
    {
    case game::Game::MENU:
      if (want_match && --menu_left <= 0)
        g.SetScene(game::Game::PENDING);
      break;
    case game::Game::PENDING:
      g.SetScene(game::Game::MELEE);
      g.fc = 0;
      g.Counters();
      if (StageCreate() == BO_WAIT)
        in_stage = true;
      break;
    case game::Game::MELEE:
      ++g.fc;
      ++g.pc;
      g.Counters();
      break;
    }
    if (on_frame)
      on_frame(*this);
    return BO_RUN;
  }
  void Dump() const
  {
    for (const auto& l : log)
      std::printf("    %s\n", l.c_str());
  }
};

// Ours (a game::Side) against an UpPeer, in real time: `ours_host` picks the roles.
inline void Run(bool ours_host)
{
  const int before = g_failures;
  constexpr uint32_t OURS_IP = 0x0A000011, UP_IP = 0x0A000022;
  constexpr uint16_t OURS_PORT = 2626, UP_PORT = 2727;
  constexpr uint32_t SEED = 0x5EED5EED;
  g_t0 = Clock::now();
  game::Net net;
  net.loss_pct = 3;
  net.delay_us = 12000;
  net.jitter_us = 6000;
  net.r = Rng(ours_host ? 5 : 6);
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
  up->local_slot = ours_host ? 1 : 0;
  up->peer_slot = 1 - up->local_slot;
  up->session_seed = up->host ? SEED : 0;
  up->have_seed = up->host;
  // the same tasks in another order and place; the host's stage variant 5
  ours.g.Build(ours_host ? 41 : 42, ours_host ? 0 : 1);
  up->g.Build(ours_host ? 42 : 41, ours_host ? 1 : 0);
  (ours_host ? ours.g : up->g).img->At(game::MM + 8 + 0x14)[0] = 5;
  ours.g.Hold(ours_host ? 0 : 1, 0x0020);
  up->g.Hold(up->local_slot, 0x0108);
  ours.menu_frames = ours.menu_left = 30;
  up->menu_left = 50;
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
  c.local_pad = (uint8_t)(ours_host ? 0 : 1);
  ours.run_frames = 1000000;  // keeps running
  CHECK(ours.Init(c, NowUs()) == 0);
  up->now = up->next = NowUs();

  std::unique_ptr<TestImage> before_apply, up_before;
  bool compared = false;
  std::string diff;
  int our_relink = -100;
  up->on_barrier = [&](UpPeer& u) {
    if (!u.host)
    {
      up_before = std::make_unique<TestImage>();
      up_before->CopyFrom(*u.g.img);
    }
  };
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
    {
      const bool was_barrier = ours.s->phase == BO_PH_BARRIER;
      const bool was_applied = ours.s->applied;
      // our joiner's memory just before it applies the host's values (taken as it enters the
      // barrier: no frame runs in between)
      ours.next = t + (ours.Step(t) == BO_WAIT ? game::WAIT_STEP_US : game::FRAME_US);
      if (!ours_host && !was_barrier && ours.s->phase == BO_PH_BARRIER && !ours.s->applied)
      {
        before_apply = std::make_unique<TestImage>();
        before_apply->CopyFrom(*ours.g.img);
      }
      if (!ours_host && !was_applied && ours.s->applied && before_apply && !compared)
      {
        // upstream WriteSyncBlock + ApplyTaskOrder on the same memory, with the host's values
        Memory::MemoryManager m2(before_apply.get());
        Core::System s2(m2);
        WriteSyncBlock(s2, up->sync);
        our_relink = ApplyTaskOrder(s2, up->task_order);
        diff = ours.g.img->Diff(*before_apply);
        compared = true;
      }
    }
    if (t >= up->next)
      up->next = t + (up->Step(t) == BO_WAIT ? game::WAIT_STEP_US : game::FRAME_US);
    if (ours.s->phase == BO_PH_RUNNING && up->phase == Phase::Running && ours.g.fc > 130 && up->g.fc > 130)
      break;
    std::this_thread::yield();
  }
  const bool running = ours.s->phase == BO_PH_RUNNING && up->phase == Phase::Running;
  CHECKF(running, "%s: ours %d, upstream %d", ours_host ? "host" : "joiner", ours.s->phase, (int)up->phase);
  CHECK(up->gekko_started && ours.s->run.link.connected);
  // S4: the running match's first frames ran on both, our checksums equal upstream GekkoNet's
  CHECKF(up->desyncs == 0 && ours.s->run.state == BO_LS_OK, "desyncs: upstream %d, ours state %d", up->desyncs,
         ours.s->run.state);
  // the same setup hash (upstream SetupKey/HashSetupKey on its memory, ours on ours)
  CHECKF(ours.s->setup_hash != 0 && ours.s->setup_hash == up->setup_hash, "%016llx %016llx",
         (unsigned long long)ours.s->setup_hash, (unsigned long long)up->setup_hash);
  // the same seeds and task order
  const auto seeds = MatchSeeds(SEED, 0);
  const auto orng = ours.g.Rngs(), urng = up->g.Rngs();
  CHECK(orng[0] == seeds[0] && orng[1] == seeds[1] && orng[2] == seeds[2] && urng == orng);
  {
    Memory::MemoryManager mo(ours.g.img.get()), mu(up->g.img.get());
    CHECK(TaskOrderNames(Guest(mo)) == TaskOrderNames(Guest(mu)));
  }
  // the countdown pads: upstream CountdownSlots on its side, ours on ours
  CHECK(!up->countdown_pads.empty() && up->countdown_pads == ours.countdown_pads);
  // pieces: we leave "sp" out, so upstream sent us 1200-byte pieces; it asks for 548 and got them
  CHECK(!std::strstr(up->state_sent.c_str(), "\"sp\":0") && up->p.small_pieces == false);
  if (!ours_host)
  {
    CHECKF(compared && diff.empty(), "our joiner's memory after the apply differs from upstream's at %s",
           diff.c_str());
    CHECK(our_relink > 0 && our_relink == ours.s->relink_result);
    CHECK(ours.g.img->At(game::MM + 8 + 0x14)[0] == 5);
    std::printf("   ours as joiner vs upstream host + GekkoNet: both running past frame 120; setup %016llx on "
                "both; our apply byte-identical to upstream WriteSyncBlock+ApplyTaskOrder on the same memory (%d "
                "lists relinked); GekkoNet started (%d messages in, %d out); %d datagrams, %d lost\n",
                (unsigned long long)ours.s->setup_hash, our_relink, up->gekko_msgs_in, up->gekko_msgs_out, net.sent,
                net.lost);
  }
  else
  {
    // the upstream joiner read our barrier message (SyncBlockFromJson, TaskListsFromJson) and
    // relinked its lists to our order; our joiner code on its memory before that does the same
    CHECK(up->relinked > 0);
    CHECK(up->g.img->At(game::MM + 8 + 0x14)[0] == 5);
    CHECK(up->small_pieces_in > 0);  // it said "sp": our host sent it 548-byte pieces
    bool same_ours = false;
    CHECK(up_before != nullptr);
    if (up_before)
    {
      auto img = std::make_unique<TestImage>();
      img->CopyFrom(*up_before);
      BoMem m = MemOf(*img);
      std::vector<uint32_t> scratch(BO_START_SCRATCH_WII);
      uint32_t counter = 0;
      bo_write_sync(&m, &ours.s->sync, scratch.data(), (uint32_t)scratch.size(), &counter);
      const int r = bo_apply_task_order(&m, &ours.s->task_order, scratch.data(), (uint32_t)scratch.size());
      // everything but g_GameFrame's two counters (the upstream joiner's frames ran since)
      auto now_img = std::make_unique<TestImage>();
      now_img->CopyFrom(*up->g.img);
      for (uint32_t a : {game::GAME_FRAME + 4, game::GAME_FRAME + 0x14})
      {
        img->Be32(a, 0);
        now_img->Be32(a, 0);
      }
      same_ours = r == up->relinked && img->Diff(*now_img).empty();
      CHECKF(same_ours, "relinked %d vs %d; differs at %s", r, up->relinked, img->Diff(*now_img).c_str());
    }
    std::printf("   ours as host vs upstream joiner + GekkoNet: both running past frame 120; setup %016llx on both; "
                "upstream parsed our barrier message and relinked %d lists; our joiner code on its memory gives "
                "the same bytes: %s; GekkoNet started (%d messages in, %d out); %d datagrams, %d lost\n",
                (unsigned long long)ours.s->setup_hash, up->relinked, same_ours ? "yes" : "no", up->gekko_msgs_in,
                up->gekko_msgs_out, net.sent, net.lost);
  }
  if (g_failures != before)
  {
    ours.Dump();
    up->Dump();
  }
  up->DestroyGekko();
}
}  // namespace uppeer

void test_upstream_peer()
{
  uppeer::Run(false);
  uppeer::Run(true);
}
