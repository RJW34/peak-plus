# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# bo_real_dolphin.ps1: Brawl Online's own netplay Dolphin (the installed launcher's copy) against OUR
# local mm and accounts, for the first test against BO's real client (docs/PPONLINE_ON_WII.md,
# "Against Brawl Online's real client"). Never touches the owner's real BO profile: it copies what
# the game needs into a separate folder, puts a LOCAL test account in it (pctest by default), and
# starts Dolphin with -C overrides that point every online setting at this PC. The launcher itself
# is not used (a fresh launcher profile fetches P+ builds, catalogs and badges from brawlonline.net).
#
#   powershell -File tools\bo_real_dolphin.ps1 -Prepare           # make C:\t\bo-dolphin (once, ~2 GB)
#   powershell -File tools\bo_real_dolphin.ps1 -Launch            # start BO's Dolphin on it
#   powershell -File tools\bo_real_dolphin.ps1 -PplusSd <folder>  # our P+ Dolphin's SD: wiitest
#                                                                 # account, PPOnline loaded
#
# Nothing is deleted. -PplusSd keeps the old ppw_net.json as ppw_net.json.before-bo-<time>.
param(
    [switch]$Prepare,
    [switch]$Launch,
    [string]$PplusSd = "",
    [string]$Dir = "C:\t\bo-dolphin",
    [string]$Account = "$PSScriptRoot\..\.build\run\pctest.user.json",
    [string]$PplusAccount = "$PSScriptRoot\..\.build\run\wiitest.user.json",
    [string]$MmHost = "127.0.0.1",
    [int]$MmPort = 43113,
    [string]$AccountsUrl = "http://127.0.0.1:8080"
)
$ErrorActionPreference = "Stop"
$bo = Join-Path $env:APPDATA "Brawl Online\netplay"
$exe = Join-Path $bo "Dolphin.exe"
$user = Join-Path $Dir "User"
$sd = Join-Path $Dir "sd.raw"
$dol = Join-Path $user "Launcher\Project+ Netplay Launcher.dol"

if ($Prepare) {
    if (Test-Path $user) { throw "$user exists already: move it aside first (nothing is overwritten)" }
    New-Item -ItemType Directory -Force (Join-Path $user "Online"), (Join-Path $user "Logs") | Out-Null
    # The game's settings, controllers, the netplay launcher DOL and the Wii's NAND. Not Online
    # (the owner's real account, chat key, codes), logs, saves, caches.
    foreach ($d in "Config", "Launcher", "GameSettings") {
        if (Test-Path (Join-Path $bo "User\$d")) {
            robocopy (Join-Path $bo "User\$d") (Join-Path $user $d) /E /NFL /NDL /NJH /NJS | Out-Null
            if ($LASTEXITCODE -ge 8) { throw "robocopy $d failed ($LASTEXITCODE)" }
        }
    }
    robocopy (Join-Path $bo "User\Wii") (Join-Path $user "Wii") /E /XF sd.raw /XD sd.raw.online /NFL /NDL /NJH /NJS | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy Wii failed ($LASTEXITCODE)" }
    $global:LASTEXITCODE = 0  # robocopy's 1 means copied
    Copy-Item (Join-Path $bo "User\Wii\sd.raw") $sd
    Copy-Item $Account (Join-Path $user "Online\user.json")
    @(
        "prepared $(Get-Date -Format s) from $bo",
        "Dolphin.exe sha256 $((Get-FileHash $exe).Hash.Substring(0,16)) (0.2.64: 0FA787A716F2C20E), $((Get-Item $exe).LastWriteTime)",
        "netplay launcher DOL $((Get-FileHash $dol).Hash.Substring(0,16))",
        "account $((Get-Content $Account | ConvertFrom-Json).displayName) from $Account"
    ) | Set-Content (Join-Path $Dir "PREPARED.txt")
    Get-Content (Join-Path $Dir "PREPARED.txt")
}

if ($PplusSd) {
    $cfg = Join-Path $PplusSd "Project+\ppw_net.json"
    $a = Get-Content $PplusAccount | ConvertFrom-Json
    if (Test-Path $cfg) { Copy-Item $cfg "$cfg.before-bo-$(Get-Date -Format yyyyMMdd-HHmmss)" }
    # PPOnline mode takes only the account from the config (the code is typed on the CSS)
    [ordered]@{ mode = "record"; server = $MmHost; port = $MmPort; uid = $a.uid; playKey = $a.playKey;
        connectCode = $a.connectCode; displayName = $a.displayName; nwc24 = $true } |
        ConvertTo-Json | Set-Content -Encoding ascii $cfg
    $rel = Join-Path $PplusSd "Project+\pf\ppwnet\PPOnlineMain.rel"
    $aside = Join-Path $PplusSd "Project+\pf\ppwnet_aside\PPOnlineMain.rel"
    if (!(Test-Path $rel) -and (Test-Path $aside)) {
        New-Item -ItemType Directory -Force (Split-Path $rel) | Out-Null
        Move-Item $aside $rel
    }
    "P+ SD: $($a.displayName) ($($a.connectCode)) on ${MmHost}:$MmPort; PPOnlineMain.rel present: $(Test-Path $rel)"
}

# netplay_args.rs (launcher 0.2.64): logging, the shared Wii aspect, the SD image, the DOL; then the
# online settings this test needs, each on Dolphin's command-line layer (not saved).
$args_ = @("-u", $user,
    "-C", "Logger.Options.WriteToFile=True", "-C", "Logger.Options.WriteToConsole=False",
    "-C", "Logger.Options.Verbosity=4", "-C", "Logger.Logs.Brawlback=True", "-C", "Logger.Logs.NETPLAY=True",
    "-C", "Logger.Logs.MASTER=True", "-C", "Logger.Logs.BOOT=True", "-C", "Logger.Logs.CORE=True",
    "-C", "Logger.Logs.OSREPORT=True",
    "-C", "SYSCONF.IPL.AR=True",
    # port 1 on the keyboard profile (6 = standard controller): the copied config reads a GC adapter
    "-C", "Dolphin.Core.SIDevice0=6",
    "-C", "Dolphin.General.WiiSDCardPath=$sd", "-C", "Dolphin.Core.WiiSDCard=True",
    "-C", "Dolphin.Core.WiiSDCardEnableFolderSync=False",
    "-C", "Dolphin.Online.UseDevServer=False",
    "-C", "Dolphin.Online.MatchmakingHost=$MmHost", "-C", "Dolphin.Online.MatchmakingPort=$MmPort",
    "-C", "Dolphin.Online.AccountsUrl=$AccountsUrl", "-C", "Dolphin.Online.IPv6=False",
    "-C", "Dolphin.Online.StreamGames=False", "-C", "Dolphin.Online.SaveReplays=False",
    "-e", $dol)
if (!$Launch) {
    "Launch command (-Launch runs it):"
    "& `"$exe`" " + (($args_ | ForEach-Object { if ($_ -match '[\s"]') { "`"$_`"" } else { $_ } }) -join " ")
    return
}
if (!(Test-Path $sd)) { throw "run -Prepare first" }
Start-Process -FilePath $exe -ArgumentList ($args_ | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -WorkingDirectory $bo
"started $exe; its log: $user\Logs\dolphin.log"
