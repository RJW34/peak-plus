# Peak+: checks your Wii SD card install and zips safe diagnostic logs to your Desktop.
#
# Never copies ppw_net.json (your playKey) or chat-identity.key. Writes a redacted config summary
# instead, alongside the log files and update-slot metadata, so the zip is safe to share in Discord
# or a GitHub issue.
#
# Run it with "Collect logs.bat" (double-click), or from PowerShell:
#   powershell -ExecutionPolicy Bypass -File collect_logs.ps1
#   powershell -ExecutionPolicy Bypass -File collect_logs.ps1 -Sd E:\
#
# SPDX-License-Identifier: GPL-2.0-or-later

param(
    [string]$Sd = "",
    [string]$OutDir = [Environment]::GetFolderPath("Desktop")
)
$ErrorActionPreference = "Stop"

function Stop-WithMessage([string]$text) {
    Write-Host ""
    Write-Host $text -ForegroundColor Red
    exit 1
}

Write-Host "Peak+ diagnostic & log collector"
Write-Host ""

# 1. Find the SD card.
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
            "or name it: collect_logs.ps1 -Sd E:")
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

# 2. Health check report.
$report = New-Object System.Collections.Generic.List[string]
$report.Add("Peak+ SD Card Health Check - $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')")
$report.Add("SD root: $root")
$report.Add("")

$problems = @()
$required = @(
    "pf\plugins\PPS1.rel",
    "pf\ppwnet\PPWNET_main.rel",
    "pf\ppwnet\PPWUPD.rel",
    "pf\ppwnet\PPOnlineMain.rel",
    "pf\ppwnet\PPWCHAT.rel"
)
$report.Add("Required files:")
foreach ($f in $required) {
    $full = "$pp\$f"
    if (Test-Path -LiteralPath $full) {
        $item = Get-Item -LiteralPath $full
        $report.Add(("  [OK]      {0} ({1} bytes, {2:yyyy-MM-dd HH:mm})" -f $f, $item.Length, $item.LastWriteTime))
    } else {
        $report.Add("  [MISSING] $f")
        $problems += "Missing $pp\$f"
    }
}
if (Test-Path -LiteralPath "$pp\pf\plugins\PPOnline.rel") {
    $report.Add("  [WARN]    pf\plugins\PPOnline.rel is present (Dolphin-only; remove it)")
    $problems += "Dolphin-only $pp\pf\plugins\PPOnline.rel is on the card"
}
$report.Add("")

# 3. Update slot state.
$report.Add("Update slots:")
$bootPath = "$pp\pf\ppwnet\boot.txt"
if (Test-Path -LiteralPath $bootPath) {
    $bootText = (Get-Content -LiteralPath $bootPath -Raw).Trim()
    $report.Add("  boot.txt: $bootText")
    Write-Host "Boot:     $bootText"
} else {
    $report.Add("  boot.txt: (not present - hand-installed files)")
    Write-Host "Boot:     hand-installed files (no boot.txt)"
}
foreach ($slot in 1, 2) {
    $mp = "$pp\pf\ppwnet\slot$slot\manifest.json"
    if (Test-Path -LiteralPath $mp) {
        try {
            $m = Get-Content -LiteralPath $mp -Raw -Encoding UTF8 | ConvertFrom-Json
            $line = "  slot$slot : $($m.version) serial=$($m.serial) brawlOnline=$($m.brawlOnline) channel=$($m.channel)"
            $report.Add($line)
            Write-Host ("Slot {0}:   {1} (serial {2}, Brawl Online {3})" -f $slot, $m.version, $m.serial, $m.brawlOnline)
        } catch {
            $report.Add("  slot$slot : manifest.json unreadable")
        }
    } else {
        $report.Add("  slot$slot : (empty)")
    }
}
$report.Add("")

