# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
"""Copies the Brawl Online functions the S2 tests compare against, verbatim, out of upstream files
that cannot be compiled whole on their own (GameplaySession.cpp needs all of Dolphin), into one
C++ file. Each item is cut from its first line to its closing brace at column 0, unchanged; only
the prelude around them (types and fixtures the functions expect) is ours.

usage: python -I extract_upstream.py <upstream brawlonline.net dir> <out .cpp> [<out start .cpp>
       [<out setup .cpp>]]

The optional second output (S3) holds the match start's functions (seeds, init block, substage,
screen, scenes, sync block, task lists, task ids, holds, countdown pads), which write guest memory
through a Core::System over the test's sparse image (upstream_prelude.h, test_image.h). It defines
none of the first file's functions, so the two can be linked together.

The optional third output (R2, test_ranked_setup.cpp's own executable) holds what the Ranked setup
test needs around upstream's GameSetup.cpp and SetFormat.cpp, which it compiles whole: the session's
DefaultStages, and GameBridge's GP_FETCH_STEP payload writer (GameStepResponse, with ToUtf16,
WriteU16Text, RandomShown, Response and the payload's offsets). It is included by a file that
includes upstream's own GameSetup.h and GameplaySession.h.
"""
import re
import sys
from pathlib import Path


def lines_of(path):
    return Path(path).read_text(encoding="utf-8").split("\n")


def cut_block(lines, start, end_marker):
    out = []
    for i in range(start, len(lines)):
        out.append(lines[i])
        if lines[i].rstrip() == end_marker and i > start:
            return out
    raise SystemExit("unterminated block at line %d" % (start + 1))


def func(lines, name, sig=None):
    """A function defined at column 0: its line names it with '(' and does not end in ';'."""
    pat = re.compile(sig or (r"^([A-Za-z].*[\s\*&:])?" + re.escape(name) + r"\("))
    for i, l in enumerate(lines):
        if pat.search(l) and not l.rstrip().endswith(";"):
            start = i - 1 if l.startswith(name + "(") else i  # the return type on the line before
            while start > 0 and lines[start - 1].startswith("template"):
                start -= 1
            return cut_block(lines, start, "}")
    raise SystemExit("function %s not found" % name)


def struct(lines, name, kind="struct"):
    pat = re.compile(r"^" + kind + r"\s+" + re.escape(name) + r"\b")
    for i, l in enumerate(lines):
        if pat.search(l) and not l.rstrip().endswith(";"):
            return cut_block(lines, i, "};")
    raise SystemExit("%s %s not found" % (kind, name))


def const(lines, name):
    pat = re.compile(r"^(constexpr|using)\b.*\b" + re.escape(name) + r"\b\s*[={]")
    for i, l in enumerate(lines):
        if pat.search(l):
            out = []
            for j in range(i, len(lines)):
                out.append(lines[j])
                if re.sub(r"//.*", "", lines[j]).rstrip().endswith(";"):
                    return out
    raise SystemExit("constant %s not found" % name)


