param([string]$HostGame = 'C:\Games\THUG2-1', [string]$JoinGame = 'C:\Games\THUG2-2',
      [string]$Level = '', [string]$Mode = '', [string]$Address = '127.0.0.1',
      [string[]]$Steps = @(), [int]$StepSeconds = 300, [int]$HangSeconds = 120,
      [string]$LogDir = '', [switch]$NoQuit, [switch]$NoLoopback, [switch]$WaitHostLevel, [int]$JoinDelay = 12, [string[]]$IniSet = @(), [string[]]$HostArgs = @(), [string[]]$JoinArgs = @())
# A two-instance LAN test (NOT ORIGINAL - game/online/lan_test.h): the host in -HostGame, the joiner in -JoinGame - two
# workspace copies (C:\Games\THUG2-n) under the game lock, a build deployed (deploy_build.ps1 -NoEditorTools), muted and
# behind other windows (the workspaces' marker), allow_multiple_instances=1 and the automation channel on.
#
#   powershell -File tools\game\lan_test.ps1 [-Level BO] [-Mode combomambo] [-Address 127.0.0.1]
#       -Steps "host: lan_chat hello from the host | join: lan_chat hello from the joiner | host: lan_level zoo | both: wait 300"
#
# What it does: starts both games (each waits for its main menu); tells the host `host_lan <level> <mode>` and, as soon
# as its server is up (its level loading), the joiner `join_lan <address>`; both `waitfor lan`; then every -Steps entry in order - "host: <command>", "join: <command>" or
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
    # -IniSet "online.thugpro_peer=0|features.skip_intro_movies=1": ini values for this test, both games (the lock's release puts
    # the ini back as it was)
    foreach ($setting in @($IniSet | ForEach-Object { $_ -split '\|' } | Where-Object { $_.Trim() })) {
        if ($setting -notmatch '^\s*([^.=\s]+)\.([^=\s]+)\s*=\s*(.*?)\s*$') { "bad -IniSet '$setting' (section.key=value)"; exit 2 }
        $text = [IO.File]::ReadAllText($ini)
        $new = Set-IniValue $text $Matches[1] $Matches[2] $Matches[3]
        if ($new -ne $text) { [IO.File]::WriteAllText($ini, $new, (New-Object Text.UTF8Encoding($false))) }
    }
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
# (`powershell -File` passes an array argument as one string: the steps may be separated by '|' - a step's text has no '|')
$Steps = @($Steps | ForEach-Object { $_ -split '\|' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$levelWords = (@($Level, $Mode) | Where-Object { $_ }) -join ' '
# Both games start at once and wait for their main menus; then the host is told to host and, the moment its server is up
# (its level still loading), the joiner to join: a join that comes once the host's level is up crashed the host in
# put_on_outbox (net_app.cpp: the host's own connection gone after the level load - see the round's record), so the
# joiner is already waiting at its menu. -WaitHostLevel: the host's level is up before the joiner joins (the crash).
Start-LanGame 'host' $HostGame @('waitfor ready 240') $HostArgs | Write-Output
Start-LanGame 'join' $JoinGame @('waitfor ready 240') $JoinArgs | Write-Output
foreach ($name in @('host', 'join')) {
    $r = Wait-LanGame $name $StepSeconds
    $r | Where-Object { $_ -is [string] } | Write-Output
    $res = $r | Where-Object { $_ -is [hashtable] }
    if ($res.trouble) { Fail-Trouble $res $name }
    if (-not $res.ok) { Stop-LanGames $false; Copy-LanLogs; "the $name did not reach its main menu - see the logs in $LogDir"; exit 1 }
}
Add-LanCommand 'host' ("host_lan $levelWords").Trim()
$g = $script:games['host']
$r = Wait-GameCommands $g.folder $g.lines $StepSeconds $g.process $g.watch   # (the host_lan line done: the server is up)
if ($r.trouble) { Fail-Trouble $r 'host' }
if (-not $r.ok) { "host: host_lan failed: $($r.why)"; Stop-LanGames $false; Copy-LanLogs; exit 1 }
if ($Level -and $WaitHostLevel) {
    Add-LanCommand 'host' 'waitfor lan 240'
    Add-LanCommand 'host' "waitfor level $Level 240"
    $r = Wait-LanGame 'host' $StepSeconds
    $r | Where-Object { $_ -is [string] } | Write-Output
}
# (the join's window: LANTEST's runs found the host crash when the join comes at once - a face texture for a skater not
# there yet (SkateNet::handle_face_texture) - and again when it comes later than ~20 s after the host began, when the host's
# own connection is gone (put_on_outbox, connection 0). 12 s after the server came up was inside the window each time.)
if (-not ($Level -and $WaitHostLevel)) { Start-Sleep -Seconds $JoinDelay }
Add-LanCommand 'join' "join_lan $Address"
Add-LanCommand 'join' 'waitfor lan 240'
if (-not ($Level -and $WaitHostLevel)) { Add-LanCommand 'host' 'waitfor lan 240' }
foreach ($name in @('host', 'join')) {
    $r = Wait-LanGame $name $StepSeconds
    $r | Where-Object { $_ -is [string] } | Write-Output
    $res = $r | Where-Object { $_ -is [hashtable] }
    if ($res.trouble) { Fail-Trouble $res $name }
    if (-not $res.ok) { Stop-LanGames $false; Copy-LanLogs; "the $name did not come up - see the logs in $LogDir"; exit 1 }
}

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
