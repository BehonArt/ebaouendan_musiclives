# The release zip: Elite Beat Ouendan: Music LIVES, the three games, the
# launcher and Customs Studio, for players who bring their own cartridge dumps.
#
#   tools\make_release.ps1 [-Version 1.3.2] [-NoBuild] [-KeepRelease] [-HeaderArt FILE]
#                           [-Toolkit "F:\...\rom_hacking\tools"] [-SkipStudioBuild]
#
# Builds the three games in release mode (cmake/eba.cmake's EBA_RELEASE: no
# saved replays or dumps; no console window) and the
# launcher, then stages dist\eba-recomp-v<version>\ and zips it to
# dist\eba-recomp-v<version>-windows-x64.zip:
#
#   eba-recomp.exe           the launcher (run this)
#   EBA.exe OE1.exe OE2.exe  the games
#   SDL3.dll libiconv-2.dll libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll
#   Customs Studio\          the chart editor (PyInstaller); studio.ini: deploy=1
#   toolkit\                 what it runs: the toolkit's own make_release.py public
#                            tree, allowlisted and verified; copied to the player's
#                            data folder on start (studio.py deploy_toolkit)
#   README.txt "CUSTOMS STUDIO GUIDE.md" CHANGELOG.md LICENSE THIRD_PARTY.txt licenses\
#
# Nothing of the games goes in: the script stops if a ROM or a save is staged.
# Header art ships only when named with -HeaderArt (original art only: a
# launcher\header.png is never picked up by itself). A test's userdata\ and
# portable.txt in the staged folder are kept (out of the zip, back afterwards;
# in build\dist_test_keep\ if the script stops on an error).
# Afterwards the build trees are put back in development mode (only the port's
# own sources rebuild), unless -KeepRelease. -NoBuild packages what is built.
param([string]$Version = "1.3.5", [string]$LeaderboardUrl = "https://musiclives-leaderboards.neonriffs.workers.dev", [switch]$NoBuild, [switch]$KeepRelease, [string]$HeaderArt = "",
      [string]$Toolkit = "F:\dxvk_remix\Claude\EBAHD Old\rom_hacking\tools", [switch]$SkipStudioBuild)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$bash = "C:\msys64\usr\bin\bash.exe"
$ucrt = "C:\msys64\ucrt64"
$rootUnix = "/" + $root.Substring(0, 1).ToLower() + ($root.Substring(2) -replace '\\', '/')
$games = [ordered]@{ EBA = "build/recomp"; OE1 = "build/oe1/recomp"; OE2 = "build/oe2/recomp" }

function Build-Tree([string]$tree, [string]$release) {
    & $bash -lc "cd '$rootUnix' && EBA_RELEASE=$release EBA_VERSION=$Version EBA_LEADERBOARD_URL=$LeaderboardUrl RECOMP_DIR=$tree tools/build.sh"
    if ($LASTEXITCODE -ne 0) { throw "the build of $tree failed" }
}

$stage = Join-Path $root "dist\eba-recomp-v$Version"
$zip = Join-Path $root "dist\eba-recomp-v$Version-windows-x64.zip"
$keep = Join-Path $root "build\dist_test_keep"
if (Test-Path $stage) {
    foreach ($n in "userdata", "portable.txt") {
        if (Test-Path (Join-Path $stage $n)) {
            New-Item -ItemType Directory -Force $keep | Out-Null
            Move-Item (Join-Path $stage $n) (Join-Path $keep $n) -Force
        }
    }
    Remove-Item -Recurse -Force $stage
}
New-Item -ItemType Directory -Force $stage, (Join-Path $stage "licenses") | Out-Null

if (-not $NoBuild) {
    foreach ($id in $games.Keys) { Write-Host "release build: $id"; Build-Tree $games[$id] "ON" }
    Write-Host "launcher"
    & $bash -lc "cd '$rootUnix' && EBA_VERSION=$Version tools/build_launcher.sh"
    if ($LASTEXITCODE -ne 0) { throw "the launcher's build failed" }
}
foreach ($id in $games.Keys) {
    Copy-Item (Join-Path $root ($games[$id] + "\b\ndsrun.exe")) (Join-Path $stage "$id.exe")
}
Copy-Item (Join-Path $root "build\launcher\eba-recomp.exe") $stage
# Unlock All's start saves (eba_unlock.cpp): the progress block only, no scores, no replays
New-Item -ItemType Directory -Force (Join-Path $stage "unlock") | Out-Null
Copy-Item (Join-Path $root "unlock\*.dat") (Join-Path $stage "unlock")
if (-not $NoBuild -and -not $KeepRelease) {
    foreach ($id in $games.Keys) { Write-Host "back to development: $id"; Build-Tree $games[$id] "OFF" }
}

