param(
    [string]$Version = '0.0.40',
    [string]$FFmpegSource = 'E:\Program Files\M3U8\ffmpeg.exe',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
$build = Join-Path $root 'build'
$mingw = 'D:\Program Files (x86)\mingw64'
$expectedFfmpegHash = 'B8033A449BE3B0B6235B2BBEF0837ADF79EA3545A78300F81BA21510D231494D'
$expectedFfmpegLength = 11442688
$expectedAriaHash = 'BE2099C214F63A3CB4954B09A0BECD6E2E34660B886D4C898D260FEBFE9D70C2'
$expectedAriaLength = 5649408

function Fail([string]$message) { throw "PACKAGE ERROR: $message" }

function Get-Sha256([string]$path) {
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

function Get-PeMachine([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    if ($b.Length -lt 0x40 -or $b[0] -ne 0x4D -or $b[1] -ne 0x5A) { Fail "不是 PE 文件：$path" }
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    if ($pe -lt 0 -or $pe + 6 -ge $b.Length) { Fail "PE 头越界：$path" }
    return [BitConverter]::ToUInt16($b, $pe + 4)
}

function Assert-File([string]$path, [long]$length, [string]$hash, [string]$label) {
    if (-not (Test-Path -LiteralPath $path)) { Fail "$label 缺失：$path" }
    $item = Get-Item -LiteralPath $path
    if ($item.Length -ne $length) { Fail "$label 大小错误：$($item.Length)，应为 $length" }
    $actual = Get-Sha256 $path
    if ($actual -ne $hash) { Fail "$label SHA256 错误：$actual" }
    return $item
}

function Assert-NoEasyLanguage([string]$path, [string]$label) {
    $vi = (Get-Item -LiteralPath $path).VersionInfo
    $text = ('' + $vi.FileDescription + ' ' + $vi.ProductName + ' ' + $vi.Comments)
    if ($text -match '易语言|eyuyan|e-language') {
        Fail "$label 被识别为易语言程序，禁止入包：$text"
    }
}

function New-ZipFromDirectory([string]$source, [string]$zipPath, [string[]]$emptyDirs = @()) {
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    $fs = [IO.File]::Open($zipPath, [IO.FileMode]::CreateNew)
    try {
        $archive = New-Object IO.Compression.ZipArchive($fs, [IO.Compression.ZipArchiveMode]::Create, $false, [Text.Encoding]::UTF8)
        try {
            $files = Get-ChildItem -LiteralPath $source -Recurse -File | Sort-Object FullName
            foreach ($file in $files) {
                $rel = $file.FullName.Substring($source.Length).TrimStart('\','/').Replace('\','/')
                $entry = $archive.CreateEntry($rel, [IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime = $file.LastWriteTime
                $out = $entry.Open()
                try {
                    $in = [IO.File]::OpenRead($file.FullName)
                    try { $in.CopyTo($out) } finally { $in.Dispose() }
                } finally { $out.Dispose() }
            }
            foreach ($dir in $emptyDirs) {
                $rel = $dir.Trim('/').Replace('\','/') + '/'
                if (-not ($archive.Entries | Where-Object { $_.FullName -eq $rel })) {
                    $entry = $archive.CreateEntry($rel, [IO.Compression.CompressionLevel]::NoCompression)
                    $entry.LastWriteTime = Get-Date
                }
            }
        } finally { $archive.Dispose() }
    } finally { $fs.Dispose() }
}

function Get-ZipEntries([string]$zipPath) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zipPath)
    try {
        return @($z.Entries | ForEach-Object { [pscustomobject]@{ Name = $_.FullName; Length = $_.Length } })
    } finally { $z.Dispose() }
}

if (-not (Test-Path -LiteralPath $dist)) { New-Item -ItemType Directory -Path $dist | Out-Null }
if (-not (Test-Path -LiteralPath $build)) { New-Item -ItemType Directory -Path $build | Out-Null }

# 先验证外部组件，绝不把错误的“易语言 ffmpeg”复制进包。
$ffmpeg = Assert-File $FFmpegSource $expectedFfmpegLength $expectedFfmpegHash '原版 FFmpeg'
Assert-NoEasyLanguage $FFmpegSource '原版 FFmpeg'
$ffmpegOutput = & $FFmpegSource -version 2>&1
if (($ffmpegOutput -join "`n") -notmatch 'ffmpeg version N-94813') {
    Fail "原版 FFmpeg 版本不正确：$($ffmpegOutput | Select-Object -First 1)"
}

$aria = 'E:\Program Files\M3U8\aria2c.exe'
$null = Assert-File $aria $expectedAriaLength $expectedAriaHash '原版 aria2c'
$ariaOutput = & $aria --version 2>&1
if (($ariaOutput -join "`n") -notmatch 'aria2 version 1\.37\.0') {
    Fail "aria2 版本不正确：$($ariaOutput | Select-Object -First 1)"
}

if (-not $SkipBuild) {
    Write-Host '=== build main ==='
    & (Join-Path $mingw 'bin\mingw32-make.exe') -C $root -j4
    if ($LASTEXITCODE -ne 0) { Fail '主程序构建失败' }

    Write-Host '=== build plugin host ==='
    Push-Location (Join-Path $root 'plugin_host')
    try {
        & cmd.exe /c 'build.bat'
        if ($LASTEXITCODE -ne 0) { Fail '插件宿主构建失败' }
    } finally { Pop-Location }
}

$mainExe = Join-Path $dist "M3U8_Rewrite_v$Version.exe"
$hostExe = Join-Path $root 'plugin_host\plugin_host.exe'
if (-not (Test-Path -LiteralPath $mainExe)) { Fail "主程序不存在：$mainExe" }
if (-not (Test-Path -LiteralPath $hostExe)) { Fail "插件宿主不存在：$hostExe" }
$mainItem = Get-Item -LiteralPath $mainExe
if ($mainItem.VersionInfo.FileVersion -ne $Version) { Fail "主程序版本不是 $Version：$($mainItem.VersionInfo.FileVersion)" }
if ((Get-PeMachine $mainExe) -ne 0x8664) { Fail '主程序不是 x64 PE' }
if ((Get-PeMachine $hostExe) -ne 0x014C) { Fail '插件宿主不是 x86 PE' }
$hostBytes = [IO.File]::ReadAllBytes($hostExe)
$hostAscii = [Text.Encoding]::ASCII.GetString($hostBytes)
if ($hostAscii.IndexOf($Version) -lt 0) { Fail "插件宿主内部版本字符串不是 $Version" }

$releaseStage = Join-Path $build "release_v$Version"
$srcStage = Join-Path $build "src_v$Version"
if (Test-Path -LiteralPath $releaseStage) { Remove-Item -LiteralPath $releaseStage -Recurse -Force }
if (Test-Path -LiteralPath $srcStage) { Remove-Item -LiteralPath $srcStage -Recurse -Force }
New-Item -ItemType Directory -Path (Join-Path $releaseStage 'output') -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $releaseStage 'plugin') -Force | Out-Null

$releaseFiles = @(
    @{ Source = (Join-Path $dist '缓存设置.json'); Target = '缓存设置.json' },
    @{ Source = (Join-Path $dist 'aria2.bconf'); Target = 'aria2.bconf' },
    @{ Source = (Join-Path $dist 'aria2.conf'); Target = 'aria2.conf' },
    @{ Source = (Join-Path $dist 'aria2.session'); Target = 'aria2.session' },
    @{ Source = $aria; Target = 'aria2c.exe' },
    @{ Source = $FFmpegSource; Target = 'ffmpeg.exe' },
    @{ Source = $mainExe; Target = (Split-Path $mainExe -Leaf) },
    @{ Source = $hostExe; Target = 'plugin_host.exe' },
    @{ Source = (Join-Path $dist 'static-module-info.json'); Target = 'static-module-info.json' },
    @{ Source = (Join-Path $dist 'view-info.json'); Target = 'view-info.json' }
)
foreach ($f in $releaseFiles) {
    if (-not (Test-Path -LiteralPath $f.Source)) { Fail "打包源文件缺失：$($f.Source)" }
    Copy-Item -LiteralPath $f.Source -Destination (Join-Path $releaseStage $f.Target) -Force
}

$releaseZip = Join-Path $dist "M3U8_Rewrite_v${Version}_release.zip"
New-ZipFromDirectory $releaseStage $releaseZip @('output','plugin')
$expectedReleaseNames = @(
    '缓存设置.json','aria2.bconf','aria2.conf','aria2.session','aria2c.exe','ffmpeg.exe',
    "M3U8_Rewrite_v$Version.exe",'plugin_host.exe','static-module-info.json','view-info.json','output/','plugin/'
) | Sort-Object
$actualReleaseNames = @(Get-ZipEntries $releaseZip | ForEach-Object { $_.Name }) | Sort-Object
if (($actualReleaseNames -join "`n") -ne ($expectedReleaseNames -join "`n")) {
    Fail "发布包条目不匹配：`n$($actualReleaseNames -join "`n")"
}

# 解压到临时目录，再做一次包内 ffmpeg 独立校验。
$checkDir = Join-Path $build "release_check_v$Version"
if (Test-Path -LiteralPath $checkDir) { Remove-Item -LiteralPath $checkDir -Recurse -Force }
New-Item -ItemType Directory -Path $checkDir | Out-Null
Expand-Archive -LiteralPath $releaseZip -DestinationPath $checkDir -Force
$packedFfmpeg = Join-Path $checkDir 'ffmpeg.exe'
$null = Assert-File $packedFfmpeg $expectedFfmpegLength $expectedFfmpegHash '发布包内 FFmpeg'
Assert-NoEasyLanguage $packedFfmpeg '发布包内 FFmpeg'
$packedVersion = & $packedFfmpeg -version 2>&1
if (($packedVersion -join "`n") -notmatch 'ffmpeg version N-94813') { Fail '发布包内 FFmpeg 版本校验失败' }
$packedMain = Join-Path $checkDir "M3U8_Rewrite_v$Version.exe"
if ((Get-Item -LiteralPath $packedMain).VersionInfo.FileVersion -ne $Version) { Fail '发布包内主程序版本错误' }

# 源码包：只收源码、资源、构建脚本和当前文档，不把 dist/build 产物打进源码包。
New-Item -ItemType Directory -Path $srcStage | Out-Null
$sourceItems = @('src','plugin_host','plugin_sdk','res')
foreach ($dir in $sourceItems) {
    $from = Join-Path $root $dir
    $to = Join-Path $srcStage $dir
    Copy-Item -LiteralPath $from -Destination $to -Recurse -Force
}
$excludeFromSrc = @((Join-Path $srcStage 'res\app_icon_1536.png'))
foreach ($x in $excludeFromSrc) { if (Test-Path -LiteralPath $x) { Remove-Item -LiteralPath $x -Force } }
foreach ($f in @('Makefile','README.md','功能对比清单.md','M3U8 批量下载器 重制版说明.md','CHANGELOG.md')) {
    $p = Join-Path $root $f
    if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination (Join-Path $srcStage $f) -Force }
}
New-Item -ItemType Directory -Path (Join-Path $srcStage 'build') -Force | Out-Null
foreach ($f in @('build.ps1','package.ps1')) {
    Copy-Item -LiteralPath (Join-Path $root "build\$f") -Destination (Join-Path $srcStage "build\$f") -Force
}
Copy-Item -LiteralPath (Join-Path $root 'build\testplugin') -Destination (Join-Path $srcStage 'build\testplugin') -Recurse -Force

# 源码包只保留源码和脚本，去掉编译产物/日志/中间文件。
$dropExtensions = @('.obj','.exe','.dll','.lib','.exp','.i','.log','.pdb','.ilk','.dxy')
Get-ChildItem -LiteralPath $srcStage -Recurse -File | Where-Object { $dropExtensions -contains $_.Extension.ToLowerInvariant() } | Remove-Item -Force

$srcZip = Join-Path $dist "M3U8_Rewrite_v${Version}_src.zip"
New-ZipFromDirectory $srcStage $srcZip

# 写全量校验清单：发布包、主程序、组件和配置都可直接核对。
$sumLines = @()
$sumTargets = @(
    (Join-Path $dist "M3U8_Rewrite_v$Version.exe"),
    $releaseZip,
    $srcZip,
    $FFmpegSource,
    $aria,
    $hostExe
)
foreach ($p in $sumTargets) {
    $sumLines += "$((Get-Sha256 $p))  $(Split-Path $p -Leaf)"
}
foreach ($name in @('缓存设置.json','aria2.bconf','aria2.conf','aria2.session','static-module-info.json','view-info.json')) {
    $p = Join-Path $dist $name
    $sumLines += "$((Get-Sha256 $p))  $name"
}
$sumFile = Join-Path $dist "SHA256SUMS_v$Version.txt"
$sumLines | Set-Content -LiteralPath $sumFile -Encoding utf8NoBOM

# 发布包清单（大小 + 哈希），方便人工核对。
$manifest = @()
$manifest += "M3U8_Rewrite v$Version 发布包文件清单"
$manifest += "生成时间：$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')"
$manifest += ""
$manifest += "条目`t大小`tSHA256"
foreach ($entry in (Get-ZipEntries $releaseZip | Sort-Object Name)) {
    if ($entry.Name.EndsWith('/')) {
        $manifest += "$($entry.Name)`t0`t<目录>"
    } else {
        $p = Join-Path $checkDir $entry.Name
        $manifest += "$($entry.Name)`t$((Get-Item -LiteralPath $p).Length)`t$((Get-Sha256 $p))"
    }
}
$manifest | Set-Content -LiteralPath (Join-Path $dist "发布包清单_v$Version.txt") -Encoding utf8NoBOM

Write-Host "OK version=$Version"
Write-Host "main=$mainExe"
Write-Host "release=$releaseZip"
Write-Host "source=$srcZip"
Write-Host "ffmpeg=$((Get-Sha256 $packedFfmpeg)) ($($ffmpeg.Length) bytes)"
Write-Host "release_sha256=$((Get-Sha256 $releaseZip))"



