// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// bo_gekko against GekkoNet's own wire code: every message type serialized by zpp_bits on
// Gekko::NetPacket (as MessageSystem::SendDataTo / SendDataToAll do) must equal bo_gekko_encode's
// bytes, each side must decode the other's (with HandleData's alloc_limit), and broken or random
// bytes must be refused by both or by neither, with the same fields when taken. Input compression
// against Gekko::Compression.
#include <cstring>
#include <variant>

#include "net.h"
#include "compression.h"
#include "zpp/zpp_bits.h"

extern "C" {
#include "bo_gekko.h"
}
#include "test_util.h"

namespace
{
constexpr uint32_t MAX_PACKET = 16 * 1024;  // backend.h MAX_PACKET_SIZE

std::vector<uint8_t> TheirEncode(const Gekko::NetPacket& p)
{
  std::vector<uint8_t> b;
  zpp::bits::out out(b);
  const auto r = out(p.header, p.body);
  CHECK(!zpp::bits::failure(r));
  return b;
}

// SendDataToAll: the body serialized on its own, appended to the header's bytes.
std::vector<uint8_t> TheirEncodeSplit(const Gekko::NetPacket& p)
{
  std::vector<uint8_t> body, b;
  zpp::bits::out bo(body);
  CHECK(!zpp::bits::failure(bo(p.body)));
  zpp::bits::out out(b);
  CHECK(!zpp::bits::failure(out(p.header)));
  b.insert(b.end(), body.begin(), body.end());
  return b;
}

// MessageSystem::HandleData's decode.
bool TheirDecode(const std::vector<uint8_t>& bytes, Gekko::NetPacket& p)
{
  std::vector<uint8_t> buf = bytes;
  zpp::bits::in in(buf, zpp::bits::alloc_limit<MAX_PACKET>{});
  try
  {
    return bytes.size() <= MAX_PACKET && !zpp::bits::failure(in(p.header, p.body));
  }
  catch (const std::exception&)
  {
    return false;
  }
}

// zpp_bits reads a bool as its byte (memcpy): any non-zero byte is "true" to GekkoNet's
// `if (body->compressed)` / `if (!body->received)`, so compare the byte, not the bool.
bool Truthy(const bool& b)
{
  uint8_t raw;
  std::memcpy(&raw, &b, 1);
  return raw != 0;
}

bool SameVec(const std::vector<u8>& v, const uint8_t* p, uint32_t n)
{
  return v.size() == n && (n == 0 || std::memcmp(v.data(), p, n) == 0);
}

// The same message on both sides?
bool Same(const Gekko::NetPacket& p, const BoGekkoMsg& m)
{
  if (p.header.type != m.type || p.header.magic != m.magic || p.body.index() != m.body)
    return false;
  switch (m.body)
  {
  case BO_GB_INPUT:
  {
    const auto& b = std::get<Gekko::InputMsg>(p.body);
    return b.start_frame == m.u.input.start_frame && b.input_count == m.u.input.input_count &&
           b.total_size == m.u.input.total_size && Truthy(b.compressed) == (m.u.input.compressed != 0) &&
           SameVec(b.inputs, m.u.input.inputs, m.u.input.inputs_len);
  }
  case BO_GB_INPUT_ACK:
  {
    const auto& b = std::get<Gekko::InputAckMsg>(p.body);
    return b.ack_frame == m.u.ack.ack_frame && b.frame_advantage == m.u.ack.frame_advantage;
  }
  case BO_GB_SYNC:
    return std::get<Gekko::SyncMsg>(p.body).rng_data == m.u.sync.rng_data;
  case BO_GB_SESSION_HEALTH:
  {
    const auto& b = std::get<Gekko::SessionHealthMsg>(p.body);
    return b.frame == m.u.health.frame && b.checksum == m.u.health.checksum;
  }
  case BO_GB_NETWORK_HEALTH:
  {
    const auto& b = std::get<Gekko::NetworkHealthMsg>(p.body);
    return b.send_time == m.u.net.send_time && Truthy(b.received) == (m.u.net.received != 0);
  }
  case BO_GB_DISCONNECT:
    return true;
  case BO_GB_DISCONNECT_CLAIM:
  {
    const auto& b = std::get<Gekko::DisconnectClaimMsg>(p.body);
    return b.player == m.u.claim.player && b.start_frame == m.u.claim.start_frame &&
           b.last_frame == m.u.claim.last_frame &&
           SameVec(b.inputs, m.u.claim.inputs, m.u.claim.inputs_len);
  }
  }
  return false;
}

struct Case
{
  const char* name;
  Gekko::NetPacket p;
  BoGekkoMsg m;
};

std::vector<uint8_t> Pads(int frames, uint32_t seed)
{
  // gfPadStatus-like: mostly the same from frame to frame, a few bytes changing.
  Rng r(seed);
  std::vector<uint8_t> v(static_cast<size_t>(frames) * 0x40);
  for (int f = 0; f < frames; ++f)
  {
    for (int i = 0; i < 0x40; ++i)
      v[f * 0x40 + i] = f == 0 ? static_cast<uint8_t>(r.below(4) ? 0 : r.next()) : v[(f - 1) * 0x40 + i];
    v[f * 0x40 + 3] = static_cast<uint8_t>(r.next());
    if (r.below(3) == 0)
      v[f * 0x40 + 0x10 + r.below(8)] ^= 0x40;
  }
  return v;
}

void RoundTrip(const Case& c, bool print)
{
  uint8_t ours[MAX_PACKET + 64];
  const uint32_t n = bo_gekko_encode(&c.m, ours, sizeof(ours));
  const std::vector<uint8_t> theirs = TheirEncode(c.p);
  CHECKF(SameVec(theirs, ours, n), "%s: zpp_bits %s, ours %s", c.name, hex(theirs).c_str(),
         hex(ours, n).c_str());
  CHECKF(TheirEncodeSplit(c.p) == theirs, "%s: SendDataToAll's bytes differ", c.name);
  if (print)
    std::printf("   %-26s %s\n", c.name, hex(theirs).c_str());
  // ours -> their decoder
  Gekko::NetPacket p;
  CHECKF(TheirDecode(std::vector<uint8_t>(ours, ours + n), p) && Same(p, c.m),
         "%s: zpp_bits does not read our bytes back", c.name);
  // theirs -> our decoder
  BoGekkoMsg m;
  CHECKF(bo_gekko_decode(theirs.data(), static_cast<uint32_t>(theirs.size()), &m) == 0 && Same(c.p, m),
         "%s: we do not read zpp_bits' bytes back", c.name);
}

void Compression()
{
  int cases = 0, compressed = 0;
  for (uint32_t seed = 1; seed <= 400; ++seed)
  {
    Rng r(seed);
    const int frames = 1 + static_cast<int>(r.below(16));
    std::vector<uint8_t> raw = Pads(frames, seed);
    if (seed % 5 == 0)  // incompressible
      for (auto& b : raw)
        b = static_cast<uint8_t>(r.next());
    if (seed == 400)
      raw.clear();
    // SendInputsToPeer's choice
    std::vector<uint8_t> want = raw;
    bool want_c = false;
    auto delta = Gekko::Compression::DeltaEncode(raw.data(), (u32)raw.size(), 0x40);
    auto rle = Gekko::Compression::RLEEncode(delta.data(), (u32)delta.size());
    if (rle.size() < raw.size())
    {
      want = rle;
      want_c = true;
    }
    std::vector<uint8_t> out(raw.size() + 2);
    uint8_t c = 2;
    const uint32_t n = bo_gekko_pack_inputs(raw.data(), (uint32_t)raw.size(), 0x40, out.data(), &c);
    CHECKF(c == (want_c ? 1 : 0) && SameVec(want, out.data(), n), "seed %u: pack differs", seed);
    // OnInputs' way back, on their bytes
    if (want_c)
    {
      std::vector<uint8_t> back(MAX_PACKET);
      const int32_t m = bo_gekko_unpack_inputs(want.data(), (uint32_t)want.size(), 0x40, back.data(), MAX_PACKET);
      CHECKF(m == (int32_t)raw.size() && std::memcmp(back.data(), raw.data(), raw.size()) == 0,
             "seed %u: unpack differs", seed);
      ++compressed;
    }
    ++cases;
  }
  // Malformed compressed inputs: OnInputs drops (odd length, nothing decoded from something,
  // more than MAX_PACKET_SIZE) exactly where we return -1; otherwise the same bytes.
  int dropped = 0;
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    std::vector<uint8_t> in(r.below(300));
    for (auto& b : in)
      b = static_cast<uint8_t>(r.below(4) == 0 ? 0 : r.next());
    if (seed % 7 == 0)  // runs long enough to pass 16 KiB
    {
      in.assign(2 * (66 + r.below(4)), 0xFF);
    }
    bool their_drop = in.size() % 2 != 0;
    std::vector<uint8_t> theirs;
    if (!their_drop)
    {
      auto d = Gekko::Compression::RLEDecode(in.data(), (u32)in.size(), MAX_PACKET);
      their_drop = d.empty() && !in.empty();
      if (!their_drop)
        theirs = Gekko::Compression::DeltaDecode(d.data(), (u32)d.size(), 0x40);
    }
    std::vector<uint8_t> out(MAX_PACKET);
    const int32_t n = bo_gekko_unpack_inputs(in.data(), (uint32_t)in.size(), 0x40, out.data(), MAX_PACKET);
    CHECKF((n < 0) == their_drop, "seed %u: drop differs (ours %d)", seed, n);
    if (n >= 0 && !their_drop)
      CHECKF(SameVec(theirs, out.data(), (uint32_t)n), "seed %u: unpacked bytes differ", seed);
    dropped += their_drop;
  }
  std::printf("   compression: %d packs (%d compressed) and 3000 unpacks (%d dropped) match GekkoNet\n",
              cases, compressed, dropped);
}

