// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// Rollback between two Wiis: two of our sessions, each on a pretend game whose state is mixed from every
// pad of every frame, that can be saved and gone back to, and whose loop passes take what they take on a
// Wii (measured there: a drawn frame, the game's logic alone; the engine's save and load estimated from
// what they copy). Over networks from a wired LAN to a bad one: both games must end each frame in the
// same state with the same pads, each player's own pad must be the one its machine read, a game set that
// only a wrong guess showed must be undone, and the match must keep 59.94 frames a second.
// Included by test_bo_session.cpp (its Pair).

namespace
{
constexpr uint32_t RB_RULE = 0x805AF800, RB_COND = 0x805AF900, RB_RINFO = 0x805AF940, RB_OPI = 0x805AFA00,
                   RB_SESSION = TestImage::ARENA2 + 0x300000;
// a frame's logic, its drawing on the CPU, and on the GPU from the drawing's start (which waits for the
// GPU to be done with the last one); each up to so much more; the engine's save and load
constexpr uint32_t LOGIC_US = 3100, LOGIC_MORE_US = 900, DRAW_US = 4200, DRAW_MORE_US = 700, GPU_US = 10900,
                   GPU_MORE_US = 900, SAVE_US = 3000, LOAD_US = 3000;
constexpr uint32_t PATIENCE_US = 8000;
constexpr uint64_t RETRACE_US3 = 50050;  // a third of a us: 16683 1/3

struct RbCase
{
  const char* name;
  uint32_t delay_us, jitter_us;
  int loss, dup;
  int frames;
  int max_delay;      // the input delay it may end at
  int max_guess_pct;  // frames run on a guess
  double min_shown;   // of the TV's refreshes, those with a new picture, in percent
};

// One machine's game, controller, clock and TV.
struct RbSide
{
  Side *sd = nullptr, *other = nullptr;
  Rng r{1};
  // the controller: what it reads at a time
  uint64_t change_at = 0;
  uint16_t buttons = 0;
  int8_t stick = 0, target = 0;
  // saved
  struct State
  {
    uint32_t rng[3], fc, pc, asked, timer;
    uint8_t set, rinfo_tied, scm_flags, opi_flags, paused, prev_start, sd_phase;
    uint8_t quit_by, quit_rb, quit_op;
    int8_t pauser;
    int sd_wait, pause_lock, quit_frames;
  } kept{}, tops[32]{};
  // the disc: a file the game has asked for (a frame that did not happen may ask for one too), and what has
  // been read, which going back does not undo
  bool disc = false;
  uint32_t asked = 0, read = 0, reads = 0, reading = 0;
  static int Loading(void* ctx) { return static_cast<RbSide*>(static_cast<Side*>(ctx)->user)->asked != 0; }
  static int IoWait(void* ctx)
  {
    RbSide& x = *static_cast<RbSide*>(static_cast<Side*>(ctx)->user);
    if (x.sd->now < x.load_until)
      return 1;
    if (x.song_wait && x.sd->now < x.song_until)
      return ++x.song_waits;
    if (!x.asked)
      return 0;
    if (!x.reading)  // from here on it writes to memory
      x.read = x.read * 31 + x.asked;
    if (++x.reading < 20 + x.r.below(100))
      return 1;
    x.asked = x.reading = 0;
    x.reads += x.sd->s->game_set_frame < 0;  // (past it, one that has stopped waiting for the peer reads on its own)
    return 0;
  }
  // a song that the stage starts now and then: being prepared for 0.2 s, in which nothing is saved or gone back to
  int songs = 0, songs_started = 0, song_waits = 0;
  uint64_t song_until = 0;
  bool song_wait = true;
  static int Music(void* ctx, int wait)
  {
    RbSide& x = *static_cast<RbSide*>(static_cast<Side*>(ctx)->user);
    x.song_wait = wait != 0;
    return x.sd->now < x.song_until;
  }
  static uint32_t ToRefresh(void* ctx, uint64_t at)
  {
    const RbSide& x = *static_cast<RbSide*>(static_cast<Side*>(ctx)->user);
    return 16683 - (uint32_t)((at + x.tv_phase) * 3 % RETRACE_US3 / 3);
  }
  int saves = 0, loads = 0, fail_save_at = 0, fail_load_at = 0;
  uint32_t extra_us = 0;
  // what each frame ran with last, and the state it left
  struct Ran
  {
    std::array<uint8_t, 4 * BO_PAD_SIZE> pads;
    std::array<uint32_t, 3> state;
    uint64_t read_at;
  };
  std::vector<Ran> ran;
  std::map<int32_t, uint64_t> read_at;
  uint32_t slow_us = 0;  // a drawn frame's extra
  int stall_at = 0, slow_clock = 0, slow_pc = 0, slow_peer_us = 0;
  int load_at = 0;  // this frame asks for files that take 470 ms, the fifth after it for one of 110 ms
  uint64_t load_until = 0;
  uint32_t stall_us = 300000;
  int gain_every = 0;   // a Dolphin's game gains 12 ms on the clock in a frame in this many
  int short_every = 0;  // 35 ms more in a frame in this many
  // pause / quit / sudden death test hooks
  bool start_pulses = false, false_quit = false, pause_sim = false;
  int quit_at = 0, sd_at = 0, sd_real_tie = 0;
  int pause_at = 0, pause_hold = 1, unpause_at = 0, lras_at = 0, runback_at = 0, false_lras_at = 0;
  uint8_t paused = 0, prev_start = 0, sd_phase = 0, quit_op = 0;
  int8_t pauser = -1;
  int sd_wait = 0, pause_lock = 0, quit_frames = 0;
  int false_quits = 0, false_starts = 0, false_unpauses = 0, false_runbacks = 0, false_sds = 0, sd_entered = 0,
      sd_on_guess = 0;
  int32_t pause_frames = 0;
  std::vector<int> led_by;  // a Dolphin's frames ahead of the Wii, at each of its frames
  // Brawl Online's Dolphin (GameplaySession.cpp's HardTimeSync, UpdateTimeSync; GekkoNet's AdvantageHistory):
  // it guesses at once, up to 7 frames, and keeps the pace by the gap that the two sides' frame advantages tell
  bool pc = false, sees_pc = false;
  int local_adv[26] = {}, remote_adv[26] = {}, catch_up = 0;
  double speed = 0;
  void PcPace(BoSession& s, int32_t f)
  {
    s.hold_left = 0;  // (ours, not a Dolphin's)
    local_adv[f % 26] = s.run.head - s.run.remote_have + s.run.delay;
    remote_adv[f % 26] = s.run.adv_last;
    double ahead = 0;
    for (int i = 0; i < 26; ++i)
      ahead += (local_adv[i] - remote_adv[i]) / 52.0;
    if (f % 30 == 0 && f)
    {
      const double us = ahead * FRAME_US;
      speed = us > -250 && us < 8000 ? 0 : us < 0 ? std::min(-us / (3 * FRAME_US), 1.0) * 0.01 : -std::min(us / (3 * FRAME_US), 1.0) * 0.005;
      if (f <= 120 && us > 10000)
        s.due += std::min((int)((us - 10000) / FRAME_US) + 1, 5) * FRAME_US;
      if (f > 120 && us < -(FRAME_US + 10000.0))
        catch_up = std::min((int)((-us - 10000) / FRAME_US) + 1, 3);
    }
    if (slow_pc)  // it has no time left to catch up with
      speed = std::min(speed, 0.0), catch_up = 0;
    if (catch_up && f % 5 == 0)
      --catch_up, s.due -= FRAME_US;
    s.due = (uint64_t)((int64_t)s.due - (int64_t)(speed * FRAME_US));
  }
  int first_set_frame = 0, false_sets = 0;
  uint64_t started = 0, ended = 0;
  // the TV and its two picture buffers (lowlat.cpp): one is on the TV, so a picture gets the other at the
  // refresh that shows the one before it, and is shown at the first refresh after it is done. After SURPLUS
  // pictures in a row that were drawn well before that refresh, the next takes the place of the one that
  // waits for it; so does one that still has no buffer when the next frame is drawn
  static constexpr int SURPLUS = 30;
  uint64_t gpu_free = 0;
  int surplus = 0;
  uint32_t tv_phase = 0;
  uint64_t last_refresh = 0, pend_issue = 0, pend_done = 0, pend_read = 0;
  int pictures = 0, skipped = 0, replaced = 0;
  double latency_sum = 0, last_latency = 0;

  // the last picture, when the next frame is drawn
  void Picture(uint64_t now)
  {
    if (!pend_issue)
      return;
    const uint64_t last_at = last_refresh ? last_refresh * RETRACE_US3 / 3 - tv_phase : 0;
    const bool early = pend_done + 2000 <= last_at;
    const uint64_t first = ((pend_done + tv_phase) * 3 + RETRACE_US3 - 1) / RETRACE_US3;
    if (last_at > pend_issue && pend_done < last_at && (last_at > now || (early && surplus >= SURPLUS)))
    {
      ++replaced;
      surplus = 0;
      latency_sum -= last_latency;
    }
    else
    {
      surplus = last_at > pend_issue && early ? surplus + 1 : 0;
      last_refresh = std::max(first, last_refresh + 1);
      ++pictures;
    }
    last_latency = (double)(last_refresh * RETRACE_US3 / 3 - tv_phase) - (double)pend_read;
    latency_sum += last_latency;
    pend_issue = 0;
  }

