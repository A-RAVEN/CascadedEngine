# dock-drop-retarget 3.2 交互验收脚本（主循环用）
# ⚠ 不维护（editor-unity-layout，2026-12-05）：默认布局改 Unity 风格后资产浏览器与 Console 同节点页签、
# 两窗矩形重合，本脚本按 `asset.x+40` 猜页签坐标会点错；后续交互验收按节点读数 + 页签条几何定位，
# 不再修本脚本。下方原文保持归档时状态。
# 判据对应 tasks 3.2：①停稳合并（并入帧 ≤ 松手帧 R+2）②输入隔离 ③甩入边界（不交付不崩、再拖成功）
param(
    [string]$Readings = "E:\Projects\CascadedEngine\test_output\TestEditorImGuiShell_editor.txt",
    [Parameter(Mandatory=$true)][string]$Phase   # merge | inputgate | flick
)
$ErrorActionPreference = "Stop"
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class NI {
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X; public int Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, IntPtr e);
    public const uint LEFTDOWN = 0x0002, LEFTUP = 0x0004, WHEEL = 0x0800;
}
"@
[void][NI]::SetProcessDpiAwarenessContext([IntPtr](-4))

function Read-Key([string]$key) {
    $lines = Get-Content $Readings -Tail 4000 -ErrorAction SilentlyContinue
    for ($i = $lines.Count - 1; $i -ge 0; $i--) {
        if ($lines[$i].StartsWith($key + "=")) { return $lines[$i].Substring($key.Length + 1) }
    }
    return $null
}
function Frame-Now() { $v = Read-Key 'shell_frame'; if (-not $v) { $v = Read-Key 'cef_pump_ticks' }; return [int]$v }
function Assert-OurWindow([int]$x, [int]$y) {
    $p = New-Object NI+POINT; $p.X = $x; $p.Y = $y
    $h = [NI]::WindowFromPoint($p); $pid2 = 0
    [void][NI]::GetWindowThreadProcessId($h, [ref]$pid2)
    $ours = Get-Process GPUBackendTester -ErrorAction SilentlyContinue | Where-Object MainWindowHandle -ne 0 | Select-Object -First 1
    if (-not $ours -or $pid2 -ne $ours.Id) { throw "point ($x,$y) not on our window (pid=$pid2)" }
}
function Move-Path([int]$x1, [int]$y1, [int]$x2, [int]$y2, [int]$steps) {
    for ($i = 1; $i -le $steps; $i++) {
        [NI]::SetCursorPos($x1 + [int](($x2 - $x1) * $i / $steps), $y1 + [int](($y2 - $y1) * $i / $steps)) | Out-Null
        Start-Sleep -Milliseconds 40
    }
}
function Get-Rect([string]$key) {
    $v = Read-Key $key; if (-not $v) { throw "$key missing" }
    $p = $v.Split(','); return @([int]$p[0], [int]$p[1], [int]$p[2], [int]$p[3])
}

$asset = Get-Rect 'shell_winrect_asset'
$console = Get-Rect 'shell_winrect_console'
$tabX = $asset[0] + 40; $tabY = $asset[1] + 12
$consoleCX = $console[0] + [int]($console[2] / 2); $consoleCY = $console[1] + [int]($console[3] / 2)
$viaX = $asset[0] + $asset[2] + 200; $viaY = $asset[1]
Write-Output ("asset=({0},{1} {2}x{3}) console=({4},{5} {6}x{7})" -f $asset[0],$asset[1],$asset[2],$asset[3],$console[0],$console[1],$console[2],$console[3])