foreach ($dll in "SDL3.dll", "libiconv-2.dll", "libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll") {
    Copy-Item (Join-Path $ucrt "bin\$dll") $stage
}
# (no skins or HD rings in 1.0: eba.h kSkins)
$readme = (Get-Content -Raw (Join-Path $root "docs\README_RELEASE.txt")) -replace "@VERSION@", "v$Version"
$readme = ($readme -replace "`r`n", "`n") -replace "`n", "`r`n"
[IO.File]::WriteAllText((Join-Path $stage "README.txt"), $readme)
Copy-Item (Join-Path $root "LICENSE") (Join-Path $stage "LICENSE.txt")
Copy-Item (Join-Path $root "CHANGELOG.md") $stage
Copy-Item (Join-Path $root "docs\CUSTOMS_STUDIO_GUIDE.md") (Join-Path $stage "CUSTOMS STUDIO GUIDE.md")
# Customs Studio and the public toolkit it runs
if (-not $SkipStudioBuild) {
    Write-Host "Customs Studio (PyInstaller)"
    & (Join-Path $root "studio\build_studio.ps1") -Toolkit $Toolkit -DistDir "dist_release"
}
# (its own folder: studio\dist is the development Studio, which may be open while this runs)
$studio = Join-Path $root "studio\dist_release\Customs Studio"
if (-not (Test-Path (Join-Path $studio "Customs Studio.exe"))) { throw "no Customs Studio.exe in $studio" }
robocopy $studio (Join-Path $stage "Customs Studio") /E /NJH /NJS /NFL /NDL /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy failed on the Studio" }
$global:LASTEXITCODE = 0
$ini = "# Customs Studio: the shipped toolkit and the games, relative to this folder`r`n[paths]`r`ntoolkit = ..\toolkit\rom_hacking\tools`r`nrecomp = ..`r`ndeploy = 1`r`n"
[IO.File]::WriteAllText((Join-Path $stage "Customs Studio\studio.ini"), $ini)   # no BOM
# Python 3.13 when installed (the Studio is built with it), else the newest (2026-12-07: 3.13 was
# removed and the release stopped here without a message)
$pyver = "-3.13"; cmd /c "py -3.13 -c pass >nul 2>&1"; if ($LASTEXITCODE -ne 0) { $pyver = "-3" }; $global:LASTEXITCODE = 0
py $pyver (Join-Path $Toolkit "make_release.py") --out (Join-Path $stage "toolkit")
if ($LASTEXITCODE -ne 0) { throw "the toolkit's release verifier failed: nothing packaged" }
Copy-Item (Join-Path $root "docs\THIRD_PARTY.txt") $stage
$lic = Join-Path $stage "licenses"
Copy-Item (Join-Path $root "ndskit\LICENSE") "$lic\ndskit.txt"
Copy-Item (Join-Path $root "third_party\imgui\LICENSE.txt") "$lic\imgui.txt"
Copy-Item (Join-Path $root "third_party\rcheevos\LICENSE") "$lic\rcheevos.txt"
Copy-Item (Join-Path $root "third_party\rl_achievements\LICENSE") "$lic\recomp-achievements.txt"
Copy-Item (Join-Path $root "third_party\rl_achievements\cjson\LICENSE") "$lic\cJSON.txt"
Copy-Item "$ucrt\share\licenses\sdl3\LICENSE.txt" "$lic\SDL3.txt"
# stb_image: its licence is at the end of the header
$stb = Get-Content -Raw (Join-Path $root "third_party\stb\stb_image.h")
[IO.File]::WriteAllText("$lic\stb_image.txt", $stb.Substring($stb.IndexOf("ALTERNATIVE A - MIT License") - 200))
if ($HeaderArt) { Copy-Item $HeaderArt (Join-Path $stage "header.png") }
Copy-Item "$ucrt\share\licenses\libiconv\COPYING.LIB" "$lic\libiconv.txt"
Get-Content "$ucrt\share\licenses\libgcc\COPYING.RUNTIME", "$ucrt\share\licenses\libgcc\COPYING3" | Set-Content "$lic\gcc-runtime.txt" -Encoding utf8
Copy-Item "$ucrt\share\licenses\libwinpthread\COPYING" "$lic\winpthreads.txt"

# nothing of the games
$bad = Get-ChildItem -Recurse $stage -File | Where-Object {
    $_.Extension -in ".nds", ".sav", ".dsv", ".seq_", ".oml_", ".sdat", ".strm", ".swar" -or $_.Name -eq "portable.txt" -or
    ($_.Extension -eq ".bin" -and $_.FullName -notlike "*\Customs Studio\_internal\*") }
if ($bad) { throw "not for the package: $($bad.FullName -join ', ')" }

if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path "$stage\*" -DestinationPath $zip -CompressionLevel Optimal
$size = (Get-Item $zip).Length / 1MB
$sha = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
Write-Host ("{0}  {1:N1} MB  sha256 {2}" -f $zip, $size, $sha)
Get-ChildItem $stage -Recurse -File | ForEach-Object { "{0,10:N0}  {1}" -f $_.Length, $_.FullName.Substring($stage.Length + 1) }
if (Test-Path $keep) {                              # the test's folder back, after the zip
    Get-ChildItem $keep | ForEach-Object { Move-Item $_.FullName (Join-Path $stage $_.Name) -Force }
    Remove-Item -Force -Recurse $keep
}
