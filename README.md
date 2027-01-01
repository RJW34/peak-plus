# Peak+

Play **Project+ online on a real Wii**, against people on [Brawl Online](https://brawlonline.net).

Peak+ runs Brawl Online's own online menus on the Wii and does the job Brawl Online's Dolphin does
on a PC: it signs in with your Brawl Online account, finds your opponent through Brawl Online's
matchmaking, connects straight to them and keeps the match in sync. The other player doesn't need
anything special. To them you're just another Brawl Online player.

- Ranked, rated like any Brawl Online player's, with its strikes, picks and sets
- Direct 1v1 against anyone on Brawl Online, by connect code, Unranked, and 1v1 rooms
- Chat: see your opponent's messages and answer with your quick chat messages
- Your own Brawl Online account, name and connect code
- Updates itself at boot: no reinstalling for new releases
- Disc or USB loading, GameCube controller

> [!TIP]
> **Setting up for the first time? Follow [SETUP.md](SETUP.md).** It goes from a plain Wii to your
> first online match one step at a time, for both disc and USB players.

> [!NOTE]
> Peak+ is an unofficial fan project, not affiliated with or endorsed by Brawl Online, the Project+
> Development Team or Nintendo. Please don't ask them for help with it; open an issue here instead.

## How it works

A Wii can't run Brawl Online's Dolphin, so the work is split, the same way
[SlippWii](https://github.com/2gifts/SlippWii) brought Slippi to real Wiis:

- **`PPOnlineMain.rel`** is Brawl Online's online plugin, built from their source without changes.
  It draws the online menus and runs the match flow, exactly as on Dolphin.
- **`PPS1.rel`** is a small Project+ plugin that loads everything else at boot.
- **`PPWNET_main.rel`** is the Peak+ client. It answers the plugin the way Brawl Online's Dolphin
  would and speaks Brawl Online's network protocol to the server and the other player.
- **`PPWUPD.rel`** checks for updates at boot and unloads itself before the game starts.
- **`PPWCHAT.rel`** is Brawl Online's chat, signed with a key of the card's own.

Brawl Online's Dolphin hides lag with rollback. Unless you turn rollback on (below), a Wii with Peak+
waits for the other player's input instead, and has the Dolphin on the other end run a few
frames ahead so that its input is already there when the Wii needs it. The Dolphin covers the
difference with rollback, as it does against any PC. On a close connection the Wii plays with no
added input delay, the same as offline; on a far one (over about 120 ms) it adds a frame or more.
Set `"lead": false` in `ppw_net.json` to go back to the Wii waiting with a fixed input delay.

**Rollback on the Wii** is a beta and off by default: **Peak+ Rollback** in the launcher's Settings
(`"rollback": 4` in `ppw_net.json`) turns it on for 1v1 matches. The Wii then plays on with a guess of
the other player's input when it isn't there yet, and goes back and corrects itself when the guess was
wrong. It has been tested on one Wii, against Brawl Online's Dolphin and against Peak+ in a Dolphin,
not yet between two Wiis.

Online matches run in low-latency mode (`"lowLatency": 3` in `ppw_net.json`, the default): the Wii
reads the controller right before each frame takes its input (1) and shows each picture one screen
refresh sooner (2), which takes up to about 33 ms (two frames) off the time from a button press to
the screen. If the Wii falls behind, the picture part turns itself off for the rest of the match.
`0` turns it off; adding 4 also polls GameCube controllers more often (a test setting).
`"lowLatencyOffline": true` uses the same timing in offline matches too.

<!-- release:start -->
## Installing Peak+

**Before you start, set up Brawl Online on a PC.** Peak+ plays with a Brawl Online account, and the
way to get one is Brawl Online's own launcher: install it from [brawlonline.net](https://brawlonline.net),
make an account, sign in and start the game once. Your Wii then uses that same account (step 3
below copies it onto the SD card), so you show up to other players under your own connect code.

You also need Project+ v3.2.1 already working on the Wii, on IOS 56 ([SETUP.md](SETUP.md) walks
through it). Peak+ is five files. They come from one build and only work
together, so always copy all five from the same release:

| File | Goes in |
|---|---|
| `PPS1.rel` | `SD:/Project+/pf/plugins/` (next to P+'s own `.rel` files) |
| `PPWNET_main.rel` | `SD:/Project+/pf/ppwnet/` (make the folder) |
| `PPWUPD.rel` | `SD:/Project+/pf/ppwnet/` |
| `PPWCHAT.rel` | `SD:/Project+/pf/ppwnet/` |
| `PPOnlineMain.rel` | `SD:/Project+/pf/ppwnet/` |

The release zip has them in an `SD` folder laid out like the card, so you can copy its `Project+`
folder onto the card's root and let it merge. Copy its `apps` folder too: it holds the Peak+
launcher (`apps/project+online/`, see [The Peak+ launcher](#the-peak-launcher)), which shows up as
Peak+ in the Homebrew Channel.

Then:

1. **If Brawl Online's own `PPOnline.rel` is in `SD:/Project+/pf/plugins/`, take it out.** Its loader
   is made for Dolphin and puts the plugin in memory a real Wii's system software uses.
2. **Install your account on the card:** with the SD card in the PC where you set up Brawl Online,
   double-click `Install account.bat` from the release zip (next section).

> [!WARNING]
> Install all five files together. `PPS1.rel` on its own does nothing useful: the online menus are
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
  Dolphin is set to; `-Server` and `-Port` pick another), the version of the Brawl Online launcher
  on this PC (`appVersion`: Brawl Online's server only lets in clients at least as new as its
  launcher), and `"nwc24": true`, keeping any other
  settings an older file had, and keeping the old file as `ppw_net.json.bak-<date>`;
- writes `chat-identity.key`, the card's own key for chat, once (later runs keep it);
- checks that all five Peak+ files are on the card and that Brawl Online's `PPOnline.rel` isn't.

It never shows your `playKey`. Do it again whenever you sign in to Brawl Online with another account,
and **whenever Brawl Online's launcher updates itself**: until you do, the Wii reports the old
version and Brawl Online's server may turn it away.

**On macOS or Linux**, run `sh install_account.sh` from the release zip (it reads Brawl Online's
`user.json` and writes `ppw_net.json`, `chat-identity.key`, and chat settings onto the SD card).
**By hand**, the file looks like this; copy the four values from your `user.json`:

```json
{
  "server": "SERVER_ADDRESS",
  "port": 43113,
  "uid": "from your user.json",
  "playKey": "from your user.json",
  "connectCode": "from your user.json, like ABCD#123",
  "displayName": "from your user.json",
  "nwc24": true,
  "appVersion": "0.2.64"
}
```

`server` is the matchmaking server: Brawl Online's is `mm.brawlonline.net` (port 43113).
`appVersion` is the version of Brawl Online's launcher (its About screen, or Windows' installed
programs list): Brawl Online's server only lets in clients at least that new, so change it when the
launcher updates. Keep `"nwc24": true`:
the Wii's network doesn't start without it.

Treat `playKey` like a password: anyone who has it can play as you. Don't share `ppw_net.json` or
post it in an issue. Peak+'s log files never contain it.

### Updates

Peak+ can update itself on the Wii, every time you start Project+, before you reach the game:

1. Right after Project+ starts, the screen stays black while Peak+ starts the Wii's network and asks
   the update server whether there's a newer release. With nothing new that takes about as long as
   the network start, usually around 6 seconds.
2. If there is one, it downloads it into `SD:/Project+/pf/ppwnet/slot1/` or `slot2/` and checks
   every byte against a signed list, still on the black screen.
3. Then the game starts as usual, already running the new release. There's nothing to restart.

It gives up and starts the game anyway if the network doesn't come up within 15 seconds, the
server doesn't answer within 5 seconds, it stops sending for 8 seconds, or the whole check takes
more than 90 seconds. Then the game runs the release you already have, and Peak+ tries again the
next time you start Project+ (nothing half-downloaded is ever used). If a new release doesn't start
properly twice in a row, the Wii goes back to the one before by itself. A start counts as failed only
when the release never got going (Peak+'s client didn't load a few seconds after the black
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

`PPS1.rel` (in `pf/plugins`) is never updated at boot. When a release needs a new one, the Wii says
so: open the Peak+ launcher and choose **Update**, which installs it (or install that release by
hand). **When you install a release by hand, delete `SD:/Project+/pf/ppwnet/slot1` and `slot2`
too**, or the Wii keeps using the downloaded release.

### The Peak+ launcher

Peak+ in the Homebrew Channel (`SD:/apps/project+online/`) opens the Peak+ launcher: Project+'s own
launcher with Peak+ built in. The news line along the top starts with the Peak+ and Brawl Online
versions on the card, whether an update is waiting and the release's news, then Project+'s news.

- **Play** starts Project+ from the disc or USB drive, as in Project+'s launcher.
- **Update** installs what's new for Peak+ first, with the same signed list and checks as the boot
  update: the Peak+ release, the launcher itself and, when a release needs one, a new `PPS1.rel`
  (the old one is kept in `SD:/Project+/pf/ppwnet/backup/`). When the launcher itself was updated it
  offers to restart into the new one. Then it runs Project+'s own update.
- **Addons** is Project+'s.
- **Settings** has Project+'s settings, then Peak+'s: automatic updates, update channel, ranked,
  chat, the two low-latency settings and rollback, written into `ppw_net.json` with everything else in it left
  as it was. **Collect Peak+ Logs**, at the end, copies the logs into `SD:/peakplus_logs/<n>/`, with a
  copy of `ppw_net.json` whose `playKey` and `uid` are blanked out.
- **Y** (or **+**) shows the launcher, Project+ and Peak+ versions.

The boot update installs the launcher too: the first boot of a release that carries a newer one
puts it in `SD:/apps/project+online/`. The `boot.dol` that was there before (the Project+ launcher, on
cards set up by an older guide) is kept as `pplus_launcher.dol`, and a `boot.elf` as
`pplus_launcher.elf`. Play uses Project+'s `loader.dol`, from the launcher's folder or from
`SD:/apps/project+/`.

### Uninstall

Delete `SD:/Project+/pf/plugins/PPS1.rel`, the `SD:/Project+/pf/ppwnet/` folder (with the update
slots in it), `SD:/Project+/ppw_net.json` and the launcher's `SD:/apps/project+online/` folder
(and `SD:/peakplus_logs/` if you collected logs). The log files listed under Troubleshooting can go too. Nothing else on
the card is changed.

## Playing

1. Start Peak+ from the Homebrew Channel and choose **Play** (or start Project+ as usual), and wait a
   few seconds after the title screen: Peak+'s client loads 2 seconds after boot and starts the
   network then.
2. From P+'s main menu choose **ONLINE**, then **WITH FRIENDS > DIRECT 1V1**. The header shows your
   name and connect code.
3. Pick a character and press START, then type the other player's connect code on the keypad and
   confirm. They type yours.
4. You'll see "Searching for ...", then "Connecting to ...", then the stage select. After each game
   you go straight back to the character select, still connected, for the next one.

**Ranked:** choose **ONLINE**, then **WITH ANYONE > RANKED**, pick a character and press START. Peak+
finds an opponent through Brawl Online's matchmaking and plays the set the way Brawl Online does
(strikes, bans, picks, best of three), and your rating moves like anyone else's. **UNRANKED** is
next to it. Ranked is played with a GameCube controller only.

**Rooms:** choose **ONLINE**, then **WITH FRIENDS**, and create a room or join one with its
four-letter code. A room plays game after game against whoever is in it, with the last game's loser
picking the next stage. Peak+ plays a room's 1v1 games: two players in slots 1 and 2, no teams, no
sets or strikes, and the room's rules stay as its host on Brawl Online set them.

**Chat:** what your opponent types in Brawl Online shows on your character select. To answer, press
the **D-pad** there: the first press opens a group of messages, the second sends one. They're your
own 16 quick chat messages from Brawl Online (the installer copies them, with your ignore list and
Brawl Online's Disable Chat setting). `"chat": false` in `ppw_net.json` turns chat off, and
`"ranked": false` turns Ranked off.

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

### Streaming a Wii's games

A Wii can send each online game it plays to a PC on the same network, which shows it live in Brawl
Online's replay player, a few seconds behind. Capture that window in OBS: no capture card needed.

1. On the PC, install Brawl Online and play one replay from its launcher, so its replay player is
   set up. You also need [Python 3](https://www.python.org/downloads/).
2. Double-click **Peak+ mirror.bat** (in the release zip). It waits for Wiis on port 51450. If
   Windows asks, let Python through the firewall on private networks.
3. Put the PC's local address (`ipconfig` shows it) into the Wii's `SD:/Project+/ppw_net.json`:
   `"mirror": "192.168.0.20"`. Add `:port` after it if you started the mirror with `--port`.
4. Play online as usual. When a game starts, the replay player opens on the PC and follows it. The
   window stays open between games, so one capture covers a whole set. Each Wii gets its own window,
   and every game is also saved as a `.brep` in `Documents\Peak+ mirror`.

Only online games can be shown for now, not games played offline on one Wii.

## Troubleshooting

Peak+ writes what it does to text files in `SD:/Project+/`. It only writes them outside matches, so
logging never slows a game down. On Windows, you can double-click `Collect logs.bat` from the
release zip to check your SD card install and save a share-safe zip of all logs (with `playKey` and
`uid` redacted) to your Desktop. Or, after a problem, power off and copy these off the card:

| File | What's in it |
|---|---|
| `ppo_loader.txt` | The boot: whether PPOnline and Peak+'s client loaded, and if not, why |
| `ppo_log.txt` | The online menus' requests: login, search, the match found, leaving |
| `ppw_net_log.txt` | The network: starting it, the connection to the other player |
| `pps3_log.txt` | Debug builds only: the match itself, the start, every game's checksums and timing |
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
- **The game crashes as the network starts.** The game is on the wrong IOS (usually 58, which
  happens when `loader.cfg` says `cios = 249` but the d2x cIOS isn't installed). Disc players: set
  `cios = 56`. USB players: install the d2x cIOS. Don't use IOS 36 or 38; P+ won't boot on them.
- **You land back at the Homebrew Channel after choosing Play.** The Brawl disc isn't in the drive.
- **A long black screen right after starting Project+.** That's the update check (see Updates). It
  ends by itself after at most 90 seconds; `ppw_update.txt` says what it waited for. Set `"update":
  false` in `ppw_net.json` to skip it.
- **"Peak+ could not check for updates at boot. Restart Project+ to try again."** Brawl Online
  refused this release as outdated, and this start's update check failed (no network, the server
  didn't answer, or the download was cut). Restart Project+ so it checks again; `ppw_update.txt` says
  why it failed.
- **"Brawl Online changed and Peak+ is not updated yet."** Brawl Online just released a new
  version and the Peak+ update for it isn't out yet. Peak+ builds one for each Brawl Online
  release by itself; restart Project+ later and the Wii picks it up at boot.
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

Peak+ uses the same toolchain as Brawl Online's game code (kuribo-llvm and elf2rel), against Brawl
Online's symbol maps. You need Git, a POSIX shell (Git Bash on Windows), GNU make and Python 3.9 or
newer. The first build downloads Brawl Online's public source at the commit in `upstream.lock` and
its pinned toolchain.

```sh
sh tools/fetch_upstream.sh       # Brawl Online's source at upstream.lock, and its toolchain
sh s1/build.sh                   # -> s1/build/PPS1.rel
sh online/wii/build.sh           # -> .build/wii/PPWNET_main.rel, PPWUPD.rel and PPWCHAT.rel
sh online/ppo/build.sh           # -> .build/ppo/PPOnlineMain.rel
sh launcher/build.sh             # -> .build/launcher/boot.dol, meta.xml, icon.png, textures.tpl
sh tools/package_release.sh      # all of it, packed as .build/release/peak-plus-<commit>.zip
```

The launcher is Project+'s launcher (iGlitch's Brawl Mod Launcher) with Peak+ built in
(`launcher/source/PeakPlus/`), a Homebrew Channel app built with devkitPPC and libogc:
`launcher/build.sh` uses devkitPPC when `DEVKITPPC` is set, and devkitPro's `devkitpro/devkitppc`
Docker image otherwise. Its look is `launcher/textures/`: `launcher/tools/tpl.py build
launcher/textures/textures.scf launcher/textures/textures.tpl` packs the PNGs there.

The tests check Peak+'s match code against Brawl Online's own, compiled from `upstream/`. They need
Windows and Visual Studio 2022 or newer:

```
online\match\test\build_tests.cmd
```

| Path | What's there |
|---|---|
| `s1/` | `PPS1.rel`, the plugin Project+ loads |
| `online/` | The client: network, matchmaking, the PPOnline backend, the updater |
| `online/match/` | The match session: Brawl Online's protocol, the start, lockstep, and its tests |
| `online/chat/` | Brawl Online's chat, in C |
| `online/wii/` | The Wii side and its build script |
| `online/ppo/` | The build for `PPOnlineMain.rel` |
| `launcher/` | The Peak+ launcher: Project+'s launcher with Peak+ built in (Homebrew Channel app) |
| `tools/` | Fetching upstream, packaging, signing updates, the account installer |

## License and credits

Peak+ is GPL-2.0-or-later (see [LICENSE](LICENSE)). It builds on:

- [Brawl Online](https://github.com/sarahkittyy/brawlonline.net): the PPOnline plugin, shipped
  unchanged (MIT), and the protocol Peak+ follows (GPL-2.0-or-later).
- [Syriinge](https://github.com/Sammi-Husky/Syriinge) (MIT): the plugin interface.
- [ENet](http://enet.bespin.org/) (MIT), [xxHash](https://github.com/Cyan4973/xxHash)
  (BSD-2-Clause), [Monocypher](https://monocypher.org/) and [BearSSL](https://bearssl.org/), vendored.
- [SlippWii](https://github.com/2gifts/SlippWii): the idea.

None of them are affiliated with Peak+. [NOTICE](NOTICE) has the details, and the release zip
carries every licence text. Peak+ contains no game data or code from Nintendo or the Project+ team:
you need your own copy of Brawl and of Project+.