def main():
    up = Path(sys.argv[1])
    out = Path(sys.argv[2])
    core = up / "core"
    sess_h = lines_of(core / "include/BrawlOnline/Rollback/GameplaySession.h")
    sess = lines_of(core / "src/Rollback/GameplaySession.cpp")
    roll_h = lines_of(core / "include/BrawlOnline/Rollback/GameplayRollback.h")
    roll = lines_of(core / "src/Rollback/GameplayRollback.cpp")
    gs_h = lines_of(core / "include/BrawlOnline/Online/GameSetup.h")
    gs = lines_of(core / "src/Online/GameSetup.cpp")
    gb_h = lines_of(core / "include/BrawlOnline/Online/GameBridge.h")
    sug = lines_of(up / "dolphin/Source/Core/Core/Rollback/InputSuggest.cpp")
    sug_h = lines_of(up / "dolphin/Source/Core/Core/Rollback/InputSuggest.h")

    parts = []

    def emit(title, blocks):
        parts.append("// ---- " + title)
        for b in blocks:
            parts.extend(b)
            parts.append("")

    parts.append('#include "upstream_prelude.h"')
    parts.append("")
    parts.append("namespace Online::GameSetup {")
    emit("GameSetup.h", [const(gs_h, n) for n in ("MAX_PORTS", "NO_TEAM", "NUM_TEAMS")] +
         [struct(gs_h, "SetupError", "enum class"), struct(gs_h, "Seat"), struct(gs_h, "TeamSetup")])
    emit("GameSetup.cpp", [func(gs, "DecideTeams")])
    parts.append("}")
    parts.append("namespace Online::GameBridge {")
    emit("GameBridge.h", [const(gb_h, n) for n in (
        "SESSION_PLAYERS_OFF", "SESSION_PLAYER_SIZE", "SESSION_RESTORE",
        "SESSION_PLAYER_RESTORE_STOCKS", "SESSION_PLAYER_RESTORE_DAMAGE", "SESSION_RESTORE_FRAMES")])
    parts.append("u32 SessionAddress();  // the test's fixture")
    parts.append("}")
    parts.append("namespace Gprb {")
    parts.append("namespace Addr {")
    emit("GameplayRollback.h", [const(roll_h, n) for n in (
        "GAME_GLOBAL_PTR", "GG_MODE_MELEE", "MODE_MELEE_SIZE", "GAME_FRAME_SIZE", "PAD_STRIDE",
        "WII_PADS", "PAD_CONFIG")])
    parts.append("}")
    emit("GameplayRollback.cpp", [func(roll, "IsMemAddr")])
    parts.append("#include \"upstream_guest.h\"  // the test's Guest over a memory image")
    parts.append("}")
    parts.append("namespace Gprb::Suggest {")
    emit("InputSuggest.h", [const(sug_h, n) for n in ("INPUT_BYTES", "DATAGRAM", "VERSION", "HEADER_SIZE")])
    emit("InputSuggest.cpp", [
        func(sug, "Encode", r"^void Encode\(s32 frame, u32 seq, const u8\* input, std::size_t input_bytes"),
        func(sug, "Decode", r"^bool Decode\(const u8\* data, std::size_t size, std::size_t input_bytes"),
    ])
    parts.append("}")
    parts.append("namespace Gprb::Session {")
    emit("GameplaySession.h", [const(sess_h, n) for n in (
        "MAX_LOBBY_PLAYERS", "NO_TEAM", "MAX_TEAM", "NO_STAGE", "STAGE_PENDING", "PORT_VALUES_SIZE",
        "PortValues", "PORT_EXTRA_SIZE", "PORT_EXTRA_V9_SIZE", "PortExtra", "ASL_SECRET", "ASL_HIGH",
        "MAX_RESTORE_STOCKS", "MAX_RESTORE_DAMAGE", "MAX_RESTORE_FRAMES")] +
        [func(sess_h, n) for n in ("AslWord", "AslLow", "AslHigh")] +
        [struct(sess_h, n) for n in ("LockIn", "LobbyPlayer", "Restore")])
    emit("GameplaySession.cpp types and constants", [
        const(sess, "INPUT_SIZE"), struct(sess, "SyncBlock"), struct(sess, "MatchSetup"),
        const(sess, "HOLD_BUTTONS"),
        const(sess, "PAD_CONFIG_KEY_SIZE"), const(sess, "GG_SET_RULE"), const(sess, "SET_RULE_KEY_SIZE"),
        const(sess, "SET_RULE_HANDICAP"), const(sess, "HANDICAP_STOCK_CONTROL"),
        const(sess, "SET_RULE_DAMAGE_GAUGE"), const(sess, "MM_PLAYER_HANDICAP"), const(sess, "MM_HAZARD"),
        const(sess, "MM_ITEM_SWITCH"), const(sess, "CODE_MENU"), const(sess, "CODE_MENU_MAIN_PAGE"),
        struct(sess, "CodeMenuLine"), const(sess, "SPECIAL_ROWS_AT"), const(sess, "ALL_STAR_TABLE"),
        const(sess, "ALL_STAR_TABLE2"), const(sess, "PPLUS_SPECIAL_HOOK"), const(sess, "MM_FLAGS"),
        const(sess, "MM_DAMAGE_HIDDEN"), const(sess, "COUNTDOWN_INPUT_VERSION"),
    ])
    emit("GameplaySession.cpp functions", [func(sess, n) for n in (
        "Hex", "PortExtraHex", "SyncBlockJson", "SyncBlockFromJson", "JsonNum", "LockJson",
        "PortExtraFromHex", "TeamFromJson", "PortValuesFromHex", "SkinFromJson", "SetupSkins", "LockFromJson",
        "SetupJson",
        "RestoreFromJson", "SetupFromJson", "TaskListsFromJson", "CountdownRuns", "CountdownRunsFrom",
        "CountdownAgreedJson", "CountdownAgreedFrom", "CodeMenuValueLines", "AppendCodeMenuValues",
        "AppendSpecialModes", "SetupKey", "HashSetupKey")])
    parts.append("}")
    out.write_text("\n".join(parts) + "\n", encoding="utf-8")
    if len(sys.argv) > 3:
        start_fns(up, Path(sys.argv[3]))
    if len(sys.argv) > 4:
        setup_fns(up, Path(sys.argv[4]))


