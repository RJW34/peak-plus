// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// A pretend Brawl for the session tests: a synthetic memory image (test_image.h) with what the
// match start reads and writes (scenes, gmGlobalModeMelee and its init block, players, pads, the
// screen byte, RNGs, the serial counter, the stage's start points, g_GameFrame, and a task
// scheduler whose 71 lists hold the same tasks in an order that depends on the menu history), and
// a frame loop: menus, the scene change to scMelee, the stage constructor, frames 0, 1 (the
// barrier), the countdown to 120, a running match, back to the menus.
//
// Also the pretend network the session tests use: per direction a queue with delay, jitter
// (reordering), loss and duplication, and filters to cut what a test wants cut.
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "test_image.h"
#include "test_util.h"
extern "C" {
#include "bo_session.h"
}

namespace game
{
constexpr uint32_t SCENE_MANAGER = 0x805A0060, MGR = 0x805AF000, SC_MENU = 0x805AF100,
                   SC_MELEE = 0x805AF200, SC_NAMES = 0x805AF300;
constexpr uint32_t GG_PTR = 0x805A00E0, GG = 0x805AC000, MM = 0x805AD000, RECORD = 0x805AE000,
                   SET_RULE = 0x805AE800;
constexpr uint32_t SCHED_PTR = 0x805A0068, SCHED = 0x805A8000;
constexpr uint32_t APP_PTR = 0x8059FFAC, STAGE_PTR = 0x80B8A428;
constexpr uint32_t GAME_FRAME = 0x901812A0, PADS = 0x805BAD00, PAD_CONFIG = 0x805B7480;
constexpr uint32_t RNG[3] = {0x805A00BC, 0x805A0424, 0x8059FF58};
constexpr uint32_t SERIAL = 0x8059C668;
constexpr uint32_t STEX = 0x8053F000;
constexpr int START_FRAME = 120;

const char* const NAMES[] = {"gfTask", "stMelee", "ftManager", "itManager", "efManager", "gfCameraManager",
                             "soArchive", "IfMngr", "ftOwner", "grFinal", "ecMgr"};
constexpr uint32_t N_NAMES = sizeof(NAMES) / sizeof(NAMES[0]);

// The 71 lists' (head offset, prev, next, count) and the suspended list.
struct Kind
{
  uint32_t head, prev, next, count;
};
constexpr Kind KINDS[3] = {{0x14, 4, 8, 17}, {0x58, 0xC, 0x10, 40}, {0xF8, 0x14, 0x18, 14}};

struct Game
{
  std::unique_ptr<TestImage> img = std::make_unique<TestImage>();
  enum Scene
  {
    MENU,
    PENDING,
    MELEE
  } scene = MENU;
  uint32_t fc = 0, pc = 1000;
  std::vector<uint32_t> tasks;
  std::array<std::vector<std::vector<uint32_t>>, 3> lists;

