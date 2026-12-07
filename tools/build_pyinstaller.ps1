# PyInstaller with its Windows launcher (run.exe) compiled from source, for Customs Studio's
# .exe: the stock prebuilt launcher is flagged by a few antivirus engines (VirusTotal, Nov 2026,
# Bkav and Zillya on Customs Studio.exe), a common false alarm with PyInstaller's shared one.
#
#   tools\build_pyinstaller.ps1 [-Version 6.15.0]
#
# Downloads that version's source from PyPI, compiles the launcher with Visual Studio's C compiler
# (waf finds it), and leaves the package in build\pyinstaller; studio\build_studio.ps1 then uses
# it (PYTHONPATH) instead of the installed PyInstaller. Nothing is installed into Python.
param([string]$Version = "6.15.0")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$tmp = Join-Path $root "build\pyinstaller_src"
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $tmp | Out-Null
py -3.13 -m pip download "pyinstaller==$Version" --no-binary :all: --no-deps --no-build-isolation -d $tmp
if ($LASTEXITCODE -ne 0) { throw "the download failed" }
tar -xzf (Join-Path $tmp "pyinstaller-$Version.tar.gz") -C $tmp
$src = Join-Path $tmp "pyinstaller-$Version"
Push-Location (Join-Path $src "bootloader")
try {
    py -3.13 ./waf distclean all --target-arch=64bit
    if ($LASTEXITCODE -ne 0) { throw "the launcher's build failed" }
} finally { Pop-Location }
$dest = Join-Path $root "build\pyinstaller"
Remove-Item -Recurse -Force $dest -ErrorAction SilentlyContinue
Move-Item $src $dest
Remove-Item -Recurse -Force $tmp
"PyInstaller $Version, launcher built from source: $dest"
(Get-FileHash (Join-Path $dest "PyInstaller\bootloader\Windows-64bit-intel\run.exe")).Hash
