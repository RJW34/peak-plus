// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S3 step 1: bo_start against the functions extract_upstream.py copies verbatim out of
// GameplaySession.cpp and GameplayRollback.cpp (the generated upstream_start_fns.cpp, included here
// once), on the same synthetic memory images (test_image.h): every function's result and every
// byte of memory afterwards, including garbage pointers, cycles, lists shared between lists,
// partial relinks and 4096-long lists. Also the seed_seq port against MSVC's std::seed_seq.
#include "upstream_start_fns.cpp"

#include <algorithm>
#include <memory>

#include "test_util.h"

using namespace Gprb::Session;
namespace PD = Gprb::PeerData;

namespace
{
struct Up
{
  Memory::MemoryManager mm;
  Core::System sys;
  explicit Up(TestImage& img) : mm(&img), sys(mm) {}
  Gprb::Guest g() const { return Gprb::Guest(mm); }
};

constexpr u32 SCHED = 0x805A8000;
constexpr u32 GG = 0x805AC000, MM = 0x805AD000, RECORD = 0x805AE000, MGR = 0x805AF000;
constexpr u32 APP = TestImage::ARENA2 + 0x3F0000, STAGE = TestImage::ARENA2 + 0x3F8000;
constexpr u32 TASK_BASE = TestImage::ARENA1, TASK_SIZE = 0x40;
constexpr u32 NAME_BASE = TestImage::ARENA2;

std::vector<uint32_t> g_scratch(1 << 20);

// ------------------------------------------------------------------ seeds

void Seeds()
{
  int n_seq = 0;
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    const uint32_t s = r.below(12);
    // output sizes across seed_seq's t thresholds (7, 39, 68, 623)
    static const uint32_t sizes[] = {1, 2, 3, 4, 6, 7, 8, 38, 39, 40, 67, 68, 69, 100, 622, 623, 624, 700};
    const uint32_t n = seed <= 18 * 50 ? sizes[seed % 18] : 1 + r.below(16);
    std::vector<uint32_t> v(s);
    for (auto& x : v)
      x = r.next() ^ (r.next() << 16);
    std::seed_seq seq(v.begin(), v.end());
    std::vector<uint32_t> theirs(n), ours(n);
    seq.generate(theirs.begin(), theirs.end());
    bo_seed_seq(v.data(), s, ours.data(), n);
    CHECKF(theirs == ours, "seed %u: s %u n %u", seed, s, n);
    ++n_seq;
  }
  int n_match = 0;
  Rng r(77);
  for (int i = 0; i < 200000; ++i)
  {
    const uint32_t seed = i < 4 ? (i & 1 ? 0xFFFFFFFFu : 0) : r.next() ^ (r.next() << 16);
    const uint32_t match = i < 4 ? (i & 2 ? 0xFFFFFFFFu : 0) : r.below(i % 3 ? 20 : 0xFFFFFFFFu);
    const auto theirs = MatchSeeds(seed, match);
    uint32_t ours[3];
    bo_match_seeds(seed, match, ours);
    CHECKF(theirs[0] == ours[0] && theirs[1] == ours[1] && theirs[2] == ours[2], "seed %08x match %u", seed,
           match);
    ++n_match;
  }
  std::printf("   seed_seq: %d inputs (0-11 words, 1-700 outputs) identical to MSVC's std::seed_seq; "
              "MatchSeeds: %d (seed, match) identical\n",
              n_seq, n_match);
}

// ------------------------------------------------------------------ init block

void InitBlocks()
{
  int n = 0, rejected = 0;
  for (uint32_t seed = 1; seed <= 20000; ++seed)
  {
    Rng r(seed);
    std::vector<u8> mine(0x20), host(0x20);
    for (auto& b : mine)
      b = static_cast<u8>(r.below(4) ? r.below(3) : r.next());
    host = mine;
    switch (r.below(5))
    {
    case 0:
      break;
    case 1:
      host[0x14] = static_cast<u8>(r.below(0x14));  // over 0x0F now and then
      break;
    case 2:
      host[r.below(0x20)] ^= static_cast<u8>(1 + r.below(255));
      break;
    default:
      host[0x14] = static_cast<u8>(r.below(0x10));
      if (r.below(3) == 0)
        host[r.below(0x20)] = static_cast<u8>(r.next());
    }
    bool rej = false;
    const auto theirs = PD::MergeInitBlock(mine, host, &rej);
    uint8_t ours[0x20];
    const int orej = bo_merge_init_block(mine.data(), host.data(), ours);
    CHECKF(rej == (orej != 0) && std::memcmp(theirs.data(), ours, 0x20) == 0, "seed %u", seed);
    rejected += rej;
    ++n;
  }
  // InitBlock from memory, with the pointers broken now and then
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  int reads = 0;
  for (uint32_t seed = 1; seed <= 500; ++seed)
  {
    Rng r(seed);
    img->Clear();
    img->Be32(Gprb::Addr::GAME_GLOBAL_PTR, r.below(6) ? GG : r.below(2) ? 0x12345678 : 0x81000000);
    img->Be32(GG + 8, r.below(6) ? MM : r.below(2) ? 0 : 0x817FFFF0);
    for (u32 i = 0; i < 0x320; ++i)
      img->At(MM + i)[0] = static_cast<u8>(r.next());
    for (u32 i = 0; i < 0x1000; ++i)
      img->At(0x817FF000 + i)[0] = static_cast<u8>(r.next());
    Up up(*img);
    const auto theirs = InitBlock(up.g());
    BoMem m = MemOf(*img);
    uint8_t ours[0x20];
    const int ok = bo_init_block(&m, ours);
    CHECKF((ok == 0) == !theirs.empty() && (theirs.empty() || std::memcmp(theirs.data(), ours, 0x20) == 0),
           "seed %u", seed);
    ++reads;
  }
  std::printf("   MergeInitBlock: %d pairs identical (%d rejected); InitBlock: %d images identical\n", n, rejected,
              reads);
}

