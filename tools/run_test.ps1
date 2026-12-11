# Runs one mate contained (tools/deskrun.c: hidden desktop, low integrity, job object) and proves afterwards that
# Windows was not changed (tools/check_clean.py). Nothing appears on the user's screen; mouse and keyboard are
# untouched. Our DLL writes frames of what the user would see to <mate folder>\shots (SMATE_SHOTS); the log is
# <mate folder>\screenmates_log.txt.
# Usage: powershell -File tools/run_test.ps1 -Mate work\felix\BRISCOLA.EXE [-Seconds 20] [-ShotsEvery 1000]
#        [-LogLevel 2] [-Window "x y w h"] [-Actions "5:rclick CHsmate;7:key DTpopmenu 27"] [-WinShots 0]
#        [-Vdm work\otvdm\otvdm.exe]   (a 16-bit mate: run by otvdm, from the mate's folder)
# The mate must be inside work\ (the only folder the contained mate may write to).
param([Parameter(Mandatory)][string]$Mate, [int]$Seconds = 20, [int]$ShotsEvery = 1000, [int]$LogLevel = 2,
      [string]$Window = "", [string]$Actions = "", [int]$WinShots = 0, [string]$Vdm = "")

$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root "work"
$exe = (Resolve-Path (Join-Path $root $Mate)).Path
if (-not $exe.StartsWith($work + "\", [StringComparison]::OrdinalIgnoreCase)) { Write-Error "the mate must be in $work"; exit 1 }
$dir = Split-Path -Parent $exe
$deskrun = Join-Path $root "wrapper\build\Release\deskrun.exe"
$out = Join-Path $root "scratch\winshots"
New-Item -ItemType Directory -Force $out | Out-Null

Remove-Item (Join-Path $dir "shots") -Recurse -ErrorAction SilentlyContinue
Remove-Item (Join-Path $dir "screenmates_log.txt") -ErrorAction SilentlyContinue
Remove-Item (Join-Path $out "win_*.bmp") -ErrorAction SilentlyContinue
$env:SMATE_LOG_LEVEL = $LogLevel
$env:SMATE_SHOTS = $ShotsEvery
$env:DESKRUN_WINDOW = $Window
$env:DESKRUN_ACTIONS = $Actions
$env:DESKRUN_DESKTOP = ""
$env:DESKRUN_DIR = ""
python -I (Join-Path $PSScriptRoot "check_clean.py") mark | Out-Null
if ($Vdm) {
    $env:DESKRUN_DIR = $dir
    & $deskrun $Seconds $WinShots $out (Resolve-Path (Join-Path $root $Vdm)).Path $exe
} else {
    & $deskrun $Seconds $WinShots $out $exe
}
"exit code $LASTEXITCODE"
"--- screenmates_log.txt"
Get-Content (Join-Path $dir "screenmates_log.txt") -Tail 60 -ErrorAction SilentlyContinue
"--- shots: " + (Get-ChildItem (Join-Path $dir "shots") -ErrorAction SilentlyContinue | Measure-Object).Count
"--- Windows untouched?"
python -I (Join-Path $PSScriptRoot "check_clean.py") check