# 4. Redacted ppw_net.json check (never copies playKey or uid).
$cfgPath = "$pp\ppw_net.json"
$redactedJson = $null
$report.Add("Config (ppw_net.json):")
if (!(Test-Path -LiteralPath $cfgPath)) {
    $report.Add("  [MISSING] ppw_net.json (run Install account.bat)")
    $problems += "Missing $cfgPath"
} else {
    try {
        $cfg = Get-Content -LiteralPath $cfgPath -Raw -Encoding UTF8 | ConvertFrom-Json
        $safe = [ordered]@{}
        foreach ($p in $cfg.PSObject.Properties) {
            if ($p.Name -eq "playKey" -or $p.Name -eq "uid") {
                $safe[$p.Name] = if ($p.Value) { "<REDACTED len=$($p.Value.ToString().Length)>" } else { "<EMPTY>" }
            } else {
                $safe[$p.Name] = $p.Value
            }
        }
        foreach ($k in "server", "uid", "playKey", "connectCode", "displayName") {
            if (!$cfg.$k) { $problems += "ppw_net.json is missing `"$k`"" }
        }
        $redactedJson = ($safe | ConvertTo-Json -Depth 6)
        $report.Add("  [OK]      valid JSON (playKey & uid redacted in ppw_net.redacted.json)")
        $report.Add("  server:   $($cfg.server):$($cfg.port)")
        $report.Add("  code:     $($cfg.connectCode) ($($cfg.displayName))")
        $report.Add("  appVer:   $($cfg.appVersion)")
    } catch {
        $report.Add("  [ERROR]   ppw_net.json is not valid JSON: $($_.Exception.Message)")
        $problems += "ppw_net.json is not valid JSON"
    }
}
$report.Add("Chat key: " + $(if (Test-Path -LiteralPath "$pp\chat-identity.key") { "present (not included in zip)" } else { "missing" }))
$report.Add("")

# 5. Stage safe files and create zip.
if (!$OutDir -or !(Test-Path -LiteralPath $OutDir)) { $OutDir = (Get-Location).Path }
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$stage = Join-Path ([System.IO.Path]::GetTempPath()) "peak-plus-logs-$stamp"
New-Item -ItemType Directory -Path $stage -Force | Out-Null

try {
    [System.IO.File]::WriteAllText((Join-Path $stage "health_check.txt"), ($report -join "`n") + "`n", (New-Object System.Text.UTF8Encoding($false)))
    if ($redactedJson) {
        [System.IO.File]::WriteAllText((Join-Path $stage "ppw_net.redacted.json"), $redactedJson + "`n", (New-Object System.Text.UTF8Encoding($false)))
    }

    $logNames = @("ppo_loader.txt", "ppo_log.txt", "ppwnet_loader.txt", "ppw_net_log.txt", "ppw_update.txt", "ppwupd_loader.txt", "pps1_log.txt", "pps3_log.txt")
    $copied = @()
    foreach ($n in $logNames) {
        $src = "$pp\$n"
        if (Test-Path -LiteralPath $src) {
            Copy-Item -LiteralPath $src -Destination (Join-Path $stage $n)
            $copied += $n
        }
    }
    foreach ($pat in "last_*.txt", "ppw_timing_*.txt") {
        Get-ChildItem -LiteralPath $pp -Filter $pat -ErrorAction SilentlyContinue | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $stage $_.Name)
            $copied += $_.Name
        }
    }
    if (Test-Path -LiteralPath $bootPath) {
        Copy-Item -LiteralPath $bootPath -Destination (Join-Path $stage "boot.txt")
    }
    foreach ($slot in 1, 2) {
        foreach ($f in "manifest.json", "installed.txt") {
            $src = "$pp\pf\ppwnet\slot$slot\$f"
            if (Test-Path -LiteralPath $src) {
                Copy-Item -LiteralPath $src -Destination (Join-Path $stage "slot${slot}_$f")
            }
        }
    }

    $zipPath = Join-Path $OutDir "peak-plus-logs-$stamp.zip"
    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    Compress-Archive -Path "$stage\*" -DestinationPath $zipPath -Force
} finally {
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host ""
if ($problems.Count) {
    Write-Host "Issues found:" -ForegroundColor Yellow
    foreach ($p in $problems) { Write-Host "  - $p" -ForegroundColor Yellow }
    Write-Host ""
} else {
    Write-Host "Install check: OK" -ForegroundColor Green
}
Write-Host ("Logs collected ({0} files): {1}" -f $copied.Count, $zipPath) -ForegroundColor Green
Write-Host "Safe to share: playKey, uid, and chat-identity.key were NOT included."
