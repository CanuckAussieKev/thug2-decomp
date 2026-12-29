# NOT ORIGINAL - installs a build into a game folder for good, under the game lock (tools/release/round.ts's install
# phase): the old exe / pdb / editor plugin are kept in <game root>\.install-backup-<Tag>; deploy_build puts the new
# files in (the level editor's tools folder too, when its bundle changed - without it a game's editor compiled its
# scripts with the converter core of its first install); the lock's backups are then replaced by the new files, so releasing the lock keeps them.
#   powershell -File tools/release/install_build.ps1 -Game C:\Games\THUG2 -BuildDir <build folder> -Tag <name>
param(
    [Parameter(Mandatory = $true)][string]$Game,
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [string]$Tag = (Get-Date -Format 'yyyy-MM-dd-HHmm'),
    [string]$Arch = 'x64'
)
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$lockScript = Join-Path $root 'tools\game\game_lock.ps1'
$gameRoot = if (Test-Path (Join-Path $Game 'Game')) { Join-Path $Game 'Game' } else { $Game }
& $lockScript -Action acquire -Owner lead-install -Game $Game -WaitMinutes 30
if ($LASTEXITCODE -ne 0) { 'lock not acquired'; exit 1 }
try {
    . (Join-Path $root 'tools\game\game_exe.ps1')
    $bak = Join-Path $gameRoot ".install-backup-$Tag"
    New-Item -ItemType Directory -Force $bak | Out-Null
    foreach ($f in @('thug2-decomp.exe', 'thug2-decomp.pdb', 'plugins\thug2-level-editor.dll', 'plugins\thug2-level-editor.pdb')) {
        $p = Join-Path $gameRoot $f
        if (Test-Path $p) { Copy-Item $p (Join-Path $bak (Split-Path $f -Leaf)) -Force }
    }
    & (Join-Path $root 'tools\game\deploy_build.ps1') -Game $Game -Arch $Arch -BuildDir $BuildDir
    if ($LASTEXITCODE -ne 0) { "deploy failed ($LASTEXITCODE)"; exit 1 }
    'deployed'
    # The lock puts its backups back on release: make the new files the backups, so they stay.
    $lock = Join-Path $gameRoot '.game-lock'
    $had = @()
    foreach ($f in $DeployedFiles) {
        $p = Join-Path $gameRoot $f
        if (Test-Path $p) { Copy-Item $p (Join-Path $lock (Get-BackupName $f)) -Force; $had += $f }
    }
    Set-Content -Path (Join-Path $lock 'deployed.txt') -Value ($had -join "`r`n") -Encoding ascii
    $hadFolders = @()
    foreach ($d in $DeployedFolders) {
        $p = Join-Path $gameRoot $d
        $b = Join-Path $lock "$d.backup"
        if (Test-Path -LiteralPath $p -PathType Container) {
            if (Test-Path -LiteralPath $b) { Remove-Item -LiteralPath $b -Recurse -Force }
            Copy-Item -LiteralPath $p -Destination $b -Recurse
            $hadFolders += $d
        }
    }
    Set-Content -Path (Join-Path $lock 'deployed_folders.txt') -Value ($hadFolders -join "`r`n") -Encoding ascii
} finally {
    & $lockScript -Action release -Owner lead-install -Game $Game
}
'installed'