// ------------------------------------------------------------------ scenes

void Scenes()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  int n = 0, melee = 0, next = 0, room = 0, sim = 0;
  const char* names[] = {"scMelee", "scMenu", "scMeleeX", "scMele", "", "sc"};
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    img->Clear();
    const u32 N = TestImage::ARENA2 + 0x1000;
    for (u32 i = 0; i < 6; ++i)
      img->Str(N + i * 0x40, names[i]);
    // an unterminated name at MEM2's last bytes
    for (u32 i = 0; i < 0x10; ++i)
      img->At(0x93FFFFF0 + i)[0] = 's';
    auto name_ptr = [&]() -> u32 {
      switch (r.below(8))
      {
      case 0: return 0x93FFFFF8;
      case 1: return 0x12345678;
      case 2: return 0x81000000;  // MEM1, not mapped
      default: return N + r.below(6) * 0x40;
      }
    };
    img->Be32(Gprb::Addr::SCENE_MANAGER_PTR, r.below(8) ? MGR : 0x7FFFFFF0);
    const u32 cur = TestImage::ARENA2 + 0x2000, nxt = TestImage::ARENA2 + 0x2100;
    img->Be32(MGR + 4, r.below(8) ? cur : 0);
    img->Be32(MGR + 8, r.below(8) ? nxt : 0x817FFFFE);
    img->Be32(cur, r.below(2) ? N : name_ptr());
    img->Be32(nxt, r.below(2) ? N : name_ptr());
    // the waiting room: Online Training with fewer than two players
    img->Be32(Gprb::Addr::GAME_GLOBAL_PTR, GG);
    img->Be32(GG + 8, r.below(10) ? MM : 0);
    img->Be16(MM + 0x1A, r.below(2) ? 0x37 : r.below(0x40));
    for (u32 p = 0; p < 4; ++p)
      img->At(MM + 0x98 + p * 0x5C + 1)[0] = static_cast<u8>(r.below(2) ? r.below(4) : 3);
    // g_GameFrame
    img->Be32(Gprb::Addr::GAME_FRAME + 4, r.below(2) ? 1 : r.below(4));
    img->Be32(Gprb::Addr::GAME_FRAME + 0x14, r.below(4));
    Up up(*img);
    BoMem m = MemOf(*img);
    const auto g = up.g();
    CHECKF(IsSceneMelee(g) == (bo_scene_melee(&m) != 0), "seed %u", seed);
    CHECKF(IsNextSceneMelee(g) == (bo_next_scene_melee(&m) != 0), "seed %u", seed);
    CHECKF(IsWaitingRoom(g) == (bo_waiting_room(&m) != 0), "seed %u", seed);
    u32 tf = 7, of = 9;
    const bool ts = IsSimStart(g, &tf);
    const bool os = bo_is_sim_start(&m, &of) != 0;
    CHECKF(ts == os && tf == of && of == bo_frame_counter(&m), "seed %u", seed);
    melee += IsSceneMelee(g);
    next += IsNextSceneMelee(g);
    room += IsWaitingRoom(g);
    sim += ts;
    ++n;
  }
  std::printf("   scenes: %d images (%d in scMelee, %d with it pending, %d waiting rooms, %d sim starts) "
              "identical to IsSceneMelee / IsNextSceneMelee / IsWaitingRoom / IsSimStart\n",
              n, melee, next, room, sim);
}

// ------------------------------------------------------------------ task lists

// The task names the lists are made of: repeats, the 47- and 48-byte edges, an empty name.
const char* const POOL[] = {"gfTask", "stMelee", "ftManager", "itManager", "efManager", "gfCameraManager",
                            "soArchive", "", "?", "IfMngr", "ftOwner"};

struct World
{
  TestImage& img;
  Rng& r;
  u32 next_task = TASK_BASE;
  std::vector<u32> name_ptrs;
  u32 short_names[3] = {};
  std::vector<u32> tasks;
  // per kind, per list: the tasks in link order
  std::array<std::vector<std::vector<u32>>, 3> lists;
  std::vector<u32> suspend;

