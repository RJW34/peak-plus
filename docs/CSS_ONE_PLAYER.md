# One player on P+'s Versus CSS

Research only (2026-12-20). No code was changed. The question: why P+'s Versus character select
(the CSS the lobby glue uses, [S4_DESIGN.md](S4_DESIGN.md) "The lobby glue") won't start with one
fighter entered, so that each machine in the 2-Dolphin run needed a local placeholder P2
([S4_WII_TEST.md](S4_WII_TEST.md), "Open"). It also covers how Brawl Online gets one panel, and
what we can do about it.

Marks: **V** = read in code, disassembly or files; **I** = inferred.

## 0. Short answer

1. **P+ already lets one player start, but only when the rule is Time.** Brawl's Versus ready
   check wants at least two entered panels. P+ 3.2.1's RSBE01 codeset patches exactly that compare:
   "1 Player Matches in Time Mode only v2 [InternetExplorer, mawwwk]",
   `HOOK @ $8068D420` (`E:\Project+\RSBE01.txt:199-212`) **V**. It is in the compiled
   `E:\Project+\RSBE01.GCT` at file offset 656 (`C268D420 00000004 2C060001 ...`) and in the second
   Dolphin's `C:\t\pplus-dolphin2\sdfolder\Project+\RSBE01.GCT` at the same offset **V**.
   With exactly one entered panel the check passes only when the set rule's style byte
   (0x9017F362) is 0 (Time).
2. **P+'s default rule is Stock**: the set rule is `00 00 01 00 ...` (style 1). See PPOnline
   `online_menu.cpp:1108-1112` and our `PPLUS_RULE` (online/wii/lobby.cpp:162-163) **V**. So on a
   fresh boot one player can't start **V**. The S3/S4 hand-set rounds used Time, but they always
   had two players. The lobby-glue run had P+'s own rule on the CSS. I could not check whether it
   was Stock in that run (**I**). It is the likeliest reason "READY TO FIGHT" never showed.
3. **The match does not depend on the CSS's rule when the glue is on.** `applyRules`
   (online/wii/lobby.cpp:160-200) always writes P+'s rule and then mm's rules into the set rule at
   sqVsMelee's setup. It also rewrites all four player records. Both writes happen after the CSS
   and stage select are done **V**. So whatever we do to let one player START, the match comes out
   the same.
4. **Brawl Online never runs this check the Versus way.** PPOnline's online CSS is Brawl's Wi-Fi CSS
   (gmSelCharData+4 = 0x10). The same ready function only asks that panel 0 be entered in that mode.
   PPOnline also masks START and makes the READY TO FIGHT banner inert, then starts the match from
   its SESSION block **V**. That isn't portable to our Versus flow (section 2).
5. **Recommended:**
   - **Now:** option A. Set P+'s rule to Time before entering the CSS. No code, works today.
   - **Then:** option B. A 15-instruction PPS1 hook at sel_char text+0xAB60. It lets one entered
     panel pass only while a session is in its menus phase, under any rule, and leaves the
     offline game alone.

   Confidence: high that this compare is the gate (both P+ and Brawl Online patch the same
   function, and the disassembly matches their addresses). Medium-high that nothing after the CSS
   minds one entry: P+ ships 1-player Time matches through the same path, but our session flow
   with it has not been run.

## 1. Where Brawl decides that two entries are needed

### 1.1 The sel_char module's address

