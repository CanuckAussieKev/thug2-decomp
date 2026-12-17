param([Parameter(Mandatory = $true)][string]$Game, [int]$Runs = 3, [switch]$Cold, [string]$ShotDir = '',
      [double]$ShotEvery = 1.0, [int]$Seconds = 60, [string]$Label = 'run', [string]$LogDir = '')
# NOT ORIGINAL - (round FASTBOOT) how long the game takes from launch to the shop's first frame and to the main menu:
# each run starts thug2-decomp.exe in a workspace (under its lock, the automation channel on), waits for the main
# menu (the status file's "ready"), quits it through the channel and prints the start-up's timeline from the log
# (platform/startup_timeline.h: "start-up: <s> s - <what>"), one line a mark.
#   -Cold: the game's own Vulkan caches (pipelines, keys, shaders) deleted before the first run - a renderer
#          update's first launch. (The OS file cache and the driver's own shader cache are not touched.)
#   -ShotDir: a picture of the window (PrintWindow, half size) every -ShotEvery seconds from launch, named by the
#          time since launch (t01.00.png) - the window only, never the screen. While the start-up's animation is up
#          (platform/boot_splash.h: a window of its own over the game's) it is the picture, named ...-anim.
#   -LogDir: each run's thug2-decomp.log kept there as <label>-<run>.log.
#   tools/game/boot_time.ps1 -Game C:\Games\THUG2-3 [-Runs 3] [-Cold] [-ShotDir out\shots\boot]
. (Join-Path $PSScriptRoot 'game_exe.ps1')
. (Join-Path $PSScriptRoot 'automation.ps1')
$Game = Resolve-GameFolder $Game
if (-not (Test-Workspace $Game)) { "boot_time.ps1 is for the workspaces only - $Game left alone"; exit 2 }
if (-not (Test-AutomationOn $Game)) { "the automation channel is off in $Game ([features] automation=1)"; exit 4 }
$exe = Join-Path $Game 'thug2-decomp.exe'
$log = Join-Path $Game 'thug2-decomp.log'
Add-Type -AssemblyName System.Drawing
if (-not ('BootShot' -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class BootShot {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string name, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint process);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    public static IntPtr Animation(uint process) {
        IntPtr at = IntPtr.Zero;
        while ((at = FindWindowExW(IntPtr.Zero, at, "thug2-decomp start-up", null)) != IntPtr.Zero) {
            uint of; GetWindowThreadProcessId(at, out of);
            if (of == process && IsWindowVisible(at)) return at;
        }
        return IntPtr.Zero;
    }
}
"@
}
function Save-Shot($process, [string]$path) {
    $process.Refresh()
    $h = [BootShot]::Animation([uint32]$process.Id)
    if ($h -ne [IntPtr]::Zero) { $path = $path -replace '\.png$', '-anim.png' } else { $h = $process.MainWindowHandle }
    if ($h -eq [IntPtr]::Zero) { return $false }
    $r = New-Object BootShot+RECT
    [BootShot]::GetClientRect($h, [ref]$r) | Out-Null
    $w = $r.Right - $r.Left; $ht = $r.Bottom - $r.Top
    if ($w -le 0 -or $ht -le 0) { return $false }
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [BootShot]::PrintWindow($h, $hdc, 3) | Out-Null
    $g.ReleaseHdc($hdc); $g.Dispose()
    $half = New-Object System.Drawing.Bitmap $bmp, ([int]($w / 2)), ([int]($ht / 2))
    $half.Save($path); $half.Dispose(); $bmp.Dispose()
    return $true
}
if ($Cold) {
    Get-ChildItem $Game -Filter 'thug2-decomp-vulkan-*' | ForEach-Object { Remove-Item $_.FullName -Force; "deleted $($_.Name)" }
}
if ($ShotDir) { New-Item -ItemType Directory -Force $ShotDir | Out-Null }
foreach ($run in 1..$Runs) {
    Clear-AutomationFiles $Game
    Add-GameCommands $Game @('waitfor ready', 'quit') | Out-Null
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $exe -WorkingDirectory $Game -PassThru
    $nextShot = 0.0
    $ready = $null
    while (-not $p.HasExited -and $watch.Elapsed.TotalSeconds -lt $Seconds) {
        $t = $watch.Elapsed.TotalSeconds
        # (before the animation is up the game's window is a busy thread's: PrintWindow would wait for it)
        $early = $t -lt 0.8 -and [BootShot]::Animation([uint32]$p.Id) -eq [IntPtr]::Zero
        if ($ShotDir -and $t -ge $nextShot -and -not $early) {
            $name = Join-Path $ShotDir ("{0}-{1}-t{2:00.00}.png" -f $Label, $run, $t)
            if (Save-Shot $p $name) { $nextShot += $ShotEvery } elseif ($t -ge $nextShot + $ShotEvery) { $nextShot += $ShotEvery }
        }
        if (-not $ready) {
            $s = Read-GameStatus $Game
            if ($s -and $s.ready) { $ready = $t }
        }
        Start-Sleep -Milliseconds $(if ($ShotDir -and $ShotEvery -lt 0.2) { 5 } else { 40 })
    }
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; "run $run`: not done in $Seconds s - killed" }
    $p.WaitForExit()
    Start-Sleep -Milliseconds 300
    if ($LogDir) { New-Item -ItemType Directory -Force $LogDir | Out-Null; Copy-Item $log (Join-Path $LogDir "$Label-$run.log") }
    "== $Label run $run (exit $($p.ExitCode); ready seen at $([math]::Round([double]$ready, 2)) s by the poll)"
    Select-String -Path $log -Pattern '^start-up: |loading screen: covered frame|loading screen: the level shown|first view:' |
        ForEach-Object { $_.Line }
}
