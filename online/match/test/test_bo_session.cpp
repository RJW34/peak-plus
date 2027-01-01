// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S3 step 2: bo_session, two of ours (a host and a joiner) over the pretend network, each on its
// own pretend game (test_game.h) whose task lists are in another order (another menu history),
// whose init block has another stage variant and whose start points are another permutation.
//   (a) they reach the running match twice (match 0 and 1) under loss, reordering, delay and
//       duplication, and agree on the seeds, the setup hash, the sync block, the task order and
//       the countdown pads;
//   (c) every timeout and mismatch path ends in the error upstream gives it, at the time upstream
//       gives it, with the leave (3 copies) where upstream sends one.
// All on a virtual clock (microseconds), so a 60 s timeout costs no real time.
#include <cinttypes>
#include <cstring>
#include <map>

#include "test_game.h"

using namespace game;

namespace
{
constexpr uint32_t HOST_IP = 0x0A000001, JOINER_IP = 0x0A000002;
constexpr uint16_t HOST_PORT = 2626, JOINER_PORT = 2627, JOINER_NAT_PORT = 40001;
constexpr uint32_t SEED = 0xC0FFEE11;
constexpr uint64_t T0 = 1000000000ull;  // the virtual clock's start
constexpr uint64_t S = 1000000;

struct Pair
{
  Net net;
  Side h, j;
  Side* sides[2] = {&h, &j};
  uint64_t t = T0;
  BoSessionConfig hc{}, jc{};

  explicit Pair(bool host_knows_joiner = false)
  {
    h.who = "host";
    j.who = "joiner";
    h.me = 0;
    j.me = 1;
    h.net = j.net = &net;
    h.ip = HOST_IP;
    h.port = h.seen_port = HOST_PORT;
    j.ip = JOINER_IP;
    j.port = JOINER_PORT;
    j.seen_port = JOINER_NAT_PORT;  // the host sees the joiner's NAT's port
    h.peer_ip = JOINER_IP;
    h.peer_seen_port = JOINER_NAT_PORT;
    j.peer_ip = HOST_IP;
    j.peer_seen_port = HOST_PORT;
    h.g.Build(11, 0);
    j.g.Build(22, 1);
    h.g.img->At(MM + 8 + 0x14)[0] = 3;  // the host's stage variant: the joiner takes it
    h.g.Hold(0, 0x0040);
    j.g.Hold(1, 0x0110);
    h.menu_frames = h.menu_left = 40;
    j.menu_frames = j.menu_left = 55;
    hc.host = 1;
    if (host_knows_joiner)
    {
      hc.peer_ip = JOINER_IP;
      hc.peer_port = JOINER_NAT_PORT;
    }
    hc.name = "WiiHost";
    hc.game_id = "RSBE01";
    hc.session_seed = SEED;
    hc.control_id = 1000;
    hc.gekko_magic = 0x1111;
    hc.input_delay = 2;
    hc.local_pad = 0;
    jc = hc;
    jc.host = 0;
    jc.peer_ip = HOST_IP;
    jc.peer_port = HOST_PORT;
    jc.name = "WiiJoiner";
    jc.session_seed = 0;
    jc.control_id = 7000;
    jc.gekko_magic = 0x2222;
    jc.local_pad = 1;
  }
  void Start()
  {
    CHECK(h.Init(hc, t) == 0);
    CHECK(j.Init(jc, t) == 0);
  }
  void Run(uint64_t until, const std::function<bool()>& stop = [] { return false; })
  {
    RunPair(net, sides, t, until, stop);
  }
  // A datagram as if from the other side's address, straight into `to`.
  void Inject(Side& to, const std::string& text)
  {
    Datagram d{t, &to == &h ? JOINER_IP : HOST_IP, &to == &h ? JOINER_NAT_PORT : HOST_PORT, {}};
    d.d.push_back('C');
    d.d.insert(d.d.end(), text.begin(), text.end());
    to.Recv(d, t);
  }
  void DumpOnFail(int before)
  {
    if (g_failures != before)
    {
      h.Dump();
      j.Dump();
    }
  }
};

std::string Leave(uint8_t slot, const char* why)
{
  char buf[512];
  const uint32_t n = bo_write_leave(slot, why, 0, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string Hex16(uint64_t v)
{
  char b[32];
  std::snprintf(b, sizeof(b), "%016" PRIx64, v);
  return b;
}

// Every leave a side sent carries `why`.
bool LeavesSay(const Side& sd, const std::string& why)
{
  for (const auto& l : sd.leave_texts)
    if (l.find("\"why\":\"" + why + "\"") == std::string::npos)
      return false;
  return true;
}

// ---------------------------------------------------------------- (a)

struct NetCase
{
  const char* name;
  int loss, dup;
  uint32_t delay_us, jitter_us;
  bool host_knows;
};

void CheckAgree(Pair& p, uint32_t match, int& checked)
{
  Side& h = p.h;
  Side& j = p.j;
  CHECKF(h.s->match_index == match && j.s->match_index == match, "match %u: %u %u", match, h.s->match_index,
         j.s->match_index);
  CHECKF(h.s->setup_hash != 0 && h.s->setup_hash == j.s->setup_hash, "setup %016" PRIx64 " %016" PRIx64,
         h.s->setup_hash, j.s->setup_hash);
  uint32_t seeds[3];
  bo_match_seeds(SEED, match, seeds);
  const auto hr = h.g.Rngs(), jr = j.g.Rngs();
  CHECKF(hr[0] == seeds[0] && hr[1] == seeds[1] && hr[2] == seeds[2], "host rng %08x %08x %08x", hr[0], hr[1], hr[2]);
  CHECKF(jr == hr, "joiner rng %08x %08x %08x", jr[0], jr[1], jr[2]);
  BoMem hm = MemOf(*h.g.img), jm = MemOf(*j.g.img);
  BoSync hs, js;
  bo_read_sync(&hm, &hs);
  bo_read_sync(&jm, &js);
  CHECK(hs.app == js.app && hs.serial == js.serial && hs.has_start_pos && js.has_start_pos &&
        std::memcmp(hs.start_pos, js.start_pos, sizeof(hs.start_pos)) == 0);
  // the host's sync block as sent equals what the joiner's memory now holds
  CHECK(std::memcmp(h.s->sync.rng, js.rng, sizeof(js.rng)) == 0 && h.s->sync.serial == js.serial &&
        h.s->sync.app == js.app);
  auto ho = std::make_unique<BoTaskOrder>(), jo = std::make_unique<BoTaskOrder>();
  CHECK(bo_task_order_names(&hm, ho.get()) == 0 && bo_task_order_names(&jm, jo.get()) == 0);
  CHECKF(ho->lists == 71 && ho->len == jo->len && std::memcmp(ho->counts, jo->counts, sizeof(ho->counts)) == 0 &&
             std::memcmp(ho->names, jo->names, ho->len) == 0,
         "task orders differ after the relink (%d)", j.s->relink_result);
  CHECKF(j.s->relink_result > 0, "the joiner relinked %d lists", j.s->relink_result);
  CHECKF(j.g.img->At(MM + 8 + 0x14)[0] == 3, "joiner's stage variant %u", j.g.img->At(MM + 8 + 0x14)[0]);
  uint16_t holds[4] = {0x0040, 0x0110, 0, 0};
  uint8_t want[4 * BO_PAD_SIZE];
  bo_countdown_slots(0x3, 1, holds, want);
  CHECK(h.countdown_pads.size() == sizeof(want) && std::memcmp(h.countdown_pads.data(), want, sizeof(want)) == 0);
  CHECK(j.countdown_pads == h.countdown_pads);
  CHECK(h.leaves == 0 && j.leaves == 0 && h.misdirected == 0 && j.misdirected == 0);
  ++checked;
}

void Agreement(const NetCase& nc, int& total_runs)
{
  const int before = g_failures;
  Pair p(nc.host_knows);
  p.net.loss_pct = nc.loss;
  p.net.dup_pct = nc.dup;
  p.net.delay_us = nc.delay_us;
  p.net.jitter_us = nc.jitter_us;
  p.net.r = Rng(nc.loss * 31 + nc.jitter_us);
  p.h.io_wait_left = 3;  // the host's last countdown frame waits for a load 3 passes
  p.Start();
  int checked = 0;
  uint64_t barrier_ms[2] = {}, start_ms[2] = {};
  bool reshuffled = false;
  p.Run(T0 + 600 * S, [&] {
    if (p.h.s->phase == BO_PH_RUNNING && p.j.s->phase == BO_PH_RUNNING && checked == (int)p.h.s->match_index)
    {
      const uint32_t m = p.h.s->match_index;
      CheckAgree(p, m, checked);
      if (m < 2)
      {
        barrier_ms[m] = (std::max(p.h.phase_at[BO_PH_COUNTDOWN], p.j.phase_at[BO_PH_COUNTDOWN]) -
                         std::min(p.h.phase_at[BO_PH_BARRIER], p.j.phase_at[BO_PH_BARRIER])) / 1000;
        start_ms[m] = (std::max(p.h.phase_at[BO_PH_RUNNING], p.j.phase_at[BO_PH_RUNNING]) -
                       std::min(p.h.phase_at[BO_PH_START_BARRIER], p.j.phase_at[BO_PH_START_BARRIER])) / 1000;
      }
      for (Side* sd : p.sides)  // the next match's times
        for (int ph : {BO_PH_BARRIER, BO_PH_COUNTDOWN, BO_PH_START_BARRIER, BO_PH_RUNNING})
          sd->phase_at[ph] = 0;
    }
    // another menu path on the joiner before the second match
    if (!reshuffled && p.j.runs == 1 && p.j.g.scene == Game::MENU)
    {
      p.j.g.Reshuffle(333);
      reshuffled = true;
    }
    return checked == 2;
  });
  CHECKF(checked == 2, "%s: reached the running match %d times (phases %d %d)", nc.name, checked, p.h.s->phase,
         p.j.s->phase);
  CHECK(p.h.io_waits == 3);
  total_runs += checked;
  std::printf("   %-34s both running in match 0 and 1 (%d datagrams, %d lost); barrier %" PRIu64 "/%" PRIu64
              " ms, start barrier %" PRIu64 "/%" PRIu64 " ms; relinked %d lists\n",
              nc.name, p.net.sent, p.net.lost, barrier_ms[0], barrier_ms[1], start_ms[0], start_ms[1],
              p.j.s->relink_result);
  p.DumpOnFail(before);
}

// ---------------------------------------------------------------- (c)

void NeverHeard()
{
  for (int who = 0; who < 2; ++who)
  {
    const int before = g_failures;
    Pair p;
    Side& alone = who == 0 ? p.h : p.j;
    Side& absent = who == 0 ? p.j : p.h;
    absent.active = false;
    p.Start();
    p.Run(T0 + 25 * S);
    const std::string want = who == 0 ? "never heard from P2" : "never heard from P1";
    const uint64_t at = alone.phase_at[BO_PH_ERROR] - T0;
    CHECKF(alone.s->phase == BO_PH_ERROR && alone.s->error == want, "%s: phase %d error '%s'", alone.who,
           alone.s->phase, alone.s->error);
    CHECKF(at > 20 * S && at <= 20 * S + FRAME_US, "%s: after %" PRIu64 " us", alone.who, at);
    // the joiner knows the host's address and leaves at once; the host knows none (nothing to send to)
    if (who == 1)
      CHECKF(alone.leaves == 3 && LeavesSay(alone, want), "%s: %d leaves", alone.who, alone.leaves);
    else
      CHECK(alone.s->leave_sent && alone.leaves == 0);
    std::printf("   never heard (%s): '%s' after %.3f s, leave sent (%d datagrams)\n", alone.who, alone.s->error,
                at / 1e6, alone.leaves);
    p.DumpOnFail(before);
  }
  {
    // a host that knows the joiner's address tells it too
    const int before = g_failures;
    Pair p(true);
    p.j.active = false;
    p.Start();
    p.Run(T0 + 25 * S);
    CHECKF(p.h.s->phase == BO_PH_ERROR && p.h.leaves == 3 && LeavesSay(p.h, "never heard from P2"), "%d", p.h.leaves);
    std::printf("   never heard (host with the joiner's address): 3 leaves\n");
    p.DumpOnFail(before);
  }
}

void Silence()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + 3 * S);
  CHECK(p.h.s->phase == BO_PH_CONNECTED && p.j.s->phase == BO_PH_CONNECTED);
  const uint64_t cut = p.t;
  p.net.drop = [](int, const uint8_t*, size_t) { return true; };
  p.Run(T0 + 20 * S);
  for (Side* sd : p.sides)
  {
    // the last whole message came before the cut (up to a tick and the delay)
    const uint64_t at = sd->phase_at[BO_PH_ENDED] - cut;
    CHECKF(sd->s->phase == BO_PH_ENDED && !std::strcmp(sd->s->error, "peer timed out") && sd->s->disconnected,
           "%s: %d '%s'", sd->who, sd->s->phase, sd->s->error);
    CHECKF(at > 7191000 - 80000 && at <= 7191000 + FRAME_US, "%s: %" PRIu64, sd->who, at);
    CHECK(sd->leaves == 0);
    std::printf("   silence (%s): '%s' %.3f s after the cut (timeout 7.191 s), no leave\n", sd->who, sd->s->error,
                at / 1e6);
  }
  p.DumpOnFail(before);
}

void KeptByDatagrams()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + 3 * S);
  p.net.drop = [](int, const uint8_t* d, size_t) { return d[0] == 'C' || d[0] == 'F'; };
  p.Run(T0 + 40 * S);
  CHECK(p.h.s->phase == BO_PH_CONNECTED && p.j.s->phase == BO_PH_CONNECTED && p.h.s->peer.kept_by_datagrams &&
        p.j.s->peer.kept_by_datagrams);
  p.net.drop = nullptr;
  p.Run(T0 + 42 * S);
  CHECK(p.h.s->phase == BO_PH_CONNECTED && !p.h.s->peer.kept_by_datagrams);
  std::printf("   control messages cut for 37 s, pings still coming: both still connected, then whole again\n");
  p.DumpOnFail(before);
}