  // `history` shuffles the task lists (another menu path), `layout` moves the tasks in memory.
  void Build(uint32_t history, uint32_t layout, uint32_t ntasks = 150)
  {
    img->GameLayout();
    TestImage& m = *img;
    Rng rh(history), rl(layout);
    // scenes
    m.Be32(SCENE_MANAGER, MGR);
    m.Str(SC_NAMES, "scMenu");
    m.Str(SC_NAMES + 0x20, "scMelee");
    m.Be32(SC_MENU, SC_NAMES);
    m.Be32(SC_MELEE, SC_NAMES + 0x20);
    SetScene(MENU);
    // gmGlobalModeMelee: the init block, two human players, a stage
    m.Be32(GG_PTR, GG);
    m.Be32(GG + 8, MM);
    m.Be32(GG + 0x24, RECORD);
    m.Be32(GG + 0x1C, SET_RULE);
    for (uint32_t i = 0; i < 0x20; ++i)
      m.At(MM + 8 + i)[0] = static_cast<uint8_t>(i * 7);
    m.At(MM + 8 + 0x14)[0] = 0;  // the stage variant
    m.Be16(MM + 0x1A, 0x02);
    for (uint32_t p = 0; p < 4; ++p)
    {
      const uint32_t pl = MM + 0x98 + p * 0x5C;
      m.At(pl)[0] = static_cast<uint8_t>(p < 2 ? 0x10 + p : 0);
      m.At(pl + 1)[0] = static_cast<uint8_t>(p < 2 ? 0 : 3);  // human, human, none, none
      m.At(pl + 4)[0] = 4;
      m.At(pl + 5)[0] = static_cast<uint8_t>(p);
    }
    for (uint32_t i = 0; i < 16; ++i)
      m.At(SET_RULE + i)[0] = static_cast<uint8_t>(i + 1);
    for (uint32_t i = 0; i < 0xB9; ++i)
      m.At(PAD_CONFIG + i)[0] = static_cast<uint8_t>(i % 5);
    m.At(RECORD + 0x838)[0] = 0xC0;  // 16:9
    // the stage and its start points (the joiner's are a permutation of the host's)
    m.Be32(STAGE_PTR, TestImage::ARENA2 + 0x3F8000);
    for (uint32_t i = 0; i < 4; ++i)
      m.Be32(TestImage::ARENA2 + 0x3F8000 + 0x1B4 + 4 * i, (i + layout) % 4);
    m.Be32(APP_PTR, TestImage::ARENA2 + 0x3F0000);
    m.Be32(TestImage::ARENA2 + 0x3F0000 + 0x100, 0x1234 + layout);
    for (uint32_t a : RNG)
      m.Be32(a, rl.next());
    m.Be32(SERIAL, 0x10000 + layout * 3);
    for (uint32_t i = 0; i < 0x18; ++i)
      m.At(GAME_FRAME + i)[0] = static_cast<uint8_t>(layout + i);
    // pads: no error, no buttons
    for (uint32_t p = 0; p < 8; ++p)
      m.At(PADS + p * 0x40 + 0x38)[0] = 0;
    // the scheduler: the same tasks on every machine (names and list membership from the index),
    // in memory where `layout` puts them, linked in the order `history` gives
    m.Be32(SCHED_PTR, SCHED);
    uint32_t name_at = TestImage::ARENA2 + 0x1000 + layout * 0x400;
    std::vector<uint32_t> names;
    for (uint32_t i = 0; i < N_NAMES; ++i, name_at += 0x20)
    {
      m.Str(name_at, NAMES[i]);
      names.push_back(name_at);
    }
    std::vector<uint32_t> slot(ntasks);
    for (uint32_t i = 0; i < ntasks; ++i)
      slot[i] = i;
    for (uint32_t i = ntasks; i > 1; --i)
      std::swap(slot[i - 1], slot[rl.below(i)]);
    tasks.assign(ntasks, 0);
    for (int k = 0; k < 3; ++k)
      lists[k].assign(KINDS[k].count, {});
    for (uint32_t i = 0; i < ntasks; ++i)
    {
      const uint32_t t = TestImage::ARENA1 + 0x10000 + slot[i] * 0x40;
      tasks[i] = t;
      m.Be32(t, names[(i * 7 + i / 13) % N_NAMES]);
      m.Be32(t + 0x28, i % 3 ? 0x10000 + i : 0x200 + i);  // ids: some in the moved range
      lists[0][(i * 5) % 7].push_back(t);  // 7 of the 17 used, a few long ones
      lists[1][(i * 11) % 40].push_back(t);
      lists[2][(i * 3) % 14].push_back(t);
    }
    for (int k = 0; k < 3; ++k)
    {
      for (uint32_t li = 0; li < KINDS[k].count; ++li)
      {
        auto& l = lists[k][li];
        for (size_t j = l.size(); j > 1; --j)
          std::swap(l[j - 1], l[rh.below((uint32_t)j)]);
        Link(SCHED + KINDS[k].head + 4 * li, KINDS[k].prev, KINDS[k].next, l);
      }
    }
    Link(SCHED + 0x130, 4, 8, {});
    Counters();
  }
  // Another menu path: every list in a new order.
  void Reshuffle(uint32_t history)
  {
    Rng rh(history);
    for (int k = 0; k < 3; ++k)
    {
      for (uint32_t li = 0; li < KINDS[k].count; ++li)
      {
        auto& l = lists[k][li];
        for (size_t j = l.size(); j > 1; --j)
          std::swap(l[j - 1], l[rh.below((uint32_t)j)]);
        Link(SCHED + KINDS[k].head + 4 * li, KINDS[k].prev, KINDS[k].next, l);
      }
    }
  }
  void Link(uint32_t head, uint32_t prev, uint32_t next, const std::vector<uint32_t>& order)
  {
    img->Be32(head, order.empty() ? 0 : order[0]);
    for (size_t k = 0; k < order.size(); ++k)
    {
      img->Be32(order[k] + prev, k ? order[k - 1] : 0);
      img->Be32(order[k] + next, k + 1 < order.size() ? order[k + 1] : 0);
    }
  }
  void SetScene(Scene sc)
  {
    scene = sc;
    img->Be32(MGR + 4, sc == MELEE ? SC_MELEE : SC_MENU);
    img->Be32(MGR + 8, sc == MENU ? SC_MENU : SC_MELEE);
  }
  void Counters()
  {
    img->Be32(GAME_FRAME + 4, fc);
    img->Be32(GAME_FRAME + 0x14, pc);
  }
  // The buttons held on pad `pad` (the hold the barrier samples).
  void Hold(int pad, uint16_t buttons)
  {
    img->Be16(PADS + pad * 0x40 + 2, buttons);
  }
  std::array<uint32_t, 3> Rngs() const { return {img->Rd32(RNG[0]), img->Rd32(RNG[1]), img->Rd32(RNG[2])}; }
};

// ---------------------------------------------------------------- the pretend network

struct Datagram
{
  uint64_t at;
  uint32_t ip;
  uint16_t port;
  std::vector<uint8_t> d;
};

struct Net
{
  std::vector<Datagram> q[2];  // [to side 0, to side 1]
  Rng r{1};
  int loss_pct = 0, dup_pct = 0;
  uint32_t delay_us = 10000, jitter_us = 0;
  // A test's cut: true drops it (dir = the receiving side).
  std::function<bool(int dir, const uint8_t* d, size_t n)> drop;
  int sent = 0, lost = 0;
  void Send(int to, uint64_t now, uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n)
  {
    ++sent;
    if (drop && drop(to, d, n))
      return;
    if (loss_pct && (int)r.below(100) < loss_pct)
    {
      ++lost;
      return;
    }
    const int copies = dup_pct && (int)r.below(100) < dup_pct ? 2 : 1;
    for (int c = 0; c < copies; ++c)
    {
      Datagram g{now + delay_us + (jitter_us ? r.below(jitter_us) : 0), ip, port, std::vector<uint8_t>(d, d + n)};
      auto it = std::upper_bound(q[to].begin(), q[to].end(), g.at,
                                 [](uint64_t at, const Datagram& x) { return at < x.at; });
      q[to].insert(it, std::move(g));
    }
  }
  uint64_t Next() const
  {
    uint64_t n = UINT64_MAX;
    for (const auto& x : q)
      if (!x.empty())
        n = std::min(n, x.front().at);
    return n;
  }
};

// ---------------------------------------------------------------- one machine: game + session

constexpr uint64_t FRAME_US = 16683, WAIT_STEP_US = 500;

struct Side
{
  const char* who;
  Game g;
  std::unique_ptr<BoSession> s = std::make_unique<BoSession>();  // about 110 KB
  std::vector<uint32_t> scratch = std::vector<uint32_t>(BO_START_SCRATCH_WII);
  Net* net = nullptr;
  void* user = nullptr;     // a test's own
  int me = 0;               // its queue in net (what it receives)
  uint32_t ip = 0;
  uint16_t port = 0;        // its own port
  uint16_t seen_port = 0;   // the port the other side sees (a NAT may change it)
  uint32_t peer_ip = 0;     // where its datagrams must go
  uint16_t peer_seen_port = 0;
  uint64_t now = 0, next = 0;
  uint64_t pass_us = FRAME_US;  // a loop pass that ran (a slow machine's are longer)
  int behind_sent = 0;          // state messages that said "behind": true
  bool active = true;       // a machine that is not running neither sends nor receives
  bool stale = false;       // what comes during a pass of over 1.5 frames is seen one look too late (a Wii's requests came back empty)
  std::vector<Datagram> unseen;
  std::vector<std::string> log;
  int leaves = 0, misdirected = 0;
  std::vector<std::string> leave_texts;
  // the game script
  bool want_match = true;
  int menu_frames = 40, menu_left = 40, run_frames = 30, ran = 0;
  bool in_stage_wait = false;
  int io_wait_left = 0, io_waits = 0;
  int runs = 0, prev_phase = BO_PH_CONNECTING;
  uint64_t phase_at[8] = {};   // when each phase was first entered
  std::vector<uint8_t> countdown_pads;  // the pads of the first countdown frame
  std::function<void(Side&)> on_running, on_frame, before;  // before: ahead of every step