function Drag-Out-Then([string]$destRectKey, [int]$dwellMs) {
    # 拖出后目标节点几何会变（资产节点塌掉、Console 扩宽、中心右移）——必须拖出后重读矩形再算落点
    Assert-OurWindow $tabX $tabY
    [NI]::SetCursorPos($tabX, $tabY) | Out-Null; Start-Sleep -Milliseconds 300
    [NI]::mouse_event([NI]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 300
    Move-Path $tabX $tabY $viaX $viaY 10          # 拖出主窗（平台视口）
    Start-Sleep -Milliseconds 500                 # 等布局收敛
    $r = Get-Rect $destRectKey                    # 重读目标节点矩形（拖出后的新几何）
    $destX = $r[0] + [int]($r[2] / 2); $destY = $r[1] + [int]($r[3] / 2)
    Write-Output ("fresh target rect=({0},{1} {2}x{3}) center=({4},{5})" -f $r[0],$r[1],$r[2],$r[3],$destX,$destY)
    Move-Path $viaX $viaY $destX $destY 10        # 拖到新中心
    if ($dwellMs -gt 0) { Start-Sleep -Milliseconds $dwellMs }   # 停稳（拖放目标连续 ≥2 帧）
    $script:releaseFrame = Frame-Now
    [NI]::mouse_event([NI]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)
}

switch ($Phase) {
    "merge" {
        Drag-Out-Then 'shell_winrect_console' 400
        $t0 = Get-Date; $merged = $false
        while (((Get-Date) - $t0).TotalSeconds -lt 10) {
            $na = Read-Key 'shell_dock_node_asset'; $nc = Read-Key 'shell_dock_node_console'
            if ($na -and $nc -and $na -ne '-' -and $na -eq $nc) { $merged = $true; break }
            Start-Sleep -Milliseconds 100
        }
        $mergeFrame = Frame-Now
        Write-Output ("release_frame=" + $script:releaseFrame + " merge_seen_frame=" + $mergeFrame + " (bound: merge <= R+2, 读数轮询 100ms)")
        Write-Output ("merged=" + $merged + " node_asset=" + (Read-Key 'shell_dock_node_asset') + " node_console=" + (Read-Key 'shell_dock_node_console'))
        Write-Output ("viewports=" + (Read-Key 'shell_platform_viewports') + " tab_visible=" + (Read-Key 'cef_tab_visible'))
        if (-not $merged) { throw "merge not observed within 10s" }
    }
    "inputgate" {
        # 点最左侧页签（Console），资产页签转不可见；再点节点区域，转发计数必须不涨
        Assert-OurWindow ($console[0] + 20) ($console[1] + 12)
        [NI]::SetCursorPos($console[0] + 20, $console[1] + 12) | Out-Null; Start-Sleep -Milliseconds 200
        [NI]::mouse_event([NI]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 100
        [NI]::mouse_event([NI]::LEFTUP, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 800
        $vis = Read-Key 'cef_tab_visible'
        $inj0 = [int](Read-Key 'cef_forward_inject'); $pump0 = [int](Read-Key 'cef_pump_ticks')
        Assert-OurWindow $consoleCX $consoleCY
        [NI]::SetCursorPos($consoleCX, $consoleCY) | Out-Null; Start-Sleep -Milliseconds 200
        [NI]::mouse_event([NI]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 100
        [NI]::mouse_event([NI]::LEFTUP, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Seconds 2
        $inj1 = [int](Read-Key 'cef_forward_inject'); $pump1 = [int](Read-Key 'cef_pump_ticks')
        Write-Output ("tab_visible=" + $vis + " inject " + $inj0 + "->" + $inj1 + " pump " + $pump0 + "->" + $pump1)
        if ($vis -ne '0') { throw "asset tab still visible after clicking Console tab" }
        if ($inj1 -ne $inj0) { throw "input leaked to invisible CEF panel" }
        if ($pump1 -le $pump0) { throw "pump stalled while invisible" }
    }
    "flick" {
        # 快速甩入即松手（不停稳）：预期不交付（窗口浮着、不崩、无兜底日志），随后再拖一次成功
        Assert-OurWindow $tabX $tabY
        [NI]::SetCursorPos($tabX, $tabY) | Out-Null; Start-Sleep -Milliseconds 300
        [NI]::mouse_event([NI]::LEFTDOWN, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 200
        Move-Path $tabX $tabY $viaX $viaY 6
        Start-Sleep -Milliseconds 500
        $fr = Get-Rect 'shell_winrect_console'          # 拖出后重读（同 merge 的几何教训）
        $fx = $fr[0] + [int]($fr[2] / 2); $fy = $fr[1] + [int]($fr[3] / 2)
        [NI]::SetCursorPos($fx, $fy) | Out-Null          # 瞬移进目标中心
        [NI]::mouse_event([NI]::LEFTUP, 0, 0, 0, [IntPtr]::Zero)  # 立即松手（同帧，accept 不满两帧）
        Start-Sleep -Seconds 2
        $na = Read-Key 'shell_dock_node_asset'; $nc = Read-Key 'shell_dock_node_console'
        $alive = [bool](Get-Process GPUBackendTester -ErrorAction SilentlyContinue | Where-Object MainWindowHandle -ne 0)
        Write-Output ("after-flick: node_asset=" + $na + " node_console=" + $nc + " alive=" + $alive + "（期望：不等或 - = 未并入；alive=True）")
    }
    default { throw "unknown phase $Phase" }
}
