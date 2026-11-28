# The full Auto Modellista hi-res run on a PC with a CUDA graphics card. Detached-safe:
# writes progress to run_full.log in the work folder, and RUN COMPLETE at the end.
#   .\run_full.ps1 -Dat2 <4x DAT2 .pth> -Sharp <4x AnimeSharp .pth> [-Work <folder>] [-Py <python>] [-Tools <folder>]
# The work folder holds these scripts, textures_all (merge_dump.py: every texture, the upscale's source) and
# textures_extracted (extract_textures.py: the disc's textures as 8-bit indexed PNGs, for the palette-following files).
#   1. DAT2 (IllustrationJaNai) on art and text textures, AnimeSharp on flat UI/logos
#   2. palette-following _i files for car paint (batch_indexed.py, from the indexed originals)
#   3. BC7 DDS with full mips for the exact-named textures (texconv)
param(
    [string]$Work   = (Get-Location).Path,
    [string]$Py     = 'python',                 # a Python with torch (CUDA), spandrel, Pillow and numpy
    [Parameter(Mandatory)][string]$Dat2,        # 4x_IllustrationJaNai_V1_DAT2_190k.pth
    [Parameter(Mandatory)][string]$Sharp,       # 4x-AnimeSharp.pth
    [string]$Tools  = ''                        # the folder with texconv.exe ('' = on the PATH)
)
$ErrorActionPreference = 'Continue'
Set-Location $Work
$log = Join-Path $Work 'run_full.log'
function Say($m) { "$(Get-Date -Format 'HH:mm:ss') $m" | Tee-Object -FilePath $log -Append }
Say 'start'
& $Py am_upscale.py --src textures_all --classify | Out-File -Encoding ascii classes.txt
$cls = Get-Content classes.txt | ForEach-Object { $p = $_ -split ' '; [pscustomobject]@{ Name = $p[0]; Class = $p[1] } }
$cls | Where-Object Class -ne 'flat' | ForEach-Object Name | Out-File -Encoding ascii list_dat2.txt
$cls | Where-Object Class -eq 'flat' | ForEach-Object Name | Out-File -Encoding ascii list_sharp.txt
Say ("classes: " + (($cls | Group-Object Class | ForEach-Object { "$($_.Name) $($_.Count)" }) -join ', '))
Say 'pass 1: DAT2'
& $Py am_upscale.py --src textures_all --dst out_png --model $Dat2 --list list_dat2.txt 2>&1 | Out-File -Append -Encoding ascii run_dat2.log
Say 'pass 2: AnimeSharp'
& $Py am_upscale.py --src textures_all --dst out_png --model $Sharp --list list_sharp.txt 2>&1 | Out-File -Append -Encoding ascii run_sharp.log
Say ("upscaled: " + (Get-ChildItem out_png -Filter *.png | Where-Object Name -notlike '*.tmp.png').Count)
Say 'palette-following files'
& $Py batch_indexed.py --orig textures_extracted --up out_png --dst out_i 2>&1 | Out-File -Append -Encoding ascii run_indexed.log
Say ("palette-following: " + (Get-ChildItem out_i -Filter *_i.png).Count)
Say 'BC7 DDS'
New-Item -ItemType Directory -Force out_dds | Out-Null
$texconv = if ($Tools) { Join-Path $Tools 'texconv.exe' } else { 'texconv.exe' }
& $texconv -nologo -f BC7_UNORM -m 0 -dx10 -y -sepalpha --ignore-srgb -o out_dds (Join-Path $Work 'out_png\*.png') | Out-Null
Say ("DDS: " + (Get-ChildItem out_dds -Filter *.dds).Count + " (texconv exit $LASTEXITCODE)")
Say 'RUN COMPLETE'