// Random and broken bytes: both refuse, or both take with the same fields.
void Fuzz(const std::vector<std::vector<uint8_t>>& valid)
{
  int taken = 0, refused = 0;
  for (uint32_t seed = 1; seed <= 20000; ++seed)
  {
    Rng r(seed);
    std::vector<uint8_t> b = valid[r.below((uint32_t)valid.size())];
    switch (r.below(5))
    {
    case 0:  // cut short
      b.resize(r.below((uint32_t)b.size() + 1));
      break;
    case 1:  // a byte changed
      if (!b.empty())
        b[r.below((uint32_t)b.size())] = static_cast<uint8_t>(r.next());
      break;
    case 2:  // the variant index
      if (b.size() > 3)
        b[3] = static_cast<uint8_t>(r.below(10));
      break;
    case 3:  // a vector size (inputs at 12, claim inputs at 16)
      if (b.size() >= 20)
      {
        const uint32_t at = b[3] == 0 ? 13 : 16;
        const uint32_t v = r.below(3) == 0 ? 0xFFFFFFF0u + r.below(16) : r.below(17000);
        std::memcpy(&b[at], &v, 4);
      }
      break;
    default:  // random
      b.resize(r.below(40));
      for (auto& x : b)
        x = static_cast<uint8_t>(r.next());
    }
    Gekko::NetPacket p;
    const bool theirs = TheirDecode(b, p);
    BoGekkoMsg m;
    const bool ours = bo_gekko_decode(b.data(), (uint32_t)b.size(), &m) == 0;
    CHECKF(theirs == ours, "seed %u: zpp_bits %s, ours %s: %s", seed, theirs ? "takes" : "refuses",
           ours ? "takes" : "refuses", hex(b).c_str());
    if (theirs && ours)
      CHECKF(Same(p, m), "seed %u: fields differ", seed);
    (theirs ? taken : refused)++;
  }
  std::printf("   20000 mutated/random packets: %d taken, %d refused, both decoders agree\n", taken,
              refused);
}
}  // namespace