  static void SendCb(void* ctx, uint32_t ip, uint16_t port, const uint8_t* d, uint32_t n)
  {
    Side& sd = *static_cast<Side*>(ctx);
    const std::string t = n > 1 && d[0] == 'C' ? std::string(reinterpret_cast<const char*>(d) + 1, n - 1) : "";
    if (t.find("\"t\":\"leave\"") != std::string::npos)
    {
      ++sd.leaves;
      sd.leave_texts.push_back(t);
    }
    if (t.find("\"behind\":true") != std::string::npos)
      ++sd.behind_sent;
    if (ip != sd.peer_ip || port != sd.peer_seen_port)
    {
      ++sd.misdirected;
      return;
    }
    sd.net->Send(1 - sd.me, sd.now, sd.ip, sd.seen_port, d, n);
  }
  static int IoWaitCb(void* ctx)
  {
    Side& sd = *static_cast<Side*>(ctx);
    if (sd.io_wait_left > 0)
    {
      --sd.io_wait_left;
      ++sd.io_waits;
      return 1;
    }
    return 0;
  }
  static void LogCb(void* ctx, const char* line)
  {
    Side& sd = *static_cast<Side*>(ctx);
    char t[32];
    std::snprintf(t, sizeof(t), "[%s %8.3f] ", sd.who, sd.now / 1e6);
    sd.log.push_back(std::string(t) + line);
    if (std::getenv("S3_LOG"))
      std::printf("    %s%s\n", t, line);
  }
  int Init(const BoSessionConfig& cfg, uint64_t t)
  {
    BoSessionEnv env{};
    env.send = SendCb;
    env.io_wait = IoWaitCb;
    env.log = LogCb;
    env.ctx = this;
    env.mem = MemOf(*g.img);
    env.scratch = scratch.data();
    env.scratch_words = (uint32_t)scratch.size();
    now = t;
    next = t;
    phase_at[BO_PH_CONNECTING] = t;
    return bo_session_init(s.get(), &cfg, &env, t);
  }
  void Note(uint64_t t)
  {
    if (s->phase != prev_phase)
    {
      if (!phase_at[s->phase])
        phase_at[s->phase] = t;
      if (s->phase == BO_PH_RUNNING)
      {
        ++runs;
        if (on_running)
          on_running(*this);
      }
      prev_phase = s->phase;
    }
  }
  void Recv(const Datagram& d, uint64_t t)
  {
    now = t;
    if (stale && pass_us > FRAME_US * 3 / 2)
    {
      unseen.push_back(d);
      return;
    }
    bo_session_recv(s.get(), d.ip, d.port, d.d.data(), (uint32_t)d.d.size(), t);
    Note(t);
  }
  // One loop-top pass (or the stage constructor's wait): BO_RUN or BO_WAIT.
  int Step(uint64_t t)
  {
    now = t;
    int r;
    if (before)
      before(*this);
    if (in_stage_wait)
    {
      r = bo_session_stage_create(s.get(), t);
      Note(t);
      if (r == BO_WAIT)
        return BO_WAIT;
      in_stage_wait = false;
      return BO_RUN;
    }
    r = bo_session_loop_top(s.get(), t);
    for (const Datagram& d : unseen)
      bo_session_recv(s.get(), d.ip, d.port, d.d.data(), (uint32_t)d.d.size(), t);
    unseen.clear();
    Note(t);
    if (r == BO_WAIT)
      return BO_WAIT;
    if (const uint8_t* pads = bo_session_pads(s.get()); pads && countdown_pads.empty())
      countdown_pads.assign(pads, pads + 4 * BO_PAD_SIZE);
    switch (g.scene)
    {
    case Game::MENU:
      if (want_match && --menu_left <= 0)
        g.SetScene(Game::PENDING);
      break;
    case Game::PENDING:
      // the loading pass: the scene changes and the stage is constructed in it
      g.SetScene(Game::MELEE);
      g.fc = 0;
      g.Counters();
      if (bo_session_stage_create(s.get(), t) == BO_WAIT)
        in_stage_wait = true;
      Note(t);
      break;
    case Game::MELEE:
      ++g.fc;
      ++g.pc;
      g.Counters();
      if (s->phase == BO_PH_RUNNING && ++ran >= run_frames)
      {
        bo_session_end_match(s.get(), "game set");
        Note(t);
        g.SetScene(Game::MENU);
        g.fc = 0;
        g.Counters();
        menu_left = menu_frames;
        ran = 0;
        countdown_pads.clear();
      }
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

// Two machines over the pretend network, run on a virtual clock until `stop` or `until`.
inline void RunPair(Net& net, Side* sides[2], uint64_t& t, uint64_t until, const std::function<bool()>& stop)
{
  while (t < until && !stop())
  {
    for (int to = 0; to < 2; ++to)
    {
      while (!net.q[to].empty() && net.q[to].front().at <= t)
      {
        Datagram d = std::move(net.q[to].front());
        net.q[to].erase(net.q[to].begin());
        if (sides[to]->active)
          sides[to]->Recv(d, t);
      }
    }
    for (int i = 0; i < 2; ++i)
    {
      Side& sd = *sides[i];
      if (sd.active && t >= sd.next)
        sd.next = t + (sd.Step(t) == BO_WAIT ? WAIT_STEP_US : sd.pass_us);
    }
    uint64_t n = net.Next();
    for (int i = 0; i < 2; ++i)
      if (sides[i]->active)
        n = std::min(n, sides[i]->next);
    t = std::max(t + 1, std::min(n, until));
  }
}

// The text of a control datagram ('C' only: a leave is one datagram), or "".
inline std::string ControlText(const uint8_t* d, size_t n)
{
  return n > 1 && d[0] == 'C' ? std::string(reinterpret_cast<const char*>(d) + 1, n - 1) : std::string();
}
}  // namespace game