void InitNeverArrived()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = false;  // the host stays on its menus
  p.Start();
  p.Run(T0 + 90 * S, [&] { return p.h.s->phase == BO_PH_ENDED; });
  const std::string want = "the host's match setup never arrived";
  CHECKF(p.j.s->phase == BO_PH_ERROR && p.j.s->error == want, "%d '%s'", p.j.s->phase, p.j.s->error);
  CHECKF(p.j.leaves == 3 && LeavesSay(p.j, want), "%d leaves", p.j.leaves);
  CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->error == "peer gave up: " + want, "host: '%s'", p.h.s->error);
  // the wait began at the loop top that saw the scene change pending
  CHECK(!p.j.s->did_frame0 && p.j.g.img->Rd32(RNG[0]) != 0);
  std::printf("   joiner without the host's init block: '%s', 3 leaves; host: '%s'\n", p.j.s->error, p.h.s->error);
  p.DumpOnFail(before);
}

void SetupDiffers()
{
  const int before = g_failures;
  Pair p;
  p.j.g.img->At(MM + 0x98 + 5)[0] = 9;  // P1's costume on the joiner's machine
  p.Start();
  p.Run(T0 + 120 * S, [&] {
    return (p.h.s->phase == BO_PH_ERROR || p.h.s->phase == BO_PH_ENDED) &&
           (p.j.s->phase == BO_PH_ERROR || p.j.s->phase == BO_PH_ENDED);
  });
  p.Run(p.t + S);  // the leaves go at the next 50 ms tick
  const uint64_t hh = p.h.s->setup_hash, jh = p.j.s->setup_hash;
  CHECK(hh && jh && hh != jh);
  int errors = 0;
  for (Side* sd : p.sides)
  {
    const bool host = sd == &p.h;
    const std::string mine = "match setup differs (local " + Hex16(host ? hh : jh) + ", peer " + Hex16(host ? jh : hh) + ")";
    const std::string theirs = "peer gave up: match setup differs (local " + Hex16(host ? jh : hh) + ", peer " +
                               Hex16(host ? hh : jh) + ")";
    if (sd->s->phase == BO_PH_ERROR)
    {
      ++errors;
      CHECKF(sd->s->error == mine, "%s: '%s'", sd->who, sd->s->error);
      // 3 copies, or none when the peer's own leave came first (SendControlCopy skips a peer that left)
      CHECKF(sd->s->leave_sent && LeavesSay(*sd, mine) &&
                 (sd->leaves == 3 || (sd->leaves == 0 && sd->s->peer.left)),
             "%s: %d leaves", sd->who, sd->leaves);
    }
    else
    {
      CHECKF(sd->s->error == theirs, "%s: '%s'", sd->who, sd->s->error);
    }
    CHECK(sd->s->match_index == 1);  // EndRunning ran
    std::printf("   setup differs (%s): '%s' (%d leave datagrams)\n", sd->who, sd->s->error, sd->leaves);
  }
  CHECK(errors >= 1);
  p.DumpOnFail(before);
}

void BarrierTimeout()
{
  const int before = g_failures;
  Pair p;
  p.j.want_match = false;  // the joiner never reaches the barrier
  p.Start();
  p.Run(T0 + 150 * S, [&] { return p.j.s->phase == BO_PH_ENDED; });
  const uint64_t waited = p.h.phase_at[BO_PH_ERROR] - p.h.phase_at[BO_PH_BARRIER];
  CHECKF(p.h.s->phase == BO_PH_ERROR && !std::strcmp(p.h.s->error, "barrier timed out"), "'%s'", p.h.s->error);
  CHECKF(waited > 60 * S && waited <= 60 * S + 2 * WAIT_STEP_US, "%" PRIu64, waited);
  CHECK(p.h.leaves == 3 && LeavesSay(p.h, "barrier timed out"));
  CHECKF(p.j.s->phase == BO_PH_ENDED && !std::strcmp(p.j.s->error, "peer gave up: barrier timed out"), "'%s'",
         p.j.s->error);
  std::printf("   barrier: '%s' after %.3f s, 3 leaves; joiner: '%s'\n", p.h.s->error, waited / 1e6, p.j.s->error);
  p.DumpOnFail(before);
}

void PortsDiffer()
{
  const int before = g_failures;
  Pair p;
  bool poked = false;
  p.Start();
  p.Run(T0 + 120 * S, [&] {
    if (!poked && p.h.s->phase == BO_PH_BARRIER)
    {
      p.h.s->match_ports = 0x1;  // a host whose match has only P1 (its holds and sync go with it)
      poked = true;
    }
    return p.j.s->phase == BO_PH_ERROR && p.h.s->phase == BO_PH_ENDED;
  });
  const std::string want = "the match's ports differ (local 0x3, host 0x1)";
  CHECKF(p.j.s->phase == BO_PH_ERROR && p.j.s->error == want, "'%s'", p.j.s->error);
  CHECKF(p.j.leaves == 3 && LeavesSay(p.j, want), "%d", p.j.leaves);
  CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->error == "peer gave up: " + want, "'%s'", p.h.s->error);
  std::printf("   ports: '%s', 3 leaves; host: '%s'\n", p.j.s->error, p.h.s->error);
  p.DumpOnFail(before);
}

void HostLeftAtBarrier()
{
  const int before = g_failures;
  Pair p;
  p.Start();
  p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_BARRIER; });
  CHECK(p.j.s->phase == BO_PH_BARRIER);
  p.h.active = false;
  p.Inject(p.j, Leave(0, "quit"));
  p.Run(p.t + 2 * S);
  CHECKF(p.j.s->phase == BO_PH_ERROR && !std::strcmp(p.j.s->error, "the host left before the match started"), "'%s'",
         p.j.s->error);
  // the leave goes to nobody: the only peer has left (SendControlCopy skips it)
  CHECK(p.j.s->leave_sent && p.j.leaves == 0);
  std::printf("   host left at the barrier: joiner '%s', leave marked sent (no peer to send it to)\n", p.j.s->error);
  p.DumpOnFail(before);
}

void PeerLeftAtBarrierHost()
{
  const int before = g_failures;
  Pair p;
  p.j.want_match = false;
  p.Start();
  p.Run(T0 + 60 * S, [&] { return p.h.s->phase == BO_PH_BARRIER; });
  p.Inject(p.h, Leave(1, "back to the menu"));
  p.Run(p.t + S);
  CHECKF(p.h.s->phase == BO_PH_ENDED && !std::strcmp(p.h.s->error, "peer gave up: back to the menu") &&
             p.h.s->match_index == 1 && p.h.s->disconnected,
         "'%s' %u", p.h.s->error, p.h.s->match_index);
  CHECK(p.h.leaves == 0);
  std::printf("   joiner left during the host's barrier: host '%s', match ended, no leave\n", p.h.s->error);
  p.DumpOnFail(before);
}

