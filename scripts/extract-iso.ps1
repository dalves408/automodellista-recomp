# Extracts an Xbox disc image (XISO or Redump) into game_files\.
# Usage:  .\scripts\extract-iso.ps1 "C:\path\Auto Modellista.iso" [-ExtractXiso C:\tools\extract-xiso.exe]
# extract-xiso: https://github.com/XboxDev/extract-xiso (or anything on PATH).
param(
    [Parameter(Mandatory)][string]$Iso,
    [string]$ExtractXiso = ""
)
$ErrorActionPreference = "Continue"
$Repo = Split-Path -Parent $PSScriptRoot
$Out  = Join-Path $Repo "game_files"
if (-not $ExtractXiso) {
    $cmd = Get-Command extract-xiso -ErrorAction SilentlyContinue
    if ($cmd) { $ExtractXiso = $cmd.Source }
    elseif (Test-Path "C:\Recomp\tools\xiso\artifacts\extract-xiso.exe") { $ExtractXiso = "C:\Recomp\tools\xiso\artifacts\extract-xiso.exe" }
    else { Write-Error "extract-xiso not found; pass -ExtractXiso <path>"; exit 1 }
}
New-Item -ItemType Directory -Force -Path $Out | Out-Null
& $ExtractXiso -x -d $Out $Iso
if ($LASTEXITCODE -ne 0 -or -not (Test-Path (Join-Path $Out "default.xbe"))) { Write-Error "extraction failed"; exit 1 }
Write-Host "Extracted to $Out" -ForegroundColor Green
