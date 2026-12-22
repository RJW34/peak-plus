# Peak+

Peak+ lets a real Wii play **Project+ online**, through [Brawl Online](https://brawlonline.net)'s
own online menus, against people playing on Brawl Online's Dolphin. It's the same idea as
[SlippWii](https://github.com/2gifts/SlippWii), which brought Slippi's online play to real Wiis:
the game-side code is Brawl Online's, unchanged, and Peak+ does on the Wii the job Brawl Online's
Dolphin does on a PC.

> [!IMPORTANT]
> **You can't play online with Brawl Online players yet.** Peak+ has played full matches on a real
> Wii, but only against our own copy of Brawl Online's servers on a home network. It doesn't work
> with Brawl Online's real servers yet, and that needs Brawl Online's owners to agree to it (see
> [Where things stand](#where-things-stand)).
>
> This is an unofficial fan project. It isn't affiliated with or endorsed by Brawl Online, SlippWii,
> Project Slippi, the Project+ Development Team or Nintendo, so please don't ask them for help with
> it. Open an issue here instead.

## Where things stand

Last updated 2026-12-21. Every test so far ran on one home network (LAN), against a copy of Brawl
Online's matchmaking and account servers running on our own PC, with test accounts on that copy.
The Brawl Online owners approved this testing.

**What works**

- **A real Wii against a Project+ Dolphin running Peak+.** The Wii shows Brawl Online's online
  menus (the ONLINE page, Direct with the connect code typed on the keypad, the character select,
  the stage pick), finds the other player through matchmaking, connects to them directly, and
  plays. Two full games went to game set with every frame's checksum identical on both sides,
  followed by a quit from the pause screen and leaving from the character select. One Wii, playing
  from the disc, on Wi-Fi.
- **Peak+ against Brawl Online's real client.** Peak+ on a Project+ Dolphin played Brawl Online's
  own netplay Dolphin (launcher 0.2.64): a game to game set, a salty runback, a quit and leaving,
  with no desyncs on either side.

**What isn't done yet**

- **The Wii against Brawl Online's real client.** The two halves above both passed; this is the
  next test.
- **Brawl Online's real servers.** Their matchmaking server would turn Peak+ away today: it holds
  every client to a minimum version, and the Wii has no entry of its own. Fixing that properly needs
  Brawl Online's owners. A Wii player would also need a Brawl Online account, and a simple way to get
  its key onto the SD card (today it's copied by hand, see [Your account](#your-account)).
- **Playing over the internet.** Two players on different home networks need their routers to let
  the direct connection through (NAT). Nothing has been tested outside one LAN.
- **Unranked from the Wii.** Only Direct (both players type each other's code) has been played.
  Ranked isn't planned.
- **Wii Remotes.** Only GameCube controllers work. With a Wii Remote the match won't stay in sync.
- **The salty runback on a Wii.** It works between Peak+ and Brawl Online's Dolphin, but hasn't been
  run on a real Wii.
- **Automatic updates on a Wii.** The Wii side is built and has run on a real Wii from a test
  server on the same network (download, checking, running the new release in the same boot, going
  back after a boot that didn't finish), but there's no update server or release key yet. See [docs/AUTO_UPDATE_PLAN.md](docs/AUTO_UPDATE_PLAN.md).
- **Other setups.** Only one Wii has been tested, playing from the disc on IOS 56. Playing from a
  USB drive and a Wii U's vWii haven't been tried.

The detailed record, with every test and where its logs are, is
[docs/PPONLINE_ON_WII.md](docs/PPONLINE_ON_WII.md). [docs/README.md](docs/README.md) lists which
documents are current.

## How it works

A Wii can't run Brawl Online's Dolphin, so Peak+ splits the work the way SlippWii does:

- **Brawl Online's PPOnline plugin** draws the online menus and runs the match flow. Peak+ builds it
  from Brawl Online's source without changing it, for Project+ only, as `PPOnlineMain.rel`.
- **`PPS1.rel`** is a small Project+ plugin. At boot it loads PPOnline into the memory the game keeps
  for its network, and 20 seconds later loads Peak+'s client.
- **`PPWNET_main.rel`** is Peak+'s client. It answers PPOnline the way Brawl Online's Dolphin would:
  it logs in to matchmaking, connects to the other player, and runs the match with Brawl Online's
  network protocol.
- **`PPWUPD.rel`** is the updater. `PPS1.rel` runs it at boot, before the game starts, and removes
  it from memory as soon as its check is done, so it never takes memory in a match.

Brawl Online's Dolphin hides lag with rollback: it guesses the other player's input and re-runs
frames when the guess was wrong. A Wii doesn't have the memory or speed for that, so Peak+ waits
for the other player's input instead (lockstep, with 2 frames of input delay). The Dolphin on the
other end still uses rollback, and the two stay in sync.

## Setting up Project+ on your Wii

Peak+ runs on top of a normal Project+ install, so that comes first. How you set it up depends on
whether you'll play from the **Brawl disc** or from a **copy of the game on a USB drive**. Both
start the same way.

### Everyone: the basics

1. **Homebrew Channel.** Follow [wii.hacks.guide](https://wii.hacks.guide/) to install it if your
   Wii doesn't have it yet.
2. **A copy of Brawl that Project+ accepts.** P+ is made for the North American (NTSC-U) version,
   game ID `RSBE01`. On a North American Wii you can use the disc. Other regions should use the
   USB route below, which the P+ team says works on any Wii.
3. **Project+ v3.2.1 on the SD card.** Download the Wii build from
   [projectplusgame.com](https://projectplusgame.com/download) (the "Wii Lite" build is for SD cards
   of 2 GB or less) and copy its contents to the root of the SD card. You should end up with
   `SD:/Project+/` and `SD:/apps/project+/`. The P+ FAQ asks for an SD card under 128 GB.
4. **Internet on the Wii.** Set up a connection in *Wii Settings > Internet* and run the connection
   test. Our tests used both a wired USB network adapter and Wi-Fi.
5. **Widescreen.** Set *Wii Settings > Screen > Widescreen* to 16:9. Brawl Online plays every online
   match in 16:9, and a different setting can make the two sides disagree. Don't change Brawl's own
   Options > Screen.

### If you play from the disc

1. Open `SD:/Project+/launcher/loader.cfg` on your computer, keep a copy of it, and change
   `cios = 249` to `cios = 56`.
   [Why the IOS setting matters](#why-the-ios-setting-matters) explains why.
2. Put the Brawl disc in, start **Project+** from the Homebrew Channel, and choose **Play**. The
   disc has to be in the drive; without it the launcher sends you back to the Homebrew Channel.

### If you play from a USB drive (a game image instead of the disc)

The P+ launcher can load Brawl from a USB drive by itself, so you don't need to start the game
through USB Loader GX. You do need the same groundwork USB Loader GX needs:

1. **Install the d2x cIOS.** Loading a game from USB needs a custom IOS. Follow
   [wii.hacks.guide/cios](https://wii.hacks.guide/cios), which installs d2x-v11-beta3 into slots
   248 to 251. Slot 249 is the one that matters here: it's built on IOS 56.
2. **Make a backup of your disc.** Use CleanRip on the Wii (also covered by wii.hacks.guide). Use
   an untouched copy: the P+ FAQ lists the checksums (MD5) of copies that work, and copies built
   with BrawlBuilder or similar tools don't.
3. **Prepare the USB drive.** Format it as FAT32 with an MBR partition table and 32 KB clusters
   ([wii.hacks.guide/loaders](https://wii.hacks.guide/loaders)). A hard drive or SSD is more
   reliable than a flash drive. Brawl is larger than 4 GB, so on FAT32 it has to be split; the
   guide's recommended tool, TinyWiiBackupManager, splits it and makes the folders for you. The
   game ends up as `USB:/wbfs/Super Smash Bros. Brawl [RSBE01]/RSBE01.wbfs` (plus `RSBE01.wbf1`).
4. **Plug it into the right port.** Use the bottom USB port with the Wii lying flat, or the port
   nearest the edge with it standing. A USB network adapter goes in the other port.
5. **Keep `cios = 249`** in `SD:/Project+/launcher/loader.cfg`. Once the d2x cIOS is installed,
   249 is the IOS 56-based one, which is what the launcher should use.
6. Start **Project+** from the Homebrew Channel and choose **Play** with no disc in the drive. The
   launcher's settings let you pick disc, USB, or automatic.

Peak+ has only been tested on a Wii playing from the disc (real IOS 56). If you try it from USB on
the d2x cIOS, please tell us how it goes.

### Why the IOS setting matters

The P+ launcher runs Brawl on the system software (IOS) named by `cios` in `loader.cfg`. The
default, 249, is the d2x cIOS slot. On a Wii without the d2x cIOS that slot is empty, and the
launcher quietly leaves the game on IOS 58. On IOS 58, starting the Wii's network crashes the
game. It crashes the same way, at the same spot, as Brawl's own "Play Online" does under P+, so
that's very likely the same problem. On our test Wii, real IOS 56 fixed it, and P+ ran normally
otherwise. Don't try IOS 36 or 38 (Brawl's own): P+ crashes at boot on them. To see which IOS the
launcher really used, set `<debugToFile>true</debugToFile>` in `SD:/Project+/launcher/config.xml`
and read `SD:/debug.txt` after a boot.

<!-- release:start -->
## Installing Peak+

> [!NOTE]
> Peak+ can't play Brawl Online's real players yet. Until it can, these steps are for testers who
> have a matchmaking server to point it at.

**Before you start, set up Brawl Online on a PC.** Peak+ plays with a Brawl Online account, and the
way to get one is Brawl Online's own launcher: install it from [brawlonline.net](https://brawlonline.net),
make an account, sign in and start the game once. Your Wii then uses that same account (step 3
below copies it onto the SD card), so you show up to other players under your own connect code.

You also need Project+ v3.2.1 already working on the Wii, on IOS 56 (see "Setting up Project+ on
your Wii" in the full README). Peak+ is four files. They come from one build and only work
together, so always copy all four from the same release:

| File | Goes in |
|---|---|
| `PPS1.rel` | `SD:/Project+/pf/plugins/` (next to P+'s own `.rel` files) |
| `PPWNET_main.rel` | `SD:/Project+/pf/ppwnet/` (make the folder) |
| `PPWUPD.rel` | `SD:/Project+/pf/ppwnet/` |
| `PPOnlineMain.rel` | `SD:/Project+/pf/ppwnet/` |

The release zip has them in an `SD` folder laid out like the card, so you can copy its `Project+`
folder onto the card's root and let it merge.

Then:

1. **If Brawl Online's own `PPOnline.rel` is in `SD:/Project+/pf/plugins/`, take it out.** Its loader
   is made for Dolphin and puts the plugin in memory a real Wii's system software uses.
2. **Install your account on the card:** with the SD card in the PC where you set up Brawl Online,
   double-click `Install account.bat` from the release zip (next section).

> [!WARNING]
> Install all four files together. `PPS1.rel` on its own does nothing useful: the online menus are
> in the others. Without `PPWUPD.rel` Peak+ still plays, but never updates itself.

### Your account

Peak+ logs in with your Brawl Online account: the same four values Brawl Online's launcher keeps for
its Dolphin in `%APPDATA%\Brawl Online\netplay\User\Online\user.json` (`uid`, `playKey`,
`connectCode`, `displayName`). Peak+ reads them from `SD:/Project+/ppw_net.json`.

**On Windows, let the installer write it.** Put the Wii's SD card in the PC you play Brawl Online on
and double-click `Install account.bat` (it runs `install_account.ps1` next to it). It:

- reads your account from Brawl Online's `user.json` (it stops and says so if Brawl Online isn't set
  up on this PC yet);
- finds the SD card with a `Project+` folder (asks which one if there are several; or name it:
  `install_account.ps1 -Sd E:`);
- writes `ppw_net.json` with your account, Brawl Online's server (or the one your Brawl Online
  Dolphin is set to; `-Server` and `-Port` pick another), and `"nwc24": true`, keeping any other
  settings an older file had, and keeping the old file as `ppw_net.json.bak-<date>`;
- checks that all four Peak+ files are on the card and that Brawl Online's `PPOnline.rel` isn't.

It never shows your `playKey`. Do it again whenever you sign in to Brawl Online with another account.

**By hand** (on a Mac or Linux PC, or if you'd rather), the file looks like this; copy the four
values from your `user.json`:

```json
{
  "server": "SERVER_ADDRESS",
  "port": 43113,
  "uid": "from your user.json",
  "playKey": "from your user.json",
  "connectCode": "from your user.json, like ABCD#123",
  "displayName": "from your user.json",
  "nwc24": true
}
```

`server` is the matchmaking server: Brawl Online's is `mm.brawlonline.net` (port 43113), which
doesn't accept the Wii yet, or the address of the one you're testing against. Keep `"nwc24": true`:
the Wii's network doesn't start without it.

Treat `playKey` like a password: anyone who has it can play as you. Don't share `ppw_net.json` or
post it in an issue. Peak+'s log files never contain it.

### Updates

Peak+ can update itself on the Wii, every time you start Project+, before you reach the game:

1. Right after Project+ starts, the screen stays black while Peak+ starts the Wii's network and asks
   the update server whether there's a newer release. With nothing new that takes about as long as
   the network start: about 6 seconds in our test on a Wii.
2. If there is one, it downloads it into `SD:/Project+/pf/ppwnet/slot1/` or `slot2/` and checks
   every byte against a signed list, still on the black screen.
3. Then the game starts as usual, already running the new release. There's nothing to restart.

It gives up and starts the game anyway if the network doesn't come up within 15 seconds, the
server doesn't answer within 5 seconds, it stops sending for 8 seconds, or the whole check takes
more than 90 seconds. Then the game runs the release you already have, and Peak+ tries again the
next time you start Project+ (nothing half-downloaded is ever used). If a new release doesn't start
properly twice in a row, the Wii goes back to the one before by itself. A start counts as failed only
when the release never got going (Peak+'s client didn't load, about 20 seconds after the black
screen), so turning the Wii off on the menus doesn't count against it.

**Without the network** (no Internet, router off): the black screen lasts up to about 15 seconds,
then the game starts as before. With `"update": false` in `ppw_net.json`, or without an account,
there is no check and no wait at all.

Updates come from `http://peakplus.walterfam.xyz`, signed with Peak+'s release key. The settings, next
to your account in the same file:

| Setting | Default | What it does |
|---|---|---|
| `"updateUrl"` | `"http://peakplus.walterfam.xyz"` | The folder updates come from, a plain `http://` address (`""` turns checking off) |
| `"update"` | `true` | `false` turns checking off |
| `"channel"` | `"stable"` | `"beta"` gets test releases first |

`PPS1.rel` (in `pf/plugins`) is never updated this way. When a release needs a new one, the Wii says
so and you install that release by hand. **When you install a release by hand, delete
`SD:/Project+/pf/ppwnet/slot1` and `slot2` too**, or the Wii keeps using the downloaded release.

### Uninstall

Delete `SD:/Project+/pf/plugins/PPS1.rel`, the `SD:/Project+/pf/ppwnet/` folder (with the update
slots in it) and `SD:/Project+/ppw_net.json`. The log files listed under Troubleshooting can go too. Nothing else on
the card is changed.

## Playing

1. Start Project+ as usual and wait about 25 seconds after the title screen: Peak+'s client loads 20
   seconds after boot and starts the network then.
2. From P+'s main menu choose **ONLINE**, then **WITH FRIENDS > DIRECT 1V1**. The header shows your
   name and connect code.
3. Pick a character and press START, then type the other player's connect code on the keypad and
   confirm. They type yours.
4. You'll see "Searching for ...", then "Connecting to ...", then the stage select. After each game
   you go straight back to the character select, still connected, for the next one.

**Use a GameCube controller**, in the controller port that matches your player slot. Wii Remotes and
the Classic Controller aren't supported yet: their input isn't sent to the other player, so the
match falls out of sync. The Wii Remote's HOME menu hasn't been tested with Peak+ loaded.

| What | Buttons (GameCube controller) |
|---|---|
| Quit a game | Pause, then hold L+R+A and press START |
| Salty runback (the same match again) | Pause, then hold L+R+A+Y and press START |
| Leave the other player | Hold B on the character select |

The quit and the runback are Project+'s and Brawl Online's own. (On a Wii Remote, Brawl Online uses
B+1+2+PLUS to quit and adds MINUS for the runback, but see above.)

## Troubleshooting

Peak+ writes what it does to text files in `SD:/Project+/`. It only writes them outside matches, so
logging never slows a game down. After a problem, power off and copy these off the card:

| File | What's in it |
|---|---|
| `ppo_loader.txt` | The boot: whether PPOnline and Peak+'s client loaded, and if not, why |
| `ppo_log.txt` | The online menus' requests: login, search, the match found, leaving |
| `ppw_net_log.txt` | The network: starting it, the connection to the other player |
| `pps3_log.txt` | The match itself: the start, every game's checksums and timing |
| `ppw_update.txt` | Updates: what was checked at boot, how long each step took, what was downloaded |
| `ppwupd_loader.txt` | How long the update check held the boot, and which release this boot runs |
| `last_<name>.txt` | The same logs from the boot before this one |

They contain your connect code, display name and network addresses, but never your `playKey`.

- **A crash screen (a screen full of numbers).** Take a photo of the whole screen, power off, copy
  the files above, and open an issue with the photo, the files, your P+ version, how you start
  the game (disc or USB, and the `cios` line of `loader.cfg`) and what you were doing.
- **There's no ONLINE option, or Brawl Online's menus don't appear.** Check that `PPOnlineMain.rel`
  is in `SD:/Project+/pf/ppwnet/`, then read `ppo_loader.txt`.
- **It searches forever, or says it can't connect.** Check the Wii's connection test, then
  `ppw_net.json` (the server address and the four account values), then `ppo_log.txt`.
- **The game crashes as the network starts.** The game is probably on IOS 58: see "Why the IOS
  setting matters" in the full README.
- **You land back at the Homebrew Channel after choosing Play.** The Brawl disc isn't in the drive.
- **A long black screen right after starting Project+.** That's the update check (see Updates). It
  ends by itself after at most 90 seconds; `ppw_update.txt` says what it waited for. Set `"update":
  false` in `ppw_net.json` to skip it.
- **"Peak+ could not check for updates at boot. Restart Project+ to try again."** Brawl Online
  refused this release as outdated, and this start's update check failed (no network, the server
  didn't answer, or the download was cut). Restart Project+ so it checks again; `ppw_update.txt` says
  why it failed.
- **"Brawl Online changed and Peak+ is not updated yet."** There's no Peak+ for Brawl Online's new
  version yet. The Wii checks again by itself; try later.
- **"... must be installed by hand."** That release needs a new `PPS1.rel`: install the whole
  release from the zip, and delete `pf/ppwnet/slot1` and `slot2`.
- **An update never arrives.** Read `ppw_update.txt`: it says where it looked and why it stopped
  ("could not connect", "HTTP 404", "not signed with our key", "the SD card refused a write"). Check
  `"updateUrl"` and that the card isn't locked or full.
- **Something broke after an update.** Delete `SD:/Project+/pf/ppwnet/slot1` and `slot2` on a PC: the
  Wii goes back to the files you installed by hand.
- **Brawl's own "Play Online" menu.** That's Brawl's old Nintendo Wi-Fi mode. It isn't part of Peak+
  and doesn't reach Brawl Online.
<!-- release:end -->

## Building from source

Peak+ is built with the same toolchain Brawl Online uses for its game code (kuribo-llvm and
elf2rel, not devkitPPC), against Brawl Online's symbol maps. You need:

- **Git**, a POSIX shell (Git Bash on Windows), **GNU make** and **Python 3.9** or newer.
- An internet connection the first time: `tools/fetch_upstream.sh` fetches Brawl Online's public
  source from GitHub at the commit in `upstream.lock`, and Brawl Online's
  `tools/gamecode/setup_toolchain.py` downloads the pinned kuribo-llvm and elf2rel (checked by
  SHA-256) into `upstream/brawlonline.net/toolchains/`. Nothing contacts Brawl Online's own
  servers. Development is on Windows; the GitHub workflow builds `PPS1.rel` on Linux.
- For the PC tests only: Windows and Visual Studio 2022 or newer with the C++ workload (MSVC, C++20).

```sh
sh tools/fetch_upstream.sh       # Brawl Online's source at upstream.lock, and its toolchain
sh s1/build.sh                   # -> s1/build/PPS1.rel
sh online/wii/build.sh           # -> .build/wii/PPWNET_main.rel and PPWUPD.rel
sh online/ppo/build.sh           # -> .build/ppo/PPOnlineMain.rel
sh tools/package_release.sh      # all four files, packed as .build/release/peak-plus-<commit>.zip
```

The PC tests check Peak+'s match code against Brawl Online's own (their GekkoNet library and session
code, compiled from `upstream/`). From a Windows command prompt:

```
online\match\test\build_tests.cmd
```

Its output goes to `C:\t\s2` (set `S2OUT` to change it), and it ends with a count like
`1966206 checks, 0 failed`. One check, `test_lockstep.cpp:493` ("Dolphin saw our Disconnect"), runs
on real time with simulated packet loss and fails now and then; a rerun passes.

`upstream.lock` is the Brawl Online commit the current build was made and tested against. Brawl
Online changes often; moving the lock forward means running the three builds and the PC tests
against the new commit (see [.github/workflows/track-upstream.yml](.github/workflows/track-upstream.yml)).

Developers who want to run Brawl Online's servers locally need the full Brawl Online repository
(the fetch above leaves out `server/`), Rust and PostgreSQL; see its `server/README.md`.
`online/build_pc.cmd` builds two PC test clients, `mmprobe` and `ppoprobe`.

### What's in this repository

| Path | What it is |
|---|---|
| `s1/` | `PPS1.rel`, the plugin P+ loads. It loads PPOnline and Peak+'s client and keeps a match in step (pacing, the stage clock). It started as a Wii-versus-Dolphin sync test, which is still in it. |
| `online/` | Peak+'s client: the network (ENet, matchmaking, the direct connection), `ppo_serve.c`, the PPOnline backend, and the updater's portable half (`update.c`, `update_slots.c`, `crypto/`) |
| `online/match/` | The match session in portable C: Brawl Online's protocol, the start barrier, lockstep. `test/` checks it against Brawl Online's code. |
| `online/wii/` | The Wii side of the client, the updater's own module (`update.cpp`, `update_tcp.c`: `PPWUPD.rel`), and its `build.sh` |
| `online/ppo/` | `build.sh` for `PPOnlineMain.rel` from Brawl Online's source |
| `tools/` | Fetching upstream, packaging, signing updates (`sign_manifest.py`), and the test helpers |
| `docs/` | Design notes and test records; [docs/README.md](docs/README.md) says which are current |

## License and credits

Peak+ is GPL-2.0-or-later (see [LICENSE](LICENSE)). It builds on the work of others, none of whom
is affiliated with it or endorses it:

- [Brawl Online](https://github.com/sarahkittyy/brawlonline.net): the PPOnline plugin Peak+ builds
  and ships unchanged (MIT), and the protocol, match start and game addresses Peak+'s own code
  follows (GPL-2.0-or-later).
- [Syriinge](https://github.com/Sammi-Husky/Syriinge) (MIT): the plugin interface.
- [ENet](http://enet.bespin.org/) (MIT) and [xxHash](https://github.com/Cyan4973/xxHash)
  (BSD-2-Clause), vendored.
- [SlippWii](https://github.com/2gifts/SlippWii): the idea, and the shape of the matchmaking client.

Details, and what each licence covers, are in [NOTICE](NOTICE); the release zip carries every
licence text. Peak+ includes no game data, code or assets of Nintendo's or the Project+ team's:
you need your own copy of Brawl and of Project+.