  World(TestImage& i, Rng& rng) : img(i), r(rng)
  {
    u32 at = NAME_BASE;
    for (const char* n : POOL)
    {
      img.Str(at, n);
      name_ptrs.push_back(at);
      at += 0x40;
    }
    std::string s47(47, 'n'), s48(48, 'm');
    img.Str(at, s47);
    name_ptrs.push_back(at);
    at += 0x40;
    img.Str(at, s48);  // no NUL within 48: "?"
    name_ptrs.push_back(at);
    at += 0x40;
    for (u32 j = 0; j < 3; ++j, at += 0x40)
    {
      img.Str(at, std::string(j, 'a'));  // "", "a", "aa"
      short_names[j] = at;
    }
    for (u32 i = 0; i < 0x10; ++i)  // unterminated to the end of MEM2
      img.At(0x93FFFFF0 + i)[0] = 'x';
  }
  u32 NamePtr()
  {
    switch (r.below(40))
    {
    case 0: return 0x12345678;  // not a pointer: ""
    case 1: return 0x81000000;  // MEM1, not mapped: "?"
    case 2: return 0x93FFFFF4;  // runs off MEM2's end: "?"
    default: return name_ptrs[r.below((uint32_t)name_ptrs.size())];
    }
  }
  u32 NewTask()
  {
    const u32 t = next_task;
    next_task += TASK_SIZE;
    for (u32 i = 0; i < TASK_SIZE; ++i)
      img.At(t + i)[0] = static_cast<u8>(r.next());
    img.Be32(t, NamePtr());
    tasks.push_back(t);
    return t;
  }
  static constexpr u32 HEAD[3] = {0x14, 0x58, 0xF8}, PREV[3] = {4, 0xC, 0x14}, NEXT[3] = {8, 0x10, 0x18},
                       COUNT[3] = {17, 40, 14};
  void Link(u32 head, u32 prev_off, u32 next_off, const std::vector<u32>& order)
  {
    img.Be32(head, order.empty() ? 0 : order[0]);
    for (size_t k = 0; k < order.size(); ++k)
    {
      img.Be32(order[k] + prev_off, k ? order[k - 1] : 0);
      img.Be32(order[k] + next_off, k + 1 < order.size() ? order[k + 1] : 0);
    }
  }
  // `ntasks` tasks, each in one list of every kind (or, now and then, in the suspended list instead
  // of a category list), in a random order per list.
  void Build(u32 ntasks, bool with_suspend)
  {
    img.Be32(0x805A0068, SCHED);
    for (int k = 0; k < 3; ++k)
      lists[k].assign(COUNT[k], {});
    for (u32 i = 0; i < ntasks; ++i)
    {
      const u32 t = NewTask();
      if (with_suspend && r.below(8) == 0)
        suspend.push_back(t);
      else
        lists[0][r.below(r.below(3) ? 4 : 17)].push_back(t);  // a few long lists, as the game has
      lists[1][r.below(r.below(3) ? 6 : 40)].push_back(t);
      lists[2][r.below(14)].push_back(t);
    }
    for (int k = 0; k < 3; ++k)
    {
      for (u32 i = 0; i < COUNT[k]; ++i)
      {
        auto& l = lists[k][i];
        for (size_t j = l.size(); j > 1; --j)
          std::swap(l[j - 1], l[r.below((uint32_t)j)]);
        Link(SCHED + HEAD[k] + 4 * i, PREV[k], NEXT[k], l);
      }
    }
    Link(SCHED + 0x130, 4, 8, suspend);
  }
  // The first list of kind k with tasks in it.
  std::vector<u32>& NonEmpty(int k)
  {
    for (auto& l : lists[k])
      if (!l.empty())
        return l;
    std::printf("  test: no list of kind %d has tasks\n", k);
    std::abort();
  }
  // A list of kind k, index i made `n` new tasks long (the 4096 cap).
  void Long(int k, u32 i, u32 n)
  {
    std::vector<u32> l;
    for (u32 j = 0; j < n; ++j)
    {
      l.push_back(NewTask());
      img.Be32(l.back(), short_names[r.below(3)]);  // 4096 names still fit one message
    }
    lists[k][i] = l;
    Link(SCHED + HEAD[k] + 4 * i, PREV[k], NEXT[k], l);
  }
  // Damage that a broken game (or a stale pointer) could leave. Returns what was done.
  std::string Garbage()
  {
    std::string what;
    const int k = (int)r.below(3);
    const u32 i = r.below(COUNT[k]);
    auto& l = lists[k][i];
    if (l.size() < 2)
      return what;
    const u32 t = l[r.below((uint32_t)l.size())];
    switch (r.below(7))
    {
    case 0:  // a cycle: the walk reads 4096 entries
      img.Be32(l.back() + NEXT[k], l[r.below((uint32_t)l.size())]);
      what = "cycle";
      break;
    case 1:  // into another list of the same kind
    {
      const auto& o = lists[k][r.below(COUNT[k])];
      if (!o.empty())
        img.Be32(t + NEXT[k], o[r.below((uint32_t)o.size())]);
      what = "shared";
      break;
    }
    case 2:
      img.Be32(t + NEXT[k], 0x0000BEEF);
      what = "cut";
      break;
    case 3:  // MEM1 but not mapped: an entry named "?" and the end of the walk
      img.Be32(t + NEXT[k], 0x81000000);
      what = "unmapped";
      break;
    case 4:  // the last bytes of MEM1: its name reads, its links at +8.. do not
      img.Be32(0x817FFFF8, name_ptrs[0]);
      img.Be32(t + NEXT[k], 0x817FFFF8);
      what = "edge";
      break;
    case 5:  // the scheduler's head points at a task's middle
      img.Be32(SCHED + HEAD[k] + 4 * i, l[0] + 2);
      what = "misaligned";
      break;
    default:
      img.Be32(t, 0x93FFFFF4);
      what = "name";
    }
    return what;
  }
};

