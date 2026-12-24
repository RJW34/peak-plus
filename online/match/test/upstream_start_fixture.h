// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// What the start functions extract_upstream.py copies out of GameplaySession.cpp (into
// upstream_start_fns.cpp) read of the session besides guest memory: the few members of its state
// `s` they touch, IsHost, and the local pad. Lives inside namespace Gprb::Session, after Mode,
// Phase and the lobby's types (extracted verbatim).
//
// The lobby's functions (MaybeDecideSetup, DrawRandomStage, NoteGameStage, StagePickers,
// DecideRestart, RestoreOf, ReadGameResult, ...) read the peers (PeerView: what they use of it),
// the connect options (NetOptions) and the lobby's members. Ranked's stage decider is not here
// (DecideStage below).
struct PeerView
{
  bool expected = false, seen = false, left = false;
  LockIn lock;
  std::optional<RecoveryList> recovery;
};
struct TestNetOptions
{
  std::vector<u16> stages;
  bool pick_from_stages = false, alternate_stages = false, anyone_picks = false, teams = false,
       team_colors = false;
  std::string stage_pool_key;
  std::vector<std::array<u8, 4>> twos_splits;
};
struct TestSessionState
{
  // the lobby
  int local_slot = 0;
  std::array<PeerView, MAX_LOBBY_PLAYERS> peers{};
  LockIn local_lock;
  MatchSetup setup;
  u8 setup_error = 0, last_pickers = 0;
  u16 last_stage = NO_STAGE;
  std::vector<u16> stage_pool;
  TestNetOptions net_opts;
  struct
  {
    bool pending = false;
    RecoveryList list;
    MatchSetup setup;
  } recovery;
  // the frame records (CHECKSUM_HISTORY of them upstream): empty unless a test gives it them
  std::vector<FrameRecord> history;
  // ReadGameResult
  u32 quit_addr = 0, session_addr = 0, end_game_frame = 0;
  int sd_stage = 0;  // the sudden death after a time-out (a ledge grab limit counts only at the time-out)
  bool gone_enabled = false;
  std::array<u8, MAX_LOBBY_PLAYERS> gone_written{};
  // the start functions'

  Mode mode = Mode::Network;
  Phase phase = Phase::Connected;
  bool host = true;
  bool have_seed = true;
  bool await_scene_exit = false;
  u32 session_seed = 0;
  u32 match_index = 0;
  struct
  {
    std::vector<u8> init;
  } pb;
  struct
  {
    u32 ports = 0x3;
  } st_opts;
  u32 match_ports = 0;
  bool holds_valid = false;
  std::array<u16, 4> holds{};
  u32 holds_until = 0;
  bool cd_on = false;
  u32 cd_from = 0;
  std::vector<std::array<u16, 4>> cd_agreed;
};
inline TestSessionState s;
// StartFrame(): every mode's start_frame is DEFAULT_START_FRAME (GameplaySession.h:180).
inline u32 StartFrame()
{
  return 120;
}
inline bool IsHost()
{
  return s.host;
}
// SampleHold reads the newest raw pads and the local controller's pad.
inline RawPads g_test_raw_pads{};
inline int g_test_local_pad = 0;
inline RawPads PadsLatestRaw()
{
  return g_test_raw_pads;
}
inline int LocalPad()
{
  return g_test_local_pad;
}
// No Ranked stage decider (SetStageDecider).
inline StageDecision DecideStage(u32)
{
  return {};
}
