// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// A real GekkoNet game session (Brawl Online's GekkoLib, configured as GameplaySession's
// CreateGekko configures it for a 1v1 on the PC side) against a delay-based peer built from our C
// alone (bo_gekko for messages and the connect handshake, bo_frame for 'G'/'B' datagrams). Between
// them a pretend network with latency and loss; on the Dolphin side the datagrams go through
// PeerData's real bundle code as GameplaySession's GekkoSend / NetThread do.
//
// Checked: the handshake reaches GekkoPlayerConnected and GekkoSessionStarted; every frame Dolphin
// confirms played our inputs, and we got Dolphin's; both acks move; Dolphin's SessionHealth equals
// what our side computes for the same frames, ours raises no desync until we send a wrong one, and
// then exactly that one; NetworkHealth both ways (Dolphin's ping is measured, ours is echoed);
// our Disconnect ends the player.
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
}
#include "test_util.h"

namespace PD = Gprb::PeerData;

namespace
{
constexpr int INPUT = 0x40;
constexpr int DOLPHIN_DELAY = 2, OUR_DELAY = 2;
constexpr int LATENCY_MS = 12;
constexpr int WRONG_FRAME = 300, END_FRAME = 360;

using Clock = std::chrono::steady_clock;
Clock::time_point t0;  // the session's start
uint32_t NowMs()
{
  return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

struct Packet
{
  uint32_t at;
  std::vector<uint8_t> data;
};

struct Net
{
  std::deque<Packet> to_dolphin, to_us;  // datagrams in flight
  std::deque<std::vector<uint8_t>> gekko_rx;  // what GameplaySession queues for GekkoReceive
  std::vector<u8> bundle;  // GekkoSend's bundle while a GekkoBatch is open
  std::vector<GekkoNetResult*> rx_ptrs;
  Rng loss{99};
  int lost = 0, sent = 0;
  bool lossy = true;
} g;

void Wire(std::deque<Packet>& q, std::vector<uint8_t> d)
{
  ++g.sent;
  if (g.lossy && g.loss.below(100) < 3)
  {
    ++g.lost;
    return;
  }
  q.push_back({NowMs() + LATENCY_MS, std::move(d)});
}

// GameplaySession's FlushGekkoBundle: one message as 'G', more as the 'B' datagram.
void FlushDolphinBundle()
{
  if (g.bundle.empty())
    return;
  const auto msgs = PD::SplitGekkoBundle(g.bundle.data(), g.bundle.size());
  if (msgs && msgs->size() == 1)
  {
    std::vector<uint8_t> pkt((*msgs)[0].size() + 1);
    pkt[0] = 'G';
    std::memcpy(pkt.data() + 1, (*msgs)[0].data(), (*msgs)[0].size());
    Wire(g.to_us, pkt);
  }
  else
  {
    Wire(g.to_us, g.bundle);
  }
  g.bundle.clear();
}

int g_bad_addr = 0;

// GameplaySession's GekkoSend inside a GekkoBatch, to a peer whose state has "gb".
void Send(GekkoNetAddress* addr, const char* data, int length)
{
  if (!addr || addr->size != 2 || std::memcmp(addr->data, "p1", 2) != 0)
    ++g_bad_addr;
  const auto* msg = reinterpret_cast<const u8*>(data);
  if (PD::AppendGekkoBundle(g.bundle, msg, (size_t)length))
    return;
  FlushDolphinBundle();
  if (PD::AppendGekkoBundle(g.bundle, msg, (size_t)length))
    return;
  std::vector<uint8_t> pkt((size_t)length + 1);
  pkt[0] = 'G';
  std::memcpy(pkt.data() + 1, data, (size_t)length);
  Wire(g.to_us, pkt);
}

// GameplaySession's GekkoReceive: each message with the sender's port as its address ("p1").
GekkoNetResult** Receive(int* length)
{
  g.rx_ptrs.clear();
  while (!g.gekko_rx.empty())
  {
    const auto& pkt = g.gekko_rx.front();
    auto* r = static_cast<GekkoNetResult*>(std::malloc(sizeof(GekkoNetResult)));
    r->data_len = (unsigned)pkt.size();
    r->data = std::malloc(pkt.size() ? pkt.size() : 1);
    std::memcpy(r->data, pkt.data(), pkt.size());
    r->addr.data = std::malloc(2);
    std::memcpy(r->addr.data, "p1", 2);
    r->addr.size = 2;
    g.rx_ptrs.push_back(r);
    g.gekko_rx.pop_front();
  }
  *length = (int)g.rx_ptrs.size();
  return g.rx_ptrs.data();
}

void Free(void* p)
{
  std::free(p);
}

// GameplaySession's NetThread for what reached Dolphin: 'G' and 'B' to GekkoNet.
int g_bad_bundles = 0;
void DolphinReceive()
{
  const uint32_t now = NowMs();
  while (!g.to_dolphin.empty() && g.to_dolphin.front().at <= now)
  {
    auto d = std::move(g.to_dolphin.front().data);
    g.to_dolphin.pop_front();
    if (d.size() > 1 && d[0] == 'G')
      g.gekko_rx.emplace_back(d.begin() + 1, d.end());
    else if (const auto msgs = d[0] == 'B' ? PD::SplitGekkoBundle(d.data(), d.size()) : std::nullopt)
      for (const auto& m : *msgs)
        g.gekko_rx.push_back(m);
    else
      ++g_bad_bundles;
  }
}

// The pretend game: its state is a hash of every frame's inputs (both players, by handle).
uint32_t Step(uint32_t s, const uint8_t* inputs, int n)
{
  for (int i = 0; i < n; ++i)
    s = (s ^ inputs[i]) * 16777619u;
  return s;
}

void DolphinPad(int frame, uint8_t* pad)
{
  std::memset(pad, 0, INPUT);
  pad[0] = (uint8_t)(frame / 30);  // buttons: change now and then
  pad[2] = (uint8_t)(frame * 3);   // stick
  pad[3] = 0x80;
}

// Our input for frame f: the delay's first frames empty, then what we sampled OUR_DELAY earlier.
void OurInput(int f, uint8_t* pad)
{
  std::memset(pad, 0, INPUT);
  if (f < OUR_DELAY)
    return;
  const int c = f - OUR_DELAY;
  pad[0] = (uint8_t)(0x10 | (c / 17));
  pad[1] = (uint8_t)(c >> 8);
  pad[4] = (uint8_t)c;
  pad[0x3C] = 0x01;
}

struct Peer
{
  BoGekkoLink link{};
  std::map<int32_t, std::vector<uint8_t>> dolphin;  // Dolphin's inputs by frame
  int32_t have = -1;     // newest frame of Dolphin's with every one before it
  int32_t acked = -1;    // newest frame of ours Dolphin acked
  int32_t frame = 0;     // our next frame to play
  uint32_t state = 2166136261u;
  std::map<int32_t, uint32_t> checksums;  // after each frame we played
  std::vector<std::vector<uint8_t>> out;  // messages for this tick
  // what we saw
  int health_seen = 0, health_same = 0, health_late = 0;
  int acks_seen = 0, adv_min = 127, adv_max = -128;
  int pings_echoed = 0, echoes_back = 0;
  std::vector<uint64_t> our_pings;  // send times of our NetworkHealth
  int inputs_msgs = 0, compressed_msgs = 0, decode_failures = 0, foreign = 0;
  bool sent_wrong = false;
} p;

void Queue(BoGekkoMsg& m)
{
  uint8_t buf[BO_GEKKO_MAX_PACKET];
  const uint32_t n = bo_gekko_encode(&m, buf, sizeof(buf));
  CHECK(n > 0);
  p.out.emplace_back(buf, buf + n);
}

// Our datagrams for this tick, bundled as Dolphin takes them ('B', or 'G' for one).
void FlushOurs()
{
  uint8_t bundle[BO_BUNDLE_MAX];
  uint32_t len = 0;
  auto flush = [&]() {
    if (len == 0)
      return;
    BoBytes msgs[BO_BUNDLE_MAX_MSGS];
    if (bo_bundle_split(bundle, len, msgs) == 1)
    {
      std::vector<uint8_t> d(msgs[0].n + 1);
      d[0] = BO_DG_GEKKO;
      std::memcpy(d.data() + 1, msgs[0].p, msgs[0].n);
      Wire(g.to_dolphin, d);
    }
    else
    {
      Wire(g.to_dolphin, std::vector<uint8_t>(bundle, bundle + len));
    }
    len = 0;
  };
  for (const auto& m : p.out)
  {
    if (bo_bundle_append(bundle, &len, m.data(), (uint32_t)m.size()) == 0)
      continue;
    flush();
    if (bo_bundle_append(bundle, &len, m.data(), (uint32_t)m.size()) == 0)
      continue;
    std::vector<uint8_t> d(m.size() + 1);  // larger than a bundle holds
    d[0] = BO_DG_GEKKO;
    std::memcpy(d.data() + 1, m.data(), m.size());
    Wire(g.to_dolphin, d);
  }
  flush();
  p.out.clear();
}

void OnMessage(const uint8_t* data, uint32_t size)
{
  BoGekkoMsg m;
  if (bo_gekko_decode(data, size, &m) != 0)
  {
    ++p.decode_failures;
    return;
  }
  const uint32_t now = NowMs();
  BoGekkoMsg reply;
  int accept = 0;
  if (bo_gekko_link_on_msg(&p.link, &m, now, &reply, &accept))
    Queue(reply);
  if (!accept)
  {
    ++p.foreign;
    return;
  }
  switch (m.type)
  {
  case BO_G_INPUTS:
  {
    if (m.body != BO_GB_INPUT)
      return;
    ++p.inputs_msgs;
    uint8_t raw[BO_GEKKO_MAX_PACKET];
    int32_t n = (int32_t)m.u.input.inputs_len;
    if (m.u.input.compressed)
    {
      ++p.compressed_msgs;
      n = bo_gekko_unpack_inputs(m.u.input.inputs, m.u.input.inputs_len, INPUT, raw, sizeof(raw));
      if (n < 0)
        return;
    }
    else
    {
      std::memcpy(raw, m.u.input.inputs, (size_t)n);
    }
    if ((int64_t)m.u.input.input_count * INPUT > n)  // OnInputs' own check (one player)
      return;
    for (uint32_t i = 0; i < m.u.input.input_count; ++i)
      p.dolphin.emplace(m.u.input.start_frame + (int32_t)i,
                        std::vector<uint8_t>(raw + i * INPUT, raw + (i + 1) * INPUT));
    while (p.dolphin.count(p.have + 1))
      ++p.have;
    // HandleReceivedInputs: one ack for the newest frame, with our frame advantage
    BoGekkoMsg ack{};
    ack.type = BO_G_INPUT_ACK;
    ack.magic = p.link.peer_magic;
    ack.u.ack.ack_frame = p.have;
    ack.u.ack.frame_advantage = (int8_t)(p.frame - p.have + OUR_DELAY);
    if (p.have >= 0)
      Queue(ack);
    return;
  }
  case BO_G_INPUT_ACK:
    if (m.body != BO_GB_INPUT_ACK)
      return;
    ++p.acks_seen;
    if (m.u.ack.ack_frame > p.acked)
      p.acked = m.u.ack.ack_frame;
    if (m.u.ack.frame_advantage < p.adv_min)
      p.adv_min = m.u.ack.frame_advantage;
    if (m.u.ack.frame_advantage > p.adv_max)
      p.adv_max = m.u.ack.frame_advantage;
    return;
  case BO_G_SESSION_HEALTH:
  {
    if (m.body != BO_GB_SESSION_HEALTH)
      return;
    ++p.health_seen;
    const auto it = p.checksums.find(m.u.health.frame);
    if (it == p.checksums.end())
      ++p.health_late;  // a frame we have not played yet (Dolphin runs ahead of us)
    else if (it->second == m.u.health.checksum)
      ++p.health_same;
    else
      CHECKF(false, "Dolphin's checksum of frame %d is %08x, ours %08x", m.u.health.frame,
             m.u.health.checksum, it->second);
    return;
  }
  case BO_G_NETWORK_HEALTH:
    if (m.body != BO_GB_NETWORK_HEALTH)
      return;
    if (!m.u.net.received)
    {
      // echo it back, unchanged, with received set (OnNetworkHealth)
      BoGekkoMsg e{};
      e.type = BO_G_NETWORK_HEALTH;
      e.magic = p.link.peer_magic;
      e.u.net.send_time = m.u.net.send_time;
      e.u.net.received = 1;
      Queue(e);
      ++p.pings_echoed;
    }
    else
    {
      CHECK(std::find(p.our_pings.begin(), p.our_pings.end(), m.u.net.send_time) != p.our_pings.end());
      ++p.echoes_back;
    }
    return;
  }
}

void OurTick()
{
  const uint32_t now = NowMs();
  // what reached us
  while (!g.to_us.empty() && g.to_us.front().at <= now)
  {
    auto d = std::move(g.to_us.front().data);
    g.to_us.pop_front();
    if (d.size() > 1 && d[0] == BO_DG_GEKKO)
    {
      OnMessage(d.data() + 1, (uint32_t)d.size() - 1);
    }
    else if (!d.empty() && d[0] == BO_DG_BUNDLE)
    {
      BoBytes msgs[BO_BUNDLE_MAX_MSGS];
      const int n = bo_bundle_split(d.data(), (uint32_t)d.size(), msgs);
      CHECK(n > 0);
      for (int i = 0; i < n; ++i)
        OnMessage(msgs[i].p, msgs[i].n);
    }
  }
  BoGekkoMsg sync;
  if (bo_gekko_link_poll(&p.link, now, &sync))
    Queue(sync);
  if (p.link.connected)
  {
    // play the frames Dolphin's inputs have come for (a delay-based peer: no prediction)
    while (p.frame <= p.have && p.frame < END_FRAME + 40)
    {
      uint8_t both[2 * INPUT];
      std::memcpy(both, p.dolphin[p.frame].data(), INPUT);  // handle 0: Dolphin (P1)
      OurInput(p.frame, both + INPUT);                      // handle 1: us (P2)
      p.state = Step(p.state, both, sizeof(both));
      p.checksums[p.frame] = p.state;
      // the checksum of the frame (Dolphin sends its confirmed frames'; ours are all confirmed)
      BoGekkoMsg h{};
      h.type = BO_G_SESSION_HEALTH;
      h.magic = p.link.peer_magic;
      h.u.health.frame = p.frame;
      h.u.health.checksum = p.state;
      if (p.frame == WRONG_FRAME)
      {
        h.u.health.checksum ^= 0x5A5A5A5A;
        p.sent_wrong = true;
      }
      Queue(h);
      ++p.frame;
    }
    // every input Dolphin has not acked, 16 frames (1 KiB raw) a message
    const int32_t last = p.frame + OUR_DELAY;  // sampled now for frame + delay
    for (int32_t start = p.acked + 1; start <= last; start += BO_GEKKO_MAX_RAW_INPUTS / INPUT)
    {
      const int32_t count = std::min<int32_t>(BO_GEKKO_MAX_RAW_INPUTS / INPUT, last - start + 1);
      uint8_t raw[BO_GEKKO_MAX_RAW_INPUTS], packed[BO_GEKKO_MAX_RAW_INPUTS];
      for (int32_t i = 0; i < count; ++i)
        OurInput(start + i, raw + i * INPUT);
      uint8_t c = 0;
      const uint32_t n = bo_gekko_pack_inputs(raw, (uint32_t)count * INPUT, INPUT, packed, &c);
      BoGekkoMsg in{};
      in.type = BO_G_INPUTS;
      in.magic = p.link.peer_magic;
      in.u.input = {start, (uint16_t)count, (uint16_t)n, c, packed, n};
      Queue(in);
    }
    // our own ping (Dolphin's go every 500 ms)
    if (p.our_pings.empty() || p.our_pings.back() + 300 < now)
    {
      BoGekkoMsg nh{};
      nh.type = BO_G_NETWORK_HEALTH;
      nh.magic = p.link.peer_magic;
      nh.u.net.send_time = now;
      nh.u.net.received = 0;
      p.our_pings.push_back(now);
      Queue(nh);
    }
  }
  FlushOurs();
}
}  // namespace

void test_session()
{
  t0 = Clock::now();
  GekkoSession* s = nullptr;
  CHECK(gekko_create(&s, GekkoGameSession));
  // CreateGekko's configuration for a network match
  GekkoConfig cfg{};
  cfg.num_players = 2;
  cfg.max_spectators = 0;
  cfg.input_prediction_window = 7;  // MAX_ROLLBACK_FRAMES
  cfg.input_size = INPUT;           // INPUT_SIZE (Addr::PAD_STRIDE)
  cfg.state_size = sizeof(uint32_t);
  cfg.limited_saving = false;
  cfg.desync_detection = true;
  cfg.check_distance = 0;
  gekko_start(s, &cfg);
  GekkoNetAdapter adapter{Send, Receive, Free};
  gekko_net_adapter_set(s, &adapter);
  const int local = gekko_add_actor(s, GekkoLocalPlayer, nullptr);  // P1: the host, Dolphin
  GekkoNetAddress addr{const_cast<char*>("p1"), 2};
  const int remote = gekko_add_actor(s, GekkoRemotePlayer, &addr);  // P2: our Wii
  CHECK(local == 0 && remote == 1);
  gekko_set_local_delay(s, local, DOLPHIN_DELAY);
  gekko_set_disconnect_timeout(s, 5000);

  bo_gekko_link_init(&p.link, 0x2B2B);

  std::map<int32_t, std::vector<uint8_t>> played;  // Dolphin's last advance of each frame
  uint32_t state = 2166136261u;
  std::map<int32_t, uint32_t> saved;
  int connected = 0, started = 0, disconnected = 0, desyncs = 0, rollbacks = 0;
  int desync_frame = -1;
  uint32_t desync_remote = 0;
  uint32_t ms_connected = 0, ms_started = 0, our_connected_ms = 0;
  uint32_t disconnect_sent = 0;
  int last_ping = -1;
  float avg_ping = 0;
  int acked_frame = -1;

  for (int tick = 0; tick < 6000; ++tick)
  {
    const uint32_t now = NowMs();
    DolphinReceive();
    // One GekkoBatch around the frame's GekkoNet calls, as GameplaySession's loop
    gekko_network_poll(s);
    const int cf = gekko_current_frame(s);
    uint8_t pad[INPUT];
    DolphinPad(cf, pad);
    gekko_add_local_input(s, local, pad);
    int n = 0;
    GekkoGameEvent** ev = gekko_update_session(s, &n);
    for (int i = 0; i < n; ++i)
    {
      GekkoGameEvent* e = ev[i];
      if (e->type == GekkoAdvanceEvent)
      {
        played[e->data.adv.frame] = std::vector<uint8_t>(e->data.adv.inputs, e->data.adv.inputs + e->data.adv.input_len);
        state = Step(state, e->data.adv.inputs, (int)e->data.adv.input_len);
        rollbacks += e->data.adv.rolling_back;
      }
      else if (e->type == GekkoSaveEvent)
      {
        *e->data.save.checksum = state;
        *e->data.save.state_len = sizeof(state);
        std::memcpy(e->data.save.state, &state, sizeof(state));
        saved[e->data.save.frame] = state;
      }
      else if (e->type == GekkoLoadEvent)
      {
        std::memcpy(&state, e->data.load.state, sizeof(state));
      }
    }
    GekkoSessionEvent** se = gekko_session_events(s, &n);
    for (int i = 0; i < n; ++i)
    {
      switch (se[i]->type)
      {
      case GekkoPlayerConnected:
        connected += se[i]->data.connected.handle == remote;
        ms_connected = now;
        break;
      case GekkoSessionStarted:
        ++started;
        ms_started = now;
        break;
      case GekkoPlayerDisconnected:
        disconnected += se[i]->data.disconnected.handle == remote;
        break;
      case GekkoDesyncDetected:
        ++desyncs;
        desync_frame = se[i]->data.desynced.frame;
        desync_remote = se[i]->data.desynced.remote_checksum;
        CHECK(se[i]->data.desynced.remote_handle == remote);
        break;
      default:
        break;
      }
    }
    FlushDolphinBundle();  // the GekkoBatch closes

    OurTick();
    if (p.link.connected && !our_connected_ms)
      our_connected_ms = now;

    GekkoNetworkStats st{};
    gekko_network_stats(s, remote, &st);
    last_ping = st.last_ping;
    avg_ping = st.avg_ping;
    acked_frame = st.acked_frame;

    if (p.frame >= END_FRAME && !disconnect_sent)
      disconnect_sent = now;
    if (disconnect_sent && disconnect_sent + 100 > now)
    {
      BoGekkoMsg d{};
      d.type = BO_G_DISCONNECT;
      d.magic = p.link.peer_magic;
      Queue(d);
      FlushOurs();
    }
    if (disconnect_sent && (disconnected || disconnect_sent + 1000 < now))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }

  // the handshake
  CHECKF(connected == 1, "GekkoPlayerConnected for our handle: %d", connected);
  CHECKF(started == 1, "GekkoSessionStarted: %d", started);
  CHECK(p.link.connected && p.link.peer_magic != 0);
  CHECK(g_bad_addr == 0 && g_bad_bundles == 0 && p.decode_failures == 0);
  std::printf("   handshake: Dolphin connected us at %u ms, session started at %u ms; we counted it "
              "connected at %u ms (Dolphin's magic %04x, ours %04x)\n",
              ms_connected, ms_started, our_connected_ms, p.link.peer_magic, p.link.own_magic);

  // our inputs in every frame Dolphin confirmed
  const int confirmed = gekko_confirmed_frame(s);
  int ours_ok = 0, theirs_ok = 0, checked = 0;
  for (int f = 0; f <= confirmed && f < END_FRAME; ++f)
  {
    const auto it = played.find(f);
    if (it == played.end() || it->second.size() != 2 * INPUT)
      continue;
    ++checked;
    uint8_t want[INPUT];
    OurInput(f, want);
    ours_ok += std::memcmp(it->second.data() + INPUT, want, INPUT) == 0;
    const auto d = p.dolphin.find(f);
    theirs_ok += d != p.dolphin.end() && std::memcmp(d->second.data(), it->second.data(), INPUT) == 0;
  }
  CHECKF(checked >= END_FRAME - 20, "frames confirmed: %d (confirmed frame %d)", checked, confirmed);
  CHECKF(ours_ok == checked, "our inputs in %d of %d frames", ours_ok, checked);
  CHECKF(theirs_ok == checked, "Dolphin's inputs reached us for %d of %d frames", theirs_ok, checked);
  std::printf("   inputs: %d frames confirmed by Dolphin, each with our input; we got Dolphin's for "
              "all of them (%d Inputs messages, %d compressed); %d rollback frames on Dolphin\n",
              checked, p.inputs_msgs, p.compressed_msgs, rollbacks);

  // acks and frame advantage
  CHECK(p.acks_seen > 0 && p.acked >= END_FRAME - 10);
  CHECK(acked_frame >= END_FRAME - 10);
  CHECK(p.adv_min >= -20 && p.adv_max <= 30);
  std::printf("   acks: Dolphin acked our frame %d (%d acks, its frame advantage %d..%d); its stats "
              "show our ack of frame %d\n",
              p.acked, p.acks_seen, p.adv_min, p.adv_max, acked_frame);

  // checksums
  CHECK(p.health_seen > 0 && p.health_same > 100);
  CHECKF(desyncs == 1 && desync_frame == WRONG_FRAME, "desync events %d, frame %d", desyncs, desync_frame);
  CHECK(desync_remote == (p.checksums[WRONG_FRAME] ^ 0x5A5A5A5A));
  std::printf("   session health: %d of Dolphin's checksums equal ours (%d for frames we had not "
              "played yet); our wrong checksum of frame %d raised exactly one GekkoDesyncDetected\n",
              p.health_same, p.health_late, WRONG_FRAME);

  // network health
  CHECK(p.pings_echoed > 0 && p.echoes_back > 0);
  CHECKF(last_ping >= 2 * LATENCY_MS - 2 && avg_ping > 0, "Dolphin's ping %d (avg %.1f)", last_ping, avg_ping);
  std::printf("   network health: we echoed %d of Dolphin's, Dolphin echoed %d of ours; Dolphin "
              "measures %d ms (avg %.1f) over the pretend %d ms each way\n",
              p.pings_echoed, p.echoes_back, last_ping, avg_ping, LATENCY_MS);

  CHECKF(disconnected == 1, "GekkoPlayerDisconnected after our Disconnect: %d", disconnected);
  std::printf("   disconnect: our Disconnect message ended our player on Dolphin's side\n");
  std::printf("   pretend network: %d datagrams, %d lost (3%%)\n", g.sent, g.lost);
  gekko_destroy(&s);
}