  void Read(uint64_t now, uint8_t pad[BO_PAD_SIZE])
  {
    while (now >= change_at)
    {
      if (stick != target)
      {
        stick = (int8_t)(stick + std::max(-30, std::min(30, target - stick)));
        change_at += 4000;
        continue;
      }
      if (r.below(3))
        target = (int8_t)((int)r.below(3) * 80 - 80);
      if (r.below(2))
        buttons = (uint16_t)(r.below(3) ? 0 : 0x0100u << r.below(4));
      change_at += 30000 + r.below(250000);
    }
    std::memset(pad, 0, BO_PAD_SIZE);
    pad[2] = (uint8_t)(buttons >> 8), pad[3] = (uint8_t)buttons;
    pad[0x30] = (uint8_t)stick;
    if (start_pulses && sd && sd->s->phase == BO_PH_RUNNING)
    {
      // Joiner holds START on frame (f % 37 == 9) and releases on 10; pause is only allowed on
      // frame (f % 37 >= 10), so a host guessing frame 10 repeats START, pauses, and must take it back.
      if (sd->s->local_slot == 1 && (sd->s->run.head + sd->s->run.delay) % 37 == 9)
        pad[2] |= 0x10;
    }
    if (sd_at && !sd_real_tie && sd && sd->s->phase == BO_PH_RUNNING)
    {
      // Around the tie that only a wrong guess shows, the stick changes in every frame: a guess there is wrong.
      const int32_t tf = sd->s->run.head + sd->s->run.delay;
      if (tf >= sd_at - 3 && tf <= sd_at + 3)
        pad[0x30] = (uint8_t)(tf & 1 ? 80 : -80);
    }
    if (pause_sim && sd && sd->s->phase == BO_PH_RUNNING && sd->s->local_slot == 1)
    {
      // Scripted joiner inputs placed on exact GekkoNet frame tf = head + delay (START=0x1000,
      // LRAS=0x1160, RUNBACK L+R+Y=0x0860).
      const int32_t tf = sd->s->run.head + sd->s->run.delay;
      uint16_t b = 0;
      if (pause_at && tf >= pause_at && tf < pause_at + pause_hold)
        b |= 0x1000;
      if (false_lras_at && tf == false_lras_at)
        b |= 0x1960;
      if (unpause_at && tf == unpause_at)
        b |= 0x1000;
      if (lras_at && tf == lras_at)
        b |= 0x1160;
      if (runback_at && tf == runback_at)
        b |= 0x0860;
      if (b)
        pad[2] |= (uint8_t)(b >> 8), pad[3] |= (uint8_t)b;
    }
  }
  State Now()
  {
    TestImage& m = *sd->g.img;
    return {{m.Rd32(RNG[0]), m.Rd32(RNG[1]), m.Rd32(RNG[2])},
            sd->g.fc,
            sd->g.pc,
            asked,
            m.Rd32(RB_RULE + 0xE0),
            m.At(RB_RULE + 0x74)[0],
            m.At(RB_RINFO + 0xF)[0],
            m.At(SC_MELEE + 0xD8)[0],
            m.At(RB_OPI + 0x11B)[0],
            paused,
            prev_start,
            sd_phase,
            m.At(RB_SESSION + 0x21D)[0],
            m.At(RB_SESSION + 0x21E)[0],
            quit_op,
            pauser,
            sd_wait,
            pause_lock,
            quit_frames};
  }
  // GekkoNet saves every frame: it goes back to the first one guessed wrong, and stays 7 ahead of a slow peer
  void EachSaved(BoSession& s)
  {
    tops[s.run.frame % 32] = Now();
    if (s.kept < s.run.sure && s.run.sure < s.run.frame && s.game_set_frame < 0)
    {
      s.kept = s.run.sure;
      kept = tops[s.kept % 32];
    }
  }
  static int Save(void* ctx, int32_t)
  {
    RbSide& x = *static_cast<RbSide*>(static_cast<Side*>(ctx)->user);
    CHECKF(x.sd->now >= x.song_until, "saved while a song is prepared");
    if (++x.saves == x.fail_save_at)
      return 0;
    x.extra_us += SAVE_US;
    x.kept = x.Now();
    return 1;
  }
  static int Load(void* ctx)
  {
    RbSide& x = *static_cast<RbSide*>(static_cast<Side*>(ctx)->user);
    CHECKF(x.sd->now >= x.song_until, "went back while a song is prepared");
    if (++x.loads == x.fail_load_at)
      return 0;
    const uint64_t at = x.sd->now + x.extra_us;  // once the GPU is done with the last picture
    x.extra_us += LOAD_US + (x.gpu_free > at ? (uint32_t)(x.gpu_free - at) : 0);
    TestImage& m = *x.sd->g.img;
    for (int i = 0; i < 3; ++i)
      m.Be32(RNG[i], x.kept.rng[i]);
    x.sd->g.fc = x.kept.fc;
    x.sd->g.pc = x.kept.pc;
    x.asked = x.kept.asked;
    x.false_sets += m.At(RB_RULE + 0x74)[0] && !x.kept.set;
    x.false_quits += (m.At(RB_OPI + 0x11B)[0] & 0x30) != 0 && !(x.kept.opi_flags & 0x30);
    x.false_starts += x.paused != x.kept.paused;
    x.false_unpauses += x.kept.paused && !x.paused;
    x.false_runbacks += m.At(RB_SESSION + 0x21E)[0] && !x.kept.quit_rb;
    x.false_sds += (m.At(RB_RINFO + 0xF)[0] > 1) && !(x.kept.rinfo_tied > 1);
    m.At(RB_RULE + 0x74)[0] = x.kept.set;
    m.Be32(RB_RULE + 0xE0, x.kept.timer);
    m.At(RB_RINFO + 0xF)[0] = x.kept.rinfo_tied;
    m.At(SC_MELEE + 0xD8)[0] = x.kept.scm_flags;
    m.At(RB_OPI + 0x11B)[0] = x.kept.opi_flags;
    m.At(RB_SESSION + 0x21D)[0] = x.kept.quit_by;
    m.At(RB_SESSION + 0x21E)[0] = x.kept.quit_rb;
    x.paused = x.kept.paused;
    x.prev_start = x.kept.prev_start;
    x.sd_phase = x.kept.sd_phase;
    x.quit_op = x.kept.quit_op;
    x.pauser = x.kept.pauser;
    x.sd_wait = x.kept.sd_wait;
    x.pause_lock = x.kept.pause_lock;
    x.quit_frames = x.kept.quit_frames;
    x.sd->g.Counters();
    return 1;
  }
  void Attach(Side& side, Side& peer, uint32_t seed)
  {
    sd = &side;
    other = &peer;
    side.user = this;
    r = Rng(seed);
    tv_phase = r.below(16683);
    side.g.img->Be32(SC_MELEE + 0x54, RB_RULE);
    side.g.img->Be32(RB_RULE + 0x44, RB_COND);
    side.g.img->Be32(RB_RULE + 0xCC, RB_RINFO);
    side.g.img->At(RB_RINFO + 0xF)[0] = 1;
    side.g.img->Be32(SC_MELEE + 0x68, RB_OPI);
    side.g.img->Be32(RB_OPI, RB_OPI + 0x180);
    side.g.img->Str(RB_OPI + 0x180, "StOperatorInfoMelee");
    side.run_frames = 1000000;
    side.on_running = [this](Side& s) {
      started = s.now;
      change_at = s.now;
    };
    side.before = [this](Side& s) {
      uint8_t pad[BO_PAD_SIZE];
      if (pc)
        s.s->run.adv_bias = 0;
      if (sees_pc)
        s.s->peer.wii = 0;
      if (s.s->phase != BO_PH_RUNNING && s.s->phase != BO_PH_START_BARRIER)
        return;
      if (pc && s.s->phase == BO_PH_RUNNING)
        EachSaved(*s.s);
      Read(s.now, pad);
      bo_session_set_local_input(s.s.get(), pad);
      if (s.s->phase == BO_PH_RUNNING && s.now >= s.s->due && !read_at.count(s.s->run.head))
        read_at[s.s->run.head] = s.now;
    };
    side.on_frame = [this](Side& s) { Frame(s); };
  }
  void Frame(Side& s)
  {
    if (s.s->phase != BO_PH_RUNNING)
    {
      if (started && !ended)
        ended = s.now;
      s.pass_us = FRAME_US;
      return;
    }
    const int32_t f = s.s->run.frame - 1;
    const uint8_t* pads = s.s->pads;
    TestImage& m = *s.g.img;
    uint32_t h = 2166136261u ^ m.Rd32(RNG[0]) ^ read;
    for (uint32_t i = 0; i < 4 * BO_PAD_SIZE; ++i)
      h = (h ^ pads[i]) * 16777619u;
    m.Be32(RNG[2], m.Rd32(RNG[1]) * 1664525u + h);
    m.Be32(RNG[1], m.Rd32(RNG[0]) + 1013904223u);
    m.Be32(RNG[0], h);
    if (disc && h % 20 == 0)
      asked = h | 1;
    if (songs && f % songs == songs - 1)
      song_until = s.now + 200000, ++songs_started;
    // the game set: the joiner's A from first_set_frame on; and before it, a frame in which the other
    // player's stick was guessed wrong shows one that never happens
    const BoLockstep& o = other->s->run;
    const int port = 1 - s.s->local_slot;
    const bool wrong_stick =
        f > o.delay && f <= o.local_last && o.local[f % BO_LS_RING][0x30] != pads[port * BO_PAD_SIZE + 0x30];
    if (start_pulses)
    {
      // START (0x1000) toggles pause when allowed (f % 37 >= 10, modelling pause-unlock after hitlag/entry);
      // while paused, g_GameFrame.frameCounter stops advancing.
      const uint8_t st_now = (uint8_t)(((pads[2] | pads[BO_PAD_SIZE + 2]) & 0x10) != 0);
      const bool allowed = (f % 37) >= 10;
      if (allowed && st_now && !prev_start)
        paused ^= 1;
      prev_start = allowed ? st_now : 0;
      if (paused)
      {
        --s.g.fc;
        s.g.Counters();
        ++pause_frames;
      }
    }
    if (pause_sim)
    {
      // Brawl + PPOnline pause screen (online_match.cpp pponline_pauseResult): START enters pause
      // (with a 10-frame entry lockout), freezes g_GameFrame.fc, ignores non-pauser; LRAS (0x1160)
      // sets OPI_QUIT (0x30), SESSION quitBy and quitRunback (L+R+Y 0x0860 same-frame or within
      // RUNBACK_LATE_FRAMES = 10), and holds paused until the session ends.
      auto held = [&](int port) -> uint16_t {
        return (uint16_t)((uint16_t)pads[port * BO_PAD_SIZE + 2] << 8 | pads[port * BO_PAD_SIZE + 3]);
      };
      const uint16_t h0 = held(0), h1 = held(1);
      const uint8_t st = (uint8_t)(((h0 & 0x1000) ? 1 : 0) | ((h1 & 0x1000) ? 2 : 0));
      if (!paused)
      {
        for (int p = 0; p < 2; ++p)
        {
          if ((st & (1 << p)) && !(prev_start & (1 << p)))
          {
            paused = 1;
            pauser = (int8_t)p;
            pause_lock = 10;
            break;
          }
        }
      }
      else
      {
        --s.g.fc;
        s.g.Counters();
        ++pause_frames;
        const uint16_t hp = held(pauser);
        if (quit_op)
        {
          ++quit_frames;
          if (!m.At(RB_SESSION + 0x21E)[0] && quit_frames <= 10 && (hp & 0x0860) == 0x0860)
            m.At(RB_SESSION + 0x21E)[0] = 1;
        }
        else if (pause_lock > 0)
        {
          --pause_lock;
        }
        else if ((hp & 0x1160) == 0x1160)
        {
          quit_op = 1;
          quit_frames = 0;
          m.At(RB_OPI + 0x11B)[0] |= 0x30;
          m.At(RB_SESSION + 0x21D)[0] = (uint8_t)(pauser + 1);
          m.At(RB_SESSION + 0x21E)[0] = (hp & 0x0860) == 0x0860 ? 1 : 0;
        }
        else if ((hp & 0x1000) != 0)
        {
          paused = 0;
          pauser = -1;
        }
      }
      prev_start = st;
    }
    if (quit_at && f >= quit_at)
      m.At(RB_OPI + 0x11B)[0] = 0x30;
    else if (false_quit && f < first_set_frame && wrong_stick)
      m.At(RB_OPI + 0x11B)[0] = 0x30;
    if (sd_at)
    {
      const uint32_t left = f < sd_at ? (uint32_t)(sd_at - f) : 0u;
      m.Be32(RB_RULE + 0xE0, left);
      if (sd_real_tie)
      {
        // Real tie at sd_at -> Sudden Death (sd_stage 0 -> 1 -> 2), then KO at first_set_frame
        if (f == sd_at && sd_phase == 0)
        {
          if (s.s->run.sure <= f)
            ++sd_on_guess;
          m.At(RB_RULE + 0x74)[0] = 1;
          m.At(RB_RINFO + 0xF)[0] = 2;
          m.At(SC_MELEE + 0xD8)[0] = 0x80;
          sd_phase = 1;
          sd_wait = 24;
        }
        else if (sd_phase == 1)
        {
          if (--sd_wait <= 0)
          {
            // Brawl clears scMelee's GAME! flag, resets frame counter, and prepares SD music stream
            m.At(SC_MELEE + 0xD8)[0] = 0;
            s.g.fc = 0;
            s.g.Counters();
            song_until = s.now + 200000;
            ++songs_started;
            sd_phase = 2;
            ++sd_entered;
          }
        }
        else if (sd_phase == 2 && f >= first_set_frame)
        {
          m.At(SC_MELEE + 0xD8)[0] = 0x80;
        }
      }
      else if (f == sd_at && wrong_stick)
      {
        // False tie / Sudden Death reached ONLY on a wrong guess; real inputs keep r[0xF] = 1
        m.At(RB_RULE + 0x74)[0] = 1;
        m.At(RB_RINFO + 0xF)[0] = 2;
        m.At(SC_MELEE + 0xD8)[0] = 0x80;
      }
      else if (f >= first_set_frame && (pads[BO_PAD_SIZE + 2] & 1) != 0)
      {
        m.At(RB_RULE + 0x74)[0] = 1;
        m.At(RB_RINFO + 0xF)[0] = 1;
      }
    }
    else if (!quit_at && !pause_sim && (f >= first_set_frame ? (pads[BO_PAD_SIZE + 2] & 1) != 0 : wrong_stick))
      m.At(RB_RULE + 0x74)[0] = 1;
    else if (pause_sim && !paused && f >= first_set_frame && (pads[BO_PAD_SIZE + 2] & 1) != 0)
      m.At(RB_RULE + 0x74)[0] = 1;
    if ((int32_t)ran.size() <= f)
      ran.resize(f + 1);
    std::copy(pads, pads + 4 * BO_PAD_SIZE, ran[f].pads.begin());
    ran[f].state = s.g.Rngs();
    // the pass's time
    uint32_t us = extra_us;
    extra_us = 0;
    if (stall_at && f == stall_at && !s.s->rerun)
      us += stall_us;
    if (load_at && (f == load_at || f == load_at + 5) && !s.s->rerun)
      load_until = s.now + (f == load_at ? 470000 : 110000);
    if (short_every && f % short_every == 0 && f && !s.s->rerun)
      us += 35000;
    if (slow_clock && f % slow_clock == 0 && !s.s->rerun)
      ++s.s->due;
    if (slow_peer_us && !pc && !s.s->rerun)
      s.s->due += slow_peer_us;
    if (pc && !s.s->rerun)
    {
      PcPace(*s.s, f);
      led_by.push_back(s.s->run.head - other->s->run.head);
      if (gain_every && f % gain_every == 0 && f)
        s.s->due -= 12000;
      s.s->due += slow_pc;
      if (slow_pc)  // (it misses its own schedule, and says so)
        s.s->behind = 1;
    }
    us += LOGIC_US + r.below(LOGIC_MORE_US);
    if (pc)  // (what a Wii takes 10 ms for is next to nothing there)
      us /= 10;
    if (s.s->rerun)
    {
      s.pass_us = us;
      return;
    }
    if (!s.s->run.guesses)
    {
      s.pass_us = FRAME_US;
      return;
    }
    const uint32_t draw = pc ? 500 : DRAW_US + r.below(DRAW_MORE_US) + slow_us,
                   gpu = pc ? 1000 : GPU_US + r.below(GPU_MORE_US) + slow_us;
    const uint64_t start = std::max(s.now + us, gpu_free);
    if (start + draw > s.s->due + 8000)
    {
      ++skipped;
      s.pass_us = us;
      return;
    }
    Picture(s.now);
    s.pass_us = start + draw - s.now;
    pend_done = gpu_free = std::max(start + gpu, start + draw + 400);
    pend_issue = start + draw;
    // the controller read for frame f - delay plays in f (one the delay grew over: the nearest)
    const auto read = read_at.lower_bound(std::max(0, f - s.s->run.delay));
    pend_read = read == read_at.end() ? s.now : read->second;  // (the first frame can run in the pass that starts the match)
  }
};

// What else happens to the joiner in a match (all 0: nothing).
struct RbTrouble
{
  uint32_t slow_us = 0;                    // a drawn frame's extra
  int fail_save_at = 0, fail_load_at = 0;  // that save or load does not work
  int stall_at = 0;                        // 300 ms pass in this frame
  int wii_load_at = 0;                     // the host's frame that asks for Zelda's files, against a Dolphin
  int wii_stall_at = 0;                    // the host's frame that takes 560 ms (Zelda's files), against a Dolphin
  int wii_short_every = 0;                 // a frame in this many takes the host 35 ms longer (Zelda's change), against a Dolphin
  bool pc_gains = false;                   // ... and the PC's game gains 12 ms on the clock in it
  bool late_pong = false;                  // a load held up one of the host's pongs for 0.8 s before the match
  int gone_at = 0;                         // switched off
  int slow_clock = 0;                      // a frame in this many takes 1 us more than the host's
  bool disc = false;                       // both games load something every second or so
  bool pc = false;                         // the joiner is Brawl Online's Dolphin
  int slow_pc = 0;                         // ... and its frames take so many us too long
  int slow_peer_us = 0;                    // joiner (Wii) frames take so many us too long
  int songs = 0;                           // the host's stage starts a song every so many frames
  int bad_from = 0;                        // everything takes 45 ms longer for 200 frames from this one on
  int leave_on_wrong_guess = 0;            // joiner sends "leave" once host has an active wrong guess at/after this frame
  int quit_at = 0;                         // real pause-quit (OPI_QUIT) on this frame
  bool false_quit = false;                 // guessed frames trigger OPI_QUIT (must be undone)
  bool start_pulses = false;               // joiner taps START periodically, pausing fc on guesses and confirmed frames
  int sd_at = 0;                           // time runs out at this frame
  bool sd_real_tie = false;                // real Sudden Death (true) vs false tie on wrong guess only (false)
  int spike_at = 0;                        // hold joiner->host packets 60 ms across this frame to force a guess on it
};

int g_false_sets = 0;

// Both in the running match at once, then `c.frames` frames of it.
void RollbackCase(const RbCase& c, uint32_t seed, bool print, const RbTrouble& w = {})
{
  const int before = g_failures;
  Pair p;
  RbSide x[2];
  p.hc.input_delay = p.jc.input_delay = -1;
  p.hc.rollback = p.jc.rollback = 4;
  p.hc.patience_us = p.jc.patience_us = PATIENCE_US;
  if (w.pc)
  {
    p.jc.input_delay = 2;
    p.jc.rollback = 7;
    p.jc.patience_us = 0;
  }
  p.net.r = Rng(seed * 77 + 5);
  p.net.delay_us = c.delay_us;
  p.net.jitter_us = c.jitter_us;
  p.net.dup_pct = c.dup;
  p.Start();
  for (int i = 0; i < 2; ++i)
  {
    x[i].Attach(*p.sides[i], *p.sides[1 - i], seed * 10 + i);
    x[i].first_set_frame = c.frames;
    p.sides[i]->s->env.save = RbSide::Save;
    p.sides[i]->s->env.load = RbSide::Load;
    x[i].disc = w.disc;
    p.sides[i]->s->env.music = RbSide::Music;
    p.sides[i]->s->env.to_refresh = RbSide::ToRefresh;
    p.sides[i]->s->env.loading = RbSide::Loading;
    p.sides[i]->s->env.io_wait = RbSide::IoWait;
  }
  if (w.late_pong)
    p.h.s->peer.rtt.rtt_us = 180000, p.h.s->peer.rtt.last[0] = 800000;
  x[0].songs = w.songs;
  x[1].slow_us = w.slow_us;
  x[1].fail_save_at = w.fail_save_at;
  x[1].fail_load_at = w.fail_load_at;
  x[1].stall_at = w.stall_at;
  x[0].stall_at = w.wii_stall_at;
  x[0].load_at = w.wii_load_at;
  x[0].stall_us = 560000;
  x[0].short_every = w.wii_short_every;
  x[1].gain_every = w.pc_gains ? w.wii_short_every : 0;
  p.h.stale = w.wii_short_every && c.delay_us < 5000;
  x[1].slow_clock = w.slow_clock;
  x[1].slow_pc = w.slow_pc;
  x[1].slow_peer_us = w.slow_peer_us;
  x[1].pc = x[0].sees_pc = w.pc;
  for (int i = 0; i < 2; ++i)
  {
    x[i].start_pulses = w.start_pulses;
    x[i].false_quit = w.false_quit;
    x[i].quit_at = w.quit_at;
    x[i].sd_at = w.sd_at;
    x[i].sd_real_tie = w.sd_real_tie ? 1 : 0;
    if (w.sd_at)
    {
      p.sides[i]->g.img->Be32(MM + 0x20, (uint32_t)w.sd_at);
      p.sides[i]->g.img->Be32(RB_RULE + 0xE0, (uint32_t)w.sd_at);
    }
  }
  p.net.loss_pct = c.loss;
  bool left_wrong = false;
  int reordered = 0;
  uint64_t prev_sent_at[2] = {};
  p.Run(T0 + 60 * S + (uint64_t)c.frames * 40000, [&] {
    if (w.gone_at && p.j.s->phase == BO_PH_RUNNING && p.j.s->run.head >= w.gone_at)
      p.j.active = false;
    if (w.leave_on_wrong_guess && !left_wrong && p.h.s->phase == BO_PH_RUNNING &&
        p.h.s->run.head >= w.leave_on_wrong_guess && p.h.s->run.sure < p.h.s->run.head)
    {
      const int32_t gf = p.h.s->run.sure;
      const BoLockstep& jo = p.j.s->run;
      if (gf <= jo.local_last &&
          std::memcmp(p.h.s->guess[gf % BO_LS_REWIND], jo.local[gf % BO_LS_RING], BO_PAD_SIZE) != 0)
      {
        bo_session_stop(p.j.s.get());
        left_wrong = true;
      }
    }
    if (w.bad_from)
      p.net.delay_us = c.delay_us + (p.h.s->run.head >= w.bad_from && p.h.s->run.head < w.bad_from + 200 ? 45000 : 0);
    if (w.spike_at)
      p.net.delay_us = c.delay_us + (p.h.s->run.head >= w.spike_at - 4 && p.h.s->run.head <= w.spike_at + 4 ? 60000 : 0);
    for (int d = 0; d < 2; ++d)
    {
      if (p.net.q[d].size() >= 2 && p.net.q[d][0].at < prev_sent_at[d])
        ++reordered;
      if (!p.net.q[d].empty())
        prev_sent_at[d] = std::max(prev_sent_at[d], p.net.q[d][0].at);
    }
    return x[0].ended && (x[1].ended || !p.j.active || left_wrong);
  });
  g_false_sets += x[0].false_sets + x[1].false_sets;
  if (w.leave_on_wrong_guess)
  {
    const BoSession& s = *p.h.s;
    CHECKF(left_wrong && x[0].ended && s.phase == BO_PH_ENDED && s.disconnected && !s.desynced &&
               s.run.head <= s.run.sure + 4,
           "%s: left_wrong %d ended %d phase %d disc %d desync %d head %d sure %d '%s'", c.name, left_wrong,
           x[0].ended != 0, s.phase, s.disconnected, s.desynced, s.run.head, s.run.sure, s.error);
    std::printf("   %-34s peer left on wrong guess: host ended at frame %d (sure %d) '%s'\n", c.name, s.run.head,
                s.run.sure, s.error);
    p.DumpOnFail(before);
    return;
  }
  if (w.wii_stall_at && x[1].led_by.size() > w.wii_stall_at + 1300u)
  {
    // it runs on while we stand still, and is back at its lead soon after, not at its own half a percent
    const auto mean = [&](int from) {
      double sum = 0;
      for (int i = 0; i < 60; ++i)
        sum += x[1].led_by[from + i] / 60.0;
      return sum;
    };
    const double led = mean(w.wii_stall_at - 60), after = mean(w.wii_stall_at + 30);
    if (print)
      std::printf("   %-34s the PC ahead by %.1f frames before, then a second each %.1f %.1f %.1f, after 10 s %.1f, 20 s %.1f; "
                  "pictures left out %d\n", c.name, led, after, mean(w.wii_stall_at + 90), mean(w.wii_stall_at + 150),
                  mean(w.wii_stall_at + 600), mean(w.wii_stall_at + 1200), x[0].skipped);
    CHECKF(after < led + 2.5, "%s seed %u: the PC %.1f frames ahead after a stall, %.1f before", c.name, seed, after, led);
  }
  if (w.pc && !w.gone_at && !w.fail_load_at && x[1].led_by.size() > 1000)
  {
    double sum = 0;
    for (size_t i = 200; i < x[1].led_by.size(); ++i)
      sum += x[1].led_by[i];
    const double led = sum / (double)(x[1].led_by.size() - 200);
    if (print)
      std::printf("   %-34s the PC ahead by %.2f frames on average, went back %u times (at most %u), the Wii %u; pictures left out %d\n", c.name, led,
                  p.j.s->rollbacks, (unsigned)p.j.s->deepest, p.h.s->rollbacks, x[0].skipped);
    CHECKF(!w.pc_gains || p.j.s->rollbacks < 5, "%s seed %u: the PC went back %u times", c.name, seed, p.j.s->rollbacks);
    CHECKF(!w.wii_short_every || (led < 1 && p.j.s->rollbacks < 230), "%s seed %u: the PC %.2f frames ahead, went back %u times", c.name, seed, led, p.j.s->rollbacks);
  }
  if (w.gone_at || w.fail_load_at)
  {
    // the host plays no further than its guesses go, and ends as it does without rollback
    const BoSession& s = *p.h.s;
    CHECKF(x[0].ended && s.run.head <= s.run.sure + 4 && s.last_winner != 0 && (w.gone_at ? s.disconnected : s.desynced),
           "%s: head %d sure %d, '%s' '%s', phase %d", c.name, s.run.head, s.run.sure, s.end_reason, s.error, s.phase);
    CHECKF(w.gone_at || (p.j.s->desynced && p.j.s->phase == BO_PH_CONNECTED), "%s: the joiner '%s'", c.name, p.j.s->end_reason);
    std::printf("   %-34s the host ended at frame %d with '%s' %s\n", c.name, s.run.head, s.end_reason, s.error);
    p.DumpOnFail(before);
    return;
  }
  if (w.late_pong)
    CHECKF(p.h.s->wait_least == 1, "%s: input delay %d", c.name, p.h.s->wait_least);
  if (w.bad_from)  // our delay went up for it (where it did not do), and has come back down
  {
    CHECKF((seed != 1 || p.h.s->loose_need > 16) && p.h.s->run.delay == p.h.s->wait_least, "%s seed %u: input delay %d, at first %d, need %u",
           c.name, seed, p.h.s->run.delay, p.h.s->wait_least, p.h.s->loose_need);
    if (print)
      std::printf("   %-34s input delay %d at the end, %d at first, %u windows of calm for the next\n", c.name, p.h.s->run.delay,
                  p.h.s->wait_least, p.h.s->loose_need);
  }
  const size_t n = std::min(x[0].ran.size(), x[1].ran.size());
  size_t bad_pads = 0, bad_state = 0, first_bad = 0;
  // the last frames may have run without the peer's input, past the game set (as today)
  const int32_t set = std::max(p.h.s->game_set_frame, 0);
  for (size_t f = 0; f < n && (int32_t)f <= set; ++f)
  {
    if (x[0].ran[f].pads != x[1].ran[f].pads && !bad_pads++)
      first_bad = f;
    bad_state += x[0].ran[f].state != x[1].ran[f].state;
  }
  CHECKF(x[0].ended && x[1].ended && (int)n > (w.quit_at ? w.quit_at : c.frames),
         "%s seed %u: ended %d %d, %zu frames, phases %d %d '%s' '%s'", c.name,
         seed, x[0].ended != 0, x[1].ended != 0, n, p.h.s->phase, p.j.s->phase, p.h.s->error, p.j.s->error);
  CHECKF(!bad_pads && !bad_state, "%s seed %u: %zu frames with other pads (first %zu), %zu in another state", c.name, seed,
         bad_pads, first_bad, bad_state);
  const char* want_end = w.quit_at ? "quit" : "game set";
  for (int i = 0; i < 2; ++i)
  {
    const BoSession& s = *p.sides[i]->s;
    CHECKF(!std::strcmp(s.end_reason, want_end) && s.game_set_frame == p.h.s->game_set_frame && !s.desynced,
           "%s seed %u: %s ended '%s' (want '%s'), game set at %d vs %d", c.name, seed, p.sides[i]->who, s.end_reason,
           want_end, s.game_set_frame, p.h.s->game_set_frame);
    CHECKF(s.redo_differ == 0 && s.run.health_in > 0, "%s: %u frames run again differ, %u checksums came", c.name,
           s.redo_differ, s.run.health_in);
    CHECKF(s.deepest <= (x[i].pc ? 7u : 4u), "%s: went back %u frames", c.name, s.deepest);
    const double secs = (x[i].ended - x[i].started) / 1e6, fps = s.run_frames / secs,
                 shown = 100.0 * x[i].pictures / (secs * 1e6 / (RETRACE_US3 / 3.0)),
                 latency = x[i].latency_sum / std::max<int>(1, s.run_frames - x[i].skipped) / 1000;
    if (print)
      std::printf("   %-34s %s: %.2f fps, input delay %d, guessed %.1f%%, went back %u times (at most %u), %u frames again, "
                  "new picture in %.1f%% of refreshes, controller to refresh %.1f ms, false game sets %d\n",
                  i ? "" : c.name, i ? "joiner" : "host  ", fps, s.run.delay, 100.0 * s.guessed / s.run_frames, s.rollbacks,
                  s.deepest, s.reruns, shown, latency, x[i].false_sets);
    if (print && !i && w.songs)
      std::printf("   %-34s %d songs started, waited for them %d times 0.5 ms\n", "", x[0].songs_started, x[0].song_waits);
    CHECKF(!w.pc || i || w.slow_pc || w.disc || w.sd_real_tie || c.dup >= 100 || (latency > 26 + 16.7 * s.wait_least && latency < 31 + 16.7 * (s.wait_least + 2)),
           "%s seed %u: %.1f ms to the TV", c.name, seed, latency);
    CHECKF((s.run.guesses == 0) == (w.fail_save_at && i == 1), "%s: %s guesses %d", c.name, p.sides[i]->who, s.run.guesses);
    CHECKF(!w.disc || (x[i].reads > 20 && x[i].reads == x[1 - i].reads), "%s: %u files read, the other %u", c.name, x[i].reads,
           x[1 - i].reads);
    if (w.pc)
    {
      // no word of the pace goes to it, and what it does as well as a Dolphin is not our business
      CHECKF(p.j.s->peer_pace.window < 0 && !p.h.s->paced && p.h.s->run.adv_bias >= -p.h.s->run.delay, "%s: a pace message went, or the lead is %d",
             c.name, p.h.s->run.adv_bias);
      if (print && !i)
        std::printf("   %-34s lead %d, held back %u ms, waited %u times\n", "", s.run.adv_bias, s.held_us / 1000, s.run_waits);
      if (i)
        continue;
    }
    if (w.slow_pc || w.slow_peer_us)  // the match at its speed
      CHECKF(std::fabs(fps - 1e6 / (1e6 / 59.94 + (w.slow_pc ? w.slow_pc : w.slow_peer_us))) < 0.5,
             "%s: %s %.2f frames a second (want %.2f)", c.name, p.sides[i]->who, fps,
             1e6 / (1e6 / 59.94 + (w.slow_pc ? w.slow_pc : w.slow_peer_us)));
    if (!w.fail_save_at && !w.stall_at && !w.wii_stall_at && !w.wii_load_at && !w.disc && !w.slow_pc && !w.slow_peer_us && !w.sd_real_tie &&
        !w.quit_at && !w.start_pulses)
    {
      CHECKF(fps > (c.loss < 5 && c.dup < 50 && !w.spike_at ? 59.7 : 58.0) && fps < (w.pc_gains ? 60.3 : 60.1), "%s seed %u: %.2f frames a second", c.name, seed, fps);
      CHECKF(s.run.delay <= (w.pc ? s.wait_least + 2 : c.max_delay), "%s seed %u: input delay %d", c.name, seed, s.run.delay);
      CHECKF(100.0 * s.guessed / s.run_frames <= c.max_guess_pct, "%s seed %u: %u of %u guessed", c.name, seed, s.guessed,
             s.run_frames);
      CHECKF(shown >= c.min_shown, "%s seed %u: %.1f%% of refreshes with a new picture", c.name, seed, shown);
    }
  }
  if (c.dup >= 100)
    CHECKF(reordered > 0, "%s: no datagrams arrived out of order", c.name);
  if (w.false_quit)
    CHECKF(x[0].false_quits + x[1].false_quits > 0, "%s: no guessed quit was triggered and undone", c.name);
  if (w.start_pulses)
    CHECKF(x[0].false_starts + x[1].false_starts > 0, "%s: no guessed START pause was triggered and undone", c.name);
  if (w.sd_at && !w.sd_real_tie)
    CHECKF(x[0].false_sds + x[1].false_sds > 0, "%s: no guessed Sudden Death tie was triggered and undone", c.name);
  if (w.sd_at && w.sd_real_tie)
    CHECKF(p.h.s->sd_stage == 2 && p.j.s->sd_stage == 2 && x[0].sd_entered == 1 && x[1].sd_entered == 1 &&
               x[0].sd_on_guess + x[1].sd_on_guess > 0,
           "%s: sd_stage %u/%u, entered %d/%d, on_guess %d/%d", c.name, p.h.s->sd_stage, p.j.s->sd_stage,
           x[0].sd_entered, x[1].sd_entered, x[0].sd_on_guess, x[1].sd_on_guess);
  if (print && (c.dup >= 100 || w.false_quit || w.start_pulses || w.sd_at))
    std::printf("   %-34s extra: reordered %d, false_quits %d, false_starts %d, false_sds %d, sd_on_guess %d\n", "",
                reordered, x[0].false_quits + x[1].false_quits, x[0].false_starts + x[1].false_starts,
                x[0].false_sds + x[1].false_sds, x[0].sd_on_guess + x[1].sd_on_guess);
  p.DumpOnFail(before);
}
}  // namespace

