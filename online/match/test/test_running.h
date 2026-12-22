// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S4: the running match's functions in bo_start.c (bo_sanitize_pad, bo_keep_port_type,
// bo_holds_after_countdown, bo_frame_checksum, bo_game_set, bo_sudden_death_follows,
// bo_scene_shows_game_set, bo_quit_requested) against Brawl Online's own: PeerData::SanitizePad
// (linked), KeepPortType, HoldsAfterCountdown, FrameChecksum with ReadFighterFields / FightersCrc,
// IsGameSet, SuddenDeathFollows, SceneShowsGameSet and IsQuitRequested (extract_upstream.py copies
// them verbatim into upstream_start_fns.cpp). Included by test_start.cpp, which holds that
// translation unit's copy of the extracted functions and of the test's Up (Guest over an image).

namespace
{
// ------------------------------------------------------------------ the pads

// Words a pad's float field may hold: zero, the 1e6f border (0x49742400) and its neighbours, Inf,
// NaN of both signs and payloads, denormals, the largest floats, -0, and plain numbers.
const uint32_t kFloatBits[] = {0,          0x80000000, 0x3F800000, 0xBF800000, 0x49742400, 0x49742401,
                               0x49742399, 0xC9742400, 0xC9742401, 0x7F800000, 0xFF800000, 0x7F800001,
                               0x7FC00000, 0xFFC00000, 0x7FFFFFFF, 0xFFFFFFFF, 0x00000001, 0x007FFFFF,
                               0x7F7FFFFF, 0xFF7FFFFF, 0x4B189680, 0x497423FF, 0x42C80000, 0xC2C80000};

void RandomPad(Rng& r, uint8_t pad[0x40])
{
  for (u32 i = 0; i < 0x40; ++i)
    pad[i] = static_cast<uint8_t>(r.next());
  // mostly neutral pads with a few fields set, so each field's cases appear on their own
  if (r.below(2))
  {
    std::memset(pad, 0, 0x40);
    pad[2] = static_cast<uint8_t>(r.next()), pad[3] = static_cast<uint8_t>(r.next());
    pad[6] = pad[2], pad[7] = pad[3];
  }
  for (u32 off = 0x18; off <= 0x2C; off += 4)
  {
    if (r.below(3) == 0)
    {
      const uint32_t v = r.below(4) ? kFloatBits[r.below(sizeof(kFloatBits) / 4)] : r.next();
      pad[off] = static_cast<uint8_t>(v >> 24), pad[off + 1] = static_cast<uint8_t>(v >> 16);
      pad[off + 2] = static_cast<uint8_t>(v >> 8), pad[off + 3] = static_cast<uint8_t>(v);
    }
  }
  static const uint8_t errs[] = {0x00, 0xFF, 0xFE, 0xFD, 0x01, 0x02, 0x7F, 0x80, 0xFC, 0x03};
  if (r.below(3))
    pad[0x38] = r.below(4) ? errs[r.below(sizeof(errs))] : static_cast<uint8_t>(r.next());
  switch (r.below(5))
  {
  case 0:  // a valid type word, 0-3
    pad[0x3C] = pad[0x3D] = pad[0x3E] = 0, pad[0x3F] = static_cast<uint8_t>(r.below(4));
    break;
  case 1:  // the low byte out of range
    pad[0x3C] = pad[0x3D] = pad[0x3E] = 0, pad[0x3F] = static_cast<uint8_t>(4 + r.below(252));
    break;
  case 2:  // a high byte set
    pad[0x3C + r.below(3)] = static_cast<uint8_t>(1 + r.below(255)), pad[0x3F] = static_cast<uint8_t>(r.below(5));
    break;
  default:
    break;  // random
  }
}

void Sanitize()
{
  int n = 0, changed = 0;
  for (uint32_t seed = 1; seed <= 60000; ++seed)
  {
    Rng r(seed);
    uint8_t a[0x40], b[0x40], orig[0x40];
    RandomPad(r, a);
    std::memcpy(b, a, 0x40);
    std::memcpy(orig, a, 0x40);
    PD::SanitizePad(a);
    bo_sanitize_pad(b);
    CHECKF(std::memcmp(a, b, 0x40) == 0, "seed %u: in %s upstream %s ours %s", seed, hex(orig, 0x40).c_str(),
           hex(a, 0x40).c_str(), hex(b, 0x40).c_str());
    changed += std::memcmp(a, orig, 0x40) != 0;
    ++n;
  }
  // every float bit pattern at the 1e6 border, each of the six fields
  for (int sign = 0; sign < 2; ++sign)
  {
    for (uint32_t m = 0x49742300; m <= 0x49742500; ++m)
    {
      for (u32 off = 0x18; off <= 0x2C; off += 4)
      {
        uint8_t a[0x40] = {}, b[0x40];
        const uint32_t v = m | (sign ? 0x80000000u : 0);
        a[off] = static_cast<uint8_t>(v >> 24), a[off + 1] = static_cast<uint8_t>(v >> 16);
        a[off + 2] = static_cast<uint8_t>(v >> 8), a[off + 3] = static_cast<uint8_t>(v);
        std::memcpy(b, a, 0x40);
        PD::SanitizePad(a);
        bo_sanitize_pad(b);
        CHECKF(std::memcmp(a, b, 0x40) == 0, "border %08x at %02x", v, off);
        ++n;
      }
    }
  }
  // the exponent range's every value, with sampled mantissas
  Rng r(99);
  for (uint32_t e = 0; e < 512; ++e)
  {
    for (int k = 0; k < 8; ++k)
    {
      uint8_t a[0x40] = {}, b[0x40];
      const uint32_t v = (e << 23) | (k == 0 ? 0 : k == 1 ? 0x7FFFFF : r.next() & 0x7FFFFF);
      a[0x20] = static_cast<uint8_t>(v >> 24), a[0x21] = static_cast<uint8_t>(v >> 16);
      a[0x22] = static_cast<uint8_t>(v >> 8), a[0x23] = static_cast<uint8_t>(v);
      std::memcpy(b, a, 0x40);
      PD::SanitizePad(a);
      bo_sanitize_pad(b);
      CHECKF(std::memcmp(a, b, 0x40) == 0, "float %08x", v);
      ++n;
    }
  }
  std::printf("   SanitizePad: %d pads identical (%d of the random ones changed)\n", n, changed);
}

void KeepTypeAndHolds()
{
  int keep = 0, kept = 0, holds = 0, ored = 0;
  for (uint32_t seed = 1; seed <= 40000; ++seed)
  {
    Rng r(seed);
    uint8_t a[0x40], b[0x40];
    RandomPad(r, a);
    if (r.below(2))  // a Wii or a GameCube pad on purpose
    {
      a[0x3C] = a[0x3D] = a[0x3E] = 0;
      a[0x3F] = static_cast<uint8_t>(r.below(4));
    }
    std::memcpy(b, a, 0x40);
    s = TestSessionState{};
    s.holds_valid = r.below(8) != 0;
    for (auto& h : s.holds)
      h = r.below(4) ? static_cast<u16>(r.next()) : static_cast<u16>(r.below(4) << HOLD_TYPE_SHIFT | r.below(2) * 0x0F7F);
    const int port = r.below(10) ? static_cast<int>(r.below(4)) : static_cast<int>(r.below(8)) - 2;
    KeepPortType(a, port);
    // ours has no port or validity: the caller picks the hold (as bo_session does), and does
    // nothing without holds or for a port outside the session
    if (s.holds_valid && port >= 0 && port < 4)
      bo_keep_port_type(b, s.holds[port]);
    CHECKF(std::memcmp(a, b, 0x40) == 0, "seed %u: KeepPortType port %d hold %04x", seed, port,
           port >= 0 && port < 4 ? s.holds[port] : 0);
    kept += std::memcmp(a, b, 0x40) != 0 || a[0x3F] != 0;
    ++keep;

    // HoldsAfterCountdown: frames around holds_until, a hold's own bits outside HOLD_BUTTONS
    RandomPad(r, a);
    std::memcpy(b, a, 0x40);
    static const u32 untils[] = {0, 1, 119, 120, 121, 139, 140, 141, 180, 181};
    s.holds_until = r.below(3) ? untils[r.below(sizeof(untils) / 4)] : r.below(400);
    // a GekkoNet frame is never negative (game frame = StartFrame() + frame)
    s64 frame = r.below(2) ? static_cast<s64>(s.holds_until) - 120 + static_cast<s64>(r.below(5)) - 2
                                  : static_cast<s64>(r.below(321)) - 120;
    frame = std::max<s64>(frame, 0);
    const int hport = static_cast<int>(r.below(4));
    HoldsAfterCountdown(a, hport, frame);
    if (s.holds_valid)
      bo_holds_after_countdown(b, s.holds[hport], static_cast<uint32_t>(120 + frame), s.holds_until);
    CHECKF(std::memcmp(a, b, 0x40) == 0, "seed %u: HoldsAfterCountdown frame %lld until %u hold %04x", seed,
           static_cast<long long>(frame), s.holds_until, s.holds[hport]);
    ored += std::memcmp(a, b, 0x40) == 0 && s.holds_valid && s.holds_until && 120 + frame < s.holds_until;
    ++holds;
  }
  // every hold value's type bits, Wii and GameCube pads
  for (u32 hold = 0; hold < 0x10000; hold += 1)
  {
    for (u32 t = 0; t < 6; ++t)
    {
      uint8_t a[0x40] = {}, b[0x40] = {};
      a[0x3F] = b[0x3F] = static_cast<uint8_t>(t);
      a[0x3C] = b[0x3C] = t == 5 ? 1 : 0;
      a[2] = b[2] = 0x12;
      s = TestSessionState{};
      s.holds_valid = true;
      s.holds[1] = static_cast<u16>(hold);
      KeepPortType(a, 1);
      bo_keep_port_type(b, static_cast<u16>(hold));
      CHECKF(std::memcmp(a, b, 0x40) == 0, "hold %04x type %u", hold, t);
      ++keep;
    }
  }
  std::printf("   KeepPortType: %d cases identical (%d changed a pad); HoldsAfterCountdown: %d identical "
              "(%d inside the window)\n",
              keep, kept, holds, ored);
}

// ------------------------------------------------------------------ the memory readers

// A sparse image of what the readers touch: the globals, the fighter entries' pointer and count at
// 0x80624780, two object pools and the last page of each memory (for objects cut off by its end).
void RunningLayout(TestImage& img)
{
  img.regions.clear();
  img.Add(0x80590000, 0x30000);
  img.Add(0x80624000, 0x1000);
  img.Add(TestImage::ARENA1, 0x20000);
  img.Add(0x817FF000, 0x1000);
  img.Add(0x90180000, 0x10000);
  img.Add(TestImage::ARENA2, 0x20000);
  img.Add(0x93FFF000, 0x1000);
}

struct Builder
{
  TestImage& img;
  Rng& r;
  uint32_t bump[2] = {TestImage::ARENA1, TestImage::ARENA2};

