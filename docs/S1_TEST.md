# S1 test: does a real Wii stay in sync with Dolphin?

> **Historical (2026-12-21).** This was the plan for the first sync test. It has since run: a
> 1-minute match on a Wii came out identical to two Dolphin runs, and S0 was closed on that
> (MATCH_PLAN.md, S0). PPS1 is now the loader of Peak+'s online client too; see README.md and
> docs/README.md.

The plugin `PPS1.rel` (source in `s1/`) makes a match reproducible and records it:
- It seeds the game's three RNGs to fixed values when the match scene starts, when the stage is
  built (the stage shuffles the fighters' start points with the RNG while loading), and when the
  match's frame counter resets to 1.
- It plays **every human port** (port 1 in this test) with generated input that depends only on
  the frame, and makes the game read that input instead of the controller queue, as Brawl Online
  does. It records whether anything overwrote the pads between frames. It can't prove from inside
  that the game used them: **watch the first match, Fox must move around on his own**.
- It makes every loop pass run one logic step, as Brawl Online does (r20 = 1 and the pacing
  accumulator set to the rate). A machine that falls behind slows down instead of skipping frames.
  The file records any pass that still ran more than one.
- When the match scene starts, it does what Brawl Online does there that doesn't need a second
  player: a stage whose layout P+ picks at random gets one chosen from the match's seed, and the game's
  object id counter starts again from the same value with the ids still in use moved out of its way.
  A stage that reads the console's clock gets the same fixed time on every machine (from boot, since
  a stage can be built before the match scene starts).
  From the frame Brawl Online's session would start at (120, the end of the countdown), the plugin
  waits at the top of a frame for any file or sound load to finish before the next frame runs, as
  Brawl Online does, so a load ends between the same two frames on every machine.
- Every game frame it computes **Brawl Online's own desync checksum** (the value that ends an online
  game when the two players' differ) and its own hash of the same values: the fighters' instance,
  damage, stocks, position and action, the RNGs and the frame number. Every 120 frames it keeps those
  values in full. It writes `/Project+/pps1_mNN.bin` on the SD card when the match scene ends
  (NN = matches since boot).

The same match on two machines should give identical files. `s1_compare.py` says whether they do,
and where they first differ. Brawl Online checks the same values, not the whole game state, so
IDENTICAL means the Wii and Dolphin agreed on those values on every frame; a difference elsewhere
shows up only once it reaches them, in Brawl Online as here. It is close to, not the same as, "a
Brawl Online match would not desync": PPS1 doesn't pin the screen at 16:9, starts the match at the
match scene rather than the frame before it, doesn't wait for the music stream, and stops waiting
for loads after one 10-second timeout where Brawl Online keeps trying.

## What you need

- Brawl NTSC-U **Rev 1** (RSBE01, the disc P+ needs) and P+ **v3.2.x** on the SD card, booted with its
  launcher (`SD:/apps/project+`) and the **disc in the drive** (without it the launcher drops back to
  the Homebrew Channel). The addresses are Rev 1's. Booting from an image file on USB or SD is untested.
- `PPS1.rel` and `s1_compare.py` from the latest release, or built from source (README).
- Python 3 on the PC, for the comparison.
- For the Dolphin runs: **P+'s own Dolphin package** (Project+ v3.2.1b Netplay, from
  projectplusgame.com), pointed at your Brawl disc image. Not Brawl Online's Dolphin: it has its own built-in
  hook at the address of PPS1's main hook (0x800171B4) and replaces the code there, so PPS1 cannot
  run in it.

## Install

1. Copy `PPS1.rel` to `SD:/Project+/pf/plugins/PPS1.rel` (Wii card and Dolphin's SD folder).
2. Make sure Brawl Online's `PPOnline.rel` is **not** in that folder. The test runs plain P+.
3. While PPS1 is installed it plays every human port in every match. Take it out to play normally.

### Dolphin's SD card

P+'s Dolphin keeps its virtual SD card in an `sd.raw` image. To put PPS1 in it and get the results
out, use Dolphin's folder conversion (*Config > Wii > SD Card*; the exact labels vary a little by
version):
1. Set **SD Sync Folder** to an empty folder and click **Convert File to Folder Now**: the card's
   files appear in that folder.
