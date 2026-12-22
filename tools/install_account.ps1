# Peak+: copies your Brawl Online account from this PC onto your Wii's SD card.
#
# Brawl Online's launcher keeps the account its Dolphin plays with in
#   %APPDATA%\Brawl Online\netplay\User\Online\user.json
# (uid, playKey, connectCode, displayName). Peak+ on the Wii logs in with the same four values,
# read from SD:/Project+/ppw_net.json. This script writes that file, so nobody has to copy a key by
# hand. Run it with "Install account.bat" (double-click), or from PowerShell:
#
#   powershell -ExecutionPolicy Bypass -File install_account.ps1              # finds the card itself
#   powershell -ExecutionPolicy Bypass -File install_account.ps1 -Sd E:\      # this card
#   ... -Server 192.168.1.50 -Port 43113                                       # a test server
#
# What it does:
#   - reads user.json (or -UserJson) and checks the four values are there;
#   - finds the SD card: the drive given with -Sd, else the removable drives with a Project+ folder
#     (asks which one when there are several);
#   - the server: -Server/-Port, else what your Brawl Online Dolphin is set to (its Dolphin.ini,
#     [Online] MatchmakingHost/MatchmakingPort), else Brawl Online's own (mm.brawlonline.net 43113);
#   - the version: Brawl Online's matchmaking only lets in clients that report a version at least as
#     new as its launcher's, so the card reports the version of the Brawl Online launcher installed on
#     this PC (Windows' installed-programs list, else its exe; -AppVersion sets it). Run this again
#     after Brawl Online's launcher updates itself;
#   - writes SD:/Project+/ppw_net.json: the account, the server, the version and "nwc24": true, keeping any other
#     settings an older ppw_net.json had (an old file is kept as ppw_net.json.bak-<date>);
#   - writes SD:/Project+/chat-identity.key once (kept on later runs): this card's own chat identity, a
#     random Ed25519 seed (64 hex digits) from Windows' cryptographic random generator, used only when
#     ppw_net.json says "chat": true;
#   - copies your chat settings from Brawl Online: your 16 quick chat messages (quick-chat.json, else
#     Brawl Online's defaults), the players you ignore (chat-hidden.json) and Disable Chat (Dolphin.ini
#     [Online] DisableChat, as "disableChat" in ppw_net.json);
#   - checks the card has Peak+'s three files and not Brawl Online's PPOnline.rel (and PPWCHAT.rel when
#     ppw_net.json says "chat": true).
#
# It never prints your playKey or the chat identity. Treat ppw_net.json and chat-identity.key like
# passwords: anyone with them can play, or chat, as you.
#
# SPDX-License-Identifier: GPL-2.0-or-later

param(
    [string]$Sd = "",
    [string]$UserJson = (Join-Path $env:APPDATA "Brawl Online\netplay\User\Online\user.json"),
    [string]$Server = "",
    [int]$Port = 0,
    [string]$AppVersion = ""
)
$ErrorActionPreference = "Stop"

function Stop-WithMessage([string]$text) {
    Write-Host ""
    Write-Host $text -ForegroundColor Red
    exit 1
}

