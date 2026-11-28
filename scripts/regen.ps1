# Re-runs the full xboxrecomp pipeline for Auto Modellista and regenerates
# src/recomp/gen. Run from anywhere:  .\scripts\regen.ps1
# Only the last step (fast, ~1 min), e.g. after editing src\am_overrides.c:
#   .\scripts\regen.ps1 -RecompOnly
# Analysis output goes to work (gitignored: it is derived from game code).

param(
    [string]$GameDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "game_files"),
    [string]$Work    = (Join-Path (Split-Path -Parent $PSScriptRoot) "work"),
    [switch]$RecompOnly
)

$ErrorActionPreference = "Stop"
$Repo  = Split-Path -Parent $PSScriptRoot
$Tk    = Join-Path $Repo "external\xboxrecomp"
$Xbe   = Join-Path $GameDir "default.xbe"
$Seeds = Join-Path $Repo "config\seed_functions.json"
$Gen   = Join-Path $Repo "src\recomp\gen"
$Overrides = Join-Path $Repo "src\am_overrides.c"

New-Item -ItemType Directory -Force -Path $Work | Out-Null
if (-not (Test-Path $Xbe)) { throw "No default.xbe in $GameDir. Extract the disc first: .\scripts\extract-iso.ps1 <path-to.iso>" }

# The project venv (python -m venv .venv; .venv\Scripts\pip install capstone)
# when present, else the system Python launcher.
$VenvPy = Join-Path $Repo ".venv\Scripts\python.exe"
if (Test-Path $VenvPy) { $Py = @($VenvPy) } else { $Py = @("py", "-3") }

function Step($name, [string[]]$argv) {
    Write-Host "== $name" -ForegroundColor Cyan
    $log = Join-Path $Work "$name.log"
    # Windows PowerShell 5.1 turns a native program's stderr into errors;
    # with "Stop" the first log line on stderr would abort the step.
    $ErrorActionPreference = "Continue"
    & $Py[0] @($Py | Select-Object -Skip 1) -m @argv *> $log
    if ($LASTEXITCODE -ne 0) {
        Get-Content $log -Tail 20
        throw "$name failed (see $log)"
    }
    Get-Content $log -Tail 3
}

Push-Location $Tk
try {
  if (-not $RecompOnly) {
    Step "xbe_parser" @("tools.xbe_parser", $Xbe, "--json", "$Work\default_analysis.json")
    Step "disasm" @("tools.disasm", $Xbe, "-o", "$Work\disasm",
                    "--analysis-json", "$Work\default_analysis.json",
                    "--seed-functions", $Seeds, "--force")
    Step "func_id" @("tools.func_id", $Xbe,
                     "--functions", "$Work\disasm\functions.json",
                     "--strings",   "$Work\disasm\strings.json",
                     "--xrefs",     "$Work\disasm\xrefs.json",
                     "-o", "$Work\func_id")
    Step "abi" @("tools.abi_analysis", $Xbe,
                 "--disasm-dir", "$Work\disasm",
                 "--func-id-dir", "$Work\func_id",
                 "--output-dir", "$Work\abi")
  }
    Step "recomp" @("tools.recomp", $Xbe, "--all", "--split", "1000",
                    "--gen-dir", $Gen,
                    "--disasm-dir", "$Work\disasm",
                    "--func-id-dir", "$Work\func_id",
                    "--abi-dir", "$Work\abi",
                    "--exclude-manual", $Overrides,
                    "--game-name", "Auto Modellista",
                    # Literal APU register accesses call the APU model
                    # directly instead of trapping (docs/PERFORMANCE.md)
                    "--direct-mmio")
}
finally {
    Pop-Location
}
Write-Host "Done. Now build:  cmake --build build --config Release" -ForegroundColor Green