void PeerGaveUpInMenus()
{
  const char* whys[] = {"test reason", ""};
  for (const char* why : whys)
  {
    const int before = g_failures;
    Pair p;
    p.h.want_match = p.j.want_match = false;
    p.Start();
    p.Run(T0 + 2 * S);
    // a stranger's leave counts for nothing
    {
      const std::string t = Leave(1, "not you");
      Datagram d{p.t, 0x0A090909, 5555, {}};
      d.d.push_back('C');
      d.d.insert(d.d.end(), t.begin(), t.end());
      p.h.Recv(d, p.t);
      CHECK(p.h.s->phase == BO_PH_CONNECTED && !p.h.s->peer.left);
    }
    p.Inject(p.h, Leave(1, why));
    p.Run(p.t + S);
    const std::string want = *why ? std::string("peer gave up: ") + why : "peer left";
    CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->error == want && p.h.s->disconnected, "'%s'", p.h.s->error);
    std::printf("   leave in the menus%s: host '%s'\n", *why ? "" : " (no reason)", p.h.s->error);
    p.DumpOnFail(before);
  }
}

// Auto input delay: half the round trip to the nearest frame, 2 at least, 9 at most.
void AutoDelay()
{
  CHECK(bo_auto_delay(-1) == 2);
  CHECK(bo_auto_delay(0) == 2);
  CHECK(bo_auto_delay(45000) == 2);
  CHECK(bo_auto_delay(83000) == 2);   // 2.49 frames one way
  CHECK(bo_auto_delay(84000) == 3);   // 2.52
  CHECK(bo_auto_delay(132000) == 4);
  CHECK(bo_auto_delay(134000) == 4);
  CHECK(bo_auto_delay(5000000) == 9);
  std::printf("   auto delay: 45 ms -> %d, 132 ms -> %d, 5 s -> %d\n", bo_auto_delay(45000), bo_auto_delay(132000),
              bo_auto_delay(5000000));
}

void AutoLead()
{
  auto at = [](int32_t rtt, int want_delay, int want_lead) {
    int d = -9, l = -9;
    bo_auto_lead(rtt, &d, &l);
    CHECKF(d == want_delay && l == want_lead, "rtt %d: delay %d lead %d", rtt, d, l);
  };
  at(-1, 0, 2);
  at(0, 0, 2);
  at(20000, 0, 2);
  at(45000, 0, 2);
  at(60000, 0, 3);
  at(116000, 0, 6);
  at(130000, 1, 6);
  at(200000, 5, 6);
  at(5000000, 9, 6);
  static const int ways[][2] = {{-1, 1}, {20000, 1}, {49999, 1}, {50000, 2}, {89999, 2}, {90000, 3}, {130000, 4}, {200000, 5}, {2000000, 9}};
  for (const auto& w : ways)
    CHECKF(bo_share_delay(w[0]) == w[1], "%d us: delay %d", w[0], bo_share_delay(w[0]));
  int d, l;
  bo_auto_lead(130000, &d, &l);
  std::printf("   auto lead: LAN -> delay 0 lead 2, 130 ms -> delay %d lead %d\n", d, l);
}

// Two Peak+ Wiis: each says "pw" in its state, so neither asks the other for a lead it could not
// run (only a rolling-back Brawl Online Dolphin can): both take the whole ping as input delay, the
// same delay on both, and the match runs.
void WiiVsWii()
{
  const int before = g_failures;
  Pair p;
  p.hc.input_delay = p.jc.input_delay = -1;  // auto, as a Wii plays
  p.net.delay_us = 60000;                    // 120 ms round trip
  p.h.run_frames = p.j.run_frames = 1000000;
  p.Start();
  p.Run(T0 + 60 * S, [&] { return p.h.s->phase == BO_PH_RUNNING && p.j.s->phase == BO_PH_RUNNING && p.j.ran >= 60; });
  CHECK(p.h.s->peer.wii == 1 && p.j.s->peer.wii == 1);
  CHECKF(p.h.s->run.delay == p.j.s->run.delay && p.h.s->run.delay >= 3 && p.h.s->run.delay <= 5,
         "delays %d / %d", p.h.s->run.delay, p.j.s->run.delay);
  CHECKF(p.h.s->run.adv_bias == 0 && p.j.s->run.adv_bias == 0, "leads %d / %d", p.h.s->run.adv_bias,
         p.j.s->run.adv_bias);
  CHECK(p.j.ran >= 60 && p.h.s->error[0] == 0 && p.j.s->error[0] == 0);
  std::printf("   Wii vs Wii, 120 ms: both see \"pw\"; input delay %d on both, no lead; %d frames run\n",
              p.h.s->run.delay, p.j.ran);
  p.DumpOnFail(before);
}

// Our give-up (the Wii's hold for a setup that never comes): we end in Error and report the
// disconnect, and the peer hears why at once.
void WeGiveUpInMenus()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + 2 * S);
  bo_session_give_up(p.j.s.get(), "test give-up");
  CHECKF(p.j.s->phase == BO_PH_ERROR && p.j.s->disconnected && !std::strcmp(p.j.s->error, "test give-up"), "%d '%s'",
         p.j.s->phase, p.j.s->error);
  bo_session_give_up(p.j.s.get(), "again");  // a second give-up changes nothing
  CHECK(!std::strcmp(p.j.s->error, "test give-up"));
  p.Run(p.t + S);
  CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->disconnected && !std::strcmp(p.h.s->error, "peer gave up: test give-up"),
         "%d '%s'", p.h.s->phase, p.h.s->error);
  std::printf("   our give-up in the menus: joiner '%s', host '%s'\n", p.j.s->error, p.h.s->error);
  p.DumpOnFail(before);
}

// A ping that lay here while we loaded gets no answer: Brawl Online would take the load for the link's round trip.
void NoLateAnswer()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + 2 * S);
  static int answers;
  answers = 0;
  p.h.s->env.send = [](void*, uint32_t, uint16_t, const uint8_t* data, uint32_t) { answers += data[0] == BO_DG_PONG; };
  const auto ping = [&](uint64_t after_us) {
    const uint8_t text[BO_PING_SIZE] = {BO_DG_PING, 1, 2, 3, 4, 5, 6, 7, 8};
    const int had = answers;
    bo_session_poll(p.h.s.get(), p.t);
    p.t += after_us;
    p.h.Recv(Datagram{p.t, JOINER_IP, JOINER_NAT_PORT, {text, text + BO_PING_SIZE}}, p.t);
    return answers - had;
  };
  CHECK(ping(1000) == 1);
  CHECK(ping(33000) == 1);
  CHECK(ping(300000) == 0);
  for (int i = 0; i < 5; ++i)
    CHECK(ping(17000) == 0);  // (one that waited behind the first four)
  CHECK(ping(17000) == 1);
  p.DumpOnFail(before);
}

// CLEANUP_CONNECTION in the menus (PPOnline's backend, GS Stop): the joiner stops, the host hears
// the leave at once (no 7.2 s silence timeout). And the lobby view's stages (anyone picks' starters).
void WeStopInMenus()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + 2 * S);
  BoLobby view;
  bo_session_lobby(p.h.s.get(), &view);
  CHECKF(view.num_stages == 15 && view.stages && view.stages[0] == 0x01, "%u stages", view.num_stages);
  bo_session_stop(p.j.s.get());
  CHECKF(p.j.s->phase == BO_PH_ENDED && !std::strcmp(p.j.s->error, "stopped") && p.j.leaves == 3, "%d '%s' %d",
         p.j.s->phase, p.j.s->error, p.j.leaves);
  const uint64_t at = p.t;
  p.Run(p.t + S);
  CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->disconnected && p.h.phase_at[BO_PH_ENDED] - at < 200000, "%d '%s'",
         p.h.s->phase, p.h.s->error);
  std::printf("   stop in the menus: joiner '%s' (3 leaves), host '%s' %.3f s later; lobby view %u stages\n",
              p.j.s->error, p.h.s->error, (p.h.phase_at[BO_PH_ENDED] - at) / 1e6, view.num_stages);
  p.DumpOnFail(before);
}

void StartBarrierTimeout()
{
  const int before = g_failures;
  Pair p;
  p.net.drop = [](int, const uint8_t* d, size_t) { return d[0] == 'G' || d[0] == 'B'; };
  p.Start();
  p.Run(T0 + 200 * S, [&] {
    return (p.h.s->phase == BO_PH_ERROR || p.h.s->phase == BO_PH_ENDED) &&
           (p.j.s->phase == BO_PH_ERROR || p.j.s->phase == BO_PH_ENDED);
  });
  p.Run(p.t + S);
  int timed_out = 0;
  for (Side* sd : p.sides)
  {
    if (sd->s->phase == BO_PH_ERROR)
    {
      ++timed_out;
      const uint64_t waited = sd->phase_at[BO_PH_ERROR] - sd->phase_at[BO_PH_START_BARRIER];
      CHECKF(!std::strcmp(sd->s->error, "start barrier timed out") && waited > 60 * S &&
                 waited <= 60 * S + 2 * WAIT_STEP_US,
             "%s: '%s' %" PRIu64, sd->who, sd->s->error, waited);
      CHECKF(sd->s->leave_sent && LeavesSay(*sd, "start barrier timed out") &&
                 (sd->leaves == 3 || (sd->leaves == 0 && sd->s->peer.left)),
             "%s: %d leaves", sd->who, sd->leaves);
    }
    else
    {
      CHECKF(!std::strcmp(sd->s->error, "peer gave up: start barrier timed out"), "%s: '%s'", sd->who, sd->s->error);
    }
    CHECK(!sd->s->run.link.connected);
    std::printf("   GekkoNet cut (%s): '%s' (%d leave datagrams)\n", sd->who, sd->s->error, sd->leaves);
  }
  CHECK(timed_out >= 1);
  p.DumpOnFail(before);
}

void LeftSceneInCountdown()
{
  const int before = g_failures;
  Pair p;
  p.Start();
  bool left = false;
  p.Run(T0 + 60 * S, [&] {
    if (!left && p.j.s->phase == BO_PH_COUNTDOWN && p.j.g.fc == 50)
    {
      p.j.g.SetScene(Game::MENU);
      p.j.want_match = false;
      left = true;
    }
    return left && p.j.s->phase != BO_PH_COUNTDOWN;
  });
  CHECKF(left && p.j.s->phase == BO_PH_CONNECTED && p.j.s->match_index == 1 &&
             !std::strcmp(p.j.s->end_reason, "left the match scene during the countdown") && !p.j.s->error[0] &&
             !bo_session_pads(p.j.s.get()) && p.j.s->await_scene_exit,
         "%d %u '%s'", p.j.s->phase, p.j.s->match_index, p.j.s->end_reason);
  CHECK(p.j.leaves == 0);
  std::printf("   scene left in the countdown: joiner back to Connected, match %u, no error\n", p.j.s->match_index);
  p.DumpOnFail(before);
}