2. Copy `PPS1.rel` into `<folder>/Project+/pf/plugins/` and click **Convert Folder to File Now**.
3. Start P+ and play. When done, **stop emulation**, click **Convert File to Folder Now** again and
   find the `pps1_*` files in `<folder>/Project+/`.

Turn **Dual Core** off for runs 1 and 2 (*Config > General > Enable Dual Core*).

## First check: did it load?

Play any match to its end, go through the results screen, then power off (Dolphin: stop
emulation). `SD:/Project+/pps1_boot.txt` should say
`loop hook 1, pad hook 1, pacing hooks 1 1, clock hook 1`.
- No file: the plugin didn't load, or SD writes don't work this way. Stop and report it.
- One of the first four shows `0`: the plugin refused to hook that address (it holds a branch), and
  installed none of the four. Stop and report it.
- Only `clock hook 0`: the plugin left the console's clock alone. Battlefield doesn't read it, so the
  test can go on; report it anyway.

## The match (exactly the same every run)

- **Brawl** mode, **Time** 1 minute (first runs; 8 minutes once those pass), **Items off**.
- One GameCube controller in **port 1**, default controls, no name tag. **P1 = Fox**, default
  costume. **P2 = Falco, CPU level 9**, default costume.
- Stage: **Battlefield** (no random layout, no clock-dependent variant). The plugin now pins random
  layouts and the stage clock as Brawl Online does, but start with Battlefield until it passes.
- The same screen setting (4:3 or 16:9) on both machines. The game copies it from the Wii's
  widescreen setting at boot: Wii Settings > Screen > Widescreen on the console, Config > Wii >
  Aspect Ratio in Dolphin (not Graphics > Aspect Ratio, which only shapes Dolphin's window). Don't
  change Brawl's own Options > Screen. The compare tool refuses two runs whose settings differ,
  because the camera follows it.
- Use the same menu path on every machine: boot, Brawl, pick the characters, Battlefield. Don't
  visit other modes first: what the menus loaded before can still change what the match loads.
- Start the match and **don't press anything** until it ends. The plugin drives port 1: Fox should
  run, jump and attack on his own. **If Fox just stands there, PPS1's input isn't reaching the game:
  stop and report it.** Don't pause and don't press HOME.
- Let it time out and go through the results screen. The file is written when the match scene ends.
- Power off, or play more matches: each one writes the next number (`pps1_m00`, `pps1_m01`, ...). The
  comparison matches files by number, so play the same matches in the same order on each machine.
- **Copy the files off before the next boot.** Numbering starts again at `m00` each boot and
  overwrites the old files.

## Runs, in this order

| # | Machine | Why |
|---|---|---|
| 1 | Dolphin, single core (*Config > General*, Dual Core off) | first check that the plugin works at all |
| 2 | Dolphin again | control: two Dolphin runs must be identical, or the plugin's syncing is at fault |
| 3 | Wii | the result |
| 4 | Wii again (fresh boot) | control: two Wii runs must be identical |
| 5 | Dolphin, dual core | what players use |

Rename each file as you copy it off, e.g. `runs/dol1_m00.bin`, `runs/wii1_m00.bin`.

## Compare

```
python s1_compare.py runs/dol1_m00.bin runs/dol2_m00.bin
python s1_compare.py runs/wii1_m00.bin runs/wii2_m00.bin
python s1_compare.py runs/wii1_m00.bin runs/dol1_m00.bin
python s1_compare.py runs/wii1_m00.bin runs/dol-dc_m00.bin
```

(From a clone of the repo, the script is `tools/s1_compare.py`.)

| Output | Exit code | Meaning |
|---|---|---|
| `IDENTICAL: N frames match` | 0 | in sync for that match: Brawl Online's desync checksum and the plugin's own hash agreed on every frame, under PPS1's setup (close to Brawl Online's; see above) |
| `IDENTICAL ... (partial coverage)` | 3 | in sync where both recorded, but one run covers fewer frames (a match ended early?) |
| `DIVERGED at game frame F` | 1 | the first frame whose recorded state differs, and what differs in the nearest snapshot. The next line says where Brawl Online's checksum first differs: an online game would have ended there |
| `NOT COMPARABLE` | 2 | different setup (characters, stage, rules, substage, controller layout), a hook or the memory failed, the driven fighter never changed action, the plugin's checksum didn't match its own snapshot, or a file is missing, bad or from another PPS1 version |