# JSON string with the escapes Peak+'s parser reads (online/json.c): quote, backslash, control chars.
function ConvertTo-JsonText([string]$s) {
    $b = New-Object System.Text.StringBuilder
    [void]$b.Append('"')
    foreach ($c in $s.ToCharArray()) {
        if ($c -eq '"' -or $c -eq '\') { [void]$b.Append('\').Append($c) }
        elseif ([int]$c -lt 0x20) { [void]$b.Append(('\u{0:x4}' -f [int]$c)) }
        else { [void]$b.Append($c) }
    }
    [void]$b.Append('"')
    $b.ToString()
}

Write-Host "Peak+ account installer"
Write-Host ""

# 1. The account.
if (!(Test-Path -LiteralPath $UserJson)) {
    Stop-WithMessage ("No Brawl Online account found at`n  $UserJson`n`n" +
        "Set up Brawl Online on this PC first (brawlonline.net): install its launcher, make an account " +
        "and sign in, and start a game once. Then run this again.")
}
$user = Get-Content -LiteralPath $UserJson -Raw -Encoding UTF8 | ConvertFrom-Json
foreach ($k in "uid", "playKey", "connectCode", "displayName") {
    if (!$user.$k) { Stop-WithMessage "$UserJson has no `"$k`". Sign in to Brawl Online's launcher again, then run this again." }
}
Write-Host ("Account:  {0} ({1})" -f $user.connectCode, $user.displayName)

# The Brawl Online launcher's version (see the top of this file).
if (!$AppVersion) {
    $keys = "HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*",
            "HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*",
            "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*"
    $app = Get-ItemProperty $keys -ErrorAction SilentlyContinue |
        Where-Object { $_.DisplayName -like "Brawl Online*" -and $_.DisplayVersion } | Select-Object -First 1
    if ($app) { $AppVersion = $app.DisplayVersion }
}
if (!$AppVersion) {
    foreach ($exe in (Join-Path $env:ProgramFiles "Brawl Online\Brawl Online.exe"),
                     (Join-Path $env:LOCALAPPDATA "Programs\Brawl Online\Brawl Online.exe")) {
        if (Test-Path -LiteralPath $exe) { $AppVersion = (Get-Item -LiteralPath $exe).VersionInfo.FileVersion; break }
    }
}
if ($AppVersion -match '^(\d+\.\d+\.\d+)') { $AppVersion = $Matches[1] } else { $AppVersion = "" }
if ($AppVersion) {
    Write-Host "Version:  $AppVersion (Brawl Online's launcher on this PC)"
} else {
    Write-Host "Brawl Online's launcher wasn't found on this PC, so the card can't report its version, and Brawl Online's server may turn the Wii away. Install Brawl Online here (brawlonline.net) and run this again." -ForegroundColor Yellow
}

# 2. The SD card.
if ($Sd) {
    $root = $Sd.TrimEnd('\', '/')
    if ($root.Length -eq 1) { $root += ":" }
    if (!(Test-Path -LiteralPath "$root\Project+")) {
        Stop-WithMessage "$root has no Project+ folder. Is that the Wii's SD card, with Project+ on it?"
    }
} else {
    $cards = @(Get-CimInstance Win32_LogicalDisk -Filter "DriveType=2" |
        Where-Object { Test-Path -LiteralPath ($_.DeviceID + "\Project+") } |
        ForEach-Object { $_.DeviceID })
    if ($cards.Count -eq 0) {
        Stop-WithMessage ("No SD card with a Project+ folder found. Put the Wii's SD card in this PC and run this again, " +
            "or name it: install_account.ps1 -Sd E:")
    }
    if ($cards.Count -eq 1) {
        $root = $cards[0]
    } else {
        Write-Host "Several cards have a Project+ folder:"
        for ($i = 0; $i -lt $cards.Count; $i++) { Write-Host ("  {0}. {1}" -f ($i + 1), $cards[$i]) }
        $pick = Read-Host "Which one (number)"
        if ($pick -notmatch '^\d+$' -or [int]$pick -lt 1 -or [int]$pick -gt $cards.Count) { Stop-WithMessage "No card picked." }
        $root = $cards[[int]$pick - 1]
    }
}
$pp = "$root\Project+"
Write-Host "SD card:  $root"

# 3. The server, and Disable Chat, from your Brawl Online Dolphin's settings.
$ini = Join-Path (Split-Path (Split-Path $UserJson)) "Config\Dolphin.ini"
$iniServer = ""; $iniPort = 0; $disableChat = $false
$section = ""
if (Test-Path -LiteralPath $ini) {
    foreach ($line in Get-Content -LiteralPath $ini) {
        if ($line -match '^\s*\[(.+)\]') { $section = $Matches[1]; continue }
        if ($section -ne "Online") { continue }
        if ($line -match '^\s*MatchmakingHost\s*=\s*(\S+)') { $iniServer = $Matches[1] }
        if ($line -match '^\s*MatchmakingPort\s*=\s*(\d+)') { $iniPort = [int]$Matches[1] }
        if ($line -match '^\s*DisableChat\s*=\s*(\S+)') { $disableChat = $Matches[1] -eq "True" }
    }
}
if (!$Server) {
    $Server = $iniServer
    if (!$Port) { $Port = $iniPort }
    if (!$Server) { $Server = "mm.brawlonline.net" }
}
if (!$Port) { $Port = 43113 }
Write-Host "Server:   $Server port $Port"

# 4. ppw_net.json: our keys, plus whatever other settings an older file had.
$path = "$pp\ppw_net.json"
$ours = [ordered]@{
    server      = ConvertTo-JsonText $Server
    port        = "$Port"
    uid         = ConvertTo-JsonText $user.uid
    playKey     = ConvertTo-JsonText $user.playKey
    connectCode = ConvertTo-JsonText $user.connectCode
    displayName = ConvertTo-JsonText $user.displayName
    nwc24       = "true"
    disableChat = $(if ($disableChat) { "true" } else { "false" })
}
if ($AppVersion) { $ours["appVersion"] = ConvertTo-JsonText $AppVersion }
if (Test-Path -LiteralPath $path) {
    $old = $null
    try { $old = Get-Content -LiteralPath $path -Raw -Encoding UTF8 | ConvertFrom-Json } catch { }
    if ($old) {
        foreach ($p in $old.PSObject.Properties) {
            if ($ours.Contains($p.Name)) { continue }
            # the sync test's setting: it makes PPS1 play every offline match by itself
            if ($p.Name -eq "mode" -and $p.Value -eq "record") { Write-Host 'Dropped the old test setting "mode": "record"'; continue }
            $v = $p.Value
            if ($v -is [string]) { $ours[$p.Name] = ConvertTo-JsonText $v }
            elseif ($v -is [bool]) { $ours[$p.Name] = $(if ($v) { "true" } else { "false" }) }
            elseif ($v -is [int] -or $v -is [long] -or $v -is [double] -or $v -is [decimal]) { $ours[$p.Name] = "$v" }
            else { $ours[$p.Name] = ($v | ConvertTo-Json -Compress -Depth 8) }
        }
    }
    $bak = "$path.bak-" + (Get-Date -Format "yyyyMMdd-HHmmss")
    Copy-Item -LiteralPath $path -Destination $bak
    Write-Host "Kept the old file as $(Split-Path $bak -Leaf)"
}
$lines = @($ours.Keys | ForEach-Object { "  `"$_`": $($ours[$_])" })
$text = "{`n" + ($lines -join ",`n") + "`n}`n"
[System.IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))  # no BOM
Write-Host "Wrote     $path"

# 5. The chat identity: made once for this card, never copied from the PC (mm keeps up to 20 keys per
# account, and a lost card then gives away only its own). Only used with "chat": true.
$keyPath = "$pp\chat-identity.key"
if (Test-Path -LiteralPath $keyPath) {
    Write-Host "Kept      $keyPath"
} else {
    $seed = New-Object byte[] 32
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    $rng.GetBytes($seed)
    $rng.Dispose()
    $hex = -join ($seed | ForEach-Object { $_.ToString("x2") })
    [System.IO.File]::WriteAllText($keyPath, "$hex`n", (New-Object System.Text.UTF8Encoding($false)))
    [Array]::Clear($seed, 0, $seed.Length)
    Write-Host "Wrote     $keyPath (this card's chat identity)"
}

# 6. Your chat settings from Brawl Online: the quick chat messages (the launcher's Settings > Social;
# without its file, the defaults every player starts with) and the players you ignore (none without
# its file). Peak+ reads them when chat starts.
$online = Split-Path $UserJson
$quickFrom = Join-Path $online "quick-chat.json"
if (Test-Path -LiteralPath $quickFrom) {
    Copy-Item -LiteralPath $quickFrom -Destination "$pp\quick-chat.json" -Force
    Write-Host "Copied    your quick chat messages to $pp\quick-chat.json"
} else {
    $defaults = "ggs", "brb", "good luck", "one more", "sorry", "lol", "nerf jigglypuff", "my b",
                "gotta go", "let's play again later", "bad connection", "one sec", "well played", "thanks", "too good", "that was fun"
    $text = '{"version": 1, "messages": [' + (($defaults | ForEach-Object { ConvertTo-JsonText $_ }) -join ", ") + "]}`n"
    [System.IO.File]::WriteAllText("$pp\quick-chat.json", $text, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Wrote     $pp\quick-chat.json (the default quick chat messages)"
}
$hiddenFrom = Join-Path $online "chat-hidden.json"
if (Test-Path -LiteralPath $hiddenFrom) {
    Copy-Item -LiteralPath $hiddenFrom -Destination "$pp\chat-hidden.json" -Force
    Write-Host "Copied    the players you ignore in chat to $pp\chat-hidden.json"
} else {
    [System.IO.File]::WriteAllText("$pp\chat-hidden.json", "{`"hidden`": []}`n", (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Wrote     $pp\chat-hidden.json (you ignore nobody)"
}
if ($disableChat) { Write-Host "Chat:     off (Disable Chat is on in Brawl Online)" }

# 7. The rest of the install.
$problems = @()
foreach ($f in "pf\plugins\PPS1.rel", "pf\ppwnet\PPWNET_main.rel", "pf\ppwnet\PPWUPD.rel", "pf\ppwnet\PPOnlineMain.rel") {
    if (!(Test-Path -LiteralPath "$pp\$f")) { $problems += "Missing $pp\$f (copy all four Peak+ files from the release zip)." }
}
if ($ours["chat"] -eq "true" -and !(Test-Path -LiteralPath "$pp\pf\ppwnet\PPWCHAT.rel")) {
    $problems += "ppw_net.json says ""chat"": true but $pp\pf\ppwnet\PPWCHAT.rel is missing (chat stays off)."
}
if (Test-Path -LiteralPath "$pp\pf\plugins\PPOnline.rel") {
    $problems += "Brawl Online's own $pp\pf\plugins\PPOnline.rel is on the card: take it out (it is for Dolphin only)."
}
Write-Host ""
if ($problems.Count) {
    foreach ($p in $problems) { Write-Host $p -ForegroundColor Yellow }
} else {
    Write-Host "Done. Peak+'s files are on the card and your account is installed." -ForegroundColor Green
}
Write-Host "Keep ppw_net.json and chat-identity.key private: they hold your play key and chat identity."