// A host's task order as the session keeps it, or nullptr when its names would not fit (a host's
// message carries at most 16 KB of them).
BoTaskOrder* OrderOf(const std::vector<std::vector<std::string>>& v, BoTaskOrder* out)
{
  out->lists = (uint32_t)v.size();
  out->len = 0;
  for (size_t i = 0; i < v.size() && i < BO_TASK_LISTS_MAX; ++i)
  {
    out->counts[i] = (uint16_t)v[i].size();
    for (const auto& n : v[i])
    {
      if (out->len + n.size() + 1 > BO_TASK_ORDER_TEXT)
        return nullptr;
      std::memcpy(out->names + out->len, n.c_str(), n.size() + 1);
      out->len += (uint32_t)n.size() + 1;
    }
  }
  return out;
}

std::vector<std::vector<std::string>> FromOrder(const BoTaskOrder& o)
{
  std::vector<std::vector<std::string>> v(o.lists);
  uint32_t at = 0;
  for (uint32_t i = 0; i < o.lists; ++i)
  {
    for (uint32_t k = 0; k < o.counts[i]; ++k)
    {
      v[i].emplace_back(o.names + at);
      at += (uint32_t)v[i].back().size() + 1;
    }
  }
  return v;
}

void TaskNames()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  auto order = std::make_unique<BoTaskOrder>();
  int n = 0, names = 0, too_many = 0;
  for (uint32_t seed = 1; seed <= 300; ++seed)
  {
    Rng r(seed);
    img->Clear();
    World w(*img, r);
    w.Build(seed % 10 == 0 ? 0 : 20 + r.below(300), true);
    for (u32 g = r.below(4); g > 0; --g)
      w.Garbage();
    if (seed % 50 == 1)
      img->Be32(0x805A0068, 0x7FFFFF00);  // no scheduler: 71 empty lists
    Up up(*img);
    const auto theirs = TaskOrderNames(up.g());
    BoMem m = MemOf(*img);
    const int ok = bo_task_order_names(&m, order.get());
    size_t text = 0;
    for (const auto& l : theirs)
      for (const auto& nm : l)
        text += nm.size() + 1;
    // more names than one message carries (a cycle's 4096): refused, else the same names
    if (text > BO_TASK_ORDER_TEXT)
    {
      CHECKF(ok == -1, "seed %u", seed);
      ++too_many;
    }
    else
    {
      CHECKF(ok == 0 && FromOrder(*order) == theirs, "seed %u: %d", seed, ok);
    }
    for (const auto& l : theirs)
      names += (int)l.size();
    ++n;
  }
  // a list over 4096 tasks, and a cycle: both stop at 4096
  if (std::getenv("S3_TRACE"))
    std::printf("  names: long list\n");
  {
    Rng r(9);
    img->Clear();
    World w(*img, r);
    w.Build(50, false);
    w.Long(0, 3, 4100);
    img->Be32(w.NonEmpty(1).back() + 0x10, w.NonEmpty(1)[0]);
    Up up(*img);
    const auto theirs = TaskOrderNames(up.g());
    BoMem m = MemOf(*img);
    // its names are too many for one message: refused (the message could not be sent anyway)
    CHECK(bo_task_order_names(&m, order.get()) == -1);
    CHECK(theirs[3].size() == 4096);
  }
  std::printf("   TaskOrderNames: %d images (%d names; garbage, cycles, no scheduler) identical, %d of them "
              "refused as over one message's names\n",
              n, names, too_many);
}

// Upstream's ApplyTaskOrder and ours on copies of the same image: the same result and the same
// bytes, unless ours refused (then nothing of ours was written).
struct RelinkStats
{
  int cases = 0, changed_lists = 0, partial = 0, minus1 = 0, refused = 0, garbage = 0, too_long = 0;
};

