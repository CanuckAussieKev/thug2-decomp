param([string]$HostGame = 'C:\Games\THUG2-1', [string]$JoinGame = 'C:\Games\THUG2-2',
      [string]$Level = '', [string]$Mode = '', [string]$Address = '127.0.0.1',
      [string[]]$Steps = @(), [int]$StepSeconds = 120, [int]$HangSeconds = 60,
      [string]$LogDir = '', [switch]$NoQuit, [switch]$NoLoopback, [string[]]$HostArgs = @(), [string[]]$JoinArgs = @())
# A two-instance LAN test (NOT ORIGINAL - game/online/lan_test.h): the host in -HostGame, the joiner in -JoinGame - two
# workspace copies (C:\Games\THUG2-n) under the game lock, a build deployed (deploy_build.ps1 -NoEditorTools), muted and
# behind other windows (the workspaces' marker), allow_multiple_instances=1 and the automation channel on.
#
#   powershell -File tools\game\lan_test.ps1 [-Level BO] [-Mode combomambo] [-Address 127.0.0.1]
#       -Steps "host: lan_chat hello from the host", "join: lan_chat hello from the joiner", "host: lan_level zoo",
#              "both: wait 300"
#
# What it does: starts the host (waitfor ready, host_lan <level> <mode>, waitfor lan), then the joiner (waitfor ready,
# join_lan <address>, waitfor lan); then every -Steps entry in order - "host: <command>", "join: <command>" or
# "both: <command>" - each an automation command (src/devtools/automation.h) written to that game's command file and
# waited for (up to -StepSeconds); then a `quit` for both and their logs copied to -LogDir (default out\lan_test in the
# repo). A step's `wait <frames>` (60 frames about a second) lets the game run on. Exit codes: 0 all steps ok, 1 a step
# failed or timed out, 2 not started (a folder isn't a workspace, a game runs there, the lock isn't held, no exe), 5 a game
# in trouble (crash, hang, dialog: closed, its log tail printed). LAN only: the game's commands refuse anything else (an
# address must be loopback / private / link-local); this script never starts an online path and never leaves a game open.
# The lock (game_lock.ps1 -Owner lantest) is the caller's: acquire both folders first, release them after.
$dir = $PSScriptRoot
. (Join-Path $dir 'game_exe.ps1')
. (Join-Path $dir 'automation.ps1')
. (Join-Path $dir 'game_health.ps1')
$HostGame = Resolve-GameFolder $HostGame
$JoinGame = Resolve-GameFolder $JoinGame
foreach ($g in @($HostGame, $JoinGame)) {
    if (-not (Test-Workspace $g)) { "$g is not a workspace (C:\Games\THUG2-n) - not started"; exit 2 }
    if (-not (Find-LaunchExe $g)) { "no thug2-decomp.exe in $g (deploy_build.ps1 -NoEditorTools, under the lock) - not started"; exit 2 }
    if (-not (Test-AutomationOn $g)) { "the automation channel is off in $g - not started"; exit 2 }
    if (Get-GameProcesses | Where-Object { $_.Path -and (Split-Path $_.Path -Parent) -eq $g }) { "a game runs from $g already - not started"; exit 2 }
    if (-not (Test-Path (Join-Path $g '.game-lock'))) { "the lock isn't held on $g (game_lock.ps1 -Action acquire -Owner lantest -Game $g) - not started"; exit 2 }
    Set-WorkspaceMuted $g
    # (two copies on one PC: the second socket falls back to a free port, the window check is skipped)
    $ini = Join-Path $g 'thug2-decomp.ini'
    $text = [IO.File]::ReadAllText($ini)
    $new = Set-IniValue $text 'features' 'allow_multiple_instances' '1'
    if ($new -ne $text) { [IO.File]::WriteAllText($ini, $new, (New-Object Text.UTF8Encoding($false))) }
    Clear-AutomationFiles $g
}
if (-not $LogDir) { $LogDir = Join-Path (Split-Path (Split-Path $dir -Parent) -Parent) 'out\lan_test' }
New-Item -ItemType Directory -Force $LogDir | Out-Null