void test_rollback()
{
  static const RbCase cases[] = {
      {"wired LAN: 0.3 ms, jitter 0.4", 300, 400, 0, 0, 3600, 0, 2, 97.0},
      {"good Wi-Fi: 1 ms, jitter 1.5, 1% loss", 1000, 1500, 1, 0, 3600, 0, 5, 97.5},
      {"poor Wi-Fi: 2 ms, jitter 4, 2% loss", 2000, 4000, 2, 0, 3600, 1, 5, 98.0},
      {"near: 5 ms, jitter 2, 1% loss", 5000, 2000, 1, 0, 3600, 1, 9, 97.0},
      {"10 ms, jitter 4, 1% loss", 10000, 4000, 1, 0, 3600, 1, 9, 97.0},
      {"25 ms, jitter 8, 2% loss", 25000, 8000, 2, 0, 3600, 2, 10, 96.5},
      {"40 ms, jitter 20, 5% loss, 5% dup", 40000, 20000, 5, 5, 3600, 4, 40, 90.0},
      {"60 ms, jitter 50, 20% loss, 10% dup", 60000, 50000, 20, 10, 3600, 9, 40, 90.0},
  };
  for (const auto& c : cases)
    for (uint32_t seed = 1; seed <= 6; ++seed)
      RollbackCase(c, seed, seed == 1);
  std::printf("   game sets that only a wrong guess showed, undone: %d\n", g_false_sets);
  CHECK(g_false_sets > 0);
  RbTrouble w;
  w.slow_clock = 2;  // 30 parts in a million
  RollbackCase({"clocks 30 ppm apart", 1000, 1500, 1, 0, 20000, 0, 5, 98.0}, 1, true, w);
  w = {};
  w.slow_us = 7000;  // over a frame: the pictures it cannot draw are left out, the match keeps its pace
  RollbackCase({"the joiner draws too slowly", 1000, 1500, 1, 0, 3600, 1, 60, 40.0}, 1, true, w);
  w = {};
  w.stall_at = 1500;
  RollbackCase({"the joiner stalls for 300 ms", 1000, 1500, 1, 0, 3600, 1, 100, 0.0}, 1, true, w);
  w = {};
  w.fail_save_at = 20;
  RollbackCase({"the joiner's 20th save fails", 2000, 9000, 15, 0, 3600, 9, 100, 0.0}, 1, true, w);
  w = {};
  w.disc = true;
  RollbackCase({"both load files, 10 ms", 10000, 4000, 1, 0, 3600, 9, 100, 0.0}, 1, true, w);
  RollbackCase({"both load files, 40 ms, 5% loss", 40000, 20000, 5, 5, 3600, 9, 100, 0.0}, 2, true, w);
  for (uint32_t seed = 3; seed < 11; ++seed)
    RollbackCase({"both load files, 40 ms, 5% loss", 40000, 20000, 5, 5, 3600, 9, 100, 0.0}, seed, false, w);
  w.disc = false;
  w.fail_load_at = 3;
  RollbackCase({"the joiner's 3rd load fails", 2000, 9000, 15, 0, 3600, 9, 100, 0.0}, 1, true, w);
  // Brawl Online's Dolphin on the other side: guesses as well, but no messages to keep the pace together. (Near
  // ones: played by our session, it saves only when no guess is open, and on a far link one always is.)
  w = {};
  w.pc = true;
  static const RbCase pcs[] = {
      {"a PC: 1 ms, jitter 1.5, 1% loss", 1000, 1500, 1, 0, 3600, 0, 5, 97.0},
      {"a PC: 5 ms, jitter 10, 3% loss", 5000, 10000, 3, 0, 3600, 0, 10, 90.0},
      {"a PC: 25 ms, jitter 8, 2% loss", 25000, 8000, 2, 0, 3600, 0, 20, 90.0},
  };
  for (const auto& c : pcs)
    for (uint32_t seed = 1; seed <= 6; ++seed)
      RollbackCase(c, seed, seed == 1, w);
  w.wii_stall_at = 1500;
  static const RbCase stalls[] = {
      {"a PC: we load for 0.56 s, 1 ms", 1000, 1500, 1, 0, 3600, 0, 100, 0.0},
      {"a PC: we load for 0.56 s, 15 ms", 15000, 4000, 1, 0, 3600, 0, 100, 0.0},
      {"a PC: we load for 0.56 s, 25 ms", 25000, 8000, 2, 0, 3600, 0, 100, 0.0},
  };
  for (const auto& c : stalls)
    for (uint32_t seed = 1; seed <= 6; ++seed)
      RollbackCase(c, seed, seed == 1, w);
  w.wii_stall_at = 0;
  w.wii_load_at = 1500;
  static const RbCase loads[] = {
      {"a PC: Zelda from the card, 1 ms", 1000, 1500, 1, 0, 3600, 0, 100, 0.0},
      {"a PC: Zelda from the card, 15 ms", 15000, 4000, 1, 0, 3600, 0, 100, 0.0},
  };
  for (const auto& c : loads)
    for (uint32_t seed = 1; seed <= 6; ++seed)
      RollbackCase(c, seed, seed == 1, w);
  w.wii_load_at = 0;
  w.wii_short_every = 300;
  static const RbCase shorts[] = {
      {"a PC: we lose 35 ms every 5 s, 1 ms", 1000, 1500, 1, 0, 3600, 0, 100, 0.0},
      {"a PC: we lose 35 ms every 5 s, 15 ms", 15000, 4000, 1, 0, 3600, 0, 100, 0.0},
  };
  for (const auto& c : shorts)
    for (uint32_t seed = 1; seed <= 6; ++seed)
      RollbackCase(c, seed, seed == 1, w);
  w.pc_gains = true;
  for (uint32_t seed = 1; seed <= 6; ++seed)
    RollbackCase({"a PC: ... and it gains 12 ms, 1 ms", 1000, 1500, 1, 0, 3600, 0, 100, 0.0}, seed, seed == 1, w);
  w.pc_gains = false;
  w.wii_short_every = 0;
  w.bad_from = 600;
  for (uint32_t seed = 1; seed <= 6; ++seed)
    RollbackCase({"a PC: 45 ms more for 3 s", 5000, 3000, 1, 0, 6000, 0, 100, 0.0}, seed, seed == 1, w);
  w.bad_from = 0;
  w.late_pong = true;
  RollbackCase({"a PC: a pong of 0.8 s, 1 ms", 1000, 1500, 1, 0, 3600, 0, 5, 97.0}, 1, true, w);
  w.late_pong = false;
  w.songs = 200;
  for (uint32_t seed = 1; seed <= 6; ++seed)
    RollbackCase({"a PC: songs change, 5 ms, jitter 3", 5000, 3000, 1, 0, 3600, 0, 10, 97.0}, seed, seed == 1, w);
  w.songs = 0;
  w.disc = true;
  RollbackCase({"a PC: both load files, 10 ms", 10000, 4000, 1, 0, 3600, 9, 100, 0.0}, 1, true, w);
  w.disc = false;
  w.slow_pc = 600;
  RollbackCase({"a PC at 57.9 frames a second", 1000, 1500, 1, 0, 3600, 0, 100, 0.0}, 1, true, w);
  w = {};
  w.gone_at = 700;
  RollbackCase({"the joiner is gone", 2000, 4000, 1, 0, 3600, 9, 100, 0.0}, 1, true, w);

  // ---- extra situational cases (a)-(f) ----
  // (a) datagrams out of order and duplicated (100% dup, 45 ms jitter > 2.5 frames)
  w = {};
  RollbackCase({"(a) out of order + 100% dup (2 Wii)", 15000, 45000, 0, 100, 3600, 9, 100, 80.0}, 1, true, w);
  w.pc = true;
  RollbackCase({"(a) out of order + 100% dup (PC)", 15000, 45000, 0, 100, 3600, 9, 100, 80.0}, 2, true, w);

  // (b) peer leaves or quits on a frame that was guessed wrong
  w = {};
  w.leave_on_wrong_guess = 600;
  RollbackCase({"(b) peer leaves on wrong guess", 2000, 12000, 5, 0, 3600, 9, 100, 0.0}, 1, true, w);
  w = {};
  w.false_quit = true;
  RollbackCase({"(b) guessed quit undone", 10000, 15000, 3, 0, 3600, 9, 100, 0.0}, 1, true, w);
  w = {};
  w.quit_at = 700;
  w.spike_at = 700;
  RollbackCase({"(b) real quit on guessed frame", 5000, 8000, 2, 0, 3600, 9, 100, 0.0}, 1, true, w);

  // (c) START pressed on a frame that was guessed wrong and taken back (g_GameFrame.fc stops during pause)
  w = {};
  w.start_pulses = true;
  RollbackCase({"(c) guessed START pause undone", 10000, 15000, 8, 0, 7200, 9, 100, 0.0}, 1, true, w);

  // (d) time running out and sudden death reached on a guessed frame
  w = {};
  w.sd_at = 600;
  w.sd_real_tie = false;
  w.spike_at = 600;
  RollbackCase({"(d) false Sudden Death undone", 5000, 10000, 2, 0, 1200, 9, 100, 0.0}, 1, true, w);
  w = {};
  w.sd_at = 600;
  w.sd_real_tie = true;
  w.spike_at = 600;
  RollbackCase({"(d) real Sudden Death on guess", 5000, 8000, 2, 0, 1200, 9, 100, 0.0}, 1, true, w);

  // (e) 28,800-frame (8 min) match with 30 ppm clock drift
  w = {};
  w.slow_clock = 2;
  RollbackCase({"(e) 28800 frames, 30 ppm (2 Wii)", 1000, 1500, 1, 0, 28800, 0, 5, 97.5}, 1, true, w);
  w.pc = true;
  RollbackCase({"(e) 28800 frames, 30 ppm (PC)", 5000, 3000, 1, 0, 28800, 0, 10, 97.0}, 1, true, w);

  // (f) a peer that only makes 55 frames a second (~18,182 us/frame -> +1500 us): we take on its pace, and do not
  // run ahead on guesses
  w = {};
  w.pc = true;
  w.slow_pc = 1500;
  RollbackCase({"(f) PC peer at 55 fps", 1000, 1500, 1, 0, 3600, 0, 20, 0.0}, 1, true, w);
  w = {};
  w.slow_peer_us = 1500;
  RollbackCase({"(f) Wii peer at 55 fps", 1000, 1500, 1, 0, 3600, 9, 20, 0.0}, 1, true, w);

  // a Peak+ without rollback on the other side: both wait for inputs, as before
  Pair p;
  p.hc.input_delay = p.jc.input_delay = -1;
  p.hc.rollback = 4;
  p.h.run_frames = p.j.run_frames = 1000000;
  p.Start();
  RbSide x;
  p.h.user = &x;
  p.h.s->env.save = RbSide::Save;
  p.h.s->env.load = RbSide::Load;
  p.Run(T0 + 60 * S, [&] { return p.h.ran >= 300 && p.j.ran >= 300; });
  CHECKF(p.h.ran >= 300 && !p.h.s->run.guesses && !p.j.s->run.guesses && p.h.s->run.delay == 2 && p.j.s->run.delay == 2 &&
             p.h.s->peer.wii == 1 && p.j.s->peer.wii == 2 && x.saves == 0,
         "guesses %d %d, delay %d %d, pw %d %d", p.h.s->run.guesses, p.j.s->run.guesses, p.h.s->run.delay,
         p.j.s->run.delay, p.h.s->peer.wii, p.j.s->peer.wii);
  std::printf("   a Peak+ without rollback: input delay %d on both, nothing guessed\n", p.h.s->run.delay);

  // both have it, but at the barrier one finds that this match cannot be rolled back: the same
  Pair q;
  q.hc.input_delay = q.jc.input_delay = -1;
  q.hc.rollback = q.jc.rollback = 4;
  q.h.run_frames = q.j.run_frames = 1000000;
  q.Start();
  RbSide y[2];
  static int asked;
  asked = 0;
  for (int i = 0; i < 2; ++i)
  {
    q.sides[i]->user = &y[i];
    q.sides[i]->s->env.save = RbSide::Save;
    q.sides[i]->s->env.load = RbSide::Load;
    q.sides[i]->s->env.arm = [](void* ctx) { return ++asked, static_cast<Side*>(ctx)->s->cfg.host ? 1 : 0; };
  }
  q.Run(T0 + 60 * S, [&] { return q.h.ran >= 300 && q.j.ran >= 300; });
  CHECKF(q.h.ran >= 300 && asked == 2 && !q.h.s->run.guesses && !q.j.s->run.guesses && q.h.s->run.delay == 2 &&
             q.j.s->run.delay == 2 && y[0].saves + y[1].saves == 0,
         "asked %d, guesses %d %d, delay %d %d", asked, q.h.s->run.guesses, q.j.s->run.guesses, q.h.s->run.delay,
         q.j.s->run.delay);

  // Ranked + rollback (1): hold_back() for a slow peer must not count as our own lateness
  // (own_late, behind, BO_CAUSE_SELF) in either Wii-vs-Wii or Wii-vs-PC; a truly slow local machine
  // must still count as BO_CAUSE_SELF.
  for (const int mode : {0, 1, 2})  // 0: slow Wii peer, 1: slow PC peer, 2: slow Wii host
  {
    const int b = g_failures;
    const bool pc = mode == 1;
    Pair r;
    RbSide rx[2];
    r.hc.ranked = r.jc.ranked = 1;
    r.hc.input_delay = r.jc.input_delay = -1;
    r.hc.rollback = 4;
    r.jc.rollback = pc ? 7 : 4;
    r.hc.patience_us = PATIENCE_US;
    r.jc.patience_us = pc ? 0 : PATIENCE_US;
    if (pc)
    {
      r.jc.input_delay = 2;
      r.hc.no_lead = 1;  // Wii paces via hold_back() against slow PC
    }
    r.net.r = Rng(900 + mode);
    r.net.delay_us = 1000;
    r.net.jitter_us = 500;
    r.net.loss_pct = 0;
    r.Start();
    for (int i = 0; i < 2; ++i)
    {
      rx[i].Attach(*r.sides[i], *r.sides[1 - i], 910 + mode * 10 + i);
      rx[i].first_set_frame = 10000;
      r.sides[i]->s->env.save = RbSide::Save;
      r.sides[i]->s->env.load = RbSide::Load;
      r.sides[i]->s->env.to_refresh = RbSide::ToRefresh;
    }
    rx[1].pc = rx[0].sees_pc = pc;
    // Slow peer (mode 0/1) or slow host (mode 2) that runs slow in bursts (80 ms, then 21 of every 32 frames at
    // +4000 us, peer.behind == 1) and recovers for 10 frames while the healthy
    // side executes hold_back() with hold_step > LATE_US and pass_wait_us == 0.
    const int slow_idx = mode == 2 ? 0 : 1;
    int host_ever_behind = 0, joiner_ever_behind = 0;
    r.sides[slow_idx]->on_running = [&](Side& s) {
      rx[slow_idx].started = s.now;
      rx[slow_idx].change_at = s.now + 1000 * S;
    };
    for (int i = 0; i < 2; ++i)
    {
      r.sides[i]->on_frame = [&, i](Side& s) {
        if (i == slow_idx && s.s->phase == BO_PH_RUNNING && !s.s->rerun)
        {
          const int32_t f = s.s->run.frame - 1;
          const int extra = (f % 32) == 0 ? 80000 : (f % 32) < 22 ? 4000 : 0;
          if (pc && i == 1)
            rx[1].slow_pc = extra;
          else
            rx[i].slow_peer_us = extra;
        }
        rx[i].Frame(s);
        if (i == 0 && s.s->behind)
          host_ever_behind = 1;
        if (i == 1 && s.s->behind)
          joiner_ever_behind = 1;
      };
    }
    r.Run(T0 + 180 * S, [&] { return r.h.s->phase == BO_PH_ENDED && r.j.s->phase == BO_PH_ENDED; });
    const BoSession &hs = *r.h.s, &js = *r.j.s;
    CHECKF(hs.phase == BO_PH_ENDED && js.phase == BO_PH_ENDED && hs.quality_aborted && js.quality_aborted,
           "mode %d: phases %d %d aborted %d %d", mode, hs.phase, js.phase, hs.quality_aborted, js.quality_aborted);
    if (mode != 2)
    {
      CHECKF(hs.held_us > 500000, "mode %d: host never held back enough (held_us %u)", mode, hs.held_us);
      CHECKF(hs.own_late == 0 && !host_ever_behind && hs.quality_cause == BO_CAUSE_PEER,
             "mode %d: healthy host blamed self: own_late %u ever_behind %d cause %u (held %u ms, peer behind %u)",
             mode, hs.own_late, host_ever_behind, hs.quality_cause, hs.held_us / 1000, hs.peer.behind);
      CHECKF(js.quality_cause == BO_CAUSE_SELF, "mode %d: slow peer cause %u (want SELF)", mode, js.quality_cause);
    }
    else
    {
      CHECKF(hs.own_late > 100 && host_ever_behind && hs.quality_cause == BO_CAUSE_SELF,
             "mode 2: slow host own_late %u ever_behind %d cause %u (want SELF)", hs.own_late, host_ever_behind,
             hs.quality_cause);
      CHECKF(js.own_late == 0 && !joiner_ever_behind && js.quality_cause == BO_CAUSE_PEER,
             "mode 2: healthy joiner blamed self: own_late %u ever_behind %d cause %u", js.own_late, joiner_ever_behind,
             js.quality_cause);
    }
    std::printf("   Ranked hold_back mode %d: host own_late %u ever_behind %d cause %u (held %u ms), joiner own_late %u cause %u\n",
                mode, hs.own_late, host_ever_behind, hs.quality_cause, hs.held_us / 1000, js.own_late, js.quality_cause);
    r.DumpOnFail(b);
  }

  // Ranked + rollback (2): after !go_back() fails locally in game 1, the restarted game plays without
  // rollback (on both sides for 2 Wiis; on the Wii with lead for Wii vs PC, no protocol change), and
  // game 2 turns rollback back on.
  for (const bool pc : {false, true})
  {
    const int b = g_failures;
    Pair r;
    RbSide rx[2];
    r.hc.ranked = r.jc.ranked = 1;
    r.hc.input_delay = r.jc.input_delay = -1;
    r.hc.rollback = 4;
    r.jc.rollback = pc ? 7 : 4;
    r.hc.patience_us = PATIENCE_US;
    r.jc.patience_us = pc ? 0 : PATIENCE_US;
    if (pc)
      r.jc.input_delay = 2;
    r.net.r = Rng(pc ? 952 : 951);
    r.net.delay_us = 2000;
    r.net.jitter_us = 15000;
    r.net.loss_pct = 5;
    r.Start();
    static int arm_calls[2];
    arm_calls[0] = arm_calls[1] = 0;
    uint32_t exited_match[2] = {0, 0};
    int seen_guesses[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    int seen_paced[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    int seen_restore[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    int seen_arm_after[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    int saves_before_m1[2] = {0, 0}, saves_after_m1[2] = {0, 0};
    int adv_m1_host = 0;
    for (int i = 0; i < 2; ++i)
    {
      rx[i].Attach(*r.sides[i], *r.sides[1 - i], 960 + (pc ? 10 : 0) + i);
      rx[i].first_set_frame = 2000;
      r.sides[i]->s->env.save = RbSide::Save;
      r.sides[i]->s->env.load = RbSide::Load;
      r.sides[i]->s->env.to_refresh = RbSide::ToRefresh;
      r.sides[i]->s->env.arm = [](void* ctx) {
        const int slot = static_cast<Side*>(ctx)->me;
        ++arm_calls[slot];
        return 1;
      };
      r.sides[i]->on_frame = [&, i](Side& s) {
        BoSession& bs = *s.s;
        if (bs.phase == BO_PH_RUNNING && bs.match_index < 3 && seen_guesses[bs.match_index][i] < 0)
        {
          seen_guesses[bs.match_index][i] = bs.run.guesses;
          seen_paced[bs.match_index][i] = bs.paced;
          seen_restore[bs.match_index][i] = bs.setup.restore.valid;
          seen_arm_after[bs.match_index][i] = arm_calls[i];
          if (bs.match_index == 1)
          {
            saves_before_m1[i] = rx[i].saves;
            if (i == 0)
              adv_m1_host = bs.run.adv_bias;
          }
        }
        if (bs.phase == BO_PH_RUNNING && bs.match_index == 0 && bs.run.frame >= 40 && i == (pc ? 0 : 1) &&
            !rx[i].fail_load_at)
          rx[i].fail_load_at = rx[i].loads + 1;
        rx[i].Frame(s);
        if (s.g.scene == Game::MELEE && bs.phase == BO_PH_CONNECTED && bs.match_index > exited_match[i] &&
            bs.match_index <= 3)
        {
          if (bs.match_index == 2)
            saves_after_m1[i] = rx[i].saves;
          exited_match[i] = bs.match_index;
          s.g.SetScene(Game::MENU);
          s.g.fc = 0;
          s.g.Counters();
          s.g.img->At(RB_RULE + 0x74)[0] = 0;
          s.menu_left = s.menu_frames;
          s.ran = 0;
          s.countdown_pads.clear();
          rx[i].started = rx[i].ended = 0;
          rx[i].ran.clear();
          rx[i].read_at.clear();
          rx[i].gpu_free = rx[i].pend_done = rx[i].pend_issue = rx[i].last_refresh = 0;
          rx[i].first_set_frame = 200;
        }
        BoLobby v;
        bo_session_lobby(&bs, &v);
        if (s.g.scene == Game::MENU && bs.phase == BO_PH_CONNECTED && bs.lock.game != v.game && bs.match_index < 3)
          LockFor(s, v.game, i ? 0x15 : 0x09);
      };
    }
    rx[1].pc = rx[0].sees_pc = pc;
    LockFor(r.h, 1, 0x09);
    LockFor(r.j, 1, 0x15);
    r.Run(T0 + 300 * S, [&] { return exited_match[0] >= 3 && exited_match[1] >= 3; });
    CHECKF(exited_match[0] == 3 && exited_match[1] == 3, "pc=%d: matches finished %u/%u (phases %d/%d)", pc,
           exited_match[0], exited_match[1], r.h.s->phase, r.j.s->phase);
    CHECKF(r.h.s->session_desyncs == 1 && r.j.s->session_desyncs == 1 && !r.h.s->desync_cancelled,
           "pc=%d: desyncs %u/%u cancelled %u", pc, r.h.s->session_desyncs, r.j.s->session_desyncs,
           r.h.s->desync_cancelled);
    // Match 0: rollback on (both sides). Match 1 (restarted game): rollback OFF (both Wiis, or Wii vs PC).
    // Match 2 (next game): rollback back ON.
    CHECKF(seen_guesses[0][0] == 1 && seen_guesses[0][1] == 1, "pc=%d: m0 guesses %d/%d", pc, seen_guesses[0][0],
           seen_guesses[0][1]);
    CHECKF(seen_restore[1][0] == 1 && seen_restore[1][1] == 1, "pc=%d: m1 restore %d/%d", pc, seen_restore[1][0],
           seen_restore[1][1]);
    CHECKF(seen_guesses[1][0] == 0 && (pc || seen_guesses[1][1] == 0), "pc=%d: m1 guesses %d/%d (want 0)", pc,
           seen_guesses[1][0], seen_guesses[1][1]);
    CHECKF(seen_paced[1][0] == 0 && (pc || seen_paced[1][1] == 0), "pc=%d: m1 paced %d/%d", pc, seen_paced[1][0],
           seen_paced[1][1]);
    CHECKF(saves_after_m1[0] == saves_before_m1[0] && (pc || saves_after_m1[1] == saves_before_m1[1]),
           "pc=%d: m1 saves %d->%d / %d->%d", pc, saves_before_m1[0], saves_after_m1[0], saves_before_m1[1],
           saves_after_m1[1]);
    const int failed_side = pc ? 0 : 1;
    CHECKF(seen_arm_after[1][failed_side] == seen_arm_after[0][failed_side],
           "pc=%d: failed side armed again in m1 (%d -> %d)", pc, seen_arm_after[0][failed_side],
           seen_arm_after[1][failed_side]);
    if (pc)
      CHECKF(adv_m1_host >= 2, "pc=1: m1 Wii lockstep lead %d (want >= 2)", adv_m1_host);
    CHECKF(seen_restore[2][0] == 0 && seen_restore[2][1] == 0 && seen_guesses[2][0] == 1 && seen_guesses[2][1] == 1,
           "pc=%d: m2 restore %d/%d guesses %d/%d", pc, seen_restore[2][0], seen_restore[2][1], seen_guesses[2][0],
           seen_guesses[2][1]);
    std::printf("   Ranked !go_back restart (pc=%d): m0 guesses %d/%d, m1 guesses %d/%d (lead %d), m2 guesses %d/%d\n",
                pc, seen_guesses[0][0], seen_guesses[0][1], seen_guesses[1][0], seen_guesses[1][1], adv_m1_host,
                seen_guesses[2][0], seen_guesses[2][1]);
    r.DumpOnFail(b);
  }

  // ---- pause, unpause, L+R+A+START quit, salty runback, disconnect during pause/quit ----
  struct PauseCfg
  {
    const char* name;
    bool pc;
    bool quit_loses;
    int pause_at, pause_hold, unpause_at, lras_at, runback_at, false_lras_at;
    int spike_at, spike_len, spike_us;
    int leave_at, gone_at;
    int first_set;
    const char* want_end;  // "game set", "quit", or nullptr (disconnect/leave)
    uint8_t want_res_end;  // BO_END_*
    bool want_false_unpause, want_false_quit, want_false_runback;
  };
  auto RunPause = [](const PauseCfg& c, uint32_t seed) {
    const int before = g_failures;
    Pair p;
    RbSide x[2];
    p.hc.input_delay = p.jc.input_delay = -1;
    p.hc.rollback = 4;
    p.jc.rollback = c.pc ? 7 : 4;
    p.hc.patience_us = PATIENCE_US;
    p.jc.patience_us = c.pc ? 0 : PATIENCE_US;
    p.hc.anyone_picks = p.jc.anyone_picks = 1;
    p.hc.alternate_stages = p.jc.alternate_stages = 1;
    p.hc.ranked = p.jc.ranked = c.quit_loses ? 1 : 0;
    if (c.pc)
      p.jc.input_delay = 2;
    p.net.r = Rng(seed * 91 + 7);
    p.net.delay_us = 3000;
    p.net.jitter_us = 3000;
    p.net.loss_pct = 1;
    p.Start();
    for (int i = 0; i < 2; ++i)
    {
      x[i].Attach(*p.sides[i], *p.sides[1 - i], seed * 13 + i);
      x[i].first_set_frame = c.first_set;
      x[i].pause_sim = true;
      x[i].pause_at = c.pause_at;
      x[i].pause_hold = c.pause_hold;
      x[i].unpause_at = c.unpause_at;
      x[i].lras_at = c.lras_at;
      x[i].runback_at = c.runback_at;
      x[i].false_lras_at = c.false_lras_at;
      p.sides[i]->s->env.save = RbSide::Save;
      p.sides[i]->s->env.load = RbSide::Load;
      p.sides[i]->s->env.music = RbSide::Music;
      p.sides[i]->s->env.to_refresh = RbSide::ToRefresh;
      p.sides[i]->s->env.loading = RbSide::Loading;
      p.sides[i]->s->env.io_wait = RbSide::IoWait;
      p.sides[i]->s->env.mem.r.session = RB_SESSION;
    }
    x[1].pc = x[0].sees_pc = c.pc;
    auto LockStage = [](Side& sd, uint8_t kind, uint16_t stage) {
      BoLock l{};
      l.ready = 1;
      l.css = l.kind = kind;
      l.costume = 1;
      l.stage = stage;
      l.game = 1;
      l.team = BO_NO_TEAM;
      bo_session_set_lock(sd.s.get(), &l);
    };
    LockStage(p.h, 0x09, 0x03);
    LockStage(p.j, 0x15, 0x03);
    bool left = false;
    p.Run(T0 + 90 * S, [&] {
      if (c.spike_at)
      {
        const int32_t h = p.h.s->run.head;
        p.net.delay_us = 3000 + (h >= c.spike_at && h < c.spike_at + c.spike_len ? (uint32_t)c.spike_us : 0u);
      }
      if (c.leave_at && !left && p.j.s->phase == BO_PH_RUNNING && p.j.s->run.head >= c.leave_at)
      {
        bo_session_stop(p.j.s.get());
        left = true;
      }
      if (c.gone_at && p.j.s->phase == BO_PH_RUNNING && p.j.s->run.head >= c.gone_at)
        p.j.active = false;
      return x[0].ended && (x[1].ended || !p.j.active || left);
    });
    if (c.leave_at)
    {
      const BoSession& hs = *p.h.s;
      CHECKF(left && x[0].ended && hs.phase == BO_PH_ENDED && hs.disconnected && !hs.desynced &&
                 hs.counter_moved > 0 && hs.run.head <= hs.run.sure + 4,
             "%s: phase %d disc %d desync %d moved %u head %d sure %d", c.name, hs.phase, hs.disconnected,
             hs.desynced, hs.counter_moved, hs.run.head, hs.run.sure);
      std::printf("   %-44s host ended cleanly while paused at frame %d (moved %u)\n", c.name, hs.run.head,
                  hs.counter_moved);
      p.DumpOnFail(before);
      return;
    }
    if (c.gone_at)
    {
      const BoSession& hs = *p.h.s;
      CHECKF(x[0].ended && !std::strcmp(hs.end_reason, "quit") && hs.phase == BO_PH_CONNECTED && !hs.desynced &&
                 hs.loose && hs.result.end == BO_END_QUIT && hs.result.quitter == 1,
             "%s: end '%s' phase %d desync %d loose %u res %u quitter %u", c.name, hs.end_reason, hs.phase,
             hs.desynced, hs.loose, hs.result.end, hs.result.quitter);
      std::printf("   %-44s host finished quit tail via loose=1 at frame %d (quitter P%u)\n", c.name, hs.run.head,
                  hs.result.quitter + 1u);
      p.DumpOnFail(before);
      return;
    }
    const size_t n = std::min(x[0].ran.size(), x[1].ran.size());
    const int32_t set = std::max(p.h.s->game_set_frame, 0);
    size_t bad_pads = 0, bad_state = 0;
    for (size_t f = 0; f < n && (int32_t)f <= set; ++f)
    {
      bad_pads += x[0].ran[f].pads != x[1].ran[f].pads;
      bad_state += x[0].ran[f].state != x[1].ran[f].state;
    }
    CHECKF(x[0].ended && x[1].ended && !bad_pads && !bad_state, "%s: ended %d/%d bad_pads %zu bad_state %zu", c.name,
           x[0].ended != 0, x[1].ended != 0, bad_pads, bad_state);
    for (int i = 0; i < 2; ++i)
    {
      const BoSession& s = *p.sides[i]->s;
      CHECKF(!std::strcmp(s.end_reason, c.want_end) && s.game_set_frame == p.h.s->game_set_frame && !s.desynced &&
                 s.redo_differ == 0 && s.counter_moved > 0,
             "%s %s: end '%s' (want '%s') set %d/%d desync %u redo %u moved %u", c.name, p.sides[i]->who, s.end_reason,
             c.want_end, s.game_set_frame, p.h.s->game_set_frame, s.desynced, s.redo_differ, s.counter_moved);
      CHECKF(s.result_seq == 1 && s.result.end == c.want_res_end, "%s %s: result_seq %u end %u (want %u)", c.name,
             p.sides[i]->who, s.result_seq, s.result.end, c.want_res_end);
      BoLobby v;
      bo_session_lobby(&s, &v);
      if (c.want_res_end == BO_END_QUIT)
      {
        const uint8_t want_win = c.quit_loses ? 0 : 0xFF;
        CHECKF(s.result.quitter == 1 && s.result.winner == want_win && !v.setup,
               "%s %s: quitter %u winner %u (want %u) setup %p", c.name, p.sides[i]->who, s.result.quitter,
               s.result.winner, want_win, (const void*)v.setup);
      }
      else if (c.want_res_end == BO_END_RUNBACK)
      {
        CHECKF(s.result.quitter == 1 && s.result.winner == 0xFF && v.setup && v.setup->game == 2,
               "%s %s: quitter %u winner %u setup %p game %u", c.name, p.sides[i]->who, s.result.quitter,
               s.result.winner, (const void*)v.setup, v.setup ? v.setup->game : 0u);
      }
    }
    if (c.want_false_unpause)
      CHECKF(x[0].false_unpauses > 0, "%s: expected host wrong-guess unpause undone", c.name);
    if (c.want_false_quit)
      CHECKF(x[0].false_quits > 0, "%s: expected host wrong-guess LRAS undone", c.name);
    if (c.want_false_runback)
      CHECKF(x[0].false_runbacks > 0 && p.h.g.img->At(RB_SESSION + 0x21D)[0] == 0 &&
                 p.h.g.img->At(RB_SESSION + 0x21E)[0] == 0,
             "%s: expected host wrong-guess runback undone (cnt %d, quitBy %u, quitRb %u)", c.name, x[0].false_runbacks,
             p.h.g.img->At(RB_SESSION + 0x21D)[0], p.h.g.img->At(RB_SESSION + 0x21E)[0]);
    std::printf("   %-44s host rb %u, fc %u/%u (paused %d), false u/q/rb %d/%d/%d\n", c.name, p.h.s->rollbacks,
                p.h.g.fc, p.j.g.fc, x[0].pause_frames, x[0].false_unpauses, x[0].false_quits, x[0].false_runbacks);
    p.DumpOnFail(before);
  };
  static const PauseCfg pause_cases[] = {
      // 1. Sustained 180-frame pause + unpause across spike -> game set
      {"pause(1): 3s pause + unpause (2 Wii)", false, false, 300, 1, 480, 0, 0, 0, 478, 8, 60000, 0, 0, 800,
       "game set", BO_END_GAME_SET, false, false, false},
      {"pause(1): 3s pause + unpause (PC)", true, false, 300, 1, 480, 0, 0, 0, 478, 8, 60000, 0, 0, 800, "game set",
       BO_END_GAME_SET, false, false, false},
      // 2. Wrong-guess unpause while genuinely paused undone -> real unpause -> game set
      {"pause(2): wrong-guess unpause (2 Wii)", false, false, 300, 11, 420, 0, 0, 0, 309, 6, 55000, 0, 0, 700,
       "game set", BO_END_GAME_SET, true, false, false},
      {"pause(2): wrong-guess unpause (PC)", true, false, 300, 11, 420, 0, 0, 0, 309, 6, 55000, 0, 0, 700, "game set",
       BO_END_GAME_SET, true, false, false},
      // 3. Real pause -> L+R+A+START quit (Direct and Ranked quit_loses)
      {"pause(3): LRAS quit Direct (2 Wii)", false, false, 300, 1, 0, 360, 0, 0, 358, 6, 55000, 0, 0, 900, "quit",
       BO_END_QUIT, false, false, false},
      {"pause(3): LRAS quit Direct (PC)", true, false, 300, 1, 0, 360, 0, 0, 358, 6, 55000, 0, 0, 900, "quit",
       BO_END_QUIT, false, false, false},
      {"pause(3): LRAS quit Ranked (PC)", true, true, 300, 1, 0, 360, 0, 0, 358, 6, 55000, 0, 0, 900, "quit",
       BO_END_QUIT, false, false, false},
      // 4. Pause -> Salty Runback (same-frame L+R+A+Y+START, and late L+R+Y 5 frames after LRAS)
      {"pause(4): salty runback same-frame (2 Wii)", false, false, 300, 1, 0, 360, 360, 0, 358, 6, 55000, 0, 0, 900,
       "quit", BO_END_RUNBACK, false, false, false},
      {"pause(4): salty runback same-frame (PC)", true, false, 300, 1, 0, 360, 360, 0, 358, 6, 55000, 0, 0, 900, "quit",
       BO_END_RUNBACK, false, false, false},
      {"pause(4): salty runback Y+5 late (2 Wii)", false, false, 300, 1, 0, 360, 365, 0, 0, 0, 0, 0, 0, 900, "quit",
       BO_END_RUNBACK, false, false, false},
      {"pause(4): salty runback Y+5 late (PC)", true, false, 300, 1, 0, 360, 365, 0, 0, 0, 0, 0, 0, 900, "quit",
       BO_END_RUNBACK, false, false, false},
      // 5. Wrong-guess L+R+A+Y+START while paused undone (SESSION restored), then unpause -> game set
      {"pause(5): wrong-guess LRAS+Y undone (2 Wii)", false, false, 300, 1, 420, 0, 0, 310, 308, 7, 55000, 0, 0, 700,
       "game set", BO_END_GAME_SET, false, true, true},
      {"pause(5): wrong-guess LRAS+Y undone (PC)", true, false, 300, 1, 420, 0, 0, 310, 305, 10, 55000, 0, 0, 700,
       "game set", BO_END_GAME_SET, false, true, true},
      // 6. Peer leaves during sustained pause; peer drops during 19-frame quit tail (past RUNBACK_LATE_FRAMES)
      {"pause(6): peer leaves while paused (2 Wii)", false, false, 300, 1, 0, 0, 0, 0, 0, 0, 0, 380, 0, 900, nullptr,
       0, false, false, false},
      {"pause(6): peer leaves while paused (PC)", true, false, 300, 1, 0, 0, 0, 0, 0, 0, 0, 380, 0, 900, nullptr, 0,
       false, false, false},
      {"pause(6): peer drops in quit tail (2 Wii)", false, false, 300, 1, 0, 360, 0, 0, 0, 0, 0, 0, 372, 900, "quit",
       BO_END_QUIT, false, false, false},
      {"pause(6): peer drops in quit tail (PC)", true, false, 300, 1, 0, 360, 0, 0, 0, 0, 0, 0, 372, 900, "quit",
       BO_END_QUIT, false, false, false},
  };
  for (uint32_t idx = 0; idx < sizeof(pause_cases) / sizeof(pause_cases[0]); ++idx)
    RunPause(pause_cases[idx], 2000 + idx);
}
