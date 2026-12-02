# CEF 运行时落位脚本（cef-realtime-web-panel 任务 1.2）。
#
# 由 CefWebView/CMakeLists.txt 在模块构建后调用（POST_BUILD），也可单独执行：
#   pwsh -NoProfile -ExecutionPolicy Bypass -File CefWebView/stage-cef-runtime.ps1 `
#        -CefRoot out/cef/cef158 -Destination out/build/x64-debug/bin/cef -Configuration Debug
#
# 落位布局（design D5 钉死）：
#   <Destination>/libcef.dll、chrome_elf.dll 等运行库 DLL（**排除** vulkan-1.dll 与 d3dcompiler_47.dll）
#   <Destination>/Resources/...        CEF 分发包的 Resources（含 locales、icudtl.dat、*.pak）
#   <Destination>/locales/...          locale pak（CEF 的 locales_dir_path 指这里）
#   <Destination>/*.pak                CEF 158 的 resource bundle 按模块目录找 pak，根目录放一份
#   <Destination>/icudtl.dat           ICU 数据（模块目录）
#   <Destination>/LICENSE.txt          CEF 许可
#
# 为什么排除那两个 DLL（design D5 / 影响面 002）：CEF 标准包里的 vulkan-1.dll（985,600 字节）与
# d3dcompiler_47.dll（4,753,864 字节）一旦落进 bin/cef，`AddDllDirectory(bin/cef)` 就会把它们加进
# 全进程搜索路径；产品 Vulkan 后端按裸名加载 vulkan-1.dll 时可能装到 CEF 那份，"隔离落位"的承诺
# 与机制相反。排除后验收里两条 Test-Path 必须为否。
#
# 幂等/性能：运行库按 libcef.dll 时间戳 + 配置戳跳过重复复制；资源每次覆盖（量小）。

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
    Fail "CEF 根目录缺少 $runtimeConfiguration\libcef.dll：$runtimeDir（先运行 fetch-cef.ps1）"
}
if (-not (Test-Path (Join-Path $CefRoot 'Resources\locales'))) {
    Fail "CEF 根目录缺少 Resources\locales：$CefRoot"
}
if (-not (Test-Path (Join-Path $CefRoot 'LICENSE.txt'))) {
    Fail "CEF 根目录缺少 LICENSE.txt：$CefRoot"
}

# 落位目标只能是本脚本约定的产品 bin 下的 cef 子目录：脚本会清空目标目录里的运行库副本，
# 路径必须能指认出唯一一个位置（不做通配、不接受仓库根）。
if (-not ($Destination -match '[\\/]bin[\\/]cef$')) {
    Fail "落位目标必须是产品 bin 下的 cef 子目录（…/bin/cef），实际：$Destination"
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null

$excludedDlls = @('vulkan-1.dll', 'd3dcompiler_47.dll')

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
    Write-Host "[落位] 复制 CEF $runtimeConfiguration 运行库 -> $Destination（排除 $($excludedDlls -join ', ')）"
    Get-ChildItem -Path $runtimeDir -File | ForEach-Object {
        if ($excludedDlls -contains $_.Name) {
            Write-Host ("  [跳过] {0}（DLL 劫持风险，design D5）" -f $_.Name)
            return
        }
        Copy-Item -Path $_.FullName -Destination (Join-Path $Destination $_.Name) -Force
    }
    Set-Content -Path $stampPath -Value $runtimeConfiguration -Encoding ASCII
} else {
    Write-Host "[落位] CEF $runtimeConfiguration 运行库已是最新，跳过复制"
}

# 排除项必须真的不在目标里：上一轮配置若把它拷进来过，这里显式删除（不让历史残留蒙混过关）。
foreach ($name in $excludedDlls) {
    $stale = Join-Path $Destination $name
    if (Test-Path $stale) {
        Remove-Item -Force $stale
        Write-Host ("  [删除] 目标里发现历史残留 {0}（DLL 劫持风险）" -f $name)
    }
}

$resourcesDest = Join-Path $Destination 'Resources'
New-Item -ItemType Directory -Force -Path $resourcesDest | Out-Null
Copy-Item -Path (Join-Path $CefRoot 'Resources\*') -Destination $resourcesDest -Recurse -Force

Copy-Item -Path (Join-Path $CefRoot 'LICENSE.txt') -Destination (Join-Path $Destination 'LICENSE.txt') -Force

# CEF 158 的 resource bundle 实际按模块目录（libcef.dll 所在目录）找 *.pak，而不是
# CefSettings.resources_dir_path（spike 实测报错路径是 <cefRoot>/chrome_100_percent.pak）。
$pakFiles = Get-ChildItem -Path (Join-Path $CefRoot 'Resources') -Filter '*.pak' -File
foreach ($pak in $pakFiles) {
    Copy-Item -Path $pak.FullName -Destination (Join-Path $Destination $pak.Name) -Force
}

# locale 同样按模块目录兜底；CefSettings.locales_dir_path 指向 <Destination>/locales。
$localesSource = Join-Path $CefRoot 'Resources\locales'
$localesDest = Join-Path $Destination 'locales'
New-Item -ItemType Directory -Force -Path $localesDest | Out-Null
Copy-Item -Path (Join-Path $localesSource '*') -Destination $localesDest -Recurse -Force

$icuSource = Join-Path $CefRoot 'Resources\icudtl.dat'
if (-not (Test-Path $icuSource)) {
    Fail "CEF 根目录缺少 Resources\icudtl.dat：$CefRoot"
}
Copy-Item -Path $icuSource -Destination (Join-Path $Destination 'icudtl.dat') -Force

$snapshotSource = Join-Path $runtimeDir 'v8_context_snapshot.bin'
if (Test-Path $snapshotSource) {
    Copy-Item -Path $snapshotSource -Destination (Join-Path $Destination 'v8_context_snapshot.bin') -Force
}

# 六项 Test-Path（tasks 1.2 / spec）：libcef.dll、Resources、locales、icudtl.dat、*.pak、LICENSE.txt。
$required = @(
    'libcef.dll',
    'Resources',
    'Resources\locales',
    'locales',
    'icudtl.dat',
    'resources.pak',
    'LICENSE.txt'
)
foreach ($relative in $required) {
    if (-not (Test-Path (Join-Path $Destination $relative))) {
        Fail "落位结果缺少关键路径：$relative（$Destination）"
    }
}

# 两条否定判据（spec: 在其中 Test-Path 全否）。
foreach ($name in $excludedDlls) {
    if (Test-Path (Join-Path $Destination $name)) {
        Fail "落位结果仍含 $name（$Destination）—— DLL 劫持风险未排除"
    }
}

Write-Host "[落位] 完成：$Destination"
Write-Host ("  libcef.dll={0}" -f (Join-Path $Destination 'libcef.dll'))
Write-Host ("  resources={0}" -f $resourcesDest)
Write-Host ("  locales={0}" -f $localesDest)
Write-Host ("  icudtl.dat={0}" -f (Join-Path $Destination 'icudtl.dat'))
Write-Host ("  license={0}" -f (Join-Path $Destination 'LICENSE.txt'))
Write-Host ("  排除确认：vulkan-1.dll={0} d3dcompiler_47.dll={1}" -f `
    (Test-Path (Join-Path $Destination 'vulkan-1.dll')), `
    (Test-Path (Join-Path $Destination 'd3dcompiler_47.dll')))
exit 0
