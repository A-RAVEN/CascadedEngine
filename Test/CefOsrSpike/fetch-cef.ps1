# CEF 158.0.6 Windows x64 标准分发包下载与解包脚本（cef-accelerated-osr-spike 任务 1.1）。
#
# 为什么锁「标准包」而不是 172 MB 的 minimal 包：探针要用官方分发包里的 libcef_dll_wrapper 源码
# 现场编静态库（硬性规矩 7），minimal 包不带 wrapper 源码。标准包实测 370,677,054 字节，
# sha1 取自 cef-builds.spotifycdn.com/index.json 里 158.0.6 的 standard 条目（索引本身带 sha1）。
#
# 用法（由主循环执行）：
#   pwsh -NoProfile -ExecutionPolicy Bypass -File Test/CefOsrSpike/fetch-cef.ps1
#
# 产物：
#   out/cef/cef158/           解出来的 CEF 分发包根目录（gitignore）
#   out/cef/cef158/Release/   运行库（libcef.dll 等）
#   out/cef/cef158/Resources/ 资源与 locales
#   out/cef/cef158/LICENSE.txt
#
# 幂等：out/cef/cef158 已存在且关键文件齐全时直接成功退出，不重复下载。

[CmdletBinding()]
param(
    [switch]$KeepArchive
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function Write-Step([string]$Message) {
    Write-Host ("[{0:HH:mm:ss}] {1}" -f (Get-Date), $Message)
}

function Fail([string]$Message) {
    Write-Host ("[错误] " + $Message) -ForegroundColor Red
    exit 1
}

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$cefRoot = Join-Path $repoRoot 'out\cef'
$targetDir = Join-Path $cefRoot 'cef158'

# 写死的版本与索引读数（cef-builds.spotifycdn.com/index.json，2026-12-01 实测）。
$version = '158.0.6'
$archiveName = 'cef_binary_158.0.6+g23f1736+chromium-158.0.8127.89_windows64.tar.bz2'
$expectedSha1 = 'd26c98395260cec5748237018f141dbf79502b5c'
$expectedSize = 370677054
$downloadUrl = "https://cef-builds.spotifycdn.com/$archiveName"

Write-Step "CEF 下载脚本启动：版本 $version，标准包 $expectedSize 字节"
Write-Step "仓库根：$repoRoot"
Write-Step "解包目标：$targetDir"

if (Test-Path (Join-Path $targetDir 'include\cef_browser.h')) {
    if (-not (Test-Path (Join-Path $targetDir 'libcef_dll\CMakeLists.txt'))) {
        Fail "已有 $targetDir，但缺少 libcef_dll\CMakeLists.txt（不是标准分发包）。请删掉该目录后重跑。"
    }
    Write-Step "已存在完整的 out/cef/cef158，跳过下载。"
    Write-Host 'CEF 下载与解包：OK（复用已有目录）'
    exit 0
}

New-Item -ItemType Directory -Force -Path $cefRoot | Out-Null
$archivePath = Join-Path $cefRoot $archiveName

$curl = Get-Command curl.exe -ErrorAction SilentlyContinue
if ($null -eq $curl) {
    Fail '找不到 curl.exe（Windows 10 1803+ 自带）。无法断点续传下载。'
}
$tar = Get-Command tar.exe -ErrorAction SilentlyContinue
if ($null -eq $tar) {
    Fail '找不到 tar.exe（Windows 10 1803+ 自带）。无法解 .tar.bz2。'
}

# 大小不对（半截包/旧包）时先清掉；大小正好时优先复用。
if (Test-Path $archivePath) {
    $existingSize = (Get-Item $archivePath).Length
    if ($existingSize -eq $expectedSize) {
        Write-Step "已有完整大小（$existingSize 字节）的压缩包，跳过下载，直接校验 sha1。"
    } elseif ($existingSize -gt $expectedSize) {
        Write-Step "压缩包比期望大（$existingSize > $expectedSize），删除重下。"
        Remove-Item -Force $archivePath
    } else {
        Write-Step "发现半截包（$existingSize / $expectedSize 字节），尝试 curl -C - 续传。"
    }
}

if (-not (Test-Path $archivePath) -or (Get-Item $archivePath).Length -ne $expectedSize) {
    Write-Step "开始下载：$downloadUrl"
    # -sS：静默进度条（进度写 stderr 会被 PS5.1 在 $ErrorActionPreference='Stop' 下当成 NativeCommandError），
    # 但保留真正的 curl 错误。原生命令的 stderr 与“失败”是两件事，所以调用期间临时把 EAP 改成 Continue，
    # 由 $LASTEXITCODE 判失败。
    $previousEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    # -C -：断点续传；-L：跟随重定向；--retry：网络抖动重试；--fail：HTTP 4xx/5xx 直接失败。
    & $curl.Source -sS -L --fail --retry 5 --retry-delay 2 -C - -o $archivePath $downloadUrl
    $curlExitCode = $LASTEXITCODE
    $ErrorActionPreference = $previousEap
    if ($curlExitCode -ne 0) {
        Fail "curl 下载失败，退出码 $curlExitCode。压缩包保留在 $archivePath 以便重跑续传。"
    }
}

$actualSize = (Get-Item $archivePath).Length
if ($actualSize -ne $expectedSize) {
    Fail "下载后大小不符：实际 $actualSize，期望 $expectedSize。压缩包保留在 $archivePath。"
}
Write-Step "下载完成，大小 $actualSize 字节。校验 sha1……"
$actualSha1 = (Get-FileHash -Algorithm SHA1 -Path $archivePath).Hash.ToLowerInvariant()
if ($actualSha1 -ne $expectedSha1) {
    Fail "sha1 校验失败：实际 $actualSha1，期望 $expectedSha1。压缩包保留在 $archivePath，未解包。"
}
Write-Step "sha1 校验通过：$actualSha1"

# 解包到 out/cef；标准包会解出一个 cef_binary_158.0.6+..._windows64 顶层目录。
$extractParent = Join-Path $cefRoot 'extract-tmp'
if (Test-Path $extractParent) {
    Remove-Item -Recurse -Force $extractParent
}
New-Item -ItemType Directory -Force -Path $extractParent | Out-Null
Write-Step "解包到临时目录：$extractParent"
$previousEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $tar.Source -xjf $archivePath -C $extractParent
$tarExitCode = $LASTEXITCODE
$ErrorActionPreference = $previousEap
if ($tarExitCode -ne 0) {
    Fail "tar 解包失败，退出码 $tarExitCode。临时目录保留：$extractParent"
}

$extractedDirs = @(Get-ChildItem -Path $extractParent -Directory |
    Where-Object { $_.Name -like 'cef_binary_158.0.6*_windows64' })
if ($extractedDirs.Count -ne 1) {
    Fail "解包后顶层目录数量不符（找到 $($extractedDirs.Count) 个 cef_binary_158.0.6*_windows64）。临时目录保留：$extractParent"
}
$extracted = $extractedDirs[0].FullName

$required = @(
    'include\cef_browser.h',
    'include\cef_render_handler.h',
    'libcef_dll\CMakeLists.txt',
    'cmake\FindCEF.cmake',
    'Release\libcef.dll',
    'Resources\locales',
    'LICENSE.txt'
)
foreach ($relative in $required) {
    if (-not (Test-Path (Join-Path $extracted $relative))) {
        Fail "解包结果缺少关键文件：$relative（$extracted）"
    }
}

if (Test-Path $targetDir) {
    # 只删自己刚解出来的同名目标；路径由脚本拼出且已核对是 out/cef/cef158。
    Remove-Item -Recurse -Force $targetDir
}
Move-Item -Path $extracted -Destination $targetDir
Remove-Item -Recurse -Force $extractParent

if (-not $KeepArchive) {
    Remove-Item -Force $archivePath
    Write-Step "已删除压缩包以省磁盘（要保留压缩包用 -KeepArchive）。"
}

Write-Step "解包完成：$targetDir"
Write-Host 'CEF 下载与解包：OK'
Write-Host ("  cef_root={0}" -f $targetDir)
Write-Host ("  version={0}" -f $version)
Write-Host ("  sha1={0}" -f $expectedSha1)
exit 0