Notes the tool may print:
- **`the fighters' start points differ`** or a divergence in the first ~240 frames: the two runs did
  not start the same (setup or loading), which says nothing about the hardware yet.
- **`the driven ports' pad slots no longer held the plugin's bytes`**: something else wrote the pad slots
  between frames, maybe the real controller. Run again with port 1's controller unplugged after the
  countdown starts (Dolphin: a GameCube controller with no input bound).
- **`the object serial counters differed`**: the plugin starts the counter from the same value on
  both, so the two loads made a different number of objects. Report it.
- **`not a PPS1 v5 file`**: the two recordings come from different PPS1 versions. Record both runs
  with the same `PPS1.rel`.
- **`the recorded Brawl Online checksum ... is not the checksum of the snapshot's own values`**: the
  plugin computed the checksum wrong on that machine. That's a plugin bug: report it with the file.
- **`the RNGs differed after the load`**: the machines used the RNGs differently while loading. The
  plugin seeds again at frame 1, so this alone is not a divergence.

**Pass (from PLAN.md):** identical through 3 full 8-minute matches, on 3 stage/character pairs.
Record each result in [S1_RESULTS.md](S1_RESULTS.md): the date, P+ version, Dolphin build, the run
pair and the tool's output. Or open an issue with the same.

## If something goes wrong

- **Black screen or freeze at boot:** take `PPS1.rel` off the card. Note the P+ version.
- **Freeze when the match starts:** probably memory. The plugin takes ~268 KB of the Network heap
  once the match runs and gives it back when the match ends. Note the characters and costumes.
- **The match stops for a moment now and then:** the plugin is waiting for a file or sound load to
  finish (Zelda/Sheik, Pokemon Trainer, items). That's intended; the compare tool prints how many
  waits each run had.
- **No `pps1_m00.bin`:** the match scene's end wasn't seen, or the write failed. In Dolphin, turn on
  *View > Show Log* and *Show Log Configuration* with the OSReport (HLE) log type; the plugin's
  `[PPS1]` lines say which (including what the SD writes returned). On a Wii there is no log:
  report it.

## Known gaps

- **Where the match start runs.** Brawl Online applies it at the frame before the match scene
  starts, PPS1 when it starts. Both runs of a comparison do it at the same point, but the object ids
  in a PPS1 run can be offset from those of a Brawl Online game.
- **The real controller still reaches P+'s own input code.** P+ processes the pads before the
  plugin writes over them, and keeps state of its own. A resting stick's noise on a real Wii could
  leak in where Dolphin's pad is perfectly still (see the pads note above).
- **The substage pin is partial.** Brawl Online also pins the random layout as the stage file loads;
  P+'s own code hooks that spot, so PPS1 pins it only at the match start and when the stage is
  built. If P+ already picked a layout earlier, the compare tool says so.
- **The music stream wait is not verified live.** Since 2026-12-20 PPS1 also waits at the loop top
  while a music stream is set up and active but not prepared (upstream StreamPreparePending), with
  the SoundArchivePlayer read at `*g_sndSystem + 0x18C` instead of upstream's sound hook. It has not
  run on any machine yet; a sudden death is where it matters.
- **Input reaching the game.** The plugin can see that nothing overwrote its pads, not that the game
  used them. The compare tool refuses a run where the driven fighter never changed action, but a CPU
  hitting an idle Fox also changes his action. Watching Fox is the real check.
- **Partial state.** The hash and Brawl Online's checksum cover six fields per fighter and the RNGs.
  Two runs can differ in other state (items, stage objects, the camera) until it reaches those
  fields; Brawl Online's check has the same blind spot.
- **Not verified on any machine yet:** that the plugin loads and records at all, the instructions
  at the hook addresses (the plugin checks only that none is a branch), that the two scene offsets
  are the match scene's start and end and the stage offset is the stage's constructor (they come
  from Brawlback and Brawl Online), whether any P+ Gecko code also patches these addresses, the
  pacing rate field, the first instruction of the stage constructor (hooked on the Wii for the first
  time here; Brawl Online hooks it only inside its Dolphin), and SD writes through `FAFopen`
  (nothing upstream writes files this way). Also new in file format 5 and untested anywhere: the
  calls into the game at the match start (the walk of the task lists) and
  at the loop top (the file manager's update and the retrace wait), and the replacement of
  `OSGetTime`.
