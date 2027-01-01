# Peak+ setup guide: from a plain Wii to playing online

This guide takes you from a Wii that has never been modded to playing Project+ online against
Brawl Online players. Do the parts in order and don't skip any. Each step is one small thing.
Plan for an hour or two the first time; most of it is waiting for things to copy.

There are two ways to play, and the guide splits only where they differ:

- **From the disc:** you put your Brawl disc in the Wii each time you play. This is the simplest,
  and the way Peak+ has been played the most.
- **From a USB drive:** the game is copied onto a USB hard drive plugged into the Wii, so you don't
  need the disc in the drive. It takes a few more steps to set up.

If you're not sure, pick **the disc**.

## Contents

1. [What you need](#1-what-you-need)
2. [Get the Homebrew Channel on your Wii](#2-get-the-homebrew-channel-on-your-wii)
3. [Get the SD card ready](#3-get-the-sd-card-ready)
4. [Copy your Brawl disc to your PC](#4-copy-your-brawl-disc-to-your-pc)
5. [Set up Brawl Online on your PC](#5-set-up-brawl-online-on-your-pc)
6. [Put Project+ on the SD card](#6-put-project-on-the-sd-card)
7. [Disc players: one setting](#7-disc-players-one-setting)
8. [USB players: set up the USB drive](#8-usb-players-set-up-the-usb-drive)
9. [Wii settings: internet and widescreen](#9-wii-settings-internet-and-widescreen)
10. [Install Peak+](#10-install-peak)
11. [Play online](#11-play-online)
12. [Keeping it working](#12-keeping-it-working)
13. [If something goes wrong](#13-if-something-goes-wrong)

---

## 1. What you need

- **A Wii with GameCube controller ports.** That's the original Wii (model RVL-001: open the little
  flap on the top or side and you'll see four GameCube ports). The later "Family Edition" (RVL-101)
  and the Wii mini have no GameCube ports, and the Wii mini can't go online, so they won't work. A
  Wii U isn't covered by this guide.
- **A GameCube controller.** Wii Remotes don't work with Peak+.
- **Super Smash Bros. Brawl, the North American version** (the disc says "NTSC" and the case is
  the US/Canada one). Project+ is made for this version.
- **An SD card**, ideally 8 to 32 GB, and no bigger than 128 GB. The Wii uses a full-size SD card;
  a microSD card in an adapter is fine. Everything on it will be erased in step 3, so use an empty
  one or copy its files off first.
- **A Windows PC** with an SD card reader (built in, or a cheap USB one). A Mac works too, but one
  step (10.4) is done by hand there.
- **Internet on the Wii:** a Wi-Fi network on **2.4 GHz** (the Wii can't see 5 GHz networks), or
  Nintendo's Wii LAN Adapter for a cable.
- **For the USB way only:** a USB **hard drive or SSD** (not a small thumb drive; they're
  unreliable on the Wii) with at least 16 GB of space. It will be erased.

> **Words you'll see:** the **Homebrew Channel** is an app on the Wii that runs fan-made software.
> An **ISO** is a copy of a game disc as a single file. A file path like `SD:/Project+/launcher`
> means: on the SD card, open the `Project+` folder, then the `launcher` folder inside it.

---

## 2. Get the Homebrew Channel on your Wii

The Homebrew Channel is what lets the Wii run Project+. If your Wii already has it (there's a
"Homebrew Channel" on the Wii Menu), skip to part 3.

The best, safest instructions are at **[wii.hacks.guide](https://wii.hacks.guide/get-started)**.
Follow that guide exactly; it's free and kept up to date. In short, it works like this:

1. **Find your Wii's version.** On the Wii Menu, open **Wii Settings** (the round "Wii" button in
   the bottom-left). The version is in the top-right corner, like `4.3U`. Write it down.
2. **Pick a method** on the guide's start page. For a normal Wii the guide offers:
   - **Wilbrand** (needs an SD card): you type your Wii's version and its MAC address (found in
     **Wii Settings > Internet > Console Information**) into a website, download a small zip, put
     its files on the SD card, then open a letter that appears on the **Wii Message Board**.
   - **str2hax** (no SD card needed): you change one internet setting on the Wii and open the
     user agreements screen.
3. **Install the Homebrew Channel.** Both methods end in the "HackMii Installer". Wait for it to let
   you continue, press **1**, then choose **Install The Homebrew Channel**, and also **BootMii**
   when it's offered. Then exit.
4. **Do the guide's safety steps:** make a **NAND backup** (a full backup of your Wii; keep the
   files on your PC) and install **Priiloader** (protection against "bricking"). The guide walks
   through both. They take ten minutes and can save your Wii if something goes wrong later.

When you're done, there's a **Homebrew Channel** on your Wii Menu.

---

## 3. Get the SD card ready

The Wii only reads SD cards formatted as **FAT32**. Windows won't make FAT32 on cards bigger than
32 GB by itself, so use these free tools:

1. Put the SD card in your PC. **Copy off anything you want to keep:** formatting erases it.
2. Make sure the card isn't locked: the little switch on its side should be pushed **up**, toward
   the metal contacts.
3. **Cards of 32 GB or less:** open **File Explorer**, right-click the card, choose **Format**, set
   **File system: FAT32** and **Allocation unit size: 32 kilobytes**, and click **Start**.
4. **Cards bigger than 32 GB:** download **guiformat** from
   [nintendohomebrew.com/guiformat](https://nintendohomebrew.com/guiformat), run it, pick the SD
   card's drive letter (double-check it's the card!), set **Allocation unit size** to **32768**,
   and click **Start**.
5. **On a Mac:** open **Disk Utility**, select the card, click **Erase**, choose **MS-DOS (FAT)**
   and **Master Boot Record**.

Don't name the card "Project+".

---

## 4. Copy your Brawl disc to your PC

Brawl Online on your PC needs a copy of your Brawl disc (an ISO), and so does the USB way. The Wii
itself can make the copy with an app called **CleanRip**. You need somewhere with about **9 GB
free** to put it: the SD card from step 3 (if it's 16 GB or bigger) or your USB drive (formatted
in step 8.2 first).

1. Download CleanRip from the [wii.hacks.guide dumping page](https://wii.hacks.guide/dump-games)
   and copy its `apps` folder to the root of the SD card.
2. Put the SD card in the Wii, open the **Homebrew Channel**, and start **CleanRip**.
3. Choose where to save it (SD or USB) and answer the questions as the guide shows. Say yes to
   downloading the "Redump" files: they let CleanRip confirm your copy is perfect.
4. Put the Brawl disc in when asked and press **A**. Copying takes 10 to 20 minutes.
5. When it finishes, CleanRip should say the copy matches (it's "verified"). Turn the Wii off.
6. Because of a FAT32 size limit, the copy is in several pieces, named like
   `RSBE01.part0.iso`, `RSBE01.part1.iso`. Put the card (or USB drive) in your PC, copy the pieces
   into one folder **on your PC's own drive**, then join them into one file:
   - **Windows:** open that folder, click the address bar, type `cmd` and press Enter. In the black
     window, type this and press Enter:
     ```
     copy /b RSBE01.part0.iso+RSBE01.part1.iso Brawl.iso
     ```
     (If there are more parts, add `+RSBE01.part2.iso` and so on, in order.)
   - **Mac:** open Terminal in that folder and run `cat RSBE01.part0.iso RSBE01.part1.iso > Brawl.iso`.
7. You now have `Brawl.iso` (about 7.9 GB). Keep it somewhere safe, and delete the `.part` files
   from the SD card to free the space.

---

## 5. Set up Brawl Online on your PC

Peak+ plays with a **Brawl Online account**, and the only way to make one is Brawl Online's own
app. Your Wii will use the same account, so other players see your name and connect code.

1. Go to **[brawlonline.net](https://brawlonline.net)**, download the launcher for your computer,
   and install it.
2. Open it and **create an account** (display name, email, password), then confirm your email.
3. **Choose your connect code** when it asks. This is what friends type to play you, like
   `ABCD#123`.
4. When it asks for the game, **select the `Brawl.iso`** from step 4.
5. **Start the game once** from the launcher, and close it when it's running. This saves your
   account where step 10 can find it.

Keep the launcher installed on this PC: step 10 reads your account and the launcher's version from it.

---

## 6. Put Project+ on the SD card

1. Go to **[projectplusgame.com/download](https://projectplusgame.com/download)** and download
   the **Wii** version of **Project+ v3.2.1** (`Project+.v3.2.1.Wii.zip`). Only use the "Wii Lite"
   one if your SD card is 2 GB.
2. **Unzip it:** right-click the zip and choose **Extract All**.
3. Open the extracted folder. Copy **everything inside it** to the root of the **SD card** (the
   top level, not inside another folder). This is a big copy; wait for it to finish.
   - It goes on the SD card, **not the USB drive** (USB players: the USB drive only ever holds
     Brawl, part 8.3).
   - Don't drag the `Project+` folder into `apps`. Windows sees `Project+` and `apps/project+` as
     the same name and quietly mixes them together, and Project+ then starts plain Brawl.
4. Check the top of the SD card:
   - a `Project+` folder, with `pf`, `launcher` and `BOOST.GCT` (among others) inside it;
   - an `apps` folder next to it, with a `project+` folder inside that holds the launcher's
     `boot.dol`, but **not** the `pf` or `launcher` folders.

   If `pf` and `launcher` ended up inside `apps/project+`, delete `apps/project+` and copy
   everything from the extracted folder to the top of the card again.
5. **Mac only:** Macs leave hidden files that confuse the Wii. Ask in Project+'s Discord
   (#support-wii) for the cleanup tool they recommend, or use any "dot clean" tool on the card.

---

## 7. Disc players: one setting

(USB players: skip to part 8.)

Project+ has to start Brawl on the right Wii system software, or the online features crash. It's
one line in one file:

1. With the SD card in your PC, open `SD:/Project+/launcher/`.
2. Right-click **`loader.cfg`**, choose **Open with > Notepad**. (Mac: TextEdit.)
3. Find the line `cios = 249` and change it to **`cios = 56`**. Don't change anything else.
4. Save (Ctrl+S) and close.

That's it. When you play, the Brawl disc goes in the Wii's disc slot before you start Project+.

---

## 8. USB players: set up the USB drive

(Disc players: skip to part 9.)

### 8.1 Install the "d2x cIOS"

Loading a game from USB needs an extra piece of Wii system software called the d2x cIOS. You
install it **on the Wii itself**, with a small app you run from the Homebrew Channel. Nothing goes
on the USB drive for this step.

**On your PC:**

1. Download the **d2x cIOS Installer** from
   [oscwii.org/library/app/d2x-cios-installer](https://oscwii.org/library/app/d2x-cios-installer)
   (the "Download" button gives you `d2x-cios-installer.zip`).
2. Open the zip. Inside is an `apps` folder. Copy that `apps` folder onto the **SD card** (the
   card's top level, next to `Project+`). If the card already has an `apps` folder, let it merge.
   You should end up with the installer's folder inside `SD:/apps/`.
3. Check the little lock switch on the side of the SD card is **not** on "Lock", then put the card
   back in the Wii.

**On the Wii** (it needs to be online, part 9 has the internet settings if you haven't done them):

4. Open the **Homebrew Channel** and start **d2x cIOS Installer**.
5. You'll see four lines. Use the D-pad: **up/down** picks a line, **left/right** changes it. Set
   them to exactly this:

   | Line | Set it to |
   |---|---|
   | Select cIOS | `d2x-v11-beta3` |
   | Select cIOS base | `38` |
   | Select cIOS slot | `248` |
   | Select cIOS revision | `65535` |

6. Press **A** (a summary screen), then **A** again to install. Wait until it's done and you're back
   on the summary screen: the slot you just installed should be **green**. If it's red, do it again.
7. Press **A** to go back to the four lines, and repeat steps 5-6 three more times, changing only
   the base and slot each time:

   | Base | Slot |
   |---|---|
   | `56` | `249` |
   | `57` | `250` |
   | `58` | `251` |

8. When all four are green, press **B** (not HOME) to go back to the Homebrew Channel.

Slot **249** is the one Project+ uses.

If something goes wrong:

- **`d2x-v11-beta3` isn't in the list:** press B to exit, and unlock the SD card's lock switch.
- **"tcp_connect timeout" or "net_gethostbyname failed":** the Wii isn't online. Check the
  connection test in Wii Settings > Internet and try again.
- **"(c)IOS detected in slot ... will be overwritten":** that's fine, carry on.
- **"Slot ... already used in batch settings":** press **-** (minus) and carry on.
- **Stuck on "Downloading..." or "Getting tmd":** it's still downloading from Nintendo's servers,
  which can be slow. Nothing is written to the Wii until the download finishes, so if it hasn't
  moved for about 5 minutes, hold the power button to turn the Wii off and run that slot again.
- Doing the slots one at a time, in separate runs, is fine. If only slot 251 won't finish, you can
  skip it: Project+ uses **249**.

Only install what's listed above. Never install anything meant for a Wii U (vWii) or a Wii mini
on a regular Wii.

### 8.2 Format the USB drive

The Wii reads USB drives formatted as **FAT32**, with an **MBR** partition table and **32 KB**
clusters. This erases the drive.

1. Plug the drive into your PC and copy off anything you want to keep.
2. Use **guiformat** ([nintendohomebrew.com/guiformat](https://nintendohomebrew.com/guiformat)):
   pick the USB drive's letter (double-check it!), **Allocation unit size: 32768**, **Start**.
3. If guiformat complains about the partition style, follow the formatting steps at
   [wii.hacks.guide/loaders](https://wii.hacks.guide/loaders).

### 8.3 Put Brawl on the USB drive

1. Download **TinyWiiBackupManager** (linked from
   [wii.hacks.guide/backups](https://wii.hacks.guide/backups)) and open it.
2. Select the **USB drive itself** (its drive letter, not a folder on it).
3. Add your **`Brawl.iso`** from step 4. It copies the game and splits it into the pieces the Wii
   needs, in a `wbfs` folder.
4. When it's done, **eject the drive safely** (the little USB icon by the clock in Windows).
5. Check: the drive has `wbfs/Super Smash Bros. Brawl [RSBE01]/` with `RSBE01.wbfs` (and
   `RSBE01.wbf1`) inside.

### 8.4 Plug it into the right port

Plug the drive into the Wii's **bottom** USB port if the Wii lies flat, or the port **closest to
the edge** if it stands up. (A LAN adapter goes in the other port.)

### 8.5 Check the Project+ setting

Open `SD:/Project+/launcher/loader.cfg` in Notepad and make sure it says **`cios = 249`** (that's
the default; with the d2x cIOS installed, 249 is the right one). Don't change anything else.

When you play, there's no disc in the Wii: Project+ finds Brawl on the USB drive.

---

## 9. Wii settings: internet and widescreen

On the Wii Menu, open **Wii Settings** (the round "Wii" button, bottom-left).

**Internet:**

1. Go to **Internet > Connection Settings** and pick an empty connection (Connection 1, 2 or 3).
2. **Wireless:** choose **Wireless Connection > Search for an Access Point**, pick your Wi-Fi
   network (it must be a **2.4 GHz** one) and type its password. The Wii understands WPA2-PSK
   (AES), WPA-PSK and WEP, but **not WPA3**: if your router uses WPA3 only, switch it to
   "WPA2/WPA3" mode or make a separate 2.4 GHz network for the Wii.
   **Cable:** with the Wii off, plug Nintendo's Wii LAN Adapter into a USB port, turn the Wii on,
   and choose **Wired Connection**.
3. Save. The Wii runs a **connection test**. It must say the test succeeded. If it offers a system
   update, say **No**.

**Widescreen** (required: Brawl Online plays every online match in 16:9, and a different setting
makes the two players' games disagree):

1. Go to **Screen > Widescreen Settings** and choose **Widescreen (16:9)**.
2. Set your TV to its 16:9 / widescreen mode too if the picture looks squashed.
3. Don't change Brawl's own Options > Screen setting.

---

## 10. Install Peak+

### 10.1 Download it

1. Go to **[the latest Peak+ release](https://github.com/RJW34/peak-plus/releases/latest)**
   (newer releases may show up there; take the newest).
2. Under **Assets**, click the zip named like **`peak-plus-v0.5.0.zip`** (not the one ending in
   `-source.zip`) to download it.
3. Right-click the zip and choose **Extract All**. You'll get a folder with an `SD` folder,
   `Install account.bat` and a few other files inside.

### 10.2 Copy Peak+ to the SD card

1. Put the Wii's SD card in your PC.
2. Open the extracted folder, then the `SD` folder inside it. You'll see a `Project+` folder and
   an `apps` folder.
3. Copy **both** folders to the **root of the SD card**. Windows asks about merging and replacing:
   choose **Replace the files in the destination**. This adds Peak+'s five files to the Project+
   that's already there, and the Peak+ app (`apps/project+online`) next to Project+'s own app in
   the Homebrew Channel.

### 10.3 If you ever installed Brawl Online's Wii files, remove them

Look in `SD:/Project+/pf/plugins/`. If there's a file named **`PPOnline.rel`** there, delete it
(it's Brawl Online's file for Dolphin and crashes a real Wii). Peak+'s own file there is
`PPS1.rel`: keep that one.

### 10.4 Put your account on the SD card

**On Windows:**

1. Keep the SD card in the PC where you set up Brawl Online (part 5).
2. In the extracted Peak+ folder, double-click **`Install account.bat`**.
   - If Windows shows "Windows protected your PC", click **More info**, then **Run anyway**.
3. A window opens and shows your connect code, the Brawl Online version, the SD card and
   `Done. Peak+'s files are on the card and your account is installed.` in green. Press a key to
   close it.
   - If it says something in red or yellow, do what it says (usually: set up Brawl Online first,
     or put the SD card in), then run it again.

**On a Mac:** the installer is Windows-only. Make the file by hand:

1. In Finder, press **Cmd+Shift+G** and go to
   `~/Library/Application Support/Brawl Online/netplay/User/Online/`, where Brawl Online usually
   keeps your account (if it isn't there, open an issue and we'll find it with you). Open
   `user.json` in TextEdit.
2. Make a new plain-text file on the SD card at `Project+/ppw_net.json` with this, putting your own
   values from `user.json` in place of the ones in capitals, and the Brawl Online launcher's version
   (from its About screen) as `appVersion`:
   ```json
   {
     "server": "mm.brawlonline.net",
     "port": 43113,
     "uid": "YOUR_UID",
     "playKey": "YOUR_PLAYKEY",
     "connectCode": "YOUR_CODE",
     "displayName": "YOUR_NAME",
     "nwc24": true,
     "appVersion": "0.2.64"
   }
   ```

Chat stays off on a card set up this way: it needs `chat-identity.key`, which only the Windows
installer makes. Everything else works.

**Keep `ppw_net.json` private:** it holds your account key. Never post it or send it to anyone.

### 10.5 Eject the card

Eject the SD card safely and put it in the Wii's SD slot (front of the Wii, behind the flap).

---

## 11. Play online

1. **Disc players:** put the Brawl disc in the Wii. **USB players:** make sure the USB drive is
   plugged in and there's no disc.
2. Turn the Wii on, open the **Homebrew Channel**, choose **Peak+**, then **Load**. The Peak+
   launcher opens: it's Project+'s launcher with the Peak+ logo, and the line along the top shows
   your Peak+ version and whether an update is waiting. Choose **Play**. (On a card set up before
   the launcher was updated, the plain Project+ launcher opens after this one: choose **Play**
   there too.) **USB players:** don't start Brawl
   from USB Loader GX, WiiFlow or another loader's game list. That starts plain Brawl, without
   Project+ or Peak+.
3. **The screen stays black for about 10 seconds.** That's Peak+ connecting and checking for
   updates. It's normal; don't turn the Wii off. (Without internet it waits up to about 15
   seconds, then starts anyway.)
4. When you reach Project+'s menus, **wait about 5 seconds** before going online: Peak+ needs
   that long to start up.
5. Plug your GameCube controller into **port 1**.
6. From the main menu choose **ONLINE**, then **WITH FRIENDS > DIRECT 1V1**. The top of the screen
   shows your name and connect code.
7. Pick your character and press **START**.
8. Type your friend's **connect code** on the keypad and confirm. Your friend types **yours**, in
   Brawl Online on their PC or on their own Wii.
9. You'll see "Searching...", then "Connecting...", then the stage select. Play!
10. After each game you go back to the character select, still connected, for the next one.

**Ranked:** from the main menu choose **ONLINE**, then **WITH ANYONE > RANKED**, pick your character
and press **START**. Peak+ finds you an opponent on Brawl Online and plays the set like Brawl Online
does: strikes, bans and picks, best of three. Your rating moves after the set. Use a GameCube
controller. **UNRANKED** is next to it if you'd rather not be rated.

**Chat:** what your opponent types in Brawl Online shows on your character select. To answer, press
the **D-pad** there: the first press opens a group of messages, the second sends one (your own quick
chat messages from Brawl Online).

| To do this | Do this (GameCube controller) |
|---|---|
| Quit a game | Pause, then hold **L + R + A** and press **START** |
| Play the same match again (salty runback) | Pause, then hold **L + R + A + Y** and press **START** |
| Leave the other player | Hold **B** on the character select |

---

## 12. Keeping it working

- **Peak+ updates itself.** Every time you start Project+, it checks for a new version during
  the black screen and installs it automatically. You don't need to do anything. The Peak+
  launcher is updated the same way.
- **The Peak+ launcher** (Peak+ in the Homebrew Channel) also has **Update** (check and install
  Peak+ and Project+ updates now, including a new `PPS1.rel` when a release needs one) and
  **Settings**: after Project+'s settings come Peak+'s (automatic updates, update channel, ranked,
  chat, low latency, rollback) and **Collect Peak+ Logs**, which puts every log in `SD:/peakplus_logs/` with
  your account details blanked out, ready to send when you ask for help.
- **When Brawl Online's launcher on your PC updates**, run `Install account.bat` again with the SD
  card in the PC (Mac: change `appVersion` to the new version). Brawl Online's server only lets in
  players on its newest version, and this tells it which one your Wii should count as.
- **If you sign in to Brawl Online with a different account**, run `Install account.bat` again.

---

## 13. If something goes wrong

| What you see | What to do |
|---|---|
| Project+ starts plain Brawl (no Project+ menus) | Start Project+ from the Homebrew Channel, not from USB Loader GX, WiiFlow or the Wii Menu (part 11 step 2). Check the top of the SD card looks like part 6 step 4, and that it's on the SD card, not the USB drive. USB players: check slot 249 in part 8.1 went green. |
| Project+ sends you back to the Homebrew Channel | Disc players: the disc isn't in, or it isn't the North American Brawl. USB players: the USB drive isn't found; check part 8 and the port. |
| The game freezes or crashes when you go online | Disc players: check part 7 (`cios = 56`). USB players: check part 8.1 and 8.5. |
| No ONLINE option, or it doesn't do anything | Wait 5 seconds after the menus appear (part 11 step 4). Check that all five Peak+ files are on the card: run `Install account.bat` again and read what it says. |
| "Searching..." never finds your friend | Both of you must type each other's code exactly, including the `#` and number. Check your Wii's connection test (part 9). |
| It says your version is too old, or you can't log in | Brawl Online's launcher updated: run `Install account.bat` again (part 12). |
| The game gets out of sync | Use a GameCube controller (not a Wii Remote) and make sure the Wii is set to 16:9 (part 9). |
| The screen stays black for a long time at start | That's the update check without internet. It gives up after about 15 seconds; check your Wii's internet settings. |

Still stuck? **Open an issue at
[github.com/RJW34/peak-plus/issues](https://github.com/RJW34/peak-plus/issues)**. Turn the Wii off,
put the SD card in your PC, and attach the `.txt` files from `SD:/Project+/` whose names start with
`pp` or `last_` (they never contain your account key). **Never attach `ppw_net.json`**: that one
does. Please don't ask Brawl Online, Project+ or
Nintendo for help with Peak+: it's an unofficial fan project.
