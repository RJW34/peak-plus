// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// bo_frame against Brawl Online's PeerData.cpp (linked whole, unchanged): control datagrams
// ('C' / 'F'), the reassembler fed the same piece streams, and 'B' bundles; ping layout.
#include <cstring>
#include <memory>
#include <string>

#include "BrawlOnline/Rollback/PeerData.h"

extern "C" {
#include "bo_frame.h"
}
#include "test_util.h"

namespace PD = Gprb::PeerData;

namespace
{
std::string Text(size_t n, uint32_t seed)
{
  Rng r(seed);
  std::string s(n, ' ');
  for (auto& c : s)
    c = static_cast<char>(' ' + r.below(95));
  return s;
}

void Datagrams()
{
  const size_t lens[] = {0, 1, 2, 546, 547, 548, 549, 1000, 1198, 1199, 1200, 1201, 2386, 2387, 5500,
                         16383, 16384, 16385, 20000};
  int compared = 0;
  for (size_t len : lens)
  {
    const std::string text = Text(len, (uint32_t)len);
    for (size_t maxd : {PD::MAX_DATAGRAM, PD::SMALL_DATAGRAM, size_t(700)})
    {
      for (size_t first : {size_t(0), size_t(1), size_t(3), size_t(40)})
      {
        const uint32_t id = 0xA1B2C3D4u + (uint32_t)first;
        const auto theirs = PD::ControlDatagrams(text, id, first, maxd);
        const uint32_t count = bo_control_count((uint32_t)len, (uint32_t)maxd);
        CHECKF(count == theirs.size(), "len %zu max %zu: %u datagrams, theirs %zu", len, maxd, count,
               theirs.size());
        for (uint32_t k = 0; k < count && k < theirs.size(); ++k)
        {
          uint8_t out[BO_DATAGRAM_MAX];
          const uint32_t n = bo_control_datagram(text.data(), (uint32_t)len, id, (uint32_t)first, k,
                                                 (uint32_t)maxd, out);
          CHECKF(n == theirs[k].size() && std::memcmp(out, theirs[k].data(), n) == 0,
                 "len %zu max %zu first %zu: datagram %u differs", len, maxd, first, k);
          ++compared;
        }
      }
    }
  }
  std::printf("   %d control datagrams byte-identical to PeerData::ControlDatagrams\n", compared);
}

// The same stream of 'F' packets (several sources, ids, copies starting further on, duplicates,
// reordering, broken pieces, more sources than slots) into both reassemblers: the same message out
// of each packet, or nothing from both.
void Reassembly()
{
  constexpr uint32_t SLOTS = 8;  // MAX_REASSEMBLY_SOURCES
  auto slots = std::make_unique<BoReasmSlot[]>(SLOTS);
  int packets = 0, messages = 0;
  for (uint32_t round = 1; round <= 60; ++round)
  {
    PD::ControlReassembler theirs;
    BoReasm ours;
    bo_reasm_init(&ours, slots.get(), SLOTS);
    Rng r(round);
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> stream;
    for (int msg = 0; msg < 30; ++msg)
    {
      const uint64_t source = (uint64_t)(0xC0A80100u + r.below(round % 3 == 0 ? 12 : 4)) << 16 | 0x6000;
      const size_t len = 1100 + r.below(15500);
      const std::string text = Text(len, round * 100 + msg);
      const size_t maxd = r.below(2) ? PD::MAX_DATAGRAM : PD::SMALL_DATAGRAM;
      const uint32_t id = r.below(4) ? r.next() : 7;
      const int copies = 1 + (int)r.below(3);
      for (int c = 0; c < copies; ++c)
      {
        auto d = PD::ControlDatagrams(text, id, c, maxd);
        for (auto& pkt : d)
        {
          if (r.below(6) == 0)
            continue;  // lost
          if (r.below(25) == 0)
            pkt[1 + r.below((uint32_t)pkt.size() - 1)] ^= static_cast<uint8_t>(1 + r.below(255));
          if (r.below(40) == 0)
            pkt.resize(1 + r.below((uint32_t)pkt.size()));
          stream.emplace_back(source, pkt);
          if (r.below(15) == 0)
            stream.emplace_back(source, pkt);  // duplicated
        }
      }
    }
    // some reordering, across sources too
    for (size_t i = 0; i + 1 < stream.size(); ++i)
      if (r.below(4) == 0)
        std::swap(stream[i], stream[i + 1 + r.below((uint32_t)std::min<size_t>(6, stream.size() - i - 1))]);
    for (const auto& [source, pkt] : stream)
    {
      const auto t = theirs.Add(source, pkt.data(), pkt.size());
      const uint8_t* text = nullptr;
      const uint32_t n = bo_reasm_add(&ours, source, pkt.data(), (uint32_t)pkt.size(), &text);
      CHECKF(t.has_value() == (n != 0), "round %u packet %d: theirs %s, ours %u", round, packets,
             t ? "complete" : "nothing", n);
      if (t && n)
        CHECKF(t->size() == n && std::memcmp(t->data(), text, n) == 0, "round %u: text differs", round);
      messages += t.has_value();
      ++packets;
    }
  }
  std::printf("   %d 'F' packets through both reassemblers: same %d messages out, same drops\n",
              packets, messages);
}

void Bundles()
{
  int appends = 0, splits = 0;
  for (uint32_t seed = 1; seed <= 300; ++seed)
  {
    Rng r(seed);
    std::vector<u8> theirs;
    uint8_t ours[BO_BUNDLE_MAX];
    uint32_t len = 0;
    for (int i = 0; i < 80; ++i)
    {
      std::vector<uint8_t> msg(r.below(4) == 0 ? r.below(400) : r.below(30));
      for (auto& b : msg)
        b = static_cast<uint8_t>(r.next());
      const bool t = PD::AppendGekkoBundle(theirs, msg.data(), msg.size());
      const int o = bo_bundle_append(ours, &len, msg.data(), (uint32_t)msg.size());
      CHECKF(t == (o == 0), "seed %u: append %d differs", seed, i);
      ++appends;
    }
    CHECK(theirs.size() == len && std::memcmp(theirs.data(), ours, len) == 0);
  }
  for (uint32_t seed = 1; seed <= 5000; ++seed)
  {
    Rng r(seed);
    std::vector<uint8_t> b;
    if (r.below(2))
    {
      // a real bundle, maybe broken
      std::vector<u8> t;
      const int n = 1 + (int)r.below(70);
      for (int i = 0; i < n; ++i)
      {
        std::vector<uint8_t> msg(1 + r.below(20), static_cast<uint8_t>(i));
        PD::AppendGekkoBundle(t, msg.data(), msg.size());
      }
      b = t;
      if (r.below(2) && b.size() > 1)
        b[1 + r.below((uint32_t)b.size() - 1)] = static_cast<uint8_t>(r.below(3) ? 0 : r.next());
      if (r.below(3) == 0)
        b.resize(r.below((uint32_t)b.size() + 1));
    }
    else
    {
      b.resize(r.below(64));
      for (auto& x : b)
        x = static_cast<uint8_t>(r.below(3) ? r.below(8) : r.next());
      if (!b.empty() && r.below(2))
        b[0] = 'B';
    }
    const auto t = PD::SplitGekkoBundle(b.data(), b.size());
    BoBytes out[BO_BUNDLE_MAX_MSGS];
    const int n = b.empty() ? -1 : bo_bundle_split(b.data(), (uint32_t)b.size(), out);
    CHECKF(t.has_value() == (n >= 0), "seed %u: split %s vs %d", seed, t ? "ok" : "refused", n);
    if (t && n >= 0)
    {
      bool same = (size_t)n == t->size();
      for (int i = 0; same && i < n; ++i)
        same = (*t)[i].size() == out[i].n && std::memcmp((*t)[i].data(), out[i].p, out[i].n) == 0;
      CHECKF(same, "seed %u: messages differ", seed);
    }
    ++splits;
  }
  std::printf("   %d bundle appends and %d splits agree with PeerData\n", appends, splits);
}

void Ping()
{
  // GameplaySession: 'P' then the sender's steady clock in us (memcpy of a u64: little-endian on
  // every PC Dolphin runs on); a 'P' is answered with the same bytes as 'Q'.
  uint8_t p[BO_PING_SIZE];
  bo_ping(p, 0x0102030405060708ull);
  const uint8_t want[BO_PING_SIZE] = {'P', 8, 7, 6, 5, 4, 3, 2, 1};
  CHECK(std::memcmp(p, want, sizeof(want)) == 0);
  uint64_t host = 0;
  std::memcpy(&host, p + 1, 8);  // what Dolphin reads back on this (little-endian) PC
  CHECK(host == 0x0102030405060708ull);
  p[0] = 'Q';
  CHECK(bo_pong_time(p) == 0x0102030405060708ull);
}
}  // namespace

void test_frame()
{
  Datagrams();
  Reassembly();
  Bundles();
  Ping();
}