$script:games = @{}
function Start-LanGame([string]$name, [string]$folder, [string[]]$commands, [string[]]$extra) {
    $lines = Add-GameCommands $folder $commands
    $exe = Find-LaunchExe $folder
    $argList = @($extra | Where-Object { $_ })
    $p = if ($argList.Count) { Start-Process -FilePath $exe -WorkingDirectory $folder -ArgumentList $argList -PassThru }
         else { Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru }
    $script:games[$name] = @{ folder = $folder; process = $p; lines = $lines; watch = (New-GameWatch $p $HangSeconds) }
    "$name started (pid $($p.Id)) in $folder"
}
function Wait-LanGame([string]$name, [int]$seconds) {
    $g = $script:games[$name]
    $r = Wait-GameCommands $g.folder $g.lines $seconds $g.process $g.watch
    "{0}: {1} after {2:N1} s: {3}" -f $name, $(if ($r.ok) { 'ok' } else { 'FAILED' }), $r.seconds, $r.why
    Format-GameStatus $r.status
    $r
}
function Add-LanCommand([string]$name, [string]$command) {
    $g = $script:games[$name]
    $g.lines = Add-GameCommands $g.folder @($command)
}
function Copy-LanLogs {
    foreach ($name in @('host', 'join')) {
        $g = $script:games[$name]
        if (-not $g) { continue }
        foreach ($f in @('thug2-decomp.log', 'thug2-decomp-status.json', 'thug2-decomp-commands.txt')) {
            $src = Join-Path $g.folder $f
            if (Test-Path $src) { Copy-Item $src (Join-Path $LogDir "$name-$f") -Force }
        }
    }
}
function Stop-LanGames([bool]$graceful) {
    foreach ($name in @('host', 'join')) {
        $g = $script:games[$name]
        if (-not $g -or $g.process.HasExited) { continue }
        if ($graceful) {
            Add-LanCommand $name 'quit'
            if (-not $g.process.WaitForExit(30000)) { Close-Game $g.process | Out-Null }
        } else { Close-Game $g.process | Out-Null }
    }
}
function Fail-Trouble($r, [string]$name) {
    $g = $script:games[$name]
    "GAME IN TROUBLE ($name): $($r.trouble)"
    Stop-LanGames $false
    Copy-LanLogs
    Get-GameLogTail $g.folder 40
    exit 5
}

# (-lan-loopback: both games' sockets bind 127.0.0.1 only - no firewall question; -NoLoopback for a real LAN test)
if (-not $NoLoopback) { $HostArgs = @($HostArgs) + '-lan-loopback'; $JoinArgs = @($JoinArgs) + '-lan-loopback' }
$levelWords = (@($Level, $Mode) | Where-Object { $_ }) -join ' '
Start-LanGame 'host' $HostGame @('waitfor ready', "host_lan $levelWords".Trim(), 'waitfor lan 120') $HostArgs | Write-Output
$r = Wait-LanGame 'host' $StepSeconds
$r | Where-Object { $_ -is [string] } | Write-Output
$res = $r | Where-Object { $_ -is [hashtable] }
if ($res.trouble) { Fail-Trouble $res 'host' }
if (-not $res.ok) { Stop-LanGames $false; Copy-LanLogs; 'the host did not come up - see the logs in ' + $LogDir; exit 1 }

Start-LanGame 'join' $JoinGame @('waitfor ready', "join_lan $Address", 'waitfor lan 120') $JoinArgs | Write-Output
$r = Wait-LanGame 'join' $StepSeconds
$r | Where-Object { $_ -is [string] } | Write-Output
$res = $r | Where-Object { $_ -is [hashtable] }
if ($res.trouble) { Fail-Trouble $res 'join' }
if (-not $res.ok) { Stop-LanGames $false; Copy-LanLogs; 'the joiner did not come up - see the logs in ' + $LogDir; exit 1 }

$exit = 0
foreach ($step in $Steps) {
    if ($step -notmatch '^\s*(host|join|both)\s*:\s*(.+)$') { "bad step '$step' (host: | join: | both: <command>)"; $exit = 1; break }
    $who = if ($Matches[1] -eq 'both') { @('host', 'join') } else { @($Matches[1]) }
    $command = $Matches[2].Trim()
    "step: $step"
    foreach ($name in $who) { Add-LanCommand $name $command }
    foreach ($name in $who) {
        $r = Wait-LanGame $name $StepSeconds
        $r | Where-Object { $_ -is [string] } | Write-Output
        $res = $r | Where-Object { $_ -is [hashtable] }
        if ($res.trouble) { Fail-Trouble $res $name }
        if (-not $res.ok) { $exit = 1 }
    }
    if ($exit) { break }
}
if ($NoQuit) { Copy-LanLogs; "left running (-NoQuit): close both before releasing the locks"; exit $exit }
Stop-LanGames $true
Copy-LanLogs
"logs in $LogDir"
exit $exit