// The peer's "desync" for this match (GS:3810-3840): the running game ends at the next loop top, no
// winner, still connected, and the lobby says desynced (GameBridge's LOCAL desync byte); one for
// another match changes nothing.
void DesyncEndsGame()
{
  const int before = g_failures;
  Pair p;
  p.h.run_frames = p.j.run_frames = 1000000;
  p.Start();
  p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.ran >= 20; });
  CHECK(p.j.s->phase == BO_PH_RUNNING && p.j.s->match_index == 0);
  char buf[128];
  uint32_t n = bo_write_desync(5, 15, buf, sizeof(buf));  // another match's: ignored
  p.Inject(p.j, std::string(buf, n));
  p.Run(p.t + S / 10);
  CHECKF(p.j.s->phase == BO_PH_RUNNING && !p.j.s->desync_end && !p.j.s->desynced, "%d", p.j.s->phase);
  n = bo_write_desync(0, 15, buf, sizeof(buf));
  p.Inject(p.j, std::string(buf, n));
  CHECK(p.j.s->desync_end == 1);
  p.Run(p.t + S, [&] { return p.j.s->phase != BO_PH_RUNNING; });
  CHECKF(p.j.s->phase == BO_PH_CONNECTED && p.j.s->desynced && !p.j.s->desync_end && p.j.s->match_index == 1 &&
             !std::strcmp(p.j.s->end_reason, "desync") && !p.j.s->error[0] && !bo_session_pads(p.j.s.get()) &&
             p.j.s->last_winner == 0xFF && p.j.leaves == 0,
         "%d desynced %d match %u '%s' '%s' winner %02x", p.j.s->phase, p.j.s->desynced, p.j.s->match_index,
         p.j.s->end_reason, p.j.s->error, p.j.s->last_winner);
  std::printf("   the peer's desync: the joiner's game ended (\"desync\"), connected, match %u, desynced %d\n",
              p.j.s->match_index, p.j.s->desynced);
  p.DumpOnFail(before);
}

// A button held when a match ends is not the next match's first input. (The Wii gives our controller's input in the
// running match only: here in the first of two.)
void LastInputForgotten()
{
  const int before = g_failures;
  Pair p;
  p.h.run_frames = p.j.run_frames = 60;
  int held = 0, seen = 0, wrong = 0;
  for (Side* sd : p.sides)
  {
    sd->on_frame = [&](Side& x) {
      BoSession& s = *x.s;
      if (s.phase != BO_PH_RUNNING)
        return;
      uint8_t pad[BO_PAD_SIZE] = {};
      pad[2] = 2;  // B (A is held in the countdown here)
      if (s.match_index == 0)
        bo_session_set_local_input(&s, pad);
      const uint8_t* pads = bo_session_pads(&s);
      for (int port = 0; pads && port < 2; ++port)
      {
        const bool b = (pads[port * BO_PAD_SIZE + 2] & 2) != 0;
        held += s.match_index == 0 && b;
        wrong += s.match_index == 1 && b;
        seen += s.match_index == 1;
      }
    };
  }
  p.Start();
  p.Run(T0 + 120 * S, [&] { return p.h.s->match_index == 2 && p.j.s->match_index == 2; });
  CHECKF(held > 100 && seen > 200 && wrong == 0, "B held %d times in match 1; match 2: %d of %d", held, wrong, seen);
  p.DumpOnFail(before);
}

// Project+'s "RoA Overtime" (BOOST.GCT, Source/Project+/Timeout.asm): a time-up with more than one
// player ranked first puts 600 frames back on the match timer (stOperatorRuleMelee +0xE0) and no
// game set comes. The session plays on through it, says so in its log, and ends at the game set
// that follows. (Two idle players at 0% loop on it for ever: the two-Dolphin run of 2026-12-20.)
void OvertimeLogged()
{
  const int before = g_failures;
  constexpr uint32_t RULE = 0x805AF800;
  constexpr int32_t TIME_UP = 100, OVERTIME = 600, GAME_SET = 250;
  Pair p;
  p.h.run_frames = p.j.run_frames = 1000000;
  for (Side* sd : p.sides)
  {
    sd->g.img->Be32(MM + 0x20, 3600);           // gmGlobalModeMelee: a time limit
    sd->g.img->Be32(SC_MELEE + 0x54, RULE);      // scMelee's stOperatorRuleMelee
    sd->g.img->Be32(RULE + 0xE0, TIME_UP);       // the timer at the first running frame
    sd->on_frame = [RULE, TIME_UP, OVERTIME, GAME_SET](Side& s) {
      if (s.s->phase != BO_PH_RUNNING)
        return;
      const int32_t f = s.s->run.frame;  // the frame the next pass makes: the same on both
      const int32_t left = f < TIME_UP ? TIME_UP - f : f < TIME_UP + 10 ? 0 : OVERTIME + TIME_UP + 10 - f;
      s.g.img->Be32(RULE + 0xE0, (uint32_t)left);
      s.g.img->At(RULE + 0x74)[0] = f >= GAME_SET ? 1 : 0;
    };
  }
  p.Start();
  p.Run(T0 + 120 * S, [&] { return p.h.runs >= 1 && p.j.runs >= 1 && p.h.s->phase != BO_PH_RUNNING &&
                                    p.j.s->phase != BO_PH_RUNNING; });
  for (Side* sd : p.sides)
  {
    int raised = 0, summary = 0, set_at = -1;
    for (const auto& l : sd->log)
    {
      if (l.find("the match timer went up from 1 to 600 frames at frame 110 (Project+'s overtime") != std::string::npos)
        ++raised;
      if (l.find("the running match: ") != std::string::npos && l.find("; overtime 1 times") != std::string::npos)
        ++summary;
      const auto at = l.find("game set at frame ");
      if (at != std::string::npos)
        set_at = std::atoi(l.c_str() + at + 18);
    }
    CHECKF(raised == 1 && summary == 1 && set_at == GAME_SET - 1 && sd->s->timer_raised == 1 &&
               !std::strcmp(sd->s->end_reason, "game set") && sd->s->phase == BO_PH_CONNECTED && !sd->s->error[0],
           "%s: raised %d summary %d game set at %d, timer raised %u, phase %d '%s' '%s'", sd->who, raised, summary,
           set_at, sd->s->timer_raised, sd->s->phase, sd->s->end_reason, sd->s->error);
  }
  std::printf("   P+'s overtime: the timer went back up once, both played on, logged it and ended at the game set "
              "(frame %d)\n", GAME_SET - 1);
  p.DumpOnFail(before);
}

// The running match's timing lines: the peer's frame
// advantage printed signed (it was printed + 128), how many frames the players saw twice (loop passes
// over 1.5 frames), the waits by length and the peer's input in hand when each frame ran. The joiner
// stops for 300 ms in the middle (an emulator's stall, or a Wii's long frame): the host waits for it
// in one pass and both lose 12-24 frames; a match without a stall loses none. (The pretend game has no
// retrace: a pass that waited is longer by the wait, so "without a stall" allows passes up to 25 ms.)
void TimingLogged()
{
  const int before = g_failures;
  for (const bool stall : {false, true})
  {
    Pair p;
    p.net.delay_us = 2000;  // within the input delay: no waits but the stall's
    p.h.run_frames = p.j.run_frames = 600;
    p.Start();
    if (stall)
    {
      p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.ran >= 200; });
      CHECK(p.j.s->phase == BO_PH_RUNNING);
      p.j.active = false;
      p.Run(p.t + 300000);
      p.j.active = true;
      p.j.next = p.t;
    }
    p.Run(T0 + 120 * S, [&] { return p.h.runs >= 1 && p.j.runs >= 1 && p.h.s->phase != BO_PH_RUNNING &&
                                      p.j.s->phase != BO_PH_RUNNING; });
    for (Side* sd : p.sides)
    {
      const BoSession& b = *sd->s;
      std::string timing, spare, summary;
      for (const auto& l : sd->log)
      {
        if (l.find("bo_session: frames shown twice or more ") != std::string::npos)
          timing = l;
        if (l.find("bo_session: the peer's input when a frame ran: ") != std::string::npos)
          spare = l;
        if (l.find("bo_session: the running match: ") != std::string::npos)
          summary = l;
      }
      const uint32_t spares = b.spare_hist[0] + b.spare_hist[1] + b.spare_hist[2];
      uint32_t waits = 0;
      for (uint32_t w : b.wait_hist)
        waits += w;
      CHECKF(!timing.empty() && !spare.empty() && !summary.empty() && summary.find("+128") == std::string::npos &&
                 spare.find("the peer's frame advantage ") != std::string::npos &&
                 spare.find("..") != std::string::npos && spare.find(", mean ") != std::string::npos,
             "%s: lines missing or old: '%s' '%s' '%s'", sd->who, summary.c_str(), timing.c_str(), spare.c_str());
      CHECKF(b.run.adv_n > 0 && b.run.adv_min >= -10 && b.run.adv_max <= 10, "%s: advantage %d..%d over %u",
             sd->who, b.run.adv_min, b.run.adv_max, b.run.adv_n);
      CHECKF(waits == b.run_waits && spares + 30 >= b.run_frames && spares <= b.run_frames,
             "%s: waits %u (counted %u), spares %u of %u frames", sd->who, waits, b.run_waits, spares, b.run_frames);
      if (!stall)
        CHECKF(b.frames_lost == 0 && b.long_passes == 0 && b.pass_max_ms <= 25 && b.wait_hist[4] == 0,
               "%s without a stall: %u frames lost in %u passes, longest %u ms", sd->who, b.frames_lost, b.long_passes,
               b.pass_max_ms);
      else
        CHECKF(b.frames_lost >= 12 && b.frames_lost <= 24 && b.long_passes >= 1 && b.pass_max_ms >= 200,
               "%s with the stall: %u frames lost in %u passes, longest %u ms", sd->who, b.frames_lost, b.long_passes,
               b.pass_max_ms);
      if (stall && sd == &p.h)
        CHECKF(b.wait_hist[4] >= 1 && b.wait_ms_max >= 250, "host: waits longer than 2 frames %u, longest %u ms",
               b.wait_hist[4], b.wait_ms_max);
      std::printf("   %s, %s: %s\n", stall ? "300 ms stall" : "no stall", sd->who, timing.c_str() + timing.find("frames"));
      std::printf("   %s, %s: %s\n", stall ? "300 ms stall" : "no stall", sd->who, spare.c_str() + spare.find("the peer"));
    }
    p.DumpOnFail(before);
  }
}