void RelinkCase(TestImage& base, const std::vector<std::vector<std::string>>& want, RelinkStats& st,
                const char* what, uint32_t seed, bool expect_refusal_possible, uint32_t scratch_words)
{
  if (std::getenv("S3_TRACE"))
    std::printf("  relink seed %u (%s)\n", seed, what);
  auto ti = std::make_unique<TestImage>();
  auto oi = std::make_unique<TestImage>();
  ti->CopyFrom(base);
  oi->CopyFrom(base);
  Up up(*ti);
  const int theirs = ApplyTaskOrder(up.sys, want);
  auto order = std::make_unique<BoTaskOrder>();
  BoMem m = MemOf(*oi);
  if (!OrderOf(want, order.get()))
  {
    ++st.too_long;  // no host's message could carry it
    return;
  }
  const int ours = bo_apply_task_order(&m, order.get(), g_scratch.data(), scratch_words);
  ++st.cases;
  if (ours == BO_RELINK_REFUSED)
  {
    ++st.refused;
    CHECKF(expect_refusal_possible, "seed %u (%s): refused", seed, what);
    CHECKF(oi->Diff(base).empty(), "seed %u (%s): refused but wrote %s", seed, what, oi->Diff(base).c_str());
    return;
  }
  CHECKF(ours == theirs, "seed %u (%s): %d vs upstream %d", seed, what, ours, theirs);
  const std::string d = oi->Diff(*ti);
  CHECKF(d.empty(), "seed %u (%s): memory differs at %s", seed, what, d.c_str());
  if (theirs > 0)
    st.changed_lists += theirs;
  if (theirs == -1)
  {
    ++st.minus1;
    st.partial += !ti->Diff(base).empty();
  }
}

void Relinks()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  RelinkStats st;
  for (uint32_t seed = 1; seed <= 1500; ++seed)
  {
    Rng r(seed);
    img->Clear();
    World w(*img, r);
    w.Build(10 + r.below(seed % 7 == 0 ? 1500 : 250), false);
    std::string what = "plain";
    bool garbage = r.below(4) == 0;
    if (garbage)
    {
      what = "";
      for (u32 g = 1 + r.below(3); g > 0; --g)
        what += w.Garbage() + " ";
      ++st.garbage;
    }
    Up up(*img);
    auto want = TaskOrderNames(up.g());
    // the host's order: some lists reordered; now and then one list's names differ, or the list
    // count is not 71
    for (auto& l : want)
    {
      if (r.below(2))
        for (size_t j = l.size(); j > 1; --j)
          std::swap(l[j - 1], l[r.below((uint32_t)j)]);
    }
    switch (r.below(10))
    {
    case 0:
    {
      auto& l = want[r.below(71)];
      if (!l.empty())
        l[r.below((uint32_t)l.size())] = "stOther";
      what += " name";
      break;
    }
    case 1:
      want[r.below(71)].push_back("gfTask");
      what += " extra";
      break;
    case 2:
    {
      auto& l = want[r.below(71)];
      if (!l.empty())
        l.pop_back();
      what += " missing";
      break;
    }
    case 3:
      if (r.below(4) == 0)
      {
        want.resize(r.below(2) ? 70 : 72);
        what += " lists";
      }
      break;
    default:
      break;
    }
    RelinkCase(*img, want, st, what.c_str(), seed, garbage, (uint32_t)g_scratch.size());
  }
  // 4096-long lists (short names, so that 4096 of them fit a host's message): one reordered, one
  // of 5000 (the walk's cap cuts it), one with a later list's names differing (the lists before it
  // relinked), and a cycle of 10 tasks read as 4096 entries
  for (uint32_t seed = 1; seed <= 4; ++seed)
  {
    Rng r(1000 + seed);
    img->Clear();
    World w(*img, r);
    w.Build(60, false);
    if (seed <= 3)
      w.Long(seed == 3 ? 1 : 0, seed == 3 ? 7 : 1, seed == 2 ? 5000 : 4096);
    else
    {
      w.Long(2, 5, 10);
      img->Be32(w.lists[2][5].back() + 0x18, w.lists[2][5][3]);
    }
    Up up(*img);
    auto want = TaskOrderNames(up.g());
    for (auto& l : want)
      for (size_t j = l.size(); j > 1; --j)
        std::swap(l[j - 1], l[r.below((uint32_t)j)]);
    if (seed == 3)
      want[40].push_back("zz");
    const int before = st.cases;
    RelinkCase(*img, want, st, "4096", seed, false, (uint32_t)g_scratch.size());
    CHECKF(st.cases == before + 1, "4096 case %u not run", seed);
  }
  std::printf("   ApplyTaskOrder: %d cases (%d with garbage pointers), %d lists relinked, %d returned -1 "
              "(%d after relinking earlier lists), %d refused by ours (an unwritable link): result and "
              "memory identical to upstream in every other case (%d orders skipped: over 16 KB of names)\n",
              st.cases, st.garbage, st.changed_lists, st.minus1, st.partial, st.refused, st.too_long);

  // Refusals: the scratch too small for the plan, or a link that cannot be written. Nothing written.
  {
    Rng r(4242);
    img->Clear();
    World w(*img, r);
    w.Build(400, false);
    Up up(*img);
    auto want = TaskOrderNames(up.g());
    for (auto& l : want)
      std::reverse(l.begin(), l.end());
    auto order = std::make_unique<BoTaskOrder>();
    auto copy = std::make_unique<TestImage>();
    copy->CopyFrom(*img);
    BoMem m = MemOf(*copy);
    CHECK(bo_apply_task_order(&m, OrderOf(want, order.get()), g_scratch.data(), BO_START_SCRATCH_MIN + 50) ==
          BO_RELINK_REFUSED);
    CHECK(copy->Diff(*img).empty());
    CHECK(bo_apply_task_order(&m, order.get(), g_scratch.data(), BO_START_SCRATCH_MIN - 1) == BO_RELINK_REFUSED);
    for (auto& reg : copy->regions)
      reg.writable = reg.base != TestImage::ARENA1;  // the tasks' links read-only
    CHECK(bo_apply_task_order(&m, order.get(), g_scratch.data(), (uint32_t)g_scratch.size()) == BO_RELINK_REFUSED);
    CHECK(copy->Diff(*img).empty());
    for (auto& reg : copy->regions)
      reg.writable = true;
    const int ours = bo_apply_task_order(&m, order.get(), g_scratch.data(), (uint32_t)g_scratch.size());
    Up up2(*img);
    CHECK(ours > 0 && ours == ApplyTaskOrder(up2.sys, want) && copy->Diff(*img).empty());
    std::printf("   refused with a small scratch or a read-only link, nothing written; then %d lists relinked "
                "as upstream\n",
                ours);
  }
}