- `sora_menu_sel_char.rel` (module id 10) is not replaced by P+: there is none in
  `E:\Project+\pf\module\`, so the disc's module runs **V**. Disassembled from
  `D:\Code\BrawlDecomp\orig\RSBE01_02\files\module\sora_menu_sel_char.rel`.
- Its sections: text at file offset 0xC4, size 0x1DF2C **V** (REL header). PPOnline's
  `SEL_CHAR_TEXT = 0x806828C4 .. 0x806A07F0` (online_menu.cpp:256-257) is the same size. That gives
  **module base 0x80682800, text 0x806828C4** **V**.
- Cross-checks that this base and this module version are the ones P+ and PPOnline patch **V**:
  - PPOnline hooks sel_char text+0xDDB0 as `cmpwi r0,1` (the banner hit test) and continues at
    0x80690678 / 0x80690700 (online_menu.cpp:2604-2626, 2648). The disassembly at 0x80690674 is
    `cmpwi r0,1; bne 0x80690700`.
  - P+'s `op li r3, 0 @ $8068D534` ("1 Team Matches") replaces `lbz r3,0x5C8(r3)` at
    0x8068D534.
  - P+'s hook at 0x8068D420 sits on `cmpwi r6,2`.
- Tools (scratch, not in the repo): the relocator
  `css1\link.py` in a session scratch folder (base
  0x80682800, sora_scene 0x806BB480) and the disassembler `...\css1\dis.py` (capstone, names from
  BrawlDecomp `symbols.txt` and `RSBE01.lst`). The full listing is `...\css1\all.txt`.

### 1.2 The ready check: `fn_10_AA74`, text+0xAA74 = 0x8068D338 .. 0x8068D760 **V**

It is called once a frame from `fn_10_A880` (text+0xA880 = 0x8068D144, at 0x8068D160). If it
returns 1 and the banner is hidden, that caller shows READY TO FIGHT (`fn_10_EFA8`(task, 1) at
0x8068D184, state at task+0x5E8) and plays SE 0x1EEC. Then START (pad bit 0x1000), or A on the
banner, from any panel with a controller (area+0x1DC >= 0) starts the CSS's exit: `fn_10_F344`,
then `fn_10_4A54`(task, 1, port, 0) at 0x8068D318. If it returns 0 and the banner is shown, the
banner is hidden again.

What it checks, in order (task = `muSelCharTask`, areas = task+0x44 + 4*i, `i < task+0x648`):

| Address | Check | Meaning |
|---|---|---|
| 0x8068D34C-0x8068D3E0 | `mode = gmSelCharData+4`; class 0 if mode 0-3, 1 if 4-11, 2 if 12-15, else 3 | gmSelCharData+4 is the menus' mode: 0 Versus, 0x10 Wi-Fi (PPOnline online_match.cpp:829-832) **V** |
| 0x8068D3EC-0x8068D41C | class 0: count areas with `area+0x1B4 != 0` into r6 | entered panels (human or CPU) **I** (P+'s comment calls r6 "player count") |
| **0x8068D420** `cmpwi r6,2` / **0x8068D424** `bge 0x8068D448` | fewer than 2: return 0 | **the Versus minimum.** P+'s GCT hook sits on 0x8068D420 |
| 0x8068D430-0x8068D444 | other classes (Wi-Fi etc.): area 0 must be entered | why the Wi-Fi CSS starts with one panel |
| 0x8068D448-0x8068D490 | a panel with a controller whose hand (area+0x1A8) state +0xA4 is not 0 or 3: return 0 | a hand still holding a coin |
| 0x8068D494-0x8068D4E8 | area+0x1AC and +0x1B4 set, area+0 != 2, hand+0xA0 != 0: return 0 | a panel mid-change **I** |
| 0x8068D4EC-0x8068D530 | `area+0 == 0` (human), entered, character `area+0x1B8 == 0x28` (none): return 0 | an entered human with no character blocks the start |
| 0x8068D534-0x8068D744 | team battle (task+0x5C8), classes 0 and 1: at least 2 teams | P+ turns this off: `li r3,0 @ 0x8068D534` ("1 Team Matches [spunit262]", RSBE01.txt:214-217) **V** |
| 0x8068D748 | return 1 | |

P+'s replacement for `cmpwi r6,2` (GCT bytes at offset 656, RSBE01.txt:203-212) **V**:

```
cmpwi r6,1 ; bne END            # not exactly one: cr0 from r6 vs 1, same result as r6 vs 2
lis r8,0x9018 ; lbz r8,-0xC9E(r8)   # 0x9017F362, the set rule's style byte (GameGlobal+0x1C +2)
cmpwi r8,0 ; beq END            # Time: cr0 eq, so the bge at 0x8068D424 passes
cmpwi r8,0xFF                   # otherwise lt (fails), unless the byte is 0xFF
END: (back to 0x8068D424)
```

No other P+ hook lands in 0x8068D144-0x8068D760, apart from the 0x8068D18C SE mute
(RSBE01.txt:2374) and the two above. I checked by scanning every hook address in
`E:\Project+\Source` and every Gecko address word in RSBE01.GCT, BOOST.GCT and NETBOOST.GCT
**V**.

Two remarks for testing:
- A second panel left entered without a character still blocks the start (row 0x8068D4EC). Only
  the player's own panel may be in.
- `D:\pplus-sd-20261219\card2_backup\Project+\RSBE01.GCT` does not have the 1-player code **V**. It
  looks like an older (3.0.5) card's backup **I**. Don't use it for this test.

## 2. How Brawl Online's CSS shows one panel, and whether it ports

- PPOnline goes through `muProcWifiAnybody` / `sqNetAnyOkiraku`, which sets gmSelCharData+4 = 0x10
  on every CSS entry (online_match.cpp:829-831) **V**. The Wi-Fi CSS builds one panel (task+0x648)
  and the ready check above only asks that area 0 be entered (class 3) **V**. Nothing is patched for
  the count.
- PPOnline then keeps Brawl from starting by itself **V**:
  - START is masked online (maskStart).
  - The READY TO FIGHT banner is hidden unless START would lock in, and its hit test is sent to
    "not over the banner" (`cssReadyBanner`, sySimpleHookRel(0xDDB0), online_menu.cpp:2597-2626).
  - Any exit the game makes on its own goes back to the CSS (online_match.cpp:840-848), because
    the Wi-Fi sequence's next step, Brawl's network stage vote, hangs.
  - The match starts from Dolphin's SESSION block, and the stage select is opened by hand with
    gmSelCharData+4 forced to 0 (online_match.cpp:821-838).
- **Not portable.** It needs the Wi-Fi menu sequence, PPOnline's scene redirects and its START and
  banner hooks, which is the large "option A" that S4_MENUS_RESEARCH.md rejected for memory and
  risk. Setting gmSelCharData+4 to a Wi-Fi value on the Versus CSS would also switch the CSS and
  stage select to their Wi-Fi paths, including the vote that hangs **I**. The one idea worth
  borrowing is the mechanism: a sySimpleHookRel on sel_char with a naked function that branches
  back to absolute addresses, exactly as `cssReadyBanner` does.

## 3. Options, smallest first

None of them changes what the match simulates. The glue's `lobbyApply` rewrites the records,
rules, items, hazards, Code Menu lines and pads at the setup (S4_DESIGN.md table), and the setup
key compares what the glue wrote **V**. With the glue off (`"lobby": false`, hand set-up) two
players are still needed, as before.

### A. No code: pick Time on P+'s rules before the CSS

- What: on each machine, *Rules > Style: Time* before entering the Versus CSS. Then one entered
  player gets READY TO FIGHT and START, through P+'s own code.
- Why it is safe: the CSS-time rule only feeds this check. The glue overwrites the set rule at the
  setup (lobby.cpp:165-180) and restores the player's own rule back on the CSS (`lobbyRestore`,
  session.cpp:442-445). So the player's Time pick survives into game 2 **V**.
- Risk:
  - It is a trap for anyone who doesn't know it: a Stock player is stuck at the CSS with no
    message.
  - Before "session started", a lone START in Time plays an ordinary offline 1-player Time match
    (P+ behaviour). The log says "set up as the menus left it" **I**. The test doc already says to
    wait for "session started".
  - A Stock rule or a second entered panel without a character still blocks.
- Test in one Dolphin (no session needed):
  1. Boot P+, set Time, enter one human, pick a character. READY TO FIGHT should show.
  2. START, then the stage select, then a 1-player match. This confirms the CSS-to-setup path
     takes one entry on this build.
  3. Switch to Stock: the banner should not show. That confirms the gate is this code.

### B. PPS1 hook at sel_char text+0xAB60 (0x8068D424, the `bge`), only in a session's menus. **Recommended**

- Why not 0x8068D420: P+'s Gecko `C2` code owns that word. The code handler rewrites its branch
  there every time it runs **I** (standard Gecko C2 behaviour), so a Syriinge hook on it would be
  overwritten. 0x8068D424 is the word P+'s code branches back to. Hooking it leaves P+'s code in
  place and sees its cr0 result.
- Registers at 0x8068D424 **V** (listing):
  - r3 = task and r0 = mode are live afterwards (0x8068D448 reads `0x648(r3)`; 0x8068D540 tests
    r0), so don't touch them.
  - r6 = count, r8 = P+'s scratch.
  - r12, cr1 and ctr are dead: 0x8068D448 sets ctr again with `mtctr r7`, and the not-ready path
    0x8068D428 is `li r3,0; b` epilogue.
- The gate is a byte PPS1 sets every loop top: `pps1_cssOneEntry = sessionOn() &&
  mainApi->phase() == PPW_PH_CONNECTED`. BO_PH_CONNECTED is the menus phase, back again between
  games (bo_session.h:58-65, bo_session.c:661) **V**. Before the session exists, after it ends or
  fails, and in record mode, the game behaves as shipped.
- Draft (s1/source/s1.cpp; same pattern as `hookSnapshot` and PPOnline's `cssReadyBanner`):

```cpp
// sel_char's ready check (text+0xAA74): Versus needs two entered panels (text+0xAB5C cmpwi r6,2,
// which P+'s "1 Player Matches in Time Mode" GCT code replaces). In a session's menus our player
// alone may start: the lobby glue writes both players at sqVsMelee's setup.
const int MODULE_SEL_CHAR = 10;          // sora_menu_sel_char, text 0x806828C4
const u32 CSS_COUNT_BGE_OFF = 0xAB60;    // 0x8068D424 `bge 0x8068D448`
extern "C" u8 pps1_cssOneEntry = 0;
__attribute__((naked)) void hookCssEntries()
{
    asm volatile("lis 12, pps1_cssOneEntry@ha\n\t"
                 "lbz 12, pps1_cssOneEntry@l(12)\n\t"
                 "cmpwi 1, 12, 0\n\t"
                 "beq 1, 1f\n\t"
                 "cmpwi 1, 6, 1\n\t"      // a session's menus: one entered panel is enough
                 "bge 1, 2f\n\t"
                 "1:\n\t"
                 "bge 0, 2f\n\t"          // the original bge, on P+'s / Brawl's cr0
                 "lis 12, 0x8068\n\t"
                 "ori 12, 12, 0xD428\n\t" // not ready
                 "mtctr 12\n\t"
                 "bctr\n\t"
                 "2:\n\t"
                 "lis 12, 0x8068\n\t"
                 "ori 12, 12, 0xD448\n\t" // the remaining checks
                 "mtctr 12\n\t"
                 "bctr\n\t");
}
// install: api->sySimpleHookRel(CSS_COUNT_BGE_OFF, (void*)hookCssEntries, MODULE_SEL_CHAR);
// onLoopTopBody, after mainApi->step():
//   pps1_cssOneEntry = sessionOn() && mainApi->phase() == PPW_PH_CONNECTED;
```

- Size: about 25 lines in PPS1. No API change: `phase` is already in PpwMain v3.
- The absolute targets assume sel_char at its fixed base, as P+'s codes and PPOnline do.
- Risk: low.
  - It only changes a branch in a menu function, and only while the session is in its menus.
  - With `"lobby": false` a session still in CONNECTED would also let one player start. The
    hand set-up then fails at the barrier with "match setup differs", as any mismatched hand
    setup does. If that matters, export the lobby flag and gate on it too (one more
    PpwMain entry). I did not add it, because nobody runs hand set-ups now.
  - Not covered: the rest of the check still applies (a second entered panel without a
    character, or a hand holding a coin, still blocks).
- Test in one Dolphin:
  1. Run option A's steps 1-3 first, to confirm the path.
  2. Build PPS1 with the hook. Set the rule to Stock. With no session (record mode, or before
     matchmaking): one player does **not** get the banner. The offline game is unchanged.
  3. To exercise the gate without a peer, write 1 to `pps1_cssOneEntry` with Dolphin's memory
     view (its address is in `s1/build/PPS1.map` plus the plugin's load address, or log
     `&pps1_cssOneEntry` once at install). The banner should appear with one Stock player.
     Writing 0 should hide it within a frame.
  4. Then the real check, two Dolphins through the local mm (S4_WII_TEST.md "(a)"), one human per
     machine, Stock rule, no placeholder. Expect in `pps3_log.txt`:
     - "lobby: locked in for game 1 from CSS port 1";
     - the hold, then "game 1 written for the setup";
     - barrier passed, identical recordings.
     Repeat for game 2 (back on the CSS: the hook must let the lone player start again).

### C. The glue fakes a second entry in the CSS's own state

- What: while locked in, set another `muSelCharPlayerArea` to entered (+0x1B4) as a CPU with a
  character (+0x1B8), so that the count reaches 2.
- Risk: medium-high, and the most work.
  - The area's fields drive models, the coin, the hand and the portrait. The meaning of +0x0 /
    +0x1AC / +0x1B4 / +0x1B8 is only inferred.
  - A half-set area can trip the later rows (a hand state, a human with no character) or crash the
    panel code.
  - The CSS's setToGlobal would carry the fake into gmSelCharData. The glue overwrites it, but
    only if the setup arrives: a session that ends at the CSS would start a local match with a
    phantom CPU.
- Not recommended. It also shows a second panel to the player.

### D. Glue forces Time on the CSS while a session is armed

- What: like A, but automatic. Write style 0 into the set rule while on the CSS, and keep the
  player's rule for `lobbyRestore`.
- Risk: low for the match, but more code than B.
  - It has to interleave with saveRules / lobbyRestore.
  - It is visible: the CSS's rule line says Time.
  - It depends on P+'s byte compare: the whole byte at 0x9017F362 must be 0.
- Prefer B.

### E. Keep the placeholder P2 and document it

- Status quo: it works, and the glue overwrites the placeholder's record.
- Cost: every player needs a second controller (S4_WII_TEST.md "What is needed") and must enter a
  fake P2. That is the problem we are solving. Keep it only as a fallback if B shows a problem
  after the CSS.

## 4. What was not verified

- Nothing was run. Each conclusion comes from disassembly, P+'s sources and GCT bytes, and
  PPOnline's sources.
- The meaning of area+0x1B4 ("entered") is inferred from how the count is used and from P+'s
  comment.
- That the path after the CSS (stage select, sqVsMelee state 3-5, the glue's lockIn) is fine with
  one entry rests on P+ shipping 1-player Time matches through it. Option A step 2 settles it in
  minutes.
- That the lobby-glue run's CSS was on Stock is inferred, not checked.
- `C:\t\pplus-dolphin2\user\Wii\sd.raw` was locked (Dolphin probably running), so I read its sync
  folder's GCT instead. The first Dolphin's card was not checked. It is P+ 3.2.1 like the others
  **I**.
- The disassembly is from the Rev 2 (RSBE01_02) disc's module. P+'s and PPOnline's addresses match
  it word for word at every point checked, so the module the Wii runs is the same at these
  addresses **I** (strong).
