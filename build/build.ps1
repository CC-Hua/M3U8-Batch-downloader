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

# 产物保留在 dist，并同步一份到本地安装目录；安装目录只保留最新一版 M3U8_Rewrite_v*.exe。
$installDir = 'E:\Program Files\M3U8'
if (Test-Path -LiteralPath $installDir) {
    $built = @(Get-ChildItem -LiteralPath (Join-Path $root 'dist') -Filter 'M3U8*.exe' -File -ErrorAction SilentlyContinue)
    foreach ($f in $built) {
        $target = Join-Path $installDir $f.Name
        try {
            Copy-Item -LiteralPath $f.FullName -Destination $target -Force
            Write-Host "synced: $($f.Name)"
        } catch {
            # 同名 exe 正在运行时无法直接覆盖：先改名腾位（运行中的程序仍可用），再同步新文件。
            try {
                $old = "$target.old"
                if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Force -ErrorAction SilentlyContinue }
                Move-Item -LiteralPath $target -Destination $old -Force
                Copy-Item -LiteralPath $f.FullName -Destination $target -Force
                Remove-Item -LiteralPath $old -Force -ErrorAction SilentlyContinue
                Write-Host "synced (old running exe renamed): $($f.Name)"
            } catch {
                Write-Warning "同步跳过（目标文件被占用，请先关闭正在运行的程序）：$($f.Name)"
            }
        }
    }
    $deployed = @(Get-ChildItem -LiteralPath $installDir -Filter 'M3U8_Rewrite_v*.exe' -File -ErrorAction SilentlyContinue)
    if ($deployed.Count -gt 0) {
        $latest = $deployed | Sort-Object LastWriteTime -Descending | Select-Object -First 1
        foreach ($old in $deployed) {
            if ($old.FullName -ne $latest.FullName) {
                try {
                    Remove-Item -LiteralPath $old.FullName -Force
                    Write-Host "removed old: $($old.Name)"
                } catch {
                    Write-Warning "旧版删除跳过（正在运行）：$($old.Name)"
                }
            }
        }
        Write-Host "OK: $($latest.FullName)"
    }
} else {
    Write-Host 'OK (install dir not found)'
}