def setup_fns(up, out):
    core = up / "core"
    sess = lines_of(core / "src/Rollback/GameplaySession.cpp")
    gb = lines_of(core / "src/Online/GameBridge.cpp")
    parts = []

    def emit(title, blocks):
        parts.append("// ---- " + title)
        for b in blocks:
            parts.extend(b)
            parts.append("")

    parts.append("namespace Gprb::Session {")
    emit("GameplaySession.cpp", [func(sess, "DefaultStages")])
    parts.append("}")
    parts.append("namespace Online::Ranked {")
    parts.append("void OnStageSelect();  // the test's fixture")
    parts.append("}")
    parts.append("namespace Online::GameBridge {")
    emit("GameBridge.cpp constants", [const(gb, n) for n in (
        "RESP_PAYLOAD", "CMD_GP_FETCH_STEP", "STATUS_OK", "NAME_LEN", "GS_KINDS", "GS_PREVIEW", "GS_PAGE",
        "GS_MAX_PAGE", "GS_PING", "GS_PREVIEW_BADGES")])
    parts.append("std::array<std::string, 4> s_port_names;  // the test sets it (GameBridge's names by in-game port)")
    parts.append("std::array<u8, 4> s_port_badges{};  // none: Peak+ shows no rank badges in the stage preview")
    parts.append("u8 s_hidden_ports = 0;  // none: names are always shown")
    emit("GameBridge.cpp", [struct(gb, "Response")] +
         [func(gb, n) for n in ("ToUtf16", "WriteU16Text", "RandomShown", "GameStepResponse")])
    parts.append("}")
    out.write_text("\n".join(parts) + "\n", encoding="utf-8")


