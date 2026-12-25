param([int]$Seconds = 40, [string]$Shot = 'shot', [string]$Keys = '', [string]$Game = 'C:\Games\THUG2',
      [string]$ShotDir = '', [string]$Level = '', [string[]]$Commands = @(),
      [switch]$WaitReady, [string]$Run = '', [int]$HangSeconds = 45, [string]$Renderer = '',
      [ValidateSet('', 'x86', 'x64')][string]$Arch = '', [string[]]$Extra = @(), [switch]$NoLightFiles)
# A game in trouble (game_health.ps1: it crashed - exit code not 0 -, Windows Error Reporting runs for it, it shows a
# dialog, or its window hasn't responded for -HangSeconds) is noticed while waiting, closed (WM_CLOSE, then killed),
# and reported with the end of its log - also appended to <folder>\thug2-decomp-crashes.txt. Exit code 5 then.
# The levels' light files (data\lights - lights_draft.ts install puts them in <folder>\thug2-decomp-lights\): a game folder
# that lacks one - with -Level, that level's - is not started (exit 2): such a level is lit by the sun and the sky alone, and
# game_lock.ps1's release takes the folder away again when it wasn't there at the acquire. -NoLightFiles starts it anyway
# (making drafts, a test of the unlit path). After the run the log is read: a level that had none is named.
# -Level <name>: the game started with -level <name> - straight into free skate there (src/game/front_end/start_level.h).
# -Arch x86|x64: the folder's thug2-decomp.exe must be a 32-bit / 64-bit build, else nothing is started (exit 2) -
#                       deploy_build.ps1 -Arch puts one there. Without it either runs; a 64-bit one says so.
# -Renderer d3d9|vulkan: [Graphics] renderer= written in a workspace's ini first (Vulkan is the default renderer: a
#                       Direct3D 9 test run says -Renderer d3d9). Never in the main install.
# Commands (the test-automation channel, src/devtools/automation.h - [features] automation=1, set in the workspaces):
#   -Commands "waitfor ready","choose menu_singlesess",...: written to <folder>\thug2-decomp-commands.txt before the
#                       game starts; the run waits until the game has done them (its status file) - -Seconds is then
#                       the most it waits - and the picture is taken right after. No fixed waits, no posted keys.
#   -WaitReady: wait until the main menu is up (the status file's "ready") instead of -Seconds (then the most).
#   -Run <script>: the game started with -run <script> (run once the main menu is up).
#   -Extra <args>: more command-line arguments for the game (e.g. -script-check <folder>: src/script_qb/script_check.h).
#   game_cmd.ps1 sends more commands to a game that runs. -Keys still works (after the commands).
# Starts the game (thug2-decomp.exe, the game built from the decomp's source) in the -Game folder (C:\Games\THUG2, or a workspace copy C:\Games\THUG2-1, -2...), waits, takes a
# picture of its window (half size), optionally sends keys, then closes that game (only the one it started).
# Workspace folders (anything but the main install, C:\Games\THUG2\Game) never take the foreground: keys are posted to the window
# (KEYS_POST) and pictures taken with PrintWindow (window_shot.ps1), so several can run while the user uses the PC.
$dir = $PSScriptRoot
# (pictures: -ShotDir, else %TEMP%\thug2-shots - never into the repo)
if (-not $ShotDir) { $ShotDir = Join-Path $env:TEMP 'thug2-shots' }
New-Item -ItemType Directory -Force $ShotDir | Out-Null
. (Join-Path $dir 'game_exe.ps1')
. (Join-Path $dir 'automation.ps1')
. (Join-Path $dir 'game_health.ps1')
$Game = Resolve-GameFolder $Game
if (-not (Find-GameExe $Game)) { "NO GAME IN $Game (no $($GameExeNames -join ' or ') in it or in its Game folder)"; exit 2 }
$exe = Find-LaunchExe $Game
if (-not $exe) { "NO $LaunchExeName IN $Game (build it and copy it in with its DLLs: the decomp's README, 'Running')"; exit 2 }
$exeArch = Get-PeArch $exe
if ($Arch -and $exeArch -ne $Arch) { "$exe is $(if ($exeArch) { $exeArch } else { 'not a PE file' }), not $Arch (deploy_build.ps1 -Game $Game -Arch $Arch, under the lock) - not started"; exit 2 }
if ($exeArch -eq 'x64') { "starting the 64-bit build: $exe" }
$workspace = $Game -notin @('C:\Games\THUG2', 'C:\Games\THUG2\Game')
$lightData = Join-Path $dir '..\..\data\lights'
if (-not $NoLightFiles -and (Test-Path -LiteralPath $lightData)) {
    $lightArgs = @((Join-Path $dir 'lights_check.ts'), 'before', '--game', $Game, '--from', $lightData)
    if ($Level) { $lightArgs += @('--level', $Level) }
    $said = & node @lightArgs
    if ($LASTEXITCODE -eq 1) { "$said - not started (-NoLightFiles starts it without)"; exit 2 }
}
function Get-GamesHere { Get-GameProcesses | Where-Object { $_.Path -and (Split-Path $_.Path -Parent) -eq $Game } }
# Never close a game that's already running: the user may be playing. Refuse instead.
if (Get-GamesHere) { "THUG2 IS ALREADY RUNNING FROM $Game (the user may be playing) - not started; try later"; exit 3 }
if ($workspace -and -not ('FocusBack' -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class FocusBack {
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
"@
}
$before = if ($workspace) { [FocusBack]::GetForegroundWindow() } else { [IntPtr]::Zero }
$useStatus = $Commands.Count -gt 0 -or $WaitReady
if ($useStatus -and -not (Test-AutomationOn $Game)) {
    "THE AUTOMATION CHANNEL IS OFF in $Game ([features] automation=1 - make_workspace.ps1 sets it) - not started"; exit 4
}
if (Test-AutomationOn $Game) { Clear-AutomationFiles $Game }  # (the last run's commands never run again)
$lines = if ($Commands.Count) { Add-GameCommands $Game $Commands } else { 0 }
$gameArgs = @()
if ($Level) { $gameArgs += @('-level', $Level) }
if ($Run) { $gameArgs += @('-run', $Run) }
$gameArgs += $Extra
Set-WorkspaceMuted $Game  # (a workspace's games always run muted: [features] mute_audio=1)
if ($Renderer) {
    if (-not (Test-Workspace $Game)) { "-Renderer is for the workspaces only - $Game's ini left alone"; exit 2 }
    if ($Renderer -notin @('d3d9', 'vulkan')) { "-Renderer d3d9 or vulkan, not $Renderer"; exit 2 }
    $iniPath = Join-Path $Game 'thug2-decomp.ini'
    $iniText = if (Test-Path $iniPath) { [IO.File]::ReadAllText($iniPath) } else { '' }
    [IO.File]::WriteAllText($iniPath, (Set-IniValue $iniText 'Graphics' 'renderer' $Renderer))
}
$started = [Diagnostics.Stopwatch]::StartNew()
$startTime = Get-Date
if ($gameArgs.Count) { $p = Start-Process -FilePath $exe -WorkingDirectory $Game -ArgumentList $gameArgs -PassThru }
else { $p = Start-Process -FilePath $exe -WorkingDirectory $Game -PassThru }
$watch = New-GameWatch $p $HangSeconds
$trouble = $null
if ($workspace) {
    # (a new window takes the front: once the game's window is up, the window the user had in front gets it back)
    for ($i = 0; $i -lt 60 -and -not $p.HasExited; $i++) {
        Start-Sleep -Milliseconds 500; $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
    }
    Start-Sleep -Seconds 2
    if ($before -ne [IntPtr]::Zero) {
        [FocusBack]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [FocusBack]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
        [FocusBack]::SetForegroundWindow($before) | Out-Null
    }
}
function Snap($name) {
    # (only the game's own window - never the rest of the screen)
    if ($workspace) { & "$dir\window_shot.ps1" -ProcessId $p.Id -Path "$ShotDir\$name.png" }
    else { & "$dir\game_shot.ps1" -Path "$ShotDir\$name.png" }
}
if ($Commands.Count) {
    $r = Wait-GameCommands $Game $lines $Seconds $p $watch
    "commands {0} after {1:N1} s from the start: {2}" -f ($(if ($r.ok) { 'done' } else { 'FAILED' })), $started.Elapsed.TotalSeconds, $r.why
    Format-GameStatus $r.status
    $trouble = $r.trouble
} elseif ($WaitReady) {
    while ($started.Elapsed.TotalSeconds -lt $Seconds -and -not $p.HasExited) {
        $s = Read-GameStatus $Game
        if ($s -and $s.ready) { break }
        $trouble = Update-GameWatch $watch
        if ($trouble) { break }
        Start-Sleep -Milliseconds 100
    }
    "ready after {0:N1} s: {1}" -f $started.Elapsed.TotalSeconds, (Format-GameStatus (Read-GameStatus $Game))
} else {
    for ($i = 0; $i -lt $Seconds; $i++) {
        Start-Sleep -Seconds 1
        if ($p.HasExited) { break }
        $trouble = Update-GameWatch $watch
        if ($trouble) { break }
    }
}
if (-not $trouble) { $trouble = Update-GameWatch $watch }
if (-not $trouble -and -not $p.HasExited) {
    # (a window that doesn't respond while the game keeps a core busy - a loop that never ends - isn't counted as idle
    # by the watch; but PrintWindow below would wait for it for ever: a hung window at the end is trouble too)
    $p.Refresh()
    $h = $p.MainWindowHandle
    if ($h -ne [IntPtr]::Zero -and [GameHealth]::IsHungAppWindow($h)) {
        $trouble = "its window doesn't respond at the end of the run (busy: a loop that never ends?)"
    }
}
if ($trouble) {
    # (a picture of a dialog's game; never of a hung window - PrintWindow would wait for it for ever)
    if (-not $p.HasExited -and $trouble -match 'dialog') { Snap "$Shot-trouble" }
    $closed = Close-Game $p
    Write-GameOutcome $Game $trouble $closed $startTime
    $cmdFile = Get-CommandFile $Game
    if (Test-Path $cmdFile) { Remove-Item $cmdFile -Force -ErrorAction SilentlyContinue }
    exit 5
}
if ($p.HasExited) {
    # (a `quit` among the commands: Wait-GameCommands waited for the process to go - an exit, not an early one)
    $how = if ($Commands.Count -and $r.exited) { 'exited after its quit' } else { 'exited early' }
    "$how (code $($p.ExitCode)) after {0:N1} s" -f $started.Elapsed.TotalSeconds
} else {
    Snap "$Shot-1"
    if ($Keys -ne '') {
        if ($workspace) { $env:KEYS_POST = '1'; $env:KEYS_NO_FOCUS = '1' }
        & "$dir\keys.ps1" -ProcessId $p.Id -Keys $Keys
        Start-Sleep -Milliseconds 400
        Snap "$Shot-mid"
        Start-Sleep -Seconds 3
        Snap "$Shot-2"
        $trouble = Update-GameWatch $watch
        if ($trouble) {
            Write-GameOutcome $Game $trouble (Close-Game $p) $startTime
            exit 5
        }
    }
    "running after {0:N1} s; responding=$($p.Responding)" -f $started.Elapsed.TotalSeconds
    Stop-Process -Id $p.Id -Force
}
# (a killed game takes a moment to go - its log is complete and the exe free only then: waited for, up to 30 s, so
# the next run or the lock's release doesn't find it still there)
if (-not $p.WaitForExit(30000)) { "not gone 30 s after the kill: $(Close-Game $p)" }
if (Test-Path -LiteralPath $lightData) {
    & node (Join-Path $dir 'lights_check.ts') after --log (Join-Path $Game 'thug2-decomp.log') --from $lightData
}
$gone = [Diagnostics.Stopwatch]::StartNew()
while ((Get-Process -Id $p.Id -ErrorAction SilentlyContinue) -and $gone.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 250 }
if (Get-Process -Id $p.Id -ErrorAction SilentlyContinue) { "STILL RUNNING" } else {
    "closed"
    # (the commands are done with: a later start mustn't run them again - the status stays for reading)
    $cmdFile = Get-CommandFile $Game
    if (Test-Path $cmdFile) { Remove-Item $cmdFile -Force -ErrorAction SilentlyContinue }
}