// Our state's "behind" (UpdatePeerFollow GS:7425-7443): a machine whose own loop passes miss their
// frame on most of a time sync's 30 frames says so, and a Brawl Online peer then follows its speed
// (PeerBehind) instead of running ahead into deep rollbacks. Waiting for the peer is not our own
// lateness: the host, held by a slow joiner, never says it. A machine at full speed never says it,
// and it is false again once the match ended (GS:5611).
void SaysBehind()
{
  const int before = g_failures;
  for (const bool slow : {false, true})
  {
    Pair p;
    p.net.delay_us = 2000;
    p.h.run_frames = p.j.run_frames = 600;
    if (slow)
      p.j.pass_us = 25000;  // the joiner runs at 40 frames a second
    uint8_t said[2] = {0, 0};
    for (Side* sd : p.sides)
      sd->on_frame = [&said, &p](Side& x) {
        if (x.s->phase == BO_PH_RUNNING && x.s->behind)
          said[&x == &p.j] = 1;
      };
    p.Start();
    p.Run(T0 + 120 * S, [&] { return p.h.runs >= 1 && p.j.runs >= 1 && p.h.s->phase != BO_PH_RUNNING &&
                                      p.j.s->phase != BO_PH_RUNNING; });
    CHECKF(p.h.runs >= 1 && p.j.runs >= 1, "%s: runs %d %d", slow ? "slow" : "normal", p.h.runs, p.j.runs);
    CHECKF(!said[0] && p.h.behind_sent == 0, "%s: the host said behind (%d sent, own late %u)",
           slow ? "slow joiner" : "normal", p.h.behind_sent, p.h.s->own_late);
    if (slow)
      CHECKF(said[1] && p.j.behind_sent > 0 && p.j.s->own_late > 400,
             "slow joiner: behind %d, %d sent, own late %u", said[1], p.j.behind_sent, p.j.s->own_late);
    else
      CHECKF(!said[1] && p.j.behind_sent == 0 && p.j.s->own_late == 0,
             "normal: the joiner said behind (%d sent, own late %u)", p.j.behind_sent, p.j.s->own_late);
    CHECK(!p.h.s->behind && !p.j.s->behind);
    std::printf("   %s: host own late %u, sent behind %d; joiner own late %u, sent behind %d\n",
                slow ? "joiner at 40 fps" : "both at 60 fps", p.h.s->own_late, p.h.behind_sent, p.j.s->own_late,
                p.j.behind_sent);
    p.DumpOnFail(before);
  }
}

// R1, Ranked: three desyncs in a set (the test switch sends one of the host's checksums wrong, at
// frame 200 of each match). The first two: both end the game "desync", the joiner sends its
// checksums ("dsr"), the host sets the same game up again from the last frame both agree on ("rs"),
// the joiner finds it the same as its own record, and the game is played again. The third cancels
// the game (desync_cancelled, the result says so). The game's own exit to the character select is
// the test's (DESYNC DETECTED, then the CSS, where both lock in again for the next game).
bool InLog(const Side& sd, const std::string& text)
{
  for (const auto& l : sd.log)
    if (l.find(text) != std::string::npos)
      return true;
  return false;
}

void LockFor(Side& sd, uint32_t game, uint8_t kind)
{
  BoLock l{};
  l.ready = 1;
  l.css = l.kind = kind;
  l.costume = 1;
  l.stage = BO_NO_STAGE;
  l.game = game;
  l.team = BO_NO_TEAM;
  bo_session_set_lock(sd.s.get(), &l);
}

void RankedDesyncs()
{
  const int before = g_failures;
  Pair p;
  p.hc.ranked = p.jc.ranked = 1;
  p.h.run_frames = p.j.run_frames = 1000000;
  uint32_t results[2][5] = {};  // per side: the result_seq seen, desyncs, cancelled, restore setups, exits
  p.Start();
  p.h.on_running = [](Side& sd) { sd.s->test_bad_crc = 1 + 200; };
  for (int i = 0; i < 2; ++i)
  {
    Side& sd = *p.sides[i];
    sd.on_frame = [&results, i](Side& x) {
      BoSession& s = *x.s;
      if (s.result_seq != results[i][0])
      {
        results[i][0] = s.result_seq;
        results[i][1] += s.result.end == BO_END_DESYNC;
        results[i][2] += s.result.cancelled;
      }
      CHECK(!s.desynced || s.phase != BO_PH_RUNNING);  // the game would end this match as well
      // DESYNC DETECTED, then the CSS
      if (x.g.scene == Game::MELEE && s.phase == BO_PH_CONNECTED && !std::strcmp(s.end_reason, "desync") &&
          results[i][4] != s.match_index)
      {
        results[i][4] = s.match_index;
        x.g.SetScene(Game::MENU);
        x.g.fc = 0;
        x.g.Counters();
        x.menu_left = x.menu_frames;
        x.ran = 0;
        x.countdown_pads.clear();
      }
      BoLobby v;
      bo_session_lobby(&s, &v);
      if (x.g.scene == Game::MENU && s.phase == BO_PH_CONNECTED && s.lock.game != v.game)
        LockFor(x, v.game, i ? 0x15 : 0x09);
      if (s.phase == BO_PH_RUNNING && s.run.frame == 1 && v.setup && v.setup->restore.valid &&
          results[i][3] < (uint32_t)x.runs)
        results[i][3] = (uint32_t)x.runs;
    };
  }
  LockFor(p.h, 1, 0x09);
  LockFor(p.j, 1, 0x15);
  p.Run(T0 + 300 * S, [&] { return p.h.s->desync_cancelled && p.j.s->desync_cancelled; });
  for (int i = 0; i < 2; ++i)
  {
    const Side& sd = *p.sides[i];
    const BoSession& s = *sd.s;
    CHECKF(s.desync_cancelled && s.session_desyncs == 3 && results[i][1] == 3 && results[i][2] == 1 &&
               s.result.end == BO_END_DESYNC && s.result.cancelled && s.result.game == 3 && s.match_index == 3 &&
               sd.runs == 3 && s.phase == BO_PH_CONNECTED && !s.recovery_pending && sd.leaves == 0,
           "%s: cancelled %d, desyncs %u, results %u desync %u cancelled, game %u, match %u, runs %d, phase %d",
           sd.who, s.desync_cancelled, s.session_desyncs, results[i][1], results[i][2], s.result.game,
           s.match_index, sd.runs, s.phase);
    // games 2 and 3 were game 1 again, from an agreed frame (with its values)
    CHECKF(results[i][3] == 3, "%s: the last run with a restore %u", sd.who, results[i][3]);
    CHECKF(InLog(sd, "bo_session: game 1 desynced: it starts again") &&
               InLog(sd, "bo_session: game 2 desynced: it starts again") &&
               InLog(sd, "bo_session: game 3 desynced, the session's desync 3: cancelled"),
           "%s: the desyncs' log lines", sd.who);
  }
  CHECK(InLog(p.h, "bo_session: game 2 setup: the desynced game again from frame ") &&
        InLog(p.h, "bo_session: game 3 setup: the desynced game again from frame "));
  CHECK(InLog(p.j, " (the same here)") && !InLog(p.j, "which our record of it does not match"));
  const BoMatchSetup& last = p.j.s->setup;
  CHECKF(last.game == 3 && last.restore.valid && last.restore.checksum != 0 && last.restore.frame > 150,
         "the joiner's last setup: game %u, restore %d frame %u", last.game, last.restore.valid, last.restore.frame);
  if (g_failures == before)
    std::printf("   Ranked: desyncs 1 and 2 restarted game 1 from frame %u (both records the same), the third "
                "cancelled it; results %u/%u\n",
                last.restore.frame, p.h.s->result_seq, p.j.s->result_seq);
  p.DumpOnFail(before);
}

// R1, Ranked's match quality. (1) A peer's leave with "abort":"quality" in a match ends ours as a
// disconnect for the match's quality (Unranked: an ordinary leave). (2) A host at 30 frames a second:
// some machine finds the debt at 30 and aborts; both end as a disconnect with quality_aborted.
void RankedQuality()
{
  const int before = g_failures;
  for (const bool ranked : {true, false})
  {
    Pair p;
    p.hc.ranked = p.jc.ranked = ranked;
    p.h.run_frames = p.j.run_frames = 1000000;
    p.Start();
    p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.ran >= 20; });
    char buf[256];
    const uint32_t n = bo_write_leave(0, "match quality low", 1, buf, sizeof(buf));
    p.Inject(p.j, std::string(buf, n));
    p.Run(p.t + S, [&] { return p.j.s->phase != BO_PH_RUNNING; });
    const BoSession& s = *p.j.s;
    CHECKF(s.phase == BO_PH_ENDED && s.disconnected && (s.quality_aborted != 0) == ranked &&
               !std::strcmp(s.error, ranked ? "match quality low" : "peer gave up: match quality low"),
           "%s: phase %d aborted %d error '%s'", ranked ? "Ranked" : "Unranked", s.phase, s.quality_aborted, s.error);
  }
  Pair p;
  p.hc.ranked = p.jc.ranked = 1;
  p.h.run_frames = p.j.run_frames = 1000000;
  p.h.pass_us = 2 * FRAME_US;  // the host at 30 frames a second
  p.Start();
  p.Run(T0 + 120 * S, [&] { return p.h.s->phase == BO_PH_ENDED && p.j.s->phase == BO_PH_ENDED; });
  int aborted_here = 0, frame = 0;
  for (Side* sd : p.sides)
  {
    const BoSession& s = *sd->s;
    CHECKF(s.phase == BO_PH_ENDED && s.disconnected && s.quality_aborted && !std::strcmp(s.error, "match quality low") &&
               s.quality_cause <= BO_CAUSE_PEER,
           "%s: phase %d disconnected %d aborted %d cause %u error '%s'", sd->who, s.phase, s.disconnected,
           s.quality_aborted, s.quality_cause, s.error);
    for (const auto& l : sd->leave_texts)
      aborted_here += l.find("\"abort\":\"quality\"") != std::string::npos;
    frame = std::max(frame, (int)s.run.frame);
  }
  CHECKF(aborted_here >= 3 && frame < 120 + 3 * 150 + 10, "abort leaves %d, frame %d", aborted_here, frame);
  CHECK(bo_session_early(p.h.s.get()) && bo_session_early(p.j.s.get()));  // the set's first match, before frame 900
  if (g_failures == before)
    std::printf("   Ranked quality: a peer's abort ends the match as a disconnect (Unranked: a leave); a host at "
                "30 fps aborted by frame %d (causes: host %u, joiner %u), reported early\n",
                frame, p.h.s->quality_cause, p.j.s->quality_cause);
  p.DumpOnFail(before);
}