  // A write of what is mapped (the others are the cut-off ones' fields: nothing there to read).
  void B(uint32_t a, uint8_t v)
  {
    if (uint8_t* p = img.Find(a, 1))
      *p = v;
  }
  void W32(uint32_t a, uint32_t v)
  {
    for (u32 i = 0; i < 4; ++i)
      B(a + i, static_cast<uint8_t>(v >> (24 - 8 * i)));
  }
  void Garbage(uint32_t a, uint32_t n)
  {
    for (u32 i = 0; i < n; ++i)
      B(a + i, static_cast<uint8_t>(r.next()));
  }
  // An object of `size` bytes: in a pool, or (one in twelve) at the end of the last page of MEM1
  // or MEM2 with 0 to 2 bytes of it cut off.
  uint32_t Obj(uint32_t size)
  {
    if (r.below(12) == 0)
      return (r.below(2) ? 0x81800000u : 0x94000000u) - size + r.below(3);
    uint32_t& b = bump[r.below(2)];
    const uint32_t at = b;
    b += (size + 0xF) & ~0xFu;
    if (b - TestImage::ARENA1 >= 0x20000 && b - TestImage::ARENA2 >= 0x20000)
      std::abort();
    return at;
  }
  // A pointer to what is good, mostly; else one that reads as nothing, or as a bad address.
  uint32_t Ptr(uint32_t good)
  {
    if (r.below(10))
      return good;
    static const uint32_t bad[] = {0,          0x12345678, 0x81000000, 0x817FFFFE, 0x93FFFFFE,
                                   0xFFFFFFFF, 0x80C3FFFF, 0x7FFFFFFC, 0x81800000, 0x94000000};
    return bad[r.below(sizeof(bad) / 4)];
  }
  void Str(uint32_t a, const char* s)
  {
    for (u32 i = 0;; ++i)
    {
      B(a + i, static_cast<uint8_t>(s[i]));
      if (!s[i])
        break;
    }
  }
  uint32_t Name(const char* const* names, u32 n)
  {
    const char* s = names[r.below(n)];
    const uint32_t a = Obj(static_cast<uint32_t>(std::strlen(s)) + 1);
    Str(a, s);
    if (r.below(16) == 0)  // the name left unterminated
      B(a + static_cast<uint32_t>(std::strlen(s)), 'x');
    return a;
  }
};

// One match's guest memory, at random: every pointer in the chains can be bad, every object cut off.
void BuildRunning(TestImage& img, Rng& r)
{
  RunningLayout(img);
  Builder b{img, r};
  // pools and last pages start as noise in a quarter of the images
  if (r.below(4) == 0)
  {
    for (auto& reg : img.regions)
    {
      if (reg.bytes.size() <= 0x20000 && reg.base != 0x80590000)
      {
        for (size_t i = 0; i < std::min<size_t>(reg.bytes.size(), 0x4000); ++i)
          reg.bytes[i] = static_cast<uint8_t>(r.next());
      }
    }
  }
  using namespace Gprb::Addr;
  b.W32(GAME_FRAME + 4, r.below(3) ? r.below(5000) : r.next());
  b.W32(MTRAND_DEFAULT_SEED, r.next());
  b.W32(MTRAND_OTHER_SEED, r.below(8) ? r.next() : 0);
  b.W32(LIBC_RAND_NEXT, r.next());

  // gmGlobalModeMelee: the players' states (0 human, 1 CPU, 2 and 3 none), the stage at +0x1A
  const uint32_t mm = b.Obj(0x320);
  {
    b.Garbage(mm, 0x320);
    for (u32 p = 0; p < 4; ++p)
      b.B(mm + 0x98 + p * 0x5C + 1, r.below(3) ? static_cast<uint8_t>(r.below(2)) : r.below(6) ? static_cast<uint8_t>(r.below(4)) : static_cast<uint8_t>(r.next()));
    if (r.below(8) == 0)  // the waiting room's stage
      b.W32(mm + 0x18, 0x00000037), b.B(mm + 0x1A, 0), b.B(mm + 0x1B, 0x37);
    b.W32(mm + 0x20, r.below(2) ? r.below(100000) : r.next());
  }
  const uint32_t gg = b.Obj(0x20);
  b.W32(GAME_GLOBAL_PTR, b.Ptr(gg));
  b.W32(gg + 8, b.Ptr(mm));

  // the fighters: the first n entries (0x244 each), ids, player numbers, the owner / fighter chains
  const uint32_t entries = b.Obj(9 * 0x244);
  b.W32(0x80624780, b.Ptr(entries));
  b.W32(0x80624784, r.below(4) ? r.below(5) : r.below(14));
  static const uint32_t ports[4] = {0, 1, 2, 3};
  for (u32 k = 0; k < 9; ++k)
  {
    const uint32_t e = entries + k * 0x244;
    b.Garbage(e, 0x244 * (r.below(3) == 0));
    b.W32(e + 0x04, r.below(6) ? k : r.below(2) ? 0xFFFFFFFFu : r.next());
    b.W32(e + 0x58, r.below(6) ? ports[k % 4] : r.below(2) ? r.below(7) : r.next());
    b.B(e + 0x0A, r.below(5) ? static_cast<uint8_t>(r.below(2) ? 0 : r.below(4)) : static_cast<uint8_t>(r.below(256)));
    const uint32_t owner = b.Obj(0x10), data = b.Obj(0x40);
    b.W32(e + 0x28, b.Ptr(owner));
    b.W32(owner, b.Ptr(data));
    // damage: a few common values (equal ones, -0), else any float but a NaN (never in a game)
    static const uint32_t damages[] = {0, 0x80000000, 0x3F800000, 0x42C80000, 0x42C80001, 0x447A0000, 0xBF800000, 0x7F800000};
    b.W32(data + 0x24, r.below(4) ? damages[r.below(8)] : r.next() & 0x7F7FFFFFu);
    b.W32(data + 0x34, r.below(4) ? r.below(5) : r.next());
    for (u32 i = 0; i < 4; ++i)
    {
      const uint32_t fighter = b.Obj(0x70), acc = b.Obj(0xE0), en = b.Obj(0x80), posture = b.Obj(0x20),
                     status = b.Obj(0x40);
      b.W32(e + 0x34 + 8 * i, b.Ptr(fighter));
      b.W32(fighter + 0x60, b.Ptr(acc));
      b.W32(acc + 0xD8, b.Ptr(en));
      b.W32(en + 0x0C, b.Ptr(posture));
      b.W32(en + 0x70, b.Ptr(status));
      b.W32(posture + 0x0C, r.next());
      b.W32(posture + 0x10, r.next());
      b.W32(status + 0x34, r.below(2) ? r.below(0x200) : r.next());
    }
  }

  // the scene manager, the scene and the operators
  static const char* const scenes[] = {"scMelee", "scMelee", "scMelee", "scMelee", "scMenu", "scMeleeX", "scMele", ""};
  static const char* const infos[] = {"StOperatorInfoMelee", "StOperatorInfoMelee", "StOperatorInfoMelee",
                                      "StOperatorInfoMeleeX", "StOperatorInfoMele", "StOperatorInfoMeleF",
                                      "stOperatorInfoMelee", "", "StOperatorInfoMelee\x01"};
  const uint32_t mgr = b.Obj(0x10), scene = b.Obj(0x120);
  b.W32(SCENE_MANAGER_PTR, b.Ptr(mgr));
  b.W32(mgr + 4, b.Ptr(scene));
  b.W32(scene, b.Ptr(b.Name(scenes, sizeof(scenes) / sizeof(*scenes))));
  b.Garbage(scene + 0x54, 8);
  const uint32_t rule = b.Obj(0x100), cond = b.Obj(0x15), result = b.Obj(0x11);
  b.W32(scene + 0x54, b.Ptr(rule));
  b.B(rule + 0x74, r.below(3) == 0 ? 0 : r.below(3) == 0 ? static_cast<uint8_t>(r.below(256)) : 1);
  b.W32(rule + 0x44, b.Ptr(cond));
  b.W32(rule + 0xCC, b.Ptr(result));
  b.W32(rule + 0xE0, r.below(4) ? r.next() : r.below(3));  // the timer; 0 or 1 once it ran out
  static const uint8_t kinds[] = {0, 1, 0xE, 0x17, 0x18, 0x1C, 2, 0x3F, 0x16, 0x19};
  b.Garbage(cond, 0x15);
  b.B(cond + 8, static_cast<uint8_t>((r.below(5) ? kinds[r.below(sizeof(kinds))] : r.below(64)) << 2 | r.below(4)));
  b.B(cond + 0x14, r.below(5) == 0 ? static_cast<uint8_t>(1 + r.below(255)) : 0);
  b.Garbage(result, 0x11);
  b.B(result + 2, r.below(2) ? 0 : static_cast<uint8_t>(r.below(4)));
  b.B(result + 0xF, static_cast<uint8_t>(r.below(4)));
  b.B(result + 0x10, static_cast<uint8_t>(r.below(4)));
  b.B(scene + 0xD8, r.below(2) ? static_cast<uint8_t>(r.below(256)) : r.below(2) ? 0x80 : 0x7F);
  const uint32_t info = b.Obj(0x120);
  b.W32(scene + 0x68, b.Ptr(info));
  b.W32(info, b.Ptr(b.Name(infos, sizeof(infos) / sizeof(*infos))));
  static const uint8_t quits[] = {0x00, 0x10, 0x20, 0x30, 0x40, 0x80, 0xB0, 0xCF, 0x31, 0x01};
  b.B(info + 0x11B, r.below(4) ? quits[r.below(sizeof(quits))] : static_cast<uint8_t>(r.below(256)));

  // S4 lobby: gmResultInfo (GameGlobal +0x18) and the rule's mode (mm+0x09, 1 = stock), which
  // ReadGameResult's places on the clock read
  const uint32_t res = b.Obj(0x24 + 4 * 0x2AC);
  b.W32(gg + 0x18, b.Ptr(res));
  b.B(mm + 9, static_cast<uint8_t>(r.below(3) << 5 | r.below(32)));
  for (u32 p = 0; p < 4; ++p)
  {
    const uint8_t* ch = img.Find(mm + 0x98 + p * 0x5C, 1);
    b.B(res + 0x24 + p * 0x2AC, r.below(4) && ch ? *ch : static_cast<uint8_t>(r.next()));
    b.B(res + 0x24 + p * 0x2AC + 0x0E, static_cast<uint8_t>(r.below(6)));
  }
}

void RunningReaders()
{
  auto img = std::make_unique<TestImage>();
  int n = 0, with_fighters = 0, set = 0, sudden = 0, shows = 0, quit = 0, checksum_vary = 0, timer_none = 0, timer_out = 0;
  uint32_t last = 0;
  for (uint32_t seed = 1; seed <= 20000; ++seed)
  {
    Rng r(seed);
    BuildRunning(*img, r);
    Up up(*img);
    const auto g = up.g();
    BoMem m = MemOf(*img);

    Gprb::Session::FrameRecord rec;
    const u32 theirs = Gprb::Session::FrameChecksum(g, &rec);
    uint32_t parts[5] = {7, 7, 7, 7, 7};
    const uint32_t ours = bo_frame_checksum(&m, parts);
    CHECKF(theirs == ours, "seed %u: checksum %08x vs %08x", seed, theirs, ours);
    CHECKF(parts[0] == g.U32(Gprb::Addr::GAME_FRAME + 4).value_or(0) && parts[1] == rec.rng[0] &&
               parts[2] == rec.rng[1] && parts[3] == rec.rng[2] && parts[4] == rec.fighters_crc,
           "seed %u: parts %08x %08x %08x %08x %08x vs rng %08x %08x %08x fighters %08x", seed, parts[0], parts[1],
           parts[2], parts[3], parts[4], rec.rng[0], rec.rng[1], rec.rng[2], rec.fighters_crc);
    CHECKF(bo_frame_checksum(&m, 0) == ours, "seed %u: checksum without parts", seed);
    checksum_vary += ours != last;
    last = ours;
    for (const auto& f : rec.fighters)
      with_fighters += f[0] != 0xFF;

    CHECKF(IsGameSet(g) == (bo_game_set(&m) != 0), "seed %u: IsGameSet", seed);
    CHECKF(SuddenDeathFollows(g) == (bo_sudden_death_follows(&m) != 0), "seed %u: SuddenDeathFollows", seed);
    CHECKF(SceneShowsGameSet(g) == (bo_scene_shows_game_set(&m) != 0), "seed %u: SceneShowsGameSet", seed);
    CHECKF(IsQuitRequested(g) == (bo_quit_requested(&m) != 0), "seed %u: IsQuitRequested", seed);
    const u32 left = RemainingFrames(g);
    CHECKF(left == bo_remaining_frames(&m), "seed %u: RemainingFrames %u vs %u", seed, left, bo_remaining_frames(&m));
    timer_none += left == 0;
    timer_out += left == 1;
    set += IsGameSet(g);
    sudden += SuddenDeathFollows(g);
    shows += SceneShowsGameSet(g);
    quit += IsQuitRequested(g);
    ++n;
  }
  std::printf("   running match: %d images: checksum and parts identical (%d fighters read, %d distinct "
              "sums); IsGameSet %d, SuddenDeathFollows %d, SceneShowsGameSet %d, IsQuitRequested %d true, "
              "RemainingFrames %d none %d out %d running, all identical\n",
              n, with_fighters, checksum_vary, set, sudden, shows, quit, timer_none, timer_out, n - timer_none - timer_out);
  // a floor, so the images keep reaching what they are for
  CHECK(with_fighters > n / 2 && set > n / 20 && sudden > n / 50 && shows > n / 20 && quit > n / 50 &&
        timer_none > n / 20 && timer_out > n / 50 && n - timer_none - timer_out > n / 20);
}
}  // namespace

void test_running()
{
  Sanitize();
  KeepTypeAndHolds();
  RunningReaders();
}