void TaskIds()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  int n = 0, moved = 0, refused = 0;
  for (uint32_t seed = 1; seed <= 1500; ++seed)
  {
    Rng r(seed);
    img->Clear();
    World w(*img, r);
    w.Build(5 + r.below(seed % 9 == 0 ? 2000 : 200), true);
    const u32 counter = r.below(3) ? 0x10000 : r.below(2) ? r.next() : 0x7FFEFFF0 + r.below(0x20);
    for (u32 t : w.tasks)
    {
      u32 id;
      switch (r.below(6))
      {
      case 0: id = r.below(counter ? counter : 1); break;
      case 1: id = counter + r.below(0x1000); break;
      case 2: id = 0x7FFF0000 + r.below(12); break;  // kept: the new ids skip them
      case 3: id = 0x80000000 + r.below(0x100); break;
      case 4: id = 0x7FFEFFFE + r.below(4); break;
      default: id = r.next() ^ (r.next() << 16);
      }
      img->Be32(t + 0x28, id);
    }
    if (r.below(3) == 0)
      w.Garbage();
    if (r.below(10) == 0)  // the same task in the suspended list and a category list
      img->Be32(SCHED + 0x130, w.tasks[r.below((uint32_t)w.tasks.size())]);
    if (r.below(10) == 0)  // a task whose id is past MEM1's end
    {
      img->Be32(0x817FFFE0, 0);
      img->Be32(w.lists[0][0].empty() ? SCHED + 0x14 : w.lists[0][0].back() + 8, 0x817FFFE0);
    }
    auto ti = std::make_unique<TestImage>();
    ti->CopyFrom(*img);
    Up up(*ti);
    const int theirs = MoveTaskIdsOutOf(up.sys, counter, "test");
    BoMem m = MemOf(*img);
    const int ours = bo_move_task_ids(&m, counter, g_scratch.data(), (uint32_t)g_scratch.size());
    CHECKF(ours == theirs, "seed %u: %d vs upstream %d", seed, ours, theirs);
    const std::string d = img->Diff(*ti);
    CHECKF(d.empty(), "seed %u: memory differs at %s", seed, d.c_str());
    moved += std::max(theirs, 0);
    ++n;
  }
  // refused when the tasks do not fit the scratch (nothing written)
  {
    Rng r(5);
    img->Clear();
    World w(*img, r);
    w.Build(300, true);
    for (u32 t : w.tasks)
      img->Be32(t + 0x28, 0x10000 + r.below(0x100));
    auto copy = std::make_unique<TestImage>();
    copy->CopyFrom(*img);
    BoMem m = MemOf(*img);
    CHECK(bo_move_task_ids(&m, 0x10000, g_scratch.data(), 2 * 100) == BO_RELINK_REFUSED);
    CHECK(img->Diff(*copy).empty());
    refused = 1;
  }
  std::printf("   MoveTaskIdsOutOf: %d images (%d ids moved; cycles, shared and unreadable tasks) identical; "
              "refused when over the scratch: %d\n",
              n, moved, refused);
}

// ------------------------------------------------------------------ sync block