// R1: the GameSetup extra ("x") goes in our state and is kept from the peer's, changes counted.
void ExtraCarried()
{
  const int before = g_failures;
  Pair p;
  p.Start();
  const std::string x1 = R"({"a":1,"strikes":[3,5]})", x2 = R"({"a":2})";
  bo_session_set_extra(p.h.s.get(), x1.data(), (uint32_t)x1.size());
  p.Run(T0 + S);
  CHECKF(std::string(p.j.s->peer.x, p.j.s->peer.x_len) == x1 && p.j.s->peer.x_seq == 1 && p.h.s->peer.x_len == 0,
         "x: '%s' seq %u", p.j.s->peer.x, p.j.s->peer.x_seq);
  bo_session_set_extra(p.h.s.get(), x2.data(), (uint32_t)x2.size());
  p.Run(p.t + S);
  CHECK(std::string(p.j.s->peer.x, p.j.s->peer.x_len) == x2 && p.j.s->peer.x_seq == 2);
  bo_session_set_extra(p.h.s.get(), "{}", 2);  // an empty one is not sent: the last stays
  p.Run(p.t + S);
  CHECK(std::string(p.j.s->peer.x, p.j.s->peer.x_len) == x2 && p.j.s->peer.x_seq == 2);
  if (g_failures == before)
    std::printf("   the extra (\"x\"): carried, changes counted (seq %u), an empty one not sent\n", p.j.s->peer.x_seq);
  p.DumpOnFail(before);
}

// P+'s salty runback (docs/game-code.md "The quit per mode, and P+'s salty runback"; EndRunning
// GS:5662-5701, 5820-5830). The pretend game does what PPOnline does: at the quit (pponline_pauseResult,
// or Unranked's clientPause) it sets the match operator's quit bits and SESSION quitBy / quitRunback
// (quitRunback up to 10 frames later), the same frame on both machines (the session's inputs); the
// session ends "quit" END_AFTER_GAME_SET frames later; then afterMatch: with its own quitBy and
// quitRunback and SESSION's next game set up (MATCH_READY for played + 1, what bo_session_lobby gives
// ppo_serve.c) straight into the same match again, else the CSS. Both machines must set up the same
// match (players, characters, costumes, stage, alternate stage) for game N + 1 without a lock-in, with
// the next match index's seeds, and the host's copy must not be taken by the joiner.
namespace runback
{
constexpr uint32_t SESSION = TestImage::ARENA2 + 0x300000, OPI = TestImage::ARENA1 + 0x300000;
constexpr int32_t QUIT_FRAME = 60;
constexpr int AFTER_MATCH = 17;  // passes from the session's end to afterMatch (the scene's exit)

struct Quit
{
  uint8_t by;      // quitBy (port + 1)
  int rb_at;       // frames after the quit that quitRunback is written; -1 never
};

struct Case
{
  const char* name;
  bool direct;     // Direct (anyone picks, alternate stages); else Unranked (random stage)
  bool locks;      // both locked in for game 1 (the host decides its setup)
  Quit q[2];       // the quit in match 0 and, after a runback, in match 1 (by 0: no quit)
  bool runback;    // match 0's quit runs back
};

struct State
{
  int quits = 0;           // matches quit so far on this machine
  int ended_at = -1;       // passes since this match's session ended on the quit
  int runbacks = 0, css = 0;
  std::vector<BoMatchSetup> setups;  // the setup played by each match, as SESSION had it
};

void Lock(Side& sd, uint8_t kind, uint8_t costume, uint16_t stage, uint16_t asl)
{
  BoLock l{};
  l.ready = 1;
  l.css = kind;
  l.kind = kind;
  l.costume = costume;
  l.stage = stage;
  l.asl = asl;
  l.game = 1;
  l.team = BO_NO_TEAM;
  bo_session_set_lock(sd.s.get(), &l);
}

bool SameSetup(const BoMatchSetup& a, const BoMatchSetup& b)
{
  return a.stage == b.stage && a.asl == b.asl && a.num_players == b.num_players && a.teams == b.teams &&
         std::memcmp(a.players, b.players, sizeof(a.players)) == 0;
}

bool Logged(const Side& sd, const std::string& text)
{
  for (const auto& l : sd.log)
    if (l.find(text) != std::string::npos)
      return true;
  return false;
}

void Run(const Case& c)
{
  const int before = g_failures;
  Pair p;
  p.h.run_frames = p.j.run_frames = 1000000;
  p.hc.anyone_picks = p.jc.anyone_picks = c.direct;
  p.hc.alternate_stages = p.jc.alternate_stages = c.direct;
  State st[2];
  p.Start();
  for (int i = 0; i < 2; ++i)
  {
    Side& sd = *p.sides[i];
    State& my = st[i];
    sd.s->env.mem.r.session = SESSION;  // PPOnline's SESSION block (session.cpp: c->ppoSession)
    sd.on_frame = [&c, &my](Side& s) {
      TestImage& m = *s.g.img;
      // the setup each match plays (SESSION's, which the barrier keyed)
      if (s.s->phase == BO_PH_RUNNING && s.s->run.frame == 1 && (int)my.setups.size() < s.runs)
      {
        BoLobby v;
        bo_session_lobby(s.s.get(), &v);
        my.setups.push_back(v.setup ? *v.setup : BoMatchSetup{});
      }
      // the game, during a running match: the quit
      if (s.s->phase == BO_PH_RUNNING && my.quits < 2 && c.q[my.quits].by)
      {
        const Quit& q = c.q[my.quits];
        const int32_t f = s.s->run.frame;  // the frame the next pass makes: the same on both
        if (f == QUIT_FRAME)
        {
          m.Be32(SC_MELEE + 0x68, OPI);
          m.Str(OPI + 0x100, "StOperatorInfoMelee");
          m.Be32(OPI, OPI + 0x100);
          m.At(OPI + 0x11B)[0] = 0x30;
          m.At(SESSION + 0x21D)[0] = q.by;
        }
        if (q.rb_at >= 0 && f == QUIT_FRAME + q.rb_at)
          m.At(SESSION + 0x21E)[0] = 1;
      }
      // the session ended on the quit: afterMatch AFTER_MATCH passes later (scMelee's end)
      if (s.g.scene == Game::MELEE && s.s->phase == BO_PH_CONNECTED && !std::strcmp(s.s->end_reason, "quit"))
      {
        if (my.ended_at < 0)
          my.ended_at = 0;
        if (++my.ended_at < AFTER_MATCH)
          return;
        const bool quit_rb = m.At(SESSION + 0x21E)[0] != 0;  // the game's own copies (s_matchQuit*)
        const uint32_t played = s.s->match_index;             // this match's game (match index + 1 before)
        ++my.quits;
        my.ended_at = -1;
        BoLobby v;
        bo_session_lobby(s.s.get(), &v);
        // setupMatch clears quitBy / quitRunback; the next scMelee has its own operator
        m.At(SESSION + 0x21D)[0] = m.At(SESSION + 0x21E)[0] = 0;
        m.Be32(SC_MELEE + 0x68, 0);
        s.g.SetScene(Game::MENU);  // scMemoryChange: one pass outside scMelee
        s.g.fc = 0;
        s.g.Counters();
        s.countdown_pads.clear();
        if (quit_rb && v.setup && v.setup->game == played + 1)
        {
          ++my.runbacks;
          s.menu_left = 1;
        }
        else
        {
          ++my.css;
          s.want_match = false;  // the CSS: nobody locks in again here
        }
      }
    };
  }
  if (c.locks)
  {
    Lock(p.h, 0x09, 2, c.direct ? 0x03 : BO_NO_STAGE, c.direct ? 0x40 : 0);
    Lock(p.j, 0x15, 4, c.direct ? 0x05 : BO_NO_STAGE, 0);
  }
  const int want_quits = c.runback && c.q[1].by ? 2 : 1;
  p.Run(T0 + 120 * S, [&] {
    if (c.runback && !c.q[1].by)  // the runback's match running on both, then stop
      return p.h.runs >= 2 && p.j.runs >= 2 && p.h.s->run.frame > 30 && p.j.s->run.frame > 30;
    return st[0].quits >= want_quits && st[1].quits >= want_quits;
  });
  for (int i = 0; i < 2; ++i)
  {
    Side& sd = *p.sides[i];
    const State& my = st[i];
    const BoSession& s = *sd.s;
    const uint8_t by = c.q[0].by;
    const bool counted_port = by >= 1 && by <= 2;
    CHECKF(my.runbacks == (c.runback ? 1 : 0) && my.css == (c.runback ? (c.q[1].by ? 1 : 0) : 1),
           "%s %s: %d runbacks, %d back to the CSS", c.name, sd.who, my.runbacks, my.css);
    CHECKF(s.last_winner == 0xFF && s.last_pickers == 0 && !s.error[0] && sd.leaves == 0,
           "%s %s: winner %02x pickers %x '%s' %d leaves", c.name, sd.who, s.last_winner, s.last_pickers, s.error,
           sd.leaves);
    const std::string q0 = std::string("bo_session: game 1 quit by P") + char('0' + by);
    CHECKF(Logged(sd, q0 + (c.q[0].rb_at >= 0 ? " with L+R+Y (runback)" : ":")) == counted_port &&
               Logged(sd, ": the same match again") == c.runback &&
               Logged(sd, "bo_session: game 2 setup: the last game again (runback)") == c.runback,
           "%s %s: the quit's log lines", c.name, sd.who);
    if (c.runback)
    {
      CHECKF(sd.runs >= 2 && my.setups.size() >= 2 && my.setups[0].game == 1 && my.setups[1].game == 2 &&
                 SameSetup(my.setups[0], my.setups[1]),
             "%s %s: %d runs, %zu setups", c.name, sd.who, sd.runs, my.setups.size());
      // nothing locked in for game 2: the runback was set up from game 1's setup alone
      CHECK(s.lock.game == 1 && s.peer.lock.game == 1);
      CHECK(s.last_stage == my.setups[0].stage);
      if (c.direct)
        CHECKF(my.setups[0].stage == 0x03 && my.setups[0].asl == 0x40 && my.setups[0].players[0].kind == 0x09 &&
                   my.setups[0].players[0].costume == 2 && my.setups[0].players[1].kind == 0x15 &&
                   my.setups[0].players[1].costume == 4,
               "%s %s: stage %#x asl %#x", c.name, sd.who, my.setups[0].stage, my.setups[0].asl);
    }
  }
  if (c.runback)
  {
    CHECKF(SameSetup(st[0].setups[1], st[1].setups[1]), "%s: the runback's setups differ", c.name);
    // the runback match: the next match index's seeds on both (CheckAgree's)
    const auto hr = p.h.g.Rngs(), jr = p.j.g.Rngs();
    uint32_t seeds[3];
    bo_match_seeds(SEED, 1, seeds);
    BoLobby v;
    bo_session_lobby(p.h.s.get(), &v);
    if (!c.q[1].by)
      CHECKF(p.h.s->match_index == 1 && p.j.s->match_index == 1 && p.h.s->setup_hash == p.j.s->setup_hash &&
                 hr == jr,
             "%s: match %u/%u", c.name, p.h.s->match_index, p.j.s->match_index);
    char seeded[80];
    std::snprintf(seeded, sizeof(seeded), "bo_session: match 1 RNG seeded (%08x %08x %08x)", seeds[0], seeds[1],
                  seeds[2]);
    for (Side* sd : p.sides)
      CHECKF(Logged(*sd, seeded), "%s %s: match 1's seeds", c.name, sd->who);
    if (c.q[1].by)
    {
      // match 1's plain quit: not counted, both on the CSS, nothing set up for game 3
      for (Side* sd : p.sides)
      {
        bo_session_lobby(sd->s.get(), &v);
        CHECKF(sd->s->match_index == 2 && v.game == 3 && !v.setup &&
                   Logged(*sd, std::string("bo_session: game 2 quit by P") + char('0' + c.q[1].by) + ": not counted"),
               "%s %s: after match 1's quit: match %u, game %u, setup %p", c.name, sd->who, sd->s->match_index, v.game,
               (const void*)v.setup);
      }
    }
  }
  else
  {
    BoLobby v;
    for (Side* sd : p.sides)
    {
      bo_session_lobby(sd->s.get(), &v);
      CHECKF(sd->s->match_index == 1 && v.game == 2 && !v.setup, "%s %s: game %u setup %p", c.name, sd->who, v.game,
             (const void*)v.setup);
    }
  }
  if (g_failures == before)
    std::printf("   %-52s %s\n", c.name,
              c.runback ? (c.q[1].by ? "both ran game 1 back as game 2 (same setup, match 1's seeds), then quit to the CSS"
                                     : "both ran game 1 back as game 2 (same setup, match 1's seeds)")
                        : "both back to the CSS, game 2 not set up");
  p.DumpOnFail(before);
}
}  // namespace runback