def start_fns(up, out):
    core = up / "core"
    sess = lines_of(core / "src/Rollback/GameplaySession.cpp")
    roll_h = lines_of(core / "include/BrawlOnline/Rollback/GameplayRollback.h")
    roll = lines_of(core / "src/Rollback/GameplayRollback.cpp")
    parts = []

    def emit(title, blocks):
        parts.append("// ---- " + title)
        for b in blocks:
            parts.extend(b)
            parts.append("")

    parts.append('#include "upstream_prelude.h"')
    parts.append("#include <span>  // TaskIdCounterFrom")
    parts.append("#include <deque>")
    parts.append("#include <map>")
    parts.append("#include <random>")
    parts.append("#include <set>")
    parts.append("")
    # S4 lobby: the host's decision (MaybeDecideSetup) and a game's result (ReadGameResult)
    gs_h = lines_of(core / "include/BrawlOnline/Online/GameSetup.h")
    gs = lines_of(core / "src/Online/GameSetup.cpp")
    gb_h = lines_of(core / "include/BrawlOnline/Online/GameBridge.h")
    parts.append("namespace Online::GameSetup {")
    emit("GameSetup.h", [const(gs_h, n) for n in ("MAX_PORTS", "NO_TEAM", "NUM_TEAMS")] +
         [struct(gs_h, "SetupError", "enum class")] +
         [struct(gs_h, n) for n in ("Seat", "TeamSetup", "PortEnd", "Outcome")])
    parts.append("TeamSetup DecideTeams(bool teams_on, const std::array<Seat, MAX_PORTS>& seats);  // upstream_fns.cpp")
    emit("GameSetup.cpp", [func(gs, n) for n in ("DecideOutcome", "StagePickPort")])
    parts.append("}")
    parts.append("namespace Online::GameBridge {")
    emit("GameBridge.h", [const(gb_h, n) for n in (
        "SESSION_PLAYERS_OFF", "SESSION_PLAYER_SIZE", "SESSION_PLAYER_OUT", "SESSION_QUIT_PORTS",
        "SESSION_LEFT_WITH_STOCKS", "SESSION_LEDGE_GRAB_LIMIT")])
    parts.append("u32 SessionAddress();  // the test's fixture (test_upstream.cpp)")
    parts.append("}")
    parts.append("namespace Gprb {")
    parts.append("namespace Addr {")
    emit("GameplayRollback.h", [const(roll_h, n) for n in (
        "SCENE_MANAGER_PTR", "APPLICATION_PTR", "APP_FRAME_COUNTER_OFF", "GAME_FRAME", "GAME_FRAME_SIZE",
        "MTRAND_DEFAULT_SEED", "MTRAND_OTHER_SEED", "LIBC_RAND_NEXT", "OBJECT_SERIAL_COUNTER",
        "GAME_GLOBAL_PTR", "GG_MODE_MELEE", "MODE_MELEE_SIZE", "PAD_STATUS", "PAD_STRIDE", "WII_PADS",
        "PAD_ERROR_OFF", "PAD_TYPE_OFF",
        # S4 (the running match)
        "SCM_OPERATOR_RULE_MELEE", "OPR_IS_GAME_SET", "OPR_CONDITION", "OPR_RESULT_INFO", "SCM_STATE_FLAGS",
        "SCM_GAME_SET_FLAG", "OPR_REMAINING_FRAMES", "MM_TIME_LIMIT", "SCM_OPERATOR_INFO", "OPI_FLAGS",
        "OPI_QUIT", "OWNER_LEDGE_GRABS")])
    parts.append("}")
    emit("GameplayRollback.h", [const(roll_h, n) for n in ("FighterFields",)])
    emit("GameplayRollback.h", [const(roll_h, n) for n in ("PAD_SLOTS_SIZE", "PadSlots", "RAW_PADS_SIZE", "RawPads")])
    parts.append("#include \"upstream_guest.h\"  // the test's Guest over a memory image")
    emit("GameplayRollback.cpp", [func(roll, "IsWiiPad"), func(roll, "CurrentScene"), func(roll, "CurrentSceneName")] +
         [const(roll, n) for n in ("STAGE_ONLINE_TRAINING", "MM_PLAYERS", "PLAYER_STATE_CPU")] +
         [func(roll, n) for n in ("IsWaitingRoom", "IsSceneMelee", "IsNextSceneMelee")] +
         # S4: the running match's readers (the checksum's, and the loop top's)
         [func(roll, n) for n in ("ForEachMatchEntry", "ReadFighterFields", "FightersCrc", "IsGameSet",
                                  "SuddenDeathFollows", "SceneShowsGameSet", "RemainingFrames", "IsQuitRequested",
                                  "ReadLedgeGrabs", "RankedFirstAddr", "StockTimeOut")])
    parts.append("}")
    sess_h = lines_of(core / "include/BrawlOnline/Rollback/GameplaySession.h")
    parts.append("namespace Gprb::Session {")
    emit("GameplaySession.h", [const(sess_h, "MAX_LOBBY_PLAYERS")])
    emit("GameplaySession.cpp: the session's phases", [struct(sess, "Mode", "enum class"), struct(sess, "Phase", "enum class")])
    emit("GameplaySession.h: the lobby's types", [const(sess_h, n) for n in (
        "NO_TEAM", "NO_STAGE", "STAGE_PENDING", "PORT_VALUES_SIZE", "PortValues", "PORT_EXTRA_SIZE", "PortExtra",
        "ASL_SECRET", "ASL_HIGH", "MAX_RESTORE_STOCKS", "MAX_RESTORE_DAMAGE", "MAX_RESTORE_FRAMES")] +
        [func(sess_h, n) for n in ("AslWord", "AslLow", "AslHigh")] +
        [struct(sess_h, n) for n in ("LockIn", "LobbyPlayer", "Restore", "StageDecision")] +
        [struct(sess_h, "GameEnd", "enum class"), struct(sess_h, "GameResult")] + [struct(sess, "MatchSetup")])
    # R1: what a desync restart reads (the fixture's state holds them)
    emit("GameplaySession.cpp: frame records and desync recovery", [const(sess, n) for n in (
        "CHECKSUM_HISTORY", "RECOVERY_WINDOW")] + [struct(sess, "FrameRecord"), struct(sess, "RecoveryList")])
    # the task id counter at the barrier (0.2.76): GameplayRollback's, used by WriteSyncBlock
    emit("GameplayRollback: task ids", [const(roll_h, "KEPT_TASK_ID_BASE"), func(roll, "TaskIdCounterFrom")])
    parts.append("#include \"upstream_start_fixture.h\"  // the session state these functions read")
    emit("GameplaySession.cpp types and constants", [const(sess, n) for n in (
        "TASK_SCHEDULER_PTR", "SERIAL_COUNTER_START", "INPUT_SIZE", "GG_RECORD", "RECORD_SCREEN", "SCREEN_BITS",
        "INIT_BLOCK_OFFSET", "INIT_BLOCK_SIZE")] + [struct(sess, "TaskListKind")] + [const(sess, n) for n in (
        "TASK_LISTS", "TASK_ID_OFF", "TASK_NEXT_OFF", "SCHED_LISTS", "SCHED_LIST_COUNT", "SCHED_SUSPEND_LIST",
        "STAGE_PTR", "STAGE_START_POS", "STEX", "STEX_MAGIC", "STEX_STAGE", "STEX_FLAGS",
        "STEX_KEEP_SUBSTAGE", "STEX_NO_SUBSTAGE", "MM_STAGE_KIND", "HOLD_BUTTONS", "HOLD_TYPE_SHIFT",
        "HOLD_TYPE_MASK", "HOLD_MASK")] + [struct(sess, "SyncBlock")])
    emit("GameplaySession.cpp functions", [func(sess, n) for n in (
        "WriteU32", "PinScreenSetting", "ModeMeleeAddr", "InitBlock", "ReadTaskLists", "TaskOrderNames",
        "ApplyTaskOrder", "LiveTasks", "MoveTaskIdsOutOf", "StageStartPosAddr", "ReadSyncBlock", "WriteSyncBlock",
        "MatchSeeds", "AgreedSubstage", "PinSubstage", "IsSimStart", "SampleHold", "CountdownLive",
        "CountdownSlots",
        # S4
        "HoldsAfterCountdown", "FrameChecksum")] + [
        func(sess, "KeepPortType", r"^void KeepPortType\(u8\* rec, int port\)\s*$")])
    emit("GameplaySession.cpp: the lobby", [const(sess, n) for n in ("MM_PLAYERS", "MM_PLAYER_SIZE", "MM_IS_TEAMS", "PI_TEAM")] +
         [func(sess, n) for n in ("GuestOf", "ForEachPeer", "Twos", "NextGame", "TwosSplitFor", "LockedFor", "DefaultStages",
                                  "AllowedStages")] +
         [struct(sess, "RoomStagePool"), ["RoomStagePool s_room_pool;"]] +
         [func(sess, n) for n in ("DrawRandomStage", "NoteGameStage", "StagePickers", "RestoreOf", "DecideRestart",
                                  "MaybeDecideSetup", "MatchTeams",
                                  "ReadQuitByte", "ReadSessionByte", "ReadScorePlaces")] +
         [struct(sess, "LedgeGrabCheck"), func(sess, "CheckLedgeGrabs"), func(sess, "ReadGameResult")])
    parts.append("}")
    out.write_text("\n".join(parts) + "\n", encoding="utf-8")


main()
