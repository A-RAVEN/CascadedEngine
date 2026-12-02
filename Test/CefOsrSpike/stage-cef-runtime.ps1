# CEF 运行时落位脚本（cef-accelerated-osr-spike 任务 1.1/6.3）。
#
# 由 Test/CefOsrSpike/CMakeLists.txt 在探针构建后调用（POST_BUILD），也可单独执行：
#   pwsh -NoProfile -ExecutionPolicy Bypass -File Test/CefOsrSpike/stage-cef-runtime.ps1 `
#        -CefRoot out/cef/cef158 -Destination out/cef-spike -Configuration Debug
#
# 落位布局（与产品 bin 隔离；这是 design D1 钉死的）：
#   out/cef-spike/libcef.dll、chrome_elf.dll、*.dll、LICENSE.txt
#   out/cef-spike/Resources/...                 （CEF 的 pak / locales）
#   out/cef-spike/icudtl.dat、bin/icudtl.dat    （ICU 数据；libcef 模块目录与 exe 目录各一份）
#   out/cef-spike/bin/CefOsrSpike.exe          （探针 exe；放在子目录，见下）
#   out/cef-spike/bin/v8_context_snapshot.bin   （CEF 的 V8 snapshot；子进程按 exe 目录找）
#   out/cef-spike/resources/test-page.html 等   （探针自带页面。注意 Windows 大小写不敏感，
#                                                它与 CEF 的 Resources 实际是同一目录；这是当前
#                                                落位的已知取舍，不影响探针按 PagePath 读取）
#
# 为什么探针 exe 放 bin/ 子目录：CEF 分发包里的 vulkan-1.dll/d3dcompiler_47.dll 若与 exe 同目录，
# Windows 加载器会先搜 exe 目录，把探针自己静态导入的 vulkan-1.dll 劫持成 CEF 自带的那份（design D1
# 明确禁止这种测法）。exe 在子目录时，静态导入先解析到 system32，libcef.dll 由探针用 delay-load +
# AddDllDirectory 从父目录加载；探针启动时会把两个模块的真实路径写进读数。

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$CefRoot,
    [Parameter(Mandatory = $true)][string]$Destination,
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'

function Fail([string]$Message) {
    Write-Host ("[错误] " + $Message) -ForegroundColor Red
    exit 1
}

$CefRoot = [System.IO.Path]::GetFullPath($CefRoot)
$Destination = [System.IO.Path]::GetFullPath($Destination)

# Debug 构建链接 CEF 分发包的 Debug\libcef.lib，运行时也必须用同一份 Debug\libcef.dll；
# 其它配置（含 RelWithDebInfo）用 Release。混用 Debug/Release 的 CEF 运行库会失败。
$runtimeConfiguration = if ($Configuration -eq 'Debug') { 'Debug' } else { 'Release' }
$runtimeDir = Join-Path $CefRoot $runtimeConfiguration

if (-not (Test-Path (Join-Path $runtimeDir 'libcef.dll'))) {
    Fail "CEF 根目录缺少 $runtimeConfiguration\libcef.dll：$runtimeDir（先运行 fetch-cef.ps1；标准包应同时含 Debug 与 Release）"
}
if (-not (Test-Path (Join-Path $CefRoot 'Resources\locales'))) {
    Fail "CEF 根目录缺少 Resources\locales：$CefRoot"
}
if (-not (Test-Path (Join-Path $CefRoot 'LICENSE.txt'))) {
    Fail "CEF 根目录缺少 LICENSE.txt：$CefRoot"
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $Destination 'bin') | Out-Null

$sourceLibcef = Join-Path $runtimeDir 'libcef.dll'
$destLibcef = Join-Path $Destination 'libcef.dll'
$stampPath = Join-Path $Destination '.cef-runtime-config'
$needRuntimeCopy = $true
if (Test-Path $destLibcef) {
    $sourceTime = (Get-Item $sourceLibcef).LastWriteTimeUtc
    $destTime = (Get-Item $destLibcef).LastWriteTimeUtc
    $previousConfig = ''
    if (Test-Path $stampPath) {
        $previousConfig = (Get-Content -Raw -Path $stampPath).Trim()
    }
    if ($destTime -ge $sourceTime -and $previousConfig -eq $runtimeConfiguration) {
        $needRuntimeCopy = $false
    }
}

if ($needRuntimeCopy) {
    Write-Host "[落位] 复制 CEF $runtimeConfiguration 运行库 -> $Destination"
    Get-ChildItem -Path $runtimeDir -File | ForEach-Object {
        Copy-Item -Path $_.FullName -Destination (Join-Path $Destination $_.Name) -Force
    }
    Set-Content -Path $stampPath -Value $runtimeConfiguration -Encoding ASCII
} else {
    Write-Host "[落位] CEF $runtimeConfiguration 运行库已是最新，跳过复制"
}