void Runbacks()
{
  static const runback::Case cases[] = {
      {"Direct: P1's L+R+A+Y+START, then P2's L+R+A+START", true, true, {{1, 0}, {2, -1}}, true},
      {"Unranked: P2's quit, Y 5 frames late", false, true, {{2, 5}, {0, -1}}, true},
      {"Direct: Y 10 frames late (RUNBACK_LATE_FRAMES)", true, true, {{1, 10}, {0, -1}}, true},
      {"Direct: L+R+A+START (no Y)", true, true, {{1, -1}, {0, -1}}, false},
      {"Direct: L+R+Y, but no setup was decided", true, false, {{1, 0}, {0, -1}}, false},
      {"Direct: quitBy names a port outside the match", true, true, {{3, 0}, {0, -1}}, false},
  };
  for (const auto& c : cases)
    runback::Run(c);
}

void Screen()
{
  {
    const int before = g_failures;
    Pair p;
    p.j.g.img->At(RECORD + 0x838)[0] = 0x00;  // a 4:3 Wii
    const auto rng = p.j.g.Rngs();
    p.Start();
    p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_ERROR && p.h.s->phase == BO_PH_ENDED; });
    const std::string want = "the screen setting is not 16:9 (0x0): set the Wii to 16:9";
    CHECKF(p.j.s->phase == BO_PH_ERROR && p.j.s->error == want, "'%s'", p.j.s->error);
    CHECK(p.j.leaves == 3 && LeavesSay(p.j, want));
    CHECK(p.j.g.Rngs() == rng && p.j.g.img->At(RECORD + 0x838)[0] == 0);  // nothing written
    CHECKF(p.h.s->phase == BO_PH_ENDED && p.h.s->error == "peer gave up: " + want, "'%s'", p.h.s->error);
    std::printf("   4:3 screen: joiner '%s', nothing written, 3 leaves\n", p.j.s->error);
    p.DumpOnFail(before);
  }
  {
    const int before = g_failures;
    Pair p;
    p.h.g.img->At(RECORD + 0x838)[0] = 0x05;
    p.j.g.img->At(RECORD + 0x838)[0] = 0x05;
    p.hc.pin_screen = p.jc.pin_screen = 1;
    p.Start();
    p.Run(T0 + 60 * S, [&] { return p.h.s->phase == BO_PH_RUNNING && p.j.s->phase == BO_PH_RUNNING; });
    CHECK(p.h.s->phase == BO_PH_RUNNING && p.j.s->phase == BO_PH_RUNNING &&
          p.h.g.img->At(RECORD + 0x838)[0] == 0xC5 && p.j.g.img->At(RECORD + 0x838)[0] == 0xC5);
    std::printf("   pin_screen: both bytes 0x05 -> 0xc5 (PinScreenSetting), match runs\n");
    p.DumpOnFail(before);
  }
}

// Pieces of two messages that interleave (a new state while the last one's pieces are still on
// the way, or reordering) both complete, and our state leaves "sp" out unless configured: a peer
// then sends us 1200-byte pieces (a Wii loses ~1% of 548-byte ones, S3 step 4).
void PiecesAndSp()
{
  const int before = g_failures;
  Pair p;
  p.Start();
  // two host states of over 1200 bytes: A carries the init block, B another name
  std::vector<std::string> names;
  std::string packed;
  std::vector<uint16_t> counts(3, 0);
  for (int i = 0; i < 300; ++i)
  {
    packed += "task_name_" + std::to_string(i);
    packed.push_back('\0');
    ++counts[i % 3];
  }
  uint8_t init[BO_INIT_BLOCK_SIZE];
  for (uint32_t i = 0; i < BO_INIT_BLOCK_SIZE; ++i)
    init[i] = (uint8_t)(0xA0 + i);
  BoSync sync{};
  BoState a{};
  a.host = 1;
  a.name = "first";
  a.game_id = "RSBE01";
  a.winner = 0xFF;
  a.lock.css = 0xFF;
  a.init_block = init;
  a.init_match = 0;
  a.at_s = 1;
  a.sync = &sync;
  a.task_lists = 3;
  a.task_counts = counts.data();
  a.task_packed = packed.c_str();
  BoState b = a;
  b.name = "second";
  b.init_block = nullptr;
  static char ta[20000], tb[20000];
  const uint32_t la = bo_write_state(&a, ta, sizeof(ta)), lb = bo_write_state(&b, tb, sizeof(tb));
  CHECK(la > 2400 && lb > 2400);
  CHECK(std::strstr(ta, "\"sp\"") != nullptr);  // no_sp 0: upstream's "sp":1
  const uint32_t ka = bo_control_count(la, 0), kb = bo_control_count(lb, 0);
  CHECK(ka > 1 && kb > 1);  // over one datagram: pieces
  // interleave A's and B's 548-byte pieces, A's first piece last
  uint8_t d[1200];
  auto piece = [&](const char* t, uint32_t len, uint32_t id, uint32_t k) {
    const uint32_t n = bo_control_datagram(t, len, id, 0, k, BO_DATAGRAM_SMALL, d);
    Datagram g{p.t, HOST_IP, HOST_PORT, std::vector<uint8_t>(d, d + n)};
    p.j.Recv(g, p.t);
  };
  const uint32_t na = (la + BO_PIECE_SMALL - 1) / BO_PIECE_SMALL, nb = (lb + BO_PIECE_SMALL - 1) / BO_PIECE_SMALL;
  int sent = 0;
  for (uint32_t k = 1; k < (na > nb ? na : nb); ++k)
  {
    if (k < na)
      piece(ta, la, 500, k), ++sent;
    if (k < nb)
      piece(tb, lb, 501, k), ++sent;
  }
  CHECK(!p.j.s->peer.has_init && !p.j.s->peer.seen);  // neither complete yet
  piece(tb, lb, 501, 0);
  CHECKF(std::strcmp(p.j.s->peer.name, "second") == 0 && !p.j.s->peer.has_init, "name %s", p.j.s->peer.name);
  piece(ta, la, 500, 0);
  CHECKF(std::strcmp(p.j.s->peer.name, "first") == 0 && p.j.s->peer.has_init &&
             std::memcmp(p.j.s->peer.init_block, init, BO_INIT_BLOCK_SIZE) == 0,
         "name %s init %d", p.j.s->peer.name, p.j.s->peer.has_init);
  CHECK(p.j.s->peer.task_order_valid);
  // our own state: no "sp" by default, "sp":1 when advertise_sp is set
  bool saw_state = false, saw_sp = false;
  p.net.drop = [&](int, const uint8_t* x, size_t n) {
    const std::string t(reinterpret_cast<const char*>(x), n);
    if (t.find("\"t\":\"st\"") != std::string::npos)
    {
      saw_state = true;
      saw_sp |= t.find("\"sp\"") != std::string::npos;
    }
    return false;
  };
  p.Run(p.t + S / 2);
  CHECK(saw_state && !saw_sp);
  Pair q;
  q.jc.advertise_sp = 1;
  q.Start();
  saw_state = saw_sp = false;
  q.net.drop = p.net.drop;
  q.Run(q.t + S / 2);
  CHECK(saw_state && saw_sp);
  if (g_failures == before)
    std::printf("   pieces: two 548-byte-piece messages (%u and %u bytes) interleaved in %d datagrams both "
              "completed; our state has no \"sp\" unless configured\n", la, lb, sent + 2);
  p.DumpOnFail(before);
}

