// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S4: bo_lockstep (the Wii's GekkoNet peer without prediction) against a real GekkoNet game
// session configured as GameplaySession's CreateGekko configures it (prediction 7, delay 2,
// desync detection), each running its own 60 Hz frame clock, over a pretend network with latency,
// jitter and loss. Dolphin's datagrams go through PeerData's real bundle code.
//
// Checked, in three runs:
//   clean   every frame Dolphin confirmed played our inputs, every frame we ran played Dolphin's,
//           no desync on either side while hundreds of checksums are compared both ways, both acks
//           move, pings both ways, our Disconnect ends our player
//   desync  our game state goes wrong at one frame: we report exactly that frame, and so does
//           Dolphin (GekkoDesyncDetected)
//   silent  Dolphin stops sending: we drop it after our silence timeout, not before
#include <chrono>
#include <cstring>
#include <algorithm>
#include <deque>
#include <map>
#include <thread>

#include "gekkonet.h"
#include "BrawlOnline/Rollback/PeerData.h"

extern "C" {
#include "bo_frame.h"
#include "bo_gekko.h"
#include "bo_lockstep.h"
}
#include "test_util.h"

namespace PD = Gprb::PeerData;

namespace
{
constexpr int INPUT = 0x40;
constexpr double FRAME_MS = 16.683;

using Clock = std::chrono::steady_clock;
Clock::time_point t0;
double NowF()
{
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}
uint32_t NowMs()
{
  return (uint32_t)NowF();
}

struct Packet
{
  uint32_t at;
  std::vector<uint8_t> data;
};

struct Net
{
  std::deque<Packet> to_dolphin, to_us;
  std::deque<std::vector<uint8_t>> gekko_rx;
  std::vector<u8> bundle;
  std::vector<GekkoNetResult*> rx_ptrs;
  Rng rng{7};
  int latency = 12, jitter = 6, loss_pct = 3;
  int lost = 0, sent = 0;
  bool dolphin_silent = false;
};
Net* g;

void Wire(std::deque<Packet>& q, std::vector<uint8_t> d)
{
  ++g->sent;
  if (g->rng.below(100) < (uint32_t)g->loss_pct)
  {
    ++g->lost;
    return;
  }
  uint32_t at = NowMs() + g->latency + g->rng.below((uint32_t)g->jitter + 1);
  if (!q.empty() && q.back().at > at)  // no reordering (UDP may, GekkoNet copes; keeps the test simple)
    at = q.back().at;
  q.push_back({at, std::move(d)});
}

void FlushDolphinBundle()
{
  if (g->bundle.empty())
    return;
  if (g->dolphin_silent)
  {
    g->bundle.clear();
    return;
  }
  const auto msgs = PD::SplitGekkoBundle(g->bundle.data(), g->bundle.size());
  if (msgs && msgs->size() == 1)
  {
    std::vector<uint8_t> pkt((*msgs)[0].size() + 1);
    pkt[0] = 'G';
    std::memcpy(pkt.data() + 1, (*msgs)[0].data(), (*msgs)[0].size());
    Wire(g->to_us, pkt);
  }
  else
  {
    Wire(g->to_us, g->bundle);
  }
  g->bundle.clear();
}

void Send(GekkoNetAddress*, const char* data, int length)
{
  const auto* msg = reinterpret_cast<const u8*>(data);
  if (PD::AppendGekkoBundle(g->bundle, msg, (size_t)length))
    return;
  FlushDolphinBundle();
  if (PD::AppendGekkoBundle(g->bundle, msg, (size_t)length))
    return;
  if (g->dolphin_silent)
    return;
  std::vector<uint8_t> pkt((size_t)length + 1);
  pkt[0] = 'G';
  std::memcpy(pkt.data() + 1, data, (size_t)length);
  Wire(g->to_us, pkt);
}

GekkoNetResult** Receive(int* length)
{
  g->rx_ptrs.clear();
  while (!g->gekko_rx.empty())
  {
    const auto& pkt = g->gekko_rx.front();
    auto* r = static_cast<GekkoNetResult*>(std::malloc(sizeof(GekkoNetResult)));
    r->data_len = (unsigned)pkt.size();
    r->data = std::malloc(pkt.size() ? pkt.size() : 1);
    std::memcpy(r->data, pkt.data(), pkt.size());
    r->addr.data = std::malloc(2);
    std::memcpy(r->addr.data, "p1", 2);
    r->addr.size = 2;
    g->rx_ptrs.push_back(r);
    g->gekko_rx.pop_front();
  }
  *length = (int)g->rx_ptrs.size();
  return g->rx_ptrs.data();
}

void Free(void* p)
{
  std::free(p);
}

void DolphinReceive()
{
  const uint32_t now = NowMs();
  while (!g->to_dolphin.empty() && g->to_dolphin.front().at <= now)
  {
    auto d = std::move(g->to_dolphin.front().data);
    g->to_dolphin.pop_front();
    if (d.size() > 1 && d[0] == 'G')
      g->gekko_rx.emplace_back(d.begin() + 1, d.end());
    else if (const auto msgs = d[0] == 'B' ? PD::SplitGekkoBundle(d.data(), d.size()) : std::nullopt)
      for (const auto& m : *msgs)
        g->gekko_rx.push_back(m);
  }
}

uint32_t Step(uint32_t s, const uint8_t* inputs, int n)
{
  for (int i = 0; i < n; ++i)
    s = (s ^ inputs[i]) * 16777619u;
  return s;
}

void DolphinPad(int frame, uint8_t* pad)
{
  std::memset(pad, 0, INPUT);
  pad[0] = (uint8_t)(frame / 30);
  pad[2] = (uint8_t)(frame * 3);
  pad[3] = 0x80;
}

// Our pad sampled at our sample number c (one per frame we try to run).
void OurPad(int c, uint8_t* pad)
{
  std::memset(pad, 0, INPUT);
  pad[0] = (uint8_t)(0x10 | (c / 17));
  pad[1] = (uint8_t)(c >> 8);
  pad[4] = (uint8_t)c;
  pad[0x3C] = 0x01;
}

// Our side's datagrams: bo_session's flush_gekko (one 'B' for several, 'G' for one).
void FlushOurs(BoLockstep& ls)
{
  uint8_t enc[BO_GEKKO_MAX_RAW_INPUTS + 64], bundle[BO_BUNDLE_MAX];
  uint32_t len = 0;
  for (uint32_t i = 0; i < ls.out_n; ++i)
  {
    const uint32_t n = bo_gekko_encode(&ls.out[i], enc + 1, sizeof(enc) - 1);
    CHECK(n > 0);
    if (ls.out_n > 1 && bo_bundle_append(bundle, &len, enc + 1, n) == 0)
      continue;
    enc[0] = BO_DG_GEKKO;
    Wire(g->to_dolphin, std::vector<uint8_t>(enc, enc + n + 1));
  }
  ls.out_n = 0;
  if (len)
    Wire(g->to_dolphin, std::vector<uint8_t>(bundle, bundle + len));
}

void OurReceive(BoLockstep& ls)
{
  const uint32_t now = NowMs();
  while (!g->to_us.empty() && g->to_us.front().at <= now)
  {
    auto d = std::move(g->to_us.front().data);
    g->to_us.pop_front();
    BoGekkoMsg m;
    if (d.size() > 1 && d[0] == BO_DG_GEKKO)
    {
      if (bo_gekko_decode(d.data() + 1, (uint32_t)d.size() - 1, &m) == 0)
        bo_ls_on_msg(&ls, &m, now);
    }
    else if (!d.empty() && d[0] == BO_DG_BUNDLE)
    {
      BoBytes msgs[BO_BUNDLE_MAX_MSGS];
      const int n = bo_bundle_split(d.data(), (uint32_t)d.size(), msgs);
      CHECK(n > 0);
      for (int i = 0; i < n; ++i)
        if (bo_gekko_decode(msgs[i].p, msgs[i].n, &m) == 0)
          bo_ls_on_msg(&ls, &m, now);
    }
  }
}

enum class Run
{
  Clean,
  Desync,
  Silent
};

void RunOne(Run kind, int latency, int jitter, int loss, int our_delay)
{
  Net net;
  net.latency = latency;
  net.jitter = jitter;
  net.loss_pct = loss;
  g = &net;
  t0 = Clock::now();
  const int END = kind == Run::Clean ? 540 : 300;
  const int BAD_FRAME = 200, SILENT_FRAME = 150;
  const uint32_t SILENCE_MS = 1500;

  GekkoSession* s = nullptr;
  CHECK(gekko_create(&s, GekkoGameSession));
  GekkoConfig cfg{};
  cfg.num_players = 2;
  cfg.input_prediction_window = 7;
  cfg.input_size = INPUT;
  cfg.state_size = sizeof(uint32_t);
  cfg.desync_detection = true;
  gekko_start(s, &cfg);
  GekkoNetAdapter adapter{Send, Receive, Free};
  gekko_net_adapter_set(s, &adapter);
  const int local = gekko_add_actor(s, GekkoLocalPlayer, nullptr);
  GekkoNetAddress addr{const_cast<char*>("p1"), 2};
  const int remote = gekko_add_actor(s, GekkoRemotePlayer, &addr);
  gekko_set_local_delay(s, local, 2);
  gekko_set_disconnect_timeout(s, 5000);

  static BoLockstep ls;  // big: not on the stack
  bo_ls_init(&ls, 0x3C3C, our_delay, SILENCE_MS);

  // Dolphin's side
  std::map<int32_t, std::vector<uint8_t>> played;
  uint32_t dstate = 2166136261u;
  int connected = 0, started = 0, disconnected = 0, desyncs = 0, rollbacks = 0, desync_frame = -1;
  double ahead_sum = 0, ahead_min = 1e9, ahead_max = -1e9;
  int ahead_n = 0, dolphin_skips = 0;
  double dolphin_next = 0;
  // our side
  uint32_t ostate = 2166136261u;
  int32_t crc_done = -1;
  int samples = 0, waits = 0, ran = 0, theirs_ok = 0;
  bool waiting = false, started_ours = false;
  double our_next = 0, wait_ms = 0, wait_since = 0, wait_max = 0;
  std::map<int32_t, std::vector<uint8_t>> our_played_local;
  int our_state_at_drop = -1;
  uint32_t dropped_at = 0, silent_since = 0;
  uint32_t disconnect_at = 0;

  for (;;)
  {
    const double nowf = NowF();
    const uint32_t now = (uint32_t)nowf;
    if (nowf > 30000)
    {
      CHECKF(false, "the run did not end (our frame %d, Dolphin's %d)", ls.frame, gekko_current_frame(s));
      break;
    }
    // ---- Dolphin: one pass a frame, its time sync slowing it when ahead (UpdateTimeSync, roughly)
    DolphinReceive();
    gekko_network_poll(s);
    if (nowf >= dolphin_next)
    {
      const float ahead = gekko_frames_ahead(s);
      double period = FRAME_MS;
      if (ahead * FRAME_MS > 8.0)
        period *= 1.0 + std::min(ahead / 30.0, 0.1);
      dolphin_next += period;
      const int cf = gekko_current_frame(s);
      uint8_t pad[INPUT];
      DolphinPad(cf < 0 ? 0 : cf, pad);
      gekko_add_local_input(s, local, pad);
      int n = 0;
      GekkoGameEvent** ev = gekko_update_session(s, &n);
      bool advanced = false;
      for (int i = 0; i < n; ++i)
      {
        GekkoGameEvent* e = ev[i];
        if (e->type == GekkoAdvanceEvent)
        {
          played[e->data.adv.frame] =
              std::vector<uint8_t>(e->data.adv.inputs, e->data.adv.inputs + e->data.adv.input_len);
          dstate = Step(dstate, e->data.adv.inputs, (int)e->data.adv.input_len);
          rollbacks += e->data.adv.rolling_back;
          advanced |= !e->data.adv.rolling_back;
        }
        else if (e->type == GekkoSaveEvent)
        {
          *e->data.save.checksum = dstate;
          *e->data.save.state_len = sizeof(dstate);
          std::memcpy(e->data.save.state, &dstate, sizeof(dstate));
        }
        else if (e->type == GekkoLoadEvent)
        {
          std::memcpy(&dstate, e->data.load.state, sizeof(dstate));
        }
      }
      dolphin_skips += !advanced && started;
      if (started)
      {
        ahead_sum += ahead;
        ++ahead_n;
        ahead_min = std::min<double>(ahead_min, ahead);
        ahead_max = std::max<double>(ahead_max, ahead);
      }
    }
    int n = 0;
    GekkoSessionEvent** se = gekko_session_events(s, &n);
    for (int i = 0; i < n; ++i)
    {
      switch (se[i]->type)
      {
      case GekkoPlayerConnected:
        connected += se[i]->data.connected.handle == remote;
        break;
      case GekkoSessionStarted:
        ++started;
        break;
      case GekkoPlayerDisconnected:
        disconnected += se[i]->data.disconnected.handle == remote;
        break;
      case GekkoDesyncDetected:
        if (!desyncs)
          desync_frame = se[i]->data.desynced.frame;
        ++desyncs;
        break;
      default:
        break;
      }
    }
    FlushDolphinBundle();
    if (kind == Run::Silent && !net.dolphin_silent && gekko_current_frame(s) >= SILENT_FRAME)
    {
      net.dolphin_silent = true;
      silent_since = now;
    }

    // ---- us: bo_session's order: the network, then a loop top when its retrace has come
    OurReceive(ls);
    const int st = bo_ls_poll(&ls, now);
    FlushOurs(ls);
    if (!started_ours && ls.link.connected)
    {
      // the start barrier: both start their frame 0 about together (here: when we connect)
      started_ours = true;
      bo_ls_start(&ls, now);
      our_next = nowf;
    }
    if (st == BO_LS_DISCONNECTED && !dropped_at)
      dropped_at = now;
    if (started_ours && !dropped_at && !disconnect_at && nowf >= our_next)
    {
      const int32_t f = ls.frame;
      if (f >= 1 && crc_done < f - 1)
      {
        bo_ls_checksum(&ls, f - 1, ostate);
        crc_done = f - 1;
      }
      uint8_t pad[INPUT];
      OurPad(samples, pad);
      bo_ls_add_local(&ls, pad);
      if (bo_ls_ready(&ls))
      {
        ++samples;
        uint8_t mine[INPUT], theirs[INPUT], both[2 * INPUT];
        bo_ls_inputs(&ls, mine, theirs);
        std::memcpy(both, theirs, INPUT);  // handle 0: Dolphin, the host
        std::memcpy(both + INPUT, mine, INPUT);
        ostate = Step(ostate, both, sizeof(both));
        if (kind == Run::Desync && f == BAD_FRAME)
          ostate ^= 0x1234;
        our_played_local[f] = std::vector<uint8_t>(mine, mine + INPUT);
        uint8_t want[INPUT];
        DolphinPad(f - 2, want);  // Dolphin's delay 2: its first two frames empty
        if (f < 2)
          std::memset(want, 0, INPUT);
        theirs_ok += std::memcmp(theirs, want, INPUT) == 0;
        bo_ls_advance(&ls);
        ++ran;
        if (waiting)
        {
          const double w = nowf - wait_since;
          wait_ms += w;
          wait_max = std::max(wait_max, w);
          waiting = false;
        }
        // the next retrace
        our_next += FRAME_MS;
        if (our_next < nowf)
          our_next += FRAME_MS * (int)((nowf - our_next) / FRAME_MS + 1);
      }
      else
      {
        // a sample that did not make a frame is not a new sample (the same pad next time)
        if (!waiting)
        {
          waiting = true;
          wait_since = nowf;
          ++waits;
        }
      }
    }
    if (kind != Run::Silent && ls.frame >= END && !disconnect_at)
    {
      disconnect_at = now;
      bo_ls_disconnect(&ls);
      FlushOurs(ls);
    }
    if (disconnect_at && (disconnected || now - disconnect_at > 2000))
      break;
    if (dropped_at)
    {
      our_state_at_drop = ls.frame;
      if (kind != Run::Silent)
        std::printf("   dropped at our frame %d: %s\n", ls.frame, ls.drop_reason);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  CHECKF(connected == 1 && started == 1, "connected %d, started %d", connected, started);
  const char* name = kind == Run::Clean ? "clean" : kind == Run::Desync ? "desync" : "silent";
  std::printf("   [%s, %d+%d ms each way, %d%% loss, our delay %d]\n", name, latency, jitter, loss, our_delay);

  // inputs: Dolphin's confirmed frames played the inputs we ran with, and we ran Dolphin's
  const int confirmed = gekko_confirmed_frame(s);
  int checked = 0, ours_ok = 0, wrong_at = -1;
  for (int f = 0; f <= confirmed && f < ls.frame; ++f)
  {
    const auto it = played.find(f);
    const auto mine = our_played_local.find(f);
    if (it == played.end() || mine == our_played_local.end())
      continue;
    ++checked;
    const bool same = std::memcmp(it->second.data() + INPUT, mine->second.data(), INPUT) == 0;
    ours_ok += same;
    wrong_at = same ? wrong_at : f;
  }
  // (the last one may have been confirmed too late for Dolphin to run it again before we stopped)
  CHECKF((ours_ok == checked || (ours_ok == checked - 1 && wrong_at == checked - 1)) && checked > 100, "our inputs in %d of %d confirmed frames (not in %d; confirmed to %d)",
         ours_ok, checked, wrong_at, confirmed);
  CHECKF(theirs_ok == ran, "Dolphin's inputs in %d of the %d frames we ran", theirs_ok, ran);
  std::printf("   inputs: %d frames both ran with the same inputs; we ran %d frames, waited for Dolphin "
              "%d times (%.0f ms in all, longest %.0f ms); Dolphin rolled back %d frames, held %d passes\n",
              checked, ran, waits, wait_ms, wait_max, rollbacks, dolphin_skips);
  std::printf("   Dolphin's frames ahead of us: avg %.2f, %.2f..%.2f; the advantage Dolphin reported "
              "to us %d..%d; ping %d ms\n",
              ahead_n ? ahead_sum / ahead_n : 0.0, ahead_min, ahead_max, ls.adv_min, ls.adv_max, ls.rtt_ms);

  if (kind == Run::Clean)
  {
    CHECKF(desyncs == 0 && ls.state != BO_LS_DESYNC, "desyncs: Dolphin %d, ours state %d (frame %d)", desyncs,
           ls.state, ls.desync_frame);
    CHECKF(ls.health_compared > 300, "checksums we compared: %u", ls.health_compared);
    CHECKF(ls.health_sent >= END - 10, "our newest checksum sent: frame %d", ls.health_sent);
    CHECK(ls.acked >= END - 10 && ls.acks_in > 0 && ls.acks_sent > 0);
    CHECK(ls.pings_echoed > 0 && ls.echoes_in > 0 && ls.rtt_ms >= 2 * latency - 2);
    CHECKF(disconnected == 1, "Dolphin saw our Disconnect: %d", disconnected);
    CHECKF(waits * 10 < ran, "we waited %d times in %d frames", waits, ran);
    std::printf("   checksums: we compared %u of Dolphin's (%u came, %u too old), no desync either "
                "side; acks %u in / %u out; inputs %u msgs (%u repeats); our Disconnect ended our player\n",
                ls.health_compared, ls.health_in, ls.late_dropped, ls.acks_in, ls.acks_sent,
                ls.inputs_sent, ls.inputs_resent);
  }
  else if (kind == Run::Desync)
  {
    CHECKF(ls.state == BO_LS_DESYNC && ls.desync_frame >= BAD_FRAME && ls.desync_frame <= BAD_FRAME + 3, "our desync: state %d frame %d",
           ls.state, ls.desync_frame);
    CHECKF(desyncs >= 1 && desync_frame >= BAD_FRAME && desync_frame <= BAD_FRAME + 3, "Dolphin's desync: %d events, first frame %d", desyncs,
           desync_frame);
    std::printf("   desync: both sides report frame %d (ours %08x, Dolphin's %08x)\n", ls.desync_frame,
                ls.desync_ours, ls.desync_theirs);
  }
  else
  {
    const uint32_t after = dropped_at - silent_since;
    CHECKF(dropped_at && after >= SILENCE_MS - 50 && after < SILENCE_MS + 500,
           "dropped %u ms after Dolphin went silent", after);
    CHECK(!std::strcmp(ls.drop_reason, "peer timed out"));
    std::printf("   silent: Dolphin went silent at its frame %d; we dropped it %u ms later (timeout %u ms) "
                "at our frame %d\n",
                SILENT_FRAME, after, SILENCE_MS, our_state_at_drop);
  }
  gekko_destroy(&s);
}
}  // namespace

void test_lockstep()
{
  RunOne(Run::Clean, 12, 6, 3, 2);
  RunOne(Run::Clean, 45, 15, 5, 4);  // delay 4 (67 ms) covers 45 + 15 ms one way
  RunOne(Run::Desync, 12, 6, 3, 2);
  RunOne(Run::Silent, 12, 6, 0, 2);
}