void SyncBlocks()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  int n = 0, taken = 0, kept = 0, frames_differ = 0;
  for (uint32_t seed = 1; seed <= 2000; ++seed)
  {
    Rng r(seed);
    img->Clear();
    World w(*img, r);
    w.Build(r.below(80), true);
    for (u32 t : w.tasks)
      img->Be32(t + 0x28, r.below(2) ? 0x10000 + r.below(0x200) : r.below(0x20000));
    for (u32 i = 0; i < 0x18; ++i)
      img->At(Gprb::Addr::GAME_FRAME + i)[0] = static_cast<u8>(r.below(3) ? r.below(4) : r.next());
    img->Be32(Gprb::Addr::APPLICATION_PTR, r.below(6) ? APP : r.below(2) ? 0x40000000 : 0x817FFF00);
    img->Be32(APP + 0x100, r.next());
    for (u32 a : {Gprb::Addr::MTRAND_DEFAULT_SEED, Gprb::Addr::MTRAND_OTHER_SEED, Gprb::Addr::LIBC_RAND_NEXT,
                  Gprb::Addr::OBJECT_SERIAL_COUNTER})
      img->Be32(a, r.next());
    img->Be32(0x80B8A428, r.below(6) ? STAGE : r.below(2) ? 0 : 0x817FFFFC - 0x1B4 + r.below(8));
    u32 mine[4];
    for (u32 i = 0; i < 4; ++i)
    {
      mine[i] = r.below(3) ? i : r.below(4);
      img->Be32(STAGE + 0x1B4 + 4 * i, mine[i]);
    }
    for (u32 i = 0; i < 0x1000; ++i)
      img->At(0x817FF000 + i)[0] = static_cast<u8>(r.below(4));
    Up up(*img);
    // ReadSyncBlock
    {
      const SyncBlock t = ReadSyncBlock(up.sys);
      BoMem m = MemOf(*img);
      BoSync o;
      bo_read_sync(&m, &o);
      bool same = std::memcmp(t.game_frame.data(), o.game_frame, 0x18) == 0 && t.app_counter == o.app &&
                  t.serial == o.serial && t.has_start_pos == (o.has_start_pos != 0);
      for (int i = 0; i < 3; ++i)
        same = same && t.rng[i] == o.rng[i];
      for (int i = 0; i < 4; ++i)
        same = same && t.start_pos[i] == o.start_pos[i];
      CHECKF(same, "seed %u: ReadSyncBlock", seed);
    }
    // WriteSyncBlock of a host's block
    SyncBlock hb{};
    for (auto& b : hb.game_frame)
      b = static_cast<u8>(r.below(3) ? r.below(4) : r.next());
    if (r.below(4) == 0)  // the frame delta not finite (inf or NaN)
    {
      hb.game_frame[0x0C] = static_cast<u8>(r.below(2) ? 0x7F : 0xFF);
      hb.game_frame[0x0D] = static_cast<u8>(0x80 | r.below(0x80));
    }
    if (r.below(3) == 0)
      std::memcpy(hb.game_frame.data(), img->At(Gprb::Addr::GAME_FRAME), 0x18);
    hb.app_counter = r.next();
    hb.rng = {r.next(), r.next(), r.next()};
    hb.serial = r.below(2) ? 0x10000 + r.below(0x100) : r.next();
    hb.has_start_pos = r.below(5) != 0;
    std::array<u32, 4> sp{mine[0], mine[1], mine[2], mine[3]};
    switch (r.below(4))
    {
    case 0: break;
    case 1: std::swap(sp[0], sp[1 + r.below(3)]); break;
    case 2: sp[r.below(4)] = r.below(6); break;
    default: std::reverse(sp.begin(), sp.end());
    }
    hb.start_pos = sp;
    hb.valid = true;
    BoSync ob{};
    std::memcpy(ob.game_frame, hb.game_frame.data(), 0x18);
    ob.app = hb.app_counter;
    ob.serial = hb.serial;
    ob.has_start_pos = hb.has_start_pos;
    for (int i = 0; i < 3; ++i)
      ob.rng[i] = hb.rng[i];
    for (int i = 0; i < 4; ++i)
      ob.start_pos[i] = hb.start_pos[i];
    auto ti = std::make_unique<TestImage>();
    ti->CopyFrom(*img);
    Up tup(*ti);
    WriteSyncBlock(tup.sys, hb);
    BoMem m = MemOf(*img);
    uint32_t counter = 0;
    const uint32_t flags = bo_write_sync(&m, &ob, g_scratch.data(), (uint32_t)g_scratch.size(), &counter);
    const std::string d = img->Diff(*ti);
    CHECKF(d.empty(), "seed %u: WriteSyncBlock memory differs at %s", seed, d.c_str());
    CHECK(!(flags & BO_SYNC_IDS_REFUSED));
    taken += !!(flags & BO_SYNC_START_TAKEN);
    kept += !!(flags & BO_SYNC_START_KEPT);
    frames_differ += !!(flags & BO_SYNC_GF_DIFFERS);
    ++n;
  }
  std::printf("   sync block: %d images, ReadSyncBlock and WriteSyncBlock (and its task id counter) identical "
              "(start points taken %d, kept %d; g_GameFrame words kept %d)\n",
              n, taken, kept, frames_differ);
}

// ------------------------------------------------------------------ substage, screen, pads