// Upstream bug #267 (GS:10176-10185, 13067-13081): if the peer leaves after game_set_frame is
// already confirmed (e.g. PC reached F+19, finished a Ranked/Room set and closed the session while
// the Wii is at F+10..F+18), the trailing side still ends with "game set" and the real winner,
// while still marking disconnected and releasing pad control. If the peer leaves before game set or
// while game_set_frame is only an unconfirmed rollback guess, it ends as a disconnect with no result.
void GameSetFinalOnPeerLeft()
{
  constexpr uint32_t RULE = 0x805AF800, ENTRIES = TestImage::ARENA2 + 0x200000, OWNERS = ENTRIES + 0x2000;
  auto setup_fighters = [&](Side& sd) {
    sd.g.img->Add(0x80624000, 0x1000);
    sd.g.img->Be32(SC_MELEE + 0x54, RULE);
    sd.g.img->Be32(0x80624780, ENTRIES);
    sd.g.img->Be32(0x80624784, 2);
    for (uint32_t port = 0; port < 2; ++port)
    {
      const uint32_t e = ENTRIES + port * 0x244, owner = OWNERS + port * 0x1000, data = owner + 0x40;
      sd.g.img->Be32(e + 0x04, port);
      sd.g.img->Be32(e + 0x58, port);
      sd.g.img->At(e + 0x0A)[0] = 0xFF;
      sd.g.img->Be32(e + 0x28, owner);
      sd.g.img->Be32(owner, data);
      sd.g.img->Be32(data + 0x24, 0);
      sd.g.img->Be32(data + 0x34, port == 0 ? 2u : 0u);  // P1 leads 2-0 stocks
    }
  };

  // (a) Confirmed game set at frame 59 -> host stops at frame 65 (before 59+19=78) -> joiner keeps winner P1
  {
    const int before = g_failures;
    Pair p;
    p.h.run_frames = p.j.run_frames = 1000000;
    for (Side* sd : p.sides)
    {
      setup_fighters(*sd);
      sd->on_frame = [RULE](Side& x) {
        if (x.s->phase == BO_PH_RUNNING)
          x.g.img->At(RULE + 0x74)[0] = x.s->run.frame >= 60 ? 1 : 0;
      };
    }
    p.Start();
    p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.s->run.frame >= 65 && p.j.s->run.sure > 59; });
    CHECKF(p.j.s->game_set_frame == 59 && p.j.s->run.sure > 59 && p.j.s->phase == BO_PH_RUNNING,
           "pre-leave: gsf %d sure %d phase %d", p.j.s->game_set_frame, p.j.s->run.sure, p.j.s->phase);
    bo_session_stop(p.h.s.get());
    p.Run(p.t + 2 * S, [&] { return p.j.s->phase == BO_PH_ENDED; });
    const BoSession& j = *p.j.s;
    CHECKF(j.phase == BO_PH_ENDED && j.disconnected && !j.pads_valid && !j.after_end && j.result_seq == 1 &&
               j.result.end == BO_END_GAME_SET && j.result.winner == 0 && j.last_winner == 0 && j.last_pickers == 0x2,
           "final on leave: phase %d disc %u pads %u after %u seq %u end %u win %u/%u pick %#x", j.phase,
           j.disconnected, j.pads_valid, j.after_end, j.result_seq, j.result.end, j.result.winner, j.last_winner,
           j.last_pickers);
    p.DumpOnFail(before);
  }

  // (b) Peer leaves before game set -> disconnect with no result
  {
    const int before = g_failures;
    Pair p;
    p.h.run_frames = p.j.run_frames = 1000000;
    for (Side* sd : p.sides)
      setup_fighters(*sd);
    p.Start();
    p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.s->run.frame >= 40; });
    bo_session_stop(p.h.s.get());
    p.Run(p.t + 2 * S, [&] { return p.j.s->phase == BO_PH_ENDED; });
    const BoSession& j = *p.j.s;
    CHECKF(j.phase == BO_PH_ENDED && j.disconnected && !j.pads_valid && j.result_seq == 0 && j.last_winner == 0xFF,
           "pre-game-set leave: phase %d disc %u seq %u win %u", j.phase, j.disconnected, j.result_seq, j.last_winner);
    p.DumpOnFail(before);
  }

  // (c) Rollback: game_set_frame set on an unconfirmed guess -> peer leaves before input arrives -> no result
  {
    const int before = g_failures;
    Pair p;
    p.h.run_frames = p.j.run_frames = 1000000;
    p.hc.rollback = p.jc.rollback = 4;
    p.hc.patience_us = p.jc.patience_us = 0;
    for (Side* sd : p.sides)
      setup_fighters(*sd);
    uint8_t saved_set[2] = {};
    p.h.user = &saved_set[0];
    p.j.user = &saved_set[1];
    p.j.on_frame = [RULE](Side& x) {
      if (x.s->phase == BO_PH_RUNNING)
        x.g.img->At(RULE + 0x74)[0] = x.s->run.frame >= 60 ? 1 : 0;
    };
    p.Start();
    p.h.s->env.save = p.j.s->env.save = [](void* ctx, int32_t) {
      Side* sd = static_cast<Side*>(ctx);
      *static_cast<uint8_t*>(sd->user) = sd->g.img->At(RULE + 0x74)[0];
      return 1;
    };
    p.h.s->env.load = p.j.s->env.load = [](void* ctx) {
      Side* sd = static_cast<Side*>(ctx);
      sd->g.img->At(RULE + 0x74)[0] = *static_cast<uint8_t*>(sd->user);
      return 1;
    };
    p.net.drop = [&](int to, const uint8_t* d, size_t) {
      return to == 1 && p.j.s->phase == BO_PH_RUNNING && p.j.s->run.frame >= 56 && (d[0] == 'G' || d[0] == 'B');
    };
    p.Run(T0 + 60 * S, [&] { return p.j.s->phase == BO_PH_RUNNING && p.j.s->game_set_frame == 59; });
    CHECKF(p.j.s->game_set_frame == 59 && p.j.s->run.sure <= 59,
           "unconfirmed guess: gsf %d sure %d", p.j.s->game_set_frame, p.j.s->run.sure);
    p.Inject(p.j, Leave(0, "left"));
    p.Run(p.t + S, [&] { return p.j.s->phase == BO_PH_ENDED; });
    const BoSession& j = *p.j.s;
    CHECKF(j.phase == BO_PH_ENDED && j.disconnected && !j.pads_valid && j.result_seq == 0 && j.last_winner == 0xFF,
           "unconfirmed leave: phase %d disc %u seq %u win %u", j.phase, j.disconnected, j.result_seq, j.last_winner);
    p.DumpOnFail(before);
  }
  std::printf("   game set when the peer leaves: confirmed keeps winner, pre-set and unconfirmed guess stay disconnect\n");
}

// Stage-select cursors ("sc"): carried on menus, cleared when turned off or stale (> 1 s),
// omitted from every packet while a match runs, and harmless to a peer that sends no "sc".
void SssCursor()
{
  const int before = g_failures;
  Pair p;
  p.h.want_match = p.j.want_match = false;
  p.Start();
  p.Run(T0 + S);
  BoSssCursor c{1, 2, 5, -1234, 4096};
  bo_session_set_sss_cursor(p.h.s.get(), &c);
  bool saw_menu_sc = false, saw_match_sc = false, saw_running_lobby_sc = false;
  p.net.drop = [&](int, const uint8_t* x, size_t n) {
    const std::string t(reinterpret_cast<const char*>(x), n);
    if (t.find("\"sc\":[") != std::string::npos)
    {
      const bool in_match = p.h.s->phase >= BO_PH_BARRIER && p.h.s->phase <= BO_PH_RUNNING;
      saw_menu_sc |= !in_match;
      saw_match_sc |= in_match;
    }
    return false;
  };
  p.Run(p.t + S / 2);
  BoLobby lb{};
  bo_session_lobby(p.j.s.get(), &lb);
  CHECKF(saw_menu_sc && lb.sss_cursors[0].on && lb.sss_cursors[0].page == 2 && lb.sss_cursors[0].turns == 5 &&
             lb.sss_cursors[0].x == -1234 && lb.sss_cursors[0].y == 4096 && !lb.sss_cursors[1].on,
         "menu cursor: saw %d on %u page %u x %d y %d", (int)saw_menu_sc, lb.sss_cursors[0].on, lb.sss_cursors[0].page,
         lb.sss_cursors[0].x, lb.sss_cursors[0].y);
  // turned off -> peer clears it immediately
  BoSssCursor off{};
  bo_session_set_sss_cursor(p.h.s.get(), &off);
  p.Run(p.t + S / 2);
  bo_session_lobby(p.j.s.get(), &lb);
  CHECK(!lb.sss_cursors[0].on);
  // back on, then stale after 1 s without hearing from the peer (drop control messages only)
  bo_session_set_sss_cursor(p.h.s.get(), &c);
  p.Run(p.t + S / 2);
  bo_session_lobby(p.j.s.get(), &lb);
  CHECK(lb.sss_cursors[0].on);
  p.net.drop = [](int, const uint8_t* x, size_t) { return x[0] == 'C' || x[0] == 'F'; };
  p.Run(p.t + S + 200000);
  bo_session_lobby(p.j.s.get(), &lb);
  CHECK(!lb.sss_cursors[0].on);
  // back on menus -> visible again, then enter a match with local_sss_cursor still set:
  // "sc" must be left out of packets during the match and cursors cleared in the lobby view.
  p.net.drop = [&](int, const uint8_t* x, size_t n) {
    const std::string t(reinterpret_cast<const char*>(x), n);
    if (t.find("\"sc\":[") != std::string::npos && p.h.s->phase >= BO_PH_BARRIER && p.h.s->phase <= BO_PH_RUNNING)
      saw_match_sc = true;
    return false;
  };
  p.Run(p.t + S / 2);
  bo_session_lobby(p.j.s.get(), &lb);
  CHECK(lb.sss_cursors[0].on);
  p.j.on_frame = [&](Side& x) {
    if (x.s->phase == BO_PH_RUNNING)
    {
      BoLobby mlb{};
      bo_session_lobby(x.s.get(), &mlb);
      saw_running_lobby_sc |= mlb.sss_cursors[0].on || mlb.sss_cursors[1].on;
    }
  };
  p.h.want_match = p.j.want_match = true;
  p.h.run_frames = p.j.run_frames = 30;
  p.Run(p.t + 60 * S, [&] { return p.h.runs >= 1 && p.j.runs >= 1; });
  CHECK(!saw_match_sc && !saw_running_lobby_sc);
  if (g_failures == before)
    std::printf("   sss cursor: carried on menus, clears on off / 1 s, omitted during matches\n");
  p.DumpOnFail(before);
}

void BadConfig()
{
  Pair p;
  BoSessionConfig c = p.jc;
  c.peer_ip = 0;
  CHECK(p.j.Init(c, T0) == -1);
  c = p.hc;
  c.gekko_magic = 0;
  CHECK(p.h.Init(c, T0) == -1);
}
}  // namespace

#include "test_rollback.h"

void test_bo_session()
{
  static const NetCase cases[] = {
      {"clean, 10 ms", 0, 0, 10000, 0, false},
      {"host knows the joiner's address", 0, 0, 10000, 0, true},
      {"5% loss, 30 ms jitter", 5, 0, 15000, 30000, false},
      {"20% loss, 80 ms jitter, 5% dup", 20, 5, 40000, 80000, false},
      {"40% loss, 150 ms jitter, 10% dup", 40, 10, 60000, 150000, true},
  };
  int runs = 0;
  for (const auto& nc : cases)
    Agreement(nc, runs);
  std::printf("   (a) %d running matches, every one agreeing on seeds, setup hash, sync block, task order, pads\n", runs);
  NeverHeard();
  Silence();
  KeptByDatagrams();
  InitNeverArrived();
  SetupDiffers();
  BarrierTimeout();
  PortsDiffer();
  HostLeftAtBarrier();
  PeerLeftAtBarrierHost();
  PeerGaveUpInMenus();
  WeGiveUpInMenus();
  NoLateAnswer();
  AutoDelay();
  AutoLead();
  WiiVsWii();
  WeStopInMenus();
  StartBarrierTimeout();
  LeftSceneInCountdown();
  DesyncEndsGame();
  LastInputForgotten();
  RankedDesyncs();
  RankedQuality();
  ExtraCarried();
  OvertimeLogged();
  TimingLogged();
  SaysBehind();
  Runbacks();
  Screen();
  BadConfig();
  PiecesAndSp();
  GameSetFinalOnPeerLeft();
  SssCursor();
}