void test_gekko()
{
  static std::vector<uint8_t> raw2 = Pads(2, 7), raw3 = Pads(3, 9), claim = Pads(3, 11);
  static uint8_t packed[0x40 * 3];
  uint8_t was_c = 0;
  const uint32_t packed_n = bo_gekko_pack_inputs(raw3.data(), (uint32_t)raw3.size(), 0x40, packed, &was_c);
  CHECK(was_c == 1);

  std::vector<Case> cases;
  auto add = [&](const char* name, Gekko::PacketType type, u16 magic, Gekko::MsgBody body) {
    Case c{name, {}, {}};
    c.p.header.type = type;
    c.p.header.magic = magic;
    c.p.body = std::move(body);
    c.m.type = static_cast<uint8_t>(type);
    c.m.magic = magic;
    c.m.body = static_cast<uint8_t>(c.p.body.index());
    cases.push_back(std::move(c));
    return &cases.back();
  };
  {
    Gekko::InputMsg in{123, 2, (u16)raw2.size(), false, raw2};
    Case* c = add("Inputs (raw)", Gekko::Inputs, 0x1234, in);
    c->m.u.input = {123, 2, (uint16_t)raw2.size(), 0, raw2.data(), (uint32_t)raw2.size()};
  }
  {
    Gekko::InputMsg in{-1, 3, (u16)packed_n, true, std::vector<u8>(packed, packed + packed_n)};
    Case* c = add("Inputs (delta+RLE)", Gekko::Inputs, 0xFFFF, in);
    c->m.u.input = {-1, 3, (uint16_t)packed_n, 1, packed, packed_n};
  }
  {
    Gekko::InputMsg in{0, 0, 0, false, {}};
    Case* c = add("Inputs (empty)", Gekko::Inputs, 1, in);
    c->m.u.input = {0, 0, 0, 0, nullptr, 0};
  }
  {
    Gekko::InputMsg in{77, 2, (u16)raw2.size(), false, raw2};
    Case* c = add("SpectatorInputs", Gekko::SpectatorInputs, 0x0102, in);
    c->m.u.input = {77, 2, (uint16_t)raw2.size(), 0, raw2.data(), (uint32_t)raw2.size()};
  }
  {
    Case* c = add("InputAck", Gekko::InputAck, 0xBEEF, Gekko::InputAckMsg{4567, -3});
    c->m.u.ack = {4567, -3};
  }
  {
    Case* c = add("InputAck (advantage 127)", Gekko::InputAck, 0x00FF, Gekko::InputAckMsg{-1, 127});
    c->m.u.ack = {-1, 127};
  }
  {
    Case* c = add("SyncRequest", Gekko::SyncRequest, 0, Gekko::SyncMsg{0xBEEF});
    c->m.u.sync.rng_data = 0xBEEF;
  }
  {
    Case* c = add("SyncResponse", Gekko::SyncResponse, 0x1234, Gekko::SyncMsg{0x00AB});
    c->m.u.sync.rng_data = 0x00AB;
  }
  {
    Case* c = add("SessionHealth", Gekko::SessionHealth, 0x4321, Gekko::SessionHealthMsg{1000, 0xDEADBEEF});
    c->m.u.health = {1000, 0xDEADBEEF};
  }
  {
    Case* c = add("NetworkHealth (ping)", Gekko::NetworkHealth, 0x4321,
                  Gekko::NetworkHealthMsg{0x0123456789ABCDEFull, false});
    c->m.u.net = {0x0123456789ABCDEFull, 0};
  }
  {
    Case* c = add("NetworkHealth (echo)", Gekko::NetworkHealth, 0x4321,
                  Gekko::NetworkHealthMsg{1766000000123ull, true});
    c->m.u.net = {1766000000123ull, 1};
  }
  add("Disconnect", Gekko::Disconnect, 0x7777, Gekko::DisconnectMsg{});
  {
    Gekko::DisconnectClaimMsg d{1, 10, 12, claim};
    Case* c = add("DisconnectClaim", Gekko::DisconnectClaim, 0x5555, d);
    c->m.u.claim = {1, 10, 12, claim.data(), (uint32_t)claim.size()};
  }
  std::vector<std::vector<uint8_t>> valid;
  for (const auto& c : cases)
  {
    RoundTrip(c, std::strcmp(c.name, "Inputs (raw)") != 0);
    valid.push_back(TheirEncode(c.p));
  }
  // A type and a body that do not belong together travel all the same (GekkoNet ignores such a
  // body): we never write one, but read it as zpp_bits does.
  {
    Gekko::NetPacket p;
    p.header.type = Gekko::SessionHealth;
    p.header.magic = 9;
    p.body = Gekko::InputAckMsg{5, 1};
    const auto b = TheirEncode(p);
    BoGekkoMsg m;
    CHECK(bo_gekko_decode(b.data(), (uint32_t)b.size(), &m) == 0 && m.type == BO_G_SESSION_HEALTH &&
          m.body == BO_GB_INPUT_ACK && Same(p, m));
    valid.push_back(b);
  }
  Compression();
  Fuzz(valid);
}