$resourcesDest = Join-Path $Destination 'Resources'
New-Item -ItemType Directory -Force -Path $resourcesDest | Out-Null
Write-Host "[落位] 复制 Resources -> $resourcesDest"
Copy-Item -Path (Join-Path $CefRoot 'Resources\*') -Destination $resourcesDest -Recurse -Force

Copy-Item -Path (Join-Path $CefRoot 'LICENSE.txt') -Destination (Join-Path $Destination 'LICENSE.txt') -Force

# CEF 158 的 resource bundle 实际按模块目录（libcef.dll 所在目录）找 *.pak，而不是
# CefSettings.resources_dir_path（实测报错路径是 out/cef-spike/chrome_100_percent.pak）。
# 根目录和 bin 各放一份：根对应 libcef.dll，bin 对应 CEF 子进程的 exe 目录。
$pakFiles = Get-ChildItem -Path (Join-Path $CefRoot 'Resources') -Filter '*.pak' -File
foreach ($pak in $pakFiles) {
    Copy-Item -Path $pak.FullName -Destination (Join-Path $Destination $pak.Name) -Force
    Copy-Item -Path $pak.FullName -Destination (Join-Path $Destination ('bin\' + $pak.Name)) -Force
}

# locale 同样按模块/进程目录兜底；CEF 的 locales_dir_path 指向根 locales。
$localesSource = Join-Path $CefRoot 'Resources\locales'
$localesDest = Join-Path $Destination 'locales'
$localesBinDest = Join-Path $Destination 'bin\locales'
New-Item -ItemType Directory -Force -Path $localesDest | Out-Null
New-Item -ItemType Directory -Force -Path $localesBinDest | Out-Null
Copy-Item -Path (Join-Path $localesSource '*') -Destination $localesDest -Recurse -Force
Copy-Item -Path (Join-Path $localesSource '*') -Destination $localesBinDest -Recurse -Force

# CefSettings.resources_dir_path 的文档只承诺 *.pak 在该目录；ICU 的 icudtl.dat 走模块目录/进程目录。
# 探针的 libcef.dll 在 $Destination，exe 在 $Destination\bin（CEF 子进程也按 exe 目录启动），
# 因此两处都放一份；分发包的 Resources 里还有一份（Resources 复制已带过去）。
$icuSource = Join-Path $CefRoot 'Resources\icudtl.dat'
if (-not (Test-Path $icuSource)) {
    Fail "CEF 根目录缺少 Resources\icudtl.dat：$CefRoot"
}
Copy-Item -Path $icuSource -Destination (Join-Path $Destination 'icudtl.dat') -Force
Copy-Item -Path $icuSource -Destination (Join-Path $Destination 'bin\icudtl.dat') -Force

# CEF 的 V8 snapshot 文件名是 v8_context_snapshot.bin（不是 snapshot_blob.bin）；分发包里没有后者。
# 运行库复制已把它放到 $Destination，子进程按 exe 目录找，所以 bin 下再放一份。
$snapshotSource = Join-Path $runtimeDir 'v8_context_snapshot.bin'
if (Test-Path $snapshotSource) {
    Copy-Item -Path $snapshotSource -Destination (Join-Path $Destination 'bin\v8_context_snapshot.bin') -Force
}

$probeResources = Join-Path $PSScriptRoot 'resources'
if (Test-Path $probeResources) {
    $probeResourcesDest = Join-Path $Destination 'resources'
    New-Item -ItemType Directory -Force -Path $probeResourcesDest | Out-Null
    Write-Host "[落位] 复制探针页面 -> $probeResourcesDest"
    Copy-Item -Path (Join-Path $probeResources '*') -Destination $probeResourcesDest -Recurse -Force
}

$required = @(
    'libcef.dll',
    'Resources\locales',
    'Resources\resources.pak',
    'Resources\icudtl.dat',
    'chrome_100_percent.pak',
    'chrome_200_percent.pak',
    'resources.pak',
    'bin\chrome_100_percent.pak',
    'bin\chrome_200_percent.pak',
    'bin\resources.pak',
    'locales\zh-CN.pak',
    'bin\locales\zh-CN.pak',
    'icudtl.dat',
    'bin\icudtl.dat',
    'bin\v8_context_snapshot.bin',
    'LICENSE.txt',
    'bin'
)
foreach ($relative in $required) {
    if (-not (Test-Path (Join-Path $Destination $relative))) {
        Fail "落位结果缺少关键路径：$relative（$Destination）"
    }
}

Write-Host "[落位] 完成：$Destination"
Write-Host ("  libcef.dll={0}" -f (Join-Path $Destination 'libcef.dll'))
Write-Host ("  icudtl.dat={0}" -f (Join-Path $Destination 'icudtl.dat'))
Write-Host ("  bin\icudtl.dat={0}" -f (Join-Path $Destination 'bin\icudtl.dat'))
Write-Host ("  locales={0}" -f (Join-Path $Destination 'Resources\locales'))
Write-Host ("  license={0}" -f (Join-Path $Destination 'LICENSE.txt'))
exit 0
