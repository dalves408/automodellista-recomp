# Boots the game N times and tallies how each boot ended: a crash (by guest
# function) or a clean watchdog stop. For intermittent startup bugs.
# Usage:  .\scripts\boot-stress.ps1 -Runs 30 -Secs 12 [-Env @{RECOMP_DISPATCH_GATE="1"}] [-Tag gate]
# Crash logs are kept in work\stress\<tag>\.
param(
    [int]$Runs = 30,
    [int]$Secs = 12,
    [hashtable]$Env = @{},
    [string]$Tag = "base",
    [string]$BuildDir = "build",
    [switch]$FreshSaves          # every boot gets a new, empty save folder (a first boot)
)
$ErrorActionPreference = "Continue"
$Repo = Split-Path -Parent $PSScriptRoot
$Out  = Join-Path $Repo "work\stress\$Tag"
New-Item -ItemType Directory -Force -Path $Out | Out-Null
# No network by default: a build folder Windows Firewall hasn't seen yet
# would put its "allow this app?" prompt on screen. -Env @{RECOMP_NET='1'} to test it.
$env:RECOMP_NET = "0"
foreach ($k in $Env.Keys) { Set-Item "Env:$k" $Env[$k] }
$tally = @{}
for ($i = 1; $i -le $Runs; $i++) {
    if ($FreshSaves) {
        # main.c takes AM_SAVE_DIR over SaveData next to the exe.
        $sd = Join-Path $Out "saves_$i"
        $env:AM_SAVE_DIR = $sd
    }
    & (Join-Path $PSScriptRoot "run.ps1") -Watchdog $Secs -BuildDir $BuildDir | Out-Null
    $log = Join-Path $Repo "work\run_err.log"
    $crash = Select-String -Path $log -Pattern '^\s+in (sub_[0-9A-F]+\+0x[0-9A-F]+)' | Select-Object -First 1
    $fps = (Select-String -Path $log -Pattern '^\[GPU\] ([0-9.]+) fps' | Select-Object -Last 1)
    if ($crash) {
        $key = $crash.Matches[0].Groups[1].Value
        Copy-Item $log (Join-Path $Out "crash_$i.log")
    } elseif (Select-String -Path $log -Pattern '\[WATCHDOG\]' -Quiet) {
        $key = "clean"
    } else {
        $key = "other"
        Copy-Item $log (Join-Path $Out "other_$i.log")
    }
    $tally[$key] = 1 + [int]$tally[$key]
    "{0,3}/{1}  {2}  {3}" -f $i, $Runs, $key, $(if ($fps) { $fps.Matches[0].Groups[1].Value + " fps" } else { "" })
}
"--- $Tag summary:"
$tally.GetEnumerator() | Sort-Object Value -Descending | ForEach-Object { "{0,4}  {1}" -f $_.Value, $_.Key }
