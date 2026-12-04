param(
    [string]$Mingw = 'D:\Program Files (x86)\mingw64'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# windres invokes the preprocessor with an unquoted path; GCC lives under
# "Program Files (x86)" here, so expose the same toolchain via a no-space junction.
$link = 'E:\mingw64'
if (-not (Test-Path (Join-Path $link 'bin\cpp.exe'))) {
    if (Test-Path $link) {
        throw "E:\mingw64 already exists but is not the expected MinGW junction. Remove it manually or set MINGW."
    }
    cmd /c mklink /J $link "$Mingw" | Out-Null
}

& (Join-Path $Mingw 'bin\mingw32-make.exe') -j4
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "OK: dist\M3U8_Rewrite_v0.0.38.exe"