void SubstageAndScreen()
{
  auto img = std::make_unique<TestImage>();
  img->GameLayout();
  int n = 0, pinned = 0, late = 0;
  for (uint32_t seed = 1; seed <= 3000; ++seed)
  {
    Rng r(seed);
    img->Clear();
    img->Be32(Gprb::Addr::GAME_GLOBAL_PTR, r.below(10) ? GG : 0);
    img->Be32(GG + 8, r.below(10) ? MM : 0x81000000);
    img->Be32(GG + 0x24, r.below(8) ? RECORD : r.below(2) ? 0x40 : 0x817FFFF0);
    img->At(RECORD + 0x838)[0] = static_cast<u8>(r.below(2) ? r.below(2) * 0xC0 : r.next());
    for (u32 i = 0; i < 0x320; ++i)
      img->At(MM + i)[0] = static_cast<u8>(r.below(4));
    const u16 stage = static_cast<u16>(r.below(3) ? 0x02 : r.below(0x40));
    img->Be16(MM + 0x1A, stage);
    img->Be32(0x8053F000, r.below(10) ? 0x53544558 : 0x53544559);
    img->Be16(0x8053EF80, r.below(4) ? stage : stage + 1);
    img->At(0x8053EF82)[0] = static_cast<u8>(r.below(2) ? 0xFF : r.below(8));
    img->Be16(0x8053F014, r.below(3) ? 0 : r.below(2) ? 0x20 : r.below(2) ? 0x08 : 0x100);
    img->At(0x8053F016)[0] = static_cast<u8>(r.below(4) ? 1 + r.below(3) : r.below(2) * 0xFF);
    img->At(0x8053F017)[0] = static_cast<u8>(r.below(8) ? 1 + r.below(10) : 0);
    for (u32 p = 0; p < 4; ++p)  // the waiting room now and then
      img->At(MM + 0x98 + p * 0x5C + 1)[0] = static_cast<u8>(r.below(2) ? 0 : 3);
    const u32 sseed = r.next() ^ (r.next() << 16), match = r.below(5);
    s = TestSessionState{};
    s.session_seed = sseed;
    s.match_index = match;
    auto ti = std::make_unique<TestImage>();
    ti->CopyFrom(*img);
    Up up(*ti);
    const bool file_load = seed % 2 == 0;  // as at the stage file's load (OnStageFileLoad) every other seed
    PinSubstage(up.sys, file_load, "test");
    PinScreenSetting(up.sys);
    BoMem m = MemOf(*img);
    const int screen_before = bo_screen_setting(&m);
    uint32_t seeds[3];
    bo_match_seeds(sseed, match, seeds);
    int lt = 0;
    const int sub = bo_pin_substage(&m, seeds[0], file_load ? 1 : 0, &lt);
    const int was = bo_pin_screen(&m);
    CHECK(was == screen_before);
    const std::string d = img->Diff(*ti);
    CHECKF(d.empty(), "seed %u: memory differs at %s", seed, d.c_str());
    Up up2(*ti);
    const auto agreed = AgreedSubstage(up2.g());  // after the pin (the same inputs)
    CHECKF((sub >= 0) == agreed.has_value(), "seed %u", seed);
    pinned += sub >= 0;
    late += lt;
    ++n;
  }
  std::printf("   PinSubstage and PinScreenSetting: %d images identical (%d substages pinned, %d picked "
              "before the agreed one)\n",
              n, pinned, late);
}

void Pads()
{
  int n = 0;
  for (uint32_t seed = 1; seed <= 20000; ++seed)
  {
    Rng r(seed);
    for (auto& b : g_test_raw_pads)
      b = static_cast<u8>(r.below(3) ? r.below(4) : r.next());
    g_test_local_pad = (int)r.below(8);
    u8* pad = g_test_raw_pads.data() + g_test_local_pad * 0x40;
    if (r.below(2))
      pad[0x38] = 0;
    if (r.below(2))
      pad[0x3C] = pad[0x3D] = pad[0x3E] = 0;
    const u16 theirs = SampleHold();
    CHECKF(theirs == bo_sample_hold(pad), "seed %u", seed);
    s = TestSessionState{};
    s.mode = Mode::Network;
    s.match_ports = r.below(4) ? r.below(16) : 0;
    s.holds_valid = r.below(4) != 0;
    for (auto& h : s.holds)
      h = static_cast<u16>(r.next());
    const auto t = CountdownSlots(r.below(130));
    uint8_t o[4 * 0x40];
    bo_countdown_slots(s.match_ports, s.holds_valid, s.holds.data(), o);
    CHECKF(std::memcmp(t.data(), o, sizeof(o)) == 0, "seed %u: CountdownSlots", seed);
    ++n;
  }
  std::printf("   SampleHold and CountdownSlots: %d cases identical\n", n);
}
}  // namespace

#include "test_running.h"
#include "test_lobby.h"

void test_start()
{
  Seeds();
  InitBlocks();
  Scenes();
  TaskNames();
  Relinks();
  TaskIds();
  SyncBlocks();
  SubstageAndScreen();
  Pads();
}

// S3 step 2 (b): our session against a peer from upstream's own code (here, the only translation
// unit with the extracted start functions).
#include "upstream_peer.h"
#include "test_lobby_peer.h"
