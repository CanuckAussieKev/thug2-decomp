# tools/game - running the game for tests

Scripts for testing builds of the game (thug2-decomp.exe, built from the decomp's source and copied into a game
folder with its DLLs - the decomp's README, "Running") and converted levels in it. Test runs go to workspace copies of an
install (C:\Games\THUG2-1 ... THUG2-4, made by make_workspace.ps1), not the install you play. Every script takes
`-Game <folder>` (default C:\Games\THUG2 - a stock install: the scripts step into its Game folder; a folder with the
game at the top works too; tools/game/game_exe.ps1's Resolve-GameFolder - the
TypeScript tools' --game / --thug2 the same, thug2-level-converter-core/lib/install.ts).

- `node tools/game/career_node_collision.ts [<overlay folder>] [--json]` (round FLOATS) - the ported careers' Vehicle /
  GameObject nodes whose model's collision depends on the preload (PreloadModels, and PortedCareer_AddNodes for the
  career's own nodes): per level, the colliding ones whose model no level node preloaded (without collision before the
  round) and after.
- `node tools/game/career_node_flags.ts [<overlay folder>] [--json]` (round LONDONCRASH) - the ported careers' nodes
  (a career copy of a level node replaces it) whose TriggerScript sets the model's lights without UseModelLights, or
  plays a stream on a LevelObject / GameObject without SupportStreams - the object is made without them and the command
  reads through null; also the level's own nodes the same way. Per level and in all.
- `node tools/game/kill_node_audit.ts [<game folder>] [--json]` (round SHPRETRY) - every level's kill calls (KillSkater,
  SK3_KillSkater / _Water / _Pungee) that look for their restart from the script's node: those with no node= /
  nodename= / prefix= (each looks from no node when the kill is cut short - SK3_Killskater_Finish2 makes the skater run
  Finish3 on its own script), and of them those in scripts that run on no node at all. Per file and in all.
- `node tools/game/proxim_audit.ts [<game folder>] [--json]` (round PROXIMFIRE) - every level's ProximNodes and how
  their scripts ask which way the camera crossed: the Inside command (the engine's flag - right, in a called script
  too) and `GotParam Inside` (never true from a node: the engine passes no parameter - 0 when every level is right).
  Per level and in all, on an unpacked game (its .json and .ts).
- `node tools/game/career_object_models.ts [<game folder>] [--json]` (round GOALITEMS) - the ported careers' goal
  objects (GameObjects other than ghosts: counter items, letters, cash, race arrows) that draw nothing: model "none" or
  a ported model path no folder holds. Per level, by Type, and in all.
- `node tools/game/goal_cameras.ts [--thps4 <data>] [--overlay <thug2-decomp-data>] [--json]` (round COMPCAM) - every
  THPS4 career goal's start / success camera: THPS4's file and pose, whether the converted level has it (exit 1 if
  not), the objects the goal's deactivate hook creates at the win (they stand in THPS4's success shot too), and the
  scripts the camera's script keys start (round WINCAM: London's success shots are made by them) - exit 1 also when one
  THPS4 defines is missing from the converted level.
- `node tools/game/lights_check.ts before --game <folder> [--level <name>]` / `after --log <thug2-decomp.log>` - whether a
  game folder has the levels' light files (`data/lights`). `run_game.ps1` asks before it starts a game - a folder that
  lacks one (with `-Level`, that level's) is not started (exit 2; `-NoLightFiles` starts it anyway) - and names a level
  the log says had none after the run: such a level is lit by the sun and the sky alone, its pictures and timings are
  not the game's. `game_lock.ps1` release removes `thug2-decomp-lights` when it wasn't there at the acquire: install the
  files again under each lock (`deploy_build.ps1`, or `lights_draft.ts install --game <folder>`).
- `node tools/game/lights_sync.ts status|pull --game <folder> [--into data/lights] [--dry-run]` (round LD4b) - a game
  folder's saved light files (the editor writes every edit at once) brought back into the repo's `data/lights`, three-way
  against what `lights_draft.ts install` put there (`.installed.json` and the base copy in `.installed\`): a file changed
  in the game is taken with its changes marked `"by": "hand"`; a file changed on both sides merges per light (hand wins)
  or stops with a report; a second pull changes nothing. `status` says which files differ and which way. Hand-marked
  lights (and a file's `"outside": "none"`) are never replaced by a draft, a collect, an install (`--force` too) or a
  pull - `light_merge.ts`.
- `lan_test.ps1 [-Level BO] [-Mode combomambo] [-Address 127.0.0.1] -Steps "host: lan_chat hi | join: lan_chat hello | host: lan_level zoo | both: wait 300"` (steps separated by `|`) -
  a two-instance LAN test (game/online/lan_test.h): the host in C:\Games\THUG2-1 and the joiner in C:\Games\THUG2-2 (`-HostGame` /
  `-JoinGame`), both held under the game lock by the caller (`game_lock.ps1 -Action acquire -Owner <you> -Game <folder>`, a build
  deployed with `deploy_build.ps1 -NoEditorTools`), muted, behind other windows, `allow_multiple_instances=1`. It starts the
  host (`host_lan`, `waitfor lan`), then the joiner (`join_lan`, `waitfor lan`), runs the `-Steps` in order (`host:` /
  `join:` / `both:` + an automation command, each waited for) and quits both; their logs, status files and command files go
  to `out\lan_test` (`-LogDir`). Without the script: `thug2-decomp.exe -host-lan [<level> [<mode>]]` / `-join-lan <address[:port]>`
  (or `[network] host_lan=` / `join_lan=` in thug2-decomp.ini) start straight into a LAN game once the main menu is up; the
  automation commands `host_lan`, `join_lan`, `lan_chat <text>`, `lan_level <level>` and `waitfor lan` (src/devtools/automation.h)
  do the same on a running game. LAN only: loopback / private / link-local addresses (default 127.0.0.1); nothing is reported to
  GameSpy; the commands refuse while the game is online. With `-lan-loopback` (the script's default) every game socket binds
  127.0.0.1 and the start-up GameSpy availability check is skipped, so nothing leaves the PC. Exit codes: 0 ok, 1 a step failed, 2 not started, 5 a game in trouble.
- `make_workspace.ps1 -Number <n>` - makes or refreshes C:\Games\THUG2-<n> as a mirror of the main install (1280x720
  window, allow_multiple_instances=1, debug_collision=0). Refuses while its lock is held or a game runs. Refresh a
  workspace before giving it to a new agent, so it starts from main.
- `node tools/game/still_series.ts <Screenshots folder> [--grid 8x6] [--smooth N]` - the slow waves of a held view's
  light: a `console pt frames` series (world frozen, camera held) split into cells, each cell's light smoothed over N
  samples - how far it wanders (range, standard deviation over its mean) and its autocorrelation at 1 - 16 samples (near
  1: an error kept for that long - lights "fading in and out"; 0: noise new every sample).
- `node tools/game/speck_count.ts <series folder> <x,y,w,h> [--skip N] [--threshold 30]` - the specks in a captured
  series (automation `capture <frames> <folder>` with the camera held): pixels over their 5x5 neighbourhood's median by
  the threshold (0-255 luma) in a rectangle, a frame on average - flickering (also over the pixel's own median over the
  series) and steady - and each pixel's standard deviation over the series, and the rectangle's mean; `--heatmap out.png`
  writes each pixel's deviation as a heat map (black, red, yellow, white at 16 / 255), `--json` one line of numbers.
  With `console set rt_debug_view <term>` before each `capture` the same counts tell which term of the light flickers
  (docs/design/vulkan.md, round FA); `rt_debug_view flicker` shows the heat map live.
- `node tools/game/launch_compare.ts <series> <series> [...] [--grid 8x6] [--rect x,y,w,h] [--skip N]` - is the same
  spot lit the same in different launches (or windows of one)? Each series' cells' mean luma, the cells whose series
  differ most against the frames' own noise.
- `node tools/game/light_samples.ts derive|plan|report ...` (round REMASTER) - a level's lighting sample set: the places
  its lighting is judged at, derived from the level (the collision's floor flood-filled from the restarts, spread by
  farthest-point sampling; four views a place), kept as `data/light_samples/<level>.json`. `derive --col <level.col.xbx>
  --nodes <level.json> --level <name> [--count 30]` makes the set; `plan <set> --tag <name> --out <file>` the commands
  that capture it (`run_game.ps1 -Level <level> -Commands ((Get-Content <file>) -join ';')`, about four seconds a
  view); `report <Screenshots\<tag>> <set> [--sheet <folder>] [--json <file>]` the table - metered cd/m2, EV100, mean,
  black and clipped shares, specks, a verdict, worst first - and contact sheets. Rerun it after every lighting change:
  a fix for one place must not make another worse. Its views are spots for `motion_error.ts --samples <set>`
  (`plan sj04_long --samples data/light_samples/sj.json`).
- `node tools/game/sky_seen.ts plan|count ...` (round REMASTER4) - what the sky-seen step (no sky behind a surface the
  draws show - docs/design/lights-data.md 5.4) changes, over a level: `plan <light sample set> --tag <name> --out <file>`
  (or `--level <name> --places "x,y,z;..."`) writes the commands - six poses a place (street level, up, under the floor
  level and looking up, behind a wall, above the roofs), each captured as the picture and as `rt_debug_view sky_seen`;
  `count <Screenshots\<tag>>` the painted pixels a pose and by pose kind: taken at a crack, taken behind a blended
  surface, and left where round REMASTER3's rule took them.
- `node tools/game/variant_error.ts plan|analyse <spot> --variants <file.json> ...` (round RETHINK0) - variants of the
  lighting compared at a spot in one session, still and moving, against the path-traced reference: each variant is a
  set of settings (`console set`) and of the lighting's experiment switches (`console rt dev <key> <value> ...` -
  src/engine/gfx/rt_dev.h: reuse cut or shortened, a clamp off, a test pass on; `rt dev` lists them, none set draws the
  frame as it is). The tables give the light ratio (bias), the error of the frames' mean and of one frame (fine and
  broad), the flicker a 16 x 16 tile with the camera held, and - the pan replayed - the bias and the noise in motion;
  `--sheets` writes 1:1 crops side by side (reference and variants), each variant's frames of the pan in a row, and
  whole-frame maps a tile a point (flicker, noise between replays, bias). A measured frame of another display's size:
  `[debug] window_any_size=1` with a borderless window.
- `node tools/game/pass_segments.ts <game.log>[=<gpu.csv>]...` (round RETHINK0) - the device's time a pass for each
  segment of a bench session: the scenario marks its segments with `echo seg <name>` (switches changed between them,
  the baseline repeated), `[debug] frame_profile=1` logs the passes every 300 frames, and the table gives each
  segment's mean and its difference from the baseline. A watcher's gpu.csv (time, load, memory, temperature, clock,
  power, the marks so far, other programs on the GPU) leaves out the segments another program shared.
- `node tools/game/region_flicker.ts reduce|table|compare|pan|memory|raw ...` (round FLICK1) - light that turns on and
  off as a player sees it: regions of the DISPLAYED picture (16 - 128 px blocks, tone-mapped captures: `capture <n>
  <folder>` with a still camera and the lights constant) whose mean pulses over tenths of a second to seconds. `reduce
  <series> <out.json> [--heatmap png] [--strip png]` each block's mean, swing and pulses (a pulse: the smoothed mean
  leaves its median by 3 levels and 3 % and comes back), a heat map and a strip of the worst block's frames; `table`
  prints reduced series; `compare <base.json> <other.json>...` the others' swing over the base's pulsing blocks (one
  switch at a time in the same launch); `pan <series> <out.json> --turn <degrees a frame>` the same along a slow pan;
  `memory <series>...` how long a pixel's outlier lasts; `raw <pt frames ... inputs folder> --crop x,y,w,h` the tail
  of the denoiser's input (the share of light in samples over 10 x / 100 x the mean).
- `motion_noise.ts <captureA> <captureB>`: a moving camera's flicker, from two captures of the same `camera` path
  (what both show is the movement; what differs is the renderer's chance).
- `node tools/game/motion_error.ts plan|analyse|compare|motion ...` (round MV) - the picture's error while the camera
  moves, against the path-traced reference. `plan <p1|p2|p3> [--seeds N] --out <file>` writes a session's automation
  commands for one of the user's BO night spots: `console measure on` (the world frozen, every frame drawn once), per
  motion (a slow pan, a fast 90-degree turn in half a second, a dolly forward - `camera ... <turn> <frames>`, poses
  tied to the frame count) and per lighting term (`rt_debug_view`) the hold, the move and 30 frames after it saved
  linear (`console pt frames`), each term's converged picture at the move's mid and stop poses, and two independent
  references there (`pt ref ... as <name>`, `waitfor pt`); `--seeds N` replays the first move N times. Run it with
  `run_game.ps1 -Level BO -Commands (Get-Content <file>) -join ';'` (about 40 minutes and 15 GB a spot). `analyse
  <Screenshots folder> <spot>` prints each frame's display-space error (ACES + sRGB at the session's median
  pre-exposure; the references' own noise taken out) against the reference and against the converged picture, whole,
  newly revealed (the pixel's direction seen by fewer than 8 frames before) and with history; `--json`, `--crops`.
  `compare <a.exr> <b.exr>` two linear pictures, means and error per cell; `motion <folder>` checks Ray
  Reconstruction's motion vectors (`pt frames <n> <folder> 1 inputs` saves its inputs) against the depth and the two
  frames' cameras and warps the albedo guide through them. (Round BIAS) `terms <spot> [--tag t]` a still session: each
  lighting term's view converged and the matching references (`pt ref` with `only <kinds>`, `direct`, `bounces 0 | 2`:
  emission and sky seen, the local lights' direct light, the disc and sky's, the indirect); `terms-analyse <Screenshots
  folder> <spot> [--tag t] [--grid CxR]` realtime / reference per term, whole and per cell; `pair <a.exr> <b.exr> <out.png>`
  pictures side by side through one exposure. (Round GRIT) `detail <picture.exr> <reference.exr> [reference2.exr]` what a
  picture keeps of the reference's detail and contrast: display-luma percentiles, three bands' RMS (fine, mid, coarse)
  and the 15 x 15 local contrast, the reference's noise taken out with a second one; `pt frames ... inputs` also saves
  the roughness guide (`inputs_NNNN_roughness.exr`).
- `node tools/game/settle_curve.ts <series folder> <x,y,w,h> [--settled N] [--threshold 30] [--frames 1,2,...]` - how a
  picture settles after a camera cut or stop (a `capture` started there, the camera then held): per listed frame the
  specks over the settled picture (the median of the last N frames) and over their 5x5 neighbourhood, and the RMS error.
- `node tools/game/workspace_parity.ts check|sync --workspace C:\Games\THUG2-<n> [--owner <lock holder>]
  [--settings main|<screenshot sidecar .txt>|none] [--dry-run]` - is a workspace the main install's game? `check`
  compares, file by file (size and time), what a look depends on - the game's Data (its building relief and surface-map
  files), the data overlays, the material library, the relit data (the folder's own files; its
  archive and bake logs aside), the TypeScript scripts, the DLLs beside the exe - prints what the game's start-up line
  "settings: capabilities" would find in each, the places that differ and the [Graphics] / [features] / [debug] keys
  that differ (exit 1 when content does). `sync` copies what's missing or different from the main install (read only)
  and removes what only the workspace has in those places, then writes the settings: `main` the main install's ini,
  or the settings a user's screenshot was taken with (its sidecar's "Graphics / features / debug <key>: <value>"
  lines; "(default)" ones taken out of the ini) - the workspace keeps its window (ResolutionX / ResolutionY /
  Borderless / WindowDisplay) and test keys (automation, mute_audio, allow_multiple_instances, start_level / start_at /
  edit_level). Without make_workspace's full mirror: the workspace's logs and other files stay, and it runs under the
  lock (`--owner`: the release puts the ini back, the content stays) or with it free (the ini change stays). Refuses
  while a game runs from the workspace or when the copy wouldn't leave 2 GB free. Before judging a look against a
  user's screenshot: `sync --settings <its .txt>`, then the sidecar's spot (`teleport` and `camera`) - and compare the
  meter's lines ("rt_hdr: histogram ... its mean") at the same camera, not another spot's.
- `game_lock.ps1 -Action acquire|release|status -Owner <name> -Game <folder>` - one game per folder. Acquire waits
  (default 8 min; prints BUSY and exits 1 if still held), refuses while a game from that folder runs, and backs up
  the deployed thug2-decomp.exe (its PDB, d3dx9_43.dll, an earlier build's dinput8.dll - those that are there) and
  thug2-decomp.ini into `<folder>\.game-lock`; release puts them back as they were - in a workspace it
  first closes a game still running from that folder (crashed, stuck or left open; recorded - "Crashes" below) and
  waits for it to go (`-ExitWaitSeconds`, default 60, then a kill), in the main install it never closes one; while a
  game from the folder still runs it refuses (exit 1: the lock kept, nothing put back - release again once it has
  exited). Under the lock you may copy your build's exe (with its PDB and d3dx9_43.dll) in - or run
  `deploy_build.ps1`, below - edit the ini, launch and close the game you started. To
  install something permanently (the lead installing main), also copy it over the `.backup` file before releasing.
- `deploy_build.ps1 -Game <folder> -Arch x86|x64 [-BuildDir <cmake build folder>] [-EditorTools <folder> | -NoEditorTools]` - puts a build into a game folder
  under its lock (refused without the lock, or while a game runs from it): thug2-decomp.exe, its PDB, the editor, and the
  DLLs the build copied beside them (d3dx9_43.dll, SDL3.dll, FFmpeg's four, gamecontrollerdb.txt) - those the build has -
  and the editor's tools folder `editor-tools\` (Import Level's Node, converters and the retail-limits DLL: `node tools/editor_tools.ts` makes
  it in `out\editor-tools`, run first unless `-EditorTools` names one; copied when its bundle.json differs; the lock
  backs the folder up whole - `$DeployedFolders`).
  **A 32-bit and a 64-bit build have the same file names, so a build goes IN PLACE of the one in the folder** (the
  folder is never both); the lock backs the same file list up (game_exe.ps1 `$DeployedFiles`), so `release` brings the
  folder back as acquired, whichever machine was deployed. Every exe / DLL is checked to be `-Arch`'s machine (default
  build folder `out\build\<Arch>-debug`). It warns when FFmpeg's DLLs for the build's machine
  (`node tools/ffmpeg/build_ffmpeg.ts --arch x86|x64`) aren't in the build folder. `run_game.ps1 -Arch x86|x64` (and
  load_check.ps1) starts nothing when the folder's exe is the other machine; without it either runs (a 64-bit one is
  announced). The TypeScript launchers (edit_level.ts, try_spot.ts...) start whatever thug2-decomp.exe is there.
- **Workspace games are muted:** `game_lock.ps1` acquire, `run_game.ps1` (so load_check and the scenic captures),
  `edit_level.ts` and `try_spot.ts` set `[features] mute_audio=1` in a workspace's ini (C:\Games\THUG2-n only -
  game_exe.ps1 Set-WorkspaceMuted / workspace_ini.ts; never the main install's). The user is at the machine.
- `run_game.ps1 -Game <folder> -Seconds N [-Keys "down,enter,shot,..."] [-Shot name] [-ShotDir dir]` - starts the game
  (the folder's thug2-decomp.exe),
  waits, takes a picture of its window, sends the keys, closes the game it started (refuses if one is already running
  from that folder). In a workspace it never takes the foreground: keys are posted to the window (KEYS_POST +
  KEYS_NO_FOCUS) and pictures taken with PrintWindow, so it runs while the user uses the PC. Pictures go to
  %TEMP%\thug2-shots unless -ShotDir. Don't pipe it into `Select-Object -First` (that stops it before it closes the game).
  `-Renderer d3d9|vulkan` writes `[Graphics] renderer=` in a workspace's ini first (Vulkan is the game's default: a
  Direct3D 9 test run says `-Renderer d3d9`; load_check.ps1 passes its own `-Renderer` on).
- **clip_frames.ts** `<clip.mp4> <out folder> [--every N | --frames a,b,c | --at seconds,...] [--crop x,y,w,h] [--scale PERCENT]
  [--game <folder>]` - frames out of a clip the clip key recorded, as `vf_<video frame>.png` plus `index.txt` / `index.json`
  pairing each with its line of the clip's sidecar (displayed frame, game frame, frame time, camera position and direction).
  The clip is decoded by the game's exe (`thug2-decomp.exe -clip-frames`, FFmpeg's decoders - no ffmpeg.exe; found next to
  the clip's `Videos` folder or in `--game`). Default `--every 60`; `--crop` + `--scale 400` looks closely at a part.
- **Commands instead of keys (prefer these):** the game's test-automation channel (src/devtools/automation.h; on in
  the workspaces - `[features] automation=1`, set by make_workspace.ps1; never on in the main install). The game reads
  `<folder>\thug2-decomp-commands.txt` once a frame and writes `<folder>\thug2-decomp-status.json` (readable while it
  runs - the log isn't). Nothing is dropped and nothing waits a fixed time: a cold start to the free-skate level select
  takes ~8 s (posted keys: ~65 s).
  - `run_game.ps1 -Game C:\Games\THUG2-4 -Commands "waitfor ready","choose menu_singlesess","choose select_skater_hmenu","choose ss_play_level","waitfor focus level_menu"`
    writes the commands before the game starts, waits until they're done (`-Seconds` is then the most it waits), takes
    the picture, closes the game. With `powershell -File` an array arrives as one string: separate commands with `;`.
    `-WaitReady`: wait for the main menu instead of `-Seconds`. `-Run <script>`: the game started with `-run <script>`.
    `-Keys` still works (after the commands).
  - `game_cmd.ps1 -Game <folder> -Commands ... [-Timeout 120] [-Shot <png>]` - more commands to a game that runs (one
    you started, under the lock); prints the result and the status. `-Status` prints only the status. Exit code 0 done,
    1 failed / refused, 2 timed out.
  - Commands (one a line, `#` comments, an id is a name or `0x<hex>`): `run <script> [name=value | flag]...`,
    `choose <id> [s]` (a menu item: its menu stepped there with pad_up / pad_down as the pad does, then pad_choose -
    waits for the item, the menu taking pad events, menu input unblocked and no loading screen; a menu id chooses its
    selected item), `focus <id> [s]`, `press <button> [frames]` (through Sio's control data: up down left right x/enter
    circle/esc square triangle start select l1 r1 l2 r2 l3 r3), `hold <button> [frames]` (the same, held for up to
    3600 frames without waiting: the next commands - a capture, a trace - run while it's down; holds of different buttons
    are held together, e.g. both triggers), `stick <x> <y> [frames]` (round T1GAP5: the left stick held at x, y - each
    -1..1, y 1 forward - for up to 3600 frames without waiting, as `hold`: steers a walking or skating skater, e.g.
    `stick 0 1 400` runs ahead; refused in net games), `wait <frames>`, `waitfor ready | frontend | ingame | pt (round MV: the `pt ref` asked for saved) |
    level <name> | menu <id> | focus <id> [s]`, `level <name>` (as -level; it waits for the front end to be up first, at most 300 s), `teleport`, `camera`, `capture` (below),
    `logtricks [count]` (a test: one trick by skater 0 over the level's trick objects - all, or the first `count` - through
    the trick object manager's log_trick_objects; the result says how many objects / clusters and changed hands: THUG2's
    own change mask crashed past 128), `rtprobe` / `colprobe` (below), `echo <text>`, `quit`. A failure or refusal
    skips the rest of the batch. After a `quit` the scripts wait for the process to exit and report its exit code
    ("the game exited (code 0) after its quit"; ok only with 0), whichever came first - the game's last status or
    its exit.
  - **Looking at one spot frame by frame** (src/game/rider/test_view.h, src/devtools/screenshot.h start_series):
    `teleport <x> <y> <z> [heading] [board] [on <object>]` (`on <object>`: x y z relative to that object's position now -
    a spot on a moving object) puts the skater there standing (walking, no momentum, on the ground below, the walk camera cut to behind it facing the heading - as `start_at` / `-at`;
    heading in degrees as the screenshot sidecar gives it; `teleport <x> <y> <z> <heading> board air <speed>` puts it on
    its board exactly at the point instead - no ground snap, in the air, moving along the heading at `speed` inches a
    second - and the game's own physics go on from there: with the grind button held (`press triangle 120`) its rail
    snap takes a rail below, a deterministic way onto a rail to test a gap, e.g. a few units above the middle of a rail
    node's segment, heading along it: `teleport -580 -40 698 270 board air 120;trace 400;press triangle 150`),
    `camera <x> <y> <z> <dx> <dy> <dz> [<vx> <vy> <vz>]` holds
    viewport 0's camera at that pose (a screenshot sidecar's [camera] lines), moved by (vx, vy, vz) every game frame
    when given (`camera off` lets go; round MV: `camera <x> <y> <z> <dx> <dy> <dz> <vx> <vy> <vz> <turn> [<frames>]`
    also turns the view about the world's up by `turn` degrees a frame, and stops the move after `frames` frames -
    the pose a function of the frames since the command, the same on every run), and `capture <frames> [folder]` saves the next 1-600 frames, every one, as
    `Screenshots\<folder>\frame_0001.png ...` with one `series.txt` (the sidecar, and each frame's game frame / vblank /
    clock). While a series runs the main loop doesn't count the capture's time, so no frame is skipped: the series is
    the game's frames 1/60 s of game time apart. `capture <frames> [folder] afterload` starts at the first frame drawn
    after the next level's loading screen (not the front end's) and is done at once (armed): with `-Level`, a level's
    first frame onward (a `camera` given before the load holds through it). Script command too:
    `TeleportSkaterStanding pos=(x, y, z) heading=f`.
    `clip start` / `clip stop` start and stop the clip recorder as its key does (F4; src/devtools/clip.h): `Videos	hug2_<time>.mp4`
    (the picture the screenshot key takes, at `[features] clip_scale=` percent of its size, `clip_fps` / `[demo] video_fps` a
    second, repeating the last frame when the game is slower) and a sidecar `.txt` of the same name: the game's state at the
    start and the stop, the frames written / dropped, the cost, and a line per displayed frame - `frame`, `vf` (the video frame
    it first shows in), `time_s`, `game` (the game's frame), `dt_ms` and the camera's position and direction.
    `screenshot` takes one picture as the screenshot key does (the picture, its sidecar and the folder's work are on a
    worker thread; the log's "screenshot: saved" line).
    In photo mode (`console photo on`, `console photo at <x> <y> <z> <yaw> <pitch>` - the game held, the HUD and the skater
    hidden) only `console`, `echo`, `screenshot` and `wait <frames>` run; a wait counts the held frames drawn, so the
    picture settles before the screenshot (`console photo at ...;wait 300;screenshot`).
    E.g. the user's screenshot spot, still and drifting sideways:
    `-Level foun -Commands "waitfor level foun 150;teleport -4087.3 -390 2386.6 -177.3;camera -4080.9 -293.7 2523.3 -0.044 -0.311 -0.949;wait 60;capture 120 still;camera -4080.9 -293.7 2523.3 -0.044 -0.311 -0.949 0.05 0 0;capture 120 side"`.
  - **One ray, two ways** (ray tracing's check against the game's collision): `rtprobe <x> <y> <z> <dx> <dy> <dz> [max]`
    traces the ray from (x, y, z) along (dx, dy, dz) up to `max` (default 100000) through the ray-traced scene's last
    TLAS (renderer=vulkan with `[Graphics] ray_tracing=1`; src/gpu_vulkan/vulkan_rt_scene.h) - the result is
    `hit <distance> instance <i> mesh <id> material <id> primitive <p> point <x y z>`, `miss`, or `no scene` (no ray
    tracing, or no frame built yet). `colprobe` takes the same arguments and casts the game's own collision feeler
    (static collision and movable objects, src/engine/render/probe_ray.h): `hit <distance> point <x y z> normal <x y z>
    face <f> object <checksum> terrain <t>` (t: the face's terrain, an index into Terrain_Types) or `miss`; in a level only. Both are read from the status file's `result`.
  - **Goals and competitions:** in a level the status file's `goals` lists every goal of the level, a line each (its
    name or `0x<checksum>`, then only the words that hold: `competition`, `active`, `paused`, `won`, the time left,
    `clock` for the one the HUD's timer shows), and `competition` the competition under way (`run <n> place <p> judges
    <five scores> points <the last run's> board <name>:<points> ...`, `*` marks the player). `score <points>` adds
    points to the skater's score as if skated (the run's total - what a competition's heat is judged on); its result
    is the new total. `goal <name>` starts one of the level's goals as its giver does when the skater takes the offer
    (the giver's accept script - THUG2's goal_accept_trigger or the career's own, THPS4's thps4_goal_accept_trigger -
    with the goal's params and force_start; a locked goal unlocked first, said in the result); its intro plays as the
    giver's does (skip it with `press x`).
    `bail [script]` makes the skater bail (its script goes to `script`, default DoingTrickBail - in a career with a
    script prefix the career's own), as a real bail would: what a goal does after a bail, without skating one.
  - **Following the skater:** `trace <frames>` writes `<folder>\thug2-decomp-trace.txt` - a line every game frame
    for the next 1-36000 frames: frame, position, velocity, the up row's y, the SkaterState state (0 ground, 1 air,
    2 wall, 3 lip, 4 rail, 5 wallplant) and physics (0 skating, 1 walking), bailing, doing a trick, the combo so far
    and its multiplier, the score's +0x20, and the last ground face's flags and collision object (each followed by a
    `  bits ...` line: the position's and velocity's floats as hex, to compare two runs bit for bit); each `teleport`
    while it runs adds a `# teleport ...` line. `trace <frames> objects` also writes
    `<folder>\thug2-decomp-trace-objects.txt`: each frame a line for every object with a motion or rigid body
    component (kind m / r / b both) - frame, id, position, velocity, the at row of its matrix. It's done at once and runs on under the next commands, so
    `teleport <x> <y> <z> <heading> board;trace 600;press up 60;wait 300` pushes off and records the ride (a manual:
    `press up 2;press down 2`; `run client_toggle_cheat cheat_flag=CHEAT_PERFECT_MANUAL on` holds its balance).
    `node tools/game/trace_summary.ts <trace.txt> [--every N | --trials]` gives the runs of one state (where, the
    highest point, the top speed), the frames where the skater bounced off something, stopped, bailed, ended or lost
    a combo, was in the air for 3 frames or less, or crossed onto another collision object; `--trials` a line per
    ride between teleports (riding at quarter pipes).
  - `node tools/pipeline/run.ts lib/frame_diff.ts <series folder> [--threshold N] [--region name:x,y,w,h]... [--heatmap out.png]`:
    how much a series flickers - per pixel the frame-to-frame changes over the threshold (summed |dRGB|, default 24),
    the share of pixels that flicker (>= 2% of the steps) per region, the mean difference, and a heat map. With the
    camera still only animation changes pixels; with a slow drift surfaces change a little and z-fighting / crawling
    ones a lot.
  - Status: frames, ready, main_menu, where (front_end / level), paused (the pause menu up), live_paused (the world running behind it), loading, level, game_mode, focus (the focused
    elements' ids), selected (the focused menus' items), lines_read / lines_done, current, last, result, errors,
    refusals. Unknown ids show as 0x<hex>: name them in a `waitfor` once and they're shown by name.
  - **Never online:** `run` refuses the network / online scripts (every script of the game's net files, and names with
    net / online / internet / lobby / login / buddy / homie / gamespy / network / server / join / host / lan), `choose` /
    `focus` / `press` refuse items whose ids or event handlers lead there (MULTIPLAYER, Network / Online Play...), and
    nothing but wait / echo / quit runs while the game is online or in a network game mode. The tables are generated:
    `node tools/game/make_automation_tables.ts` (reads the game's loose scripts) -> src/devtools/automation_tables.inc.
  - With the channel on, the game also keeps drawing while its window is in the background (PrintWindow pictures show
    the current frame; without it the main loop stops drawing when the window loses the focus).
- `node tools/game/renderer_parity.ts run <plan.json> --game C:\Games\THUG2-<n> --out <folder> [--runs N]
  [--renderers d3d9,vulkan] [--groups a,b] [--build <folder>] [--exp-build <folder>] [--owner <name>]
  [--set Section.key=value]... [--pictures]` - the two renderers side by side: for each run, renderer and group of the
  plan (`renderer_parity.json`: the five smoke levels' spots, the new front end's menus, the level editor, a frame-time
  run per level), the workspace's ini written with `[Graphics] renderer=` and the plan's / --set's values, the game started
  through run_game.ps1 and the group's spots captured with the automation channel (`teleport`, `camera`, `capture 1` -
  the frame the screenshot key would save) into `<out>/<renderer>/run<k>/<spot>.png`. The whole run holds the
  workspace's lock (game_lock.ps1 with `--owner`; --build's thug2-decomp.exe, .pdb and d3dx9_43.dll copied in, all put
  back at the release). Workspaces only - it refuses any other folder. Groups: `spots` (each its commands, then a
  capture), `commands` (with `capture <n> <name>` lines of their own: the front end), `window` (the window's PrintWindow
  picture at full size after `seconds` - the level editor, where the channel stops), `collect` (the .png / .ppm files a
  measuring build writes into the `{dir}` its `env` names: movie and loading-screen frames; `exp` groups run
  `--exp-build`'s exe), `frametime: <frames>` (that many frames timed from the status file, polled every 100 ms, and the
  Vulkan log's "ms a frame" line; the status counts the game's frames, not the presented ones - a measuring build's "exp-frames" lines time those). Then `compare`:
  `node tools/game/renderer_parity.ts compare <folder> [--threshold 8] [--grow 1] [--pictures]` - per picture name, each
  renderer's noise (the pixels that differ by more than the threshold between any two of its runs), the union grown by
  `--grow` pixels, and run 1 of each renderer compared outside it: the mean channel difference, the mean signed one
  (Vulkan minus Direct3D 9), the largest, the pixels over the threshold, their bounding rectangle and the three 80x80
  cells holding most of them; also the same over every pixel. `report.txt` / `report.json`; `--pictures` writes
  `sbs/<name>.png` (Direct3D 9 | Vulkan | the difference x4, the noise mask blue).
- `node tools/game/water_survey.ts [--game <install>] [--levels AU,BA,...]` - which of the levels' materials `[Graphics]
  rt_water` shades as water, read from the level files (nothing run): every moving material (a UV wibble or a texture
  animation), whether it counts (render_pc/water_materials.cpp's rule and the shader's test of its texture's mean colour -
  not warm, near white or near black), the mean colour, its meshes' bounding box and how flat it is.
- `node tools/game/light_volume_survey.ts [--game <install>] [--levels TR,BA,...] [--near]` - the levels' light volumes
  (src/engine/gfx/rt_lights.h light_volume: the cones and pools of light the artists drew under lamps, hidden while
  relit and no surface for rays), read from the level files of the game and its overlays (nothing run); `--near` also
  lists the meshes one test keeps out (a dark texture, a moving one).
- `node tools/game/shine_mask_survey.ts [--game <install>] [--levels TR,BA,...] [--list]` - (round SHINE) the levels'
  environment-mapped glass not painted into its texture, by the class its meshes take for rays
  (src/engine/gfx/rt_surface_class.h reflection_class_on): a shine mask's coat on a solid mesh, glass on a seen-through
  one - meshes and materials per level (`--list` names them); read from the level files, nothing run.
- `node tools/game/world_paint_audit.ts [--game <install>] [--levels sch,BO,...] [--rows] [--hist <file>]` - (round
  RAILCOLOUR) the world meshes coloured by their vertex colours and the world-paint rule's verdict on each region
  (src/engine/gfx/rt_world_paint.h), before and after the paint's cone: regions painted per level, added and taken away;
  `--rows` lists them, `--hist` writes every coloured, rare region's measures; read from the level files, nothing run.
- `node tools/game/water_check.ts run --game C:\Games\THUG2-<n> --out <folder> --build <x64 build folder>
  [--settings <ini>] [--levels BA,AU,BE,NO,SE] [--configs off,on] [--set Section.key=value]...` - the water spots of five
  levels (the open sea, harbours, a canal, a river, a pool, a shoreline close up) with `rt_water=0` and `1` over the
  user's [Graphics] (the main install's ini, read only - the window's keys the workspace's), under the workspace's lock,
  the build deployed: `<out>/<off|on>/<spot>.png`, each level's log, and report.txt - the frame profile's device
  milliseconds a frame with the camera held on the level's first spot (1800 frames; the last 20 s averaged).
  `--timed <frames>` (0: none), `--spots <file.json>` (a list of `{level, spots: [{name, camera}]}`) - other spots.
- `node tools/game/first_frame_check.ts run --game C:\Games\THUG2-<n> --out <folder> --build <x64 build folder>
  [--settings <ini>] [--levels BO,AU,z_dt,foun] [--set Graphics.key=value]...` - the first frame after a load
  (docs/design/vulkan.md "The first frame after a load"): under the workspace's lock, the build deployed, each level
  started with `-Level` and a camera held through the load, `capture 61 ... afterload`; `on` the [Graphics] of
  `--settings` (default the main install's ini, read only; the window's keys left as the workspace's), `off` the same
  with ray tracing and every `rt_` effect off. Then `compare <folder> [--threshold 12] [--grow 2]`: frame 1 against
  frame 60 outside the noise (`off`'s frame 1 / 60 and `on`'s frames 50 - 60): at most 0.5% of the pixels changed and a
  mean difference of at most 0.6; the log's new-world line before the series' first frame; the times reported.
- `node tools/game/rt_shadows_check.ts run --game C:\Games\THUG2-<n> --out <folder> --build <x64 build folder>
  [--baseline-build <folder>] [--groups foun,BO] [--runs 2] [--owner <name>] [--set Graphics.rt_shadow_strength=0.5]...
  [--expect shadows|none]` - ray-traced sun shadows (`[Graphics] rt_shadows`) in the game: under the workspace's lock,
  the x64 build deployed (deploy_build.ps1 -Arch x64), the spots of `rt_shadows.json` (renderer_parity's five levels)
  captured with `ray_tracing=1` and `rt_shadows=0` / `1` (and `--baseline-build`'s exe as the workspace's ini has it)
  into `<out>/<off|on|baseline>/run<k>/`, then compared outside each configuration's run-to-run noise. `--expect shadows`:
  the shadows only darken (at most 0.1% of the pixels lighter), at most 80% of a picture darkened and at least 0.5% in
  some spot, the darkened pixels' median brightness ratio from 1 - strength - 0.2 to 0.9 (where 1% or more is
  darkened), the sun lined up with the level's bake (over every spot, the pixels `off` shows darker - under its Otsu
  threshold - darkened at least 1.5 times as often as the brighter ones), a level whose bake shows no sun (the log's
  "rt: the baked sun: none") unchanged, the `on` logs showing the pass (or that "none") and no skip; the share of the
  darkened pixels in the picture's lower half is reported. `--expect none` (no
  acceleration structures yet): on and off the same, the pass logged as skipped. The baseline: off and baseline the
  same. `compare <folder>` does the comparison again; report.txt / report.json, exit 1 on a failure.
  `--effect ao` (both commands): ray-traced ambient occlusion (`[Graphics] rt_ao`) instead - `rt_ao=0` / `1` with
  `rt_shadows=0`; `--expect drawn` (= `shadows`): the occlusion only darkens (at most 0.1% lighter), at most 60% of a
  picture darkened and at least 0.5% somewhere, at most 0.1% darker than full occlusion leaves (1 - `rt_ao_strength` -
  0.05: a NaN or runaway value shows as black), the darkened pixels' median ratio no lower than 1 - strength - 0.2, the
  `on` logs showing "rt_ao: the first ambient occlusion pass" and no skip. After R2: `node tools/game/rt_shadows_check.ts
  run --effect ao --expect drawn --game C:\Games\THUG2-<n> --out <folder> --build <x64 build> --baseline-build <main's
  x64 build> --groups foun,BO`.
  `--effect reflections` (both commands): ray-traced reflections (`[Graphics] rt_reflections`) - `rt_reflections=0` /
  `1` with `rt_shadows=0`, `rt_ao=0`; `--expect drawn`: per spot by its group's `on` log - where the pass ran ("rt_reflections:
  the first reflection pass"), at most 60% of the picture changed (lighter or darker) and at most 0.1% turned black (a
  NaN, a missing texture); where the level has nothing reflective ("nothing reflective in the scene"), on and off the
  same; at least one group drew reflections and some spot changed by 0.1% or more; no "couldn't" line.
  `--effect hdr` (both commands): HDR rendering and tone mapping (`[Graphics] rt_hdr`) - `rt_hdr=0` / `1`, the rest of
  the ini as the workspace has it (`--set` reaches both: `--set Graphics.rt_exposure=1` changes only `on`,
  `--set Graphics.ray_tracing=1 --set Graphics.rt_shadows=1 ...` puts the ray-traced effects on float targets in both);
  `--expect drawn` (the defaults): per spot at most 0.1% of the pixels changed by more than 12 in a channel and the
  mean at most 1.0 (the shoulder takes white to ~247; a material pass above 1 no longer clipped before the next
  multiplies it changes a few pixels more), the largest and the mean reported; `--expect brighter` (exposure raised): at most 0.1% darker or turned
  black, pure-white pixels growing by at most 10 points of the picture, some spot +2 or more on average. Both: the `on`
  logs show "rt_hdr: the first tone-mapping pass", the `off` ones none; each configuration's frame times (the Vulkan
  "ms a frame" lines) reported. With `--baseline-build <main's x64 build>`, off against main's build: at most 0.1%
  changed. E.g. `node tools/game/rt_shadows_check.ts run --effect hdr --game C:\Games\THUG2-<n> --out <folder> --build
  <x64 build> --baseline-build <main's> --groups foun,z_dt,BO`.
  `--effect fog` (both commands): volumetric fog and light shafts (`[Graphics] rt_fog`) - `rt_fog=0` / `1` with
  `rt_shadows=0`, `rt_ao=0`, `rt_reflections=0` (`--set Graphics.rt_fog_mode=1` etc. for the other settings);
  `--expect drawn`: the picture's mean luma change at most 40 (the share changed is reported), at most 0.1% turned black (a NaN, garbage) and 0.5% turned white
  (the fog or the sky blown out); every `on` log shows "rt_fog: the first fog pass" (or "the level has no fog"), at
  least one group drew the fog, no "couldn't" line; the passes' device time from the logs ("rt_fog: the passes take")
  in the report.
  `--effect gi` (both commands): one-bounce indirect light (`[Graphics] rt_gi`) - `rt_gi=0` / `1` with `rt_shadows`,
  `rt_ao`, `rt_reflections` 0; `--expect drawn`: the bounce only adds light (at most 0.1% darker, 0.1% turned black, 0.1%
  lighter by more than 112 in luma - a NaN or runaway value), at most 80% of a picture brightened and at least 0.5%
  somewhere; a level whose bake shows no sun ("rt: the baked sun: none") unchanged; over every spot the baked-dark pixels
  brightened more often than the baked-bright ones (more in the shade); the `on` logs showing "rt_gi: the first indirect
  light pass" and no skip. `--set Graphics.rt_gi_rays=4` etc. try the other settings; the passes' device time is in the
  logs ("rt_gi: <x> ms a pass on the device").
  `--effect tess` (both commands): smoothed curves (`[Graphics] rt_tessellation`) - 0 / 1, the rest as the ini and --set
  have it; the plan's `qpsch` and `qpBO` groups (`--groups qpsch,qpBO`: sch's quarter pipe still and with the skater
  riding up it, fences, barriers, a taxi; BO's start, cannons, statues). `--expect drawn`: the mean luma change at most 6,
  at most 0.1% turned black (a hole) or white (the sky through a crack), some spot changed by 0.05% or more; the `on`
  logs show "rt_tessellation: on" and a "meshes smoothed" line, the `off` ones neither; the levels' smoothing totals and
  the frame times reported.
  `--effect relit` (both commands): the relit mode (`[Graphics] rt_relit` - the level lit again from its relit data,
  engine/gfx/draft/rt_relit.h; the data made first by relit_bake.ts below) - 0 / 1 with `ray_tracing=1`, the other effects as the ini and --set have them; `--set` reaches
  the baseline too (main's build with the same look: `off` must be it). `--expect drawn`: the mean luma change at most
  20 and the mean (signed) within 6 levels, at most 0.1% turned black and 0.5% white; a level whose bake shows no sun
  changed at most 0.1%; the `on` logs show "rt_relit: ... meshes written" (or "the bake shows no sun"), the `off` ones
  no `rt_relit:` line; the analysis's lines and the frame times reported.
  `--effect pbr` (both commands): per-pixel lighting and surface maps (`[Graphics] rt_pbr`) - `rt_pbr=0` / `1`, the rest
  of the ini as the workspace has it with `--set`'s values (the user's look: `--set Graphics.ray_tracing=1 ...`); make
  the workspace's maps first (`node tools/pbr_maps/pbr_maps.ts make --game <workspace> --levels foun,z_dt,bo,...`,
  under its lock; `remove` after). `--expect drawn`: the mean luma change at most 25, at most 0.1% turned black and 2%
  white, some spot changed by 0.5% or more; the `on` logs showing "rt_pbr: per-pixel lighting on" and maps attached,
  the `off` ones neither; each configuration's frame times reported.
  `--effect upscale [--upscaler dlss|fsr|auto[:dlaa|quality|balanced|performance|ultra]]` (both commands): upscaling
  (`[Graphics] upscaler`) - `off` upscaler=off (the window's size, the workspace's msaa), `on` the `--upscaler` given
  (fsr:quality by default), the rest as the ini and --set have it. compare: per spot, `on` against `off` - PSNR (at
  least 20 dB) and SSIM (luma, 8 x 8 windows), at most 0.2% turned black; each configuration's frame time; the `on`
  logs must show "upscaler: the first frame upscaled by" and no failure, the `off` ones no upscaled frame.
- `node tools/game/light_units.ts census --game <folder> [--json <file>] [--levels a,b]` - every level's lamps (cd, lm, surface
  cd/m^2, reach before / after and the light at the old reach), emitting triangles and fog (extinction per metre,
  visibility) through the one physical-unit conversion (docs/design/vulkan.md "Round UNITS"); only reads the folder.
- `node tools/game/light_audit.ts walk|capture|compare|html|textures ...` - the light energy audit (docs/design/vulkan.md
  "Each light counted once"): `walk --game C:\Games\THUG2-<n> --build <x64 build> --out <folder> [--levels BO,BE,LA,NO,nj
  | all] [--restarts 4]` loads each level in a game of its own, takes the census there (`console rt census`: the world's
  meshes by what lights them - relit with its light stream, kept bake and why, not relit and why, the sky's, hidden -
  and the objects', models' and particles' ways a frame) and walks its first restarts (`console restart`: F8's) - their
  places into `<out>/spots.json`, the census into `<out>/census/<level>.txt`; `capture ... --config bake|full [--tag
  name] [--probe]` stands the skater at each place (teleport, the game's camera) and captures it - `bake`: rt_relit and
  every ray-traced light off, `full`: relit with rt_shadows, rt_ao, rt_gi, rt_lights=auto - both at tod=level with the
  effects that don't light off; any build (no console command needed); `--probe` logs `rt probe` on a 4 x 3 grid of each
  picture; `compare <out> --a <tag-config> --b <tag-config>` - each region's brightness ratio (whole, lit, shade,
  corners, lamps, the skater's box) with limits, heat maps and the worst cells (with the nearest probe's mesh and
  material); `html <out>` a self-contained page; `textures --game <folder> --out <folder>` every level's textures by
  their file's alpha against how the levels draw them (nothing run). Workspaces only, under the lock, muted.
- `node tools/game/tess_gap.ts run --game C:\Games\THUG2-<n> --build <x64 build> --level <name> --at x,y,z,heading --out
  <folder> [--set S.key=v]...` - how far the drawn surfaces are from the collision with `rt_tessellation` 0 and 1: under
  the workspace's lock, the build deployed, the level loaded twice (`ray_tracing=1`), the skater stood at --at and a fan
  of rays (every 10 degrees round, four pitches down, from 150 units over him) cast with `colprobe` and `rtprobe`; per
  ray hitting a slope (the collision's normal 0.2 - 0.97 up) on the same surface both ways, the gap along its normal
  (positive: the drawn surface behind the collision - the wheels float; negative: they sink). Fails when the smoothing
  moved a surface more than --cap (2). `report <folder>` reads the logs again. E.g. sch's quarter pipe: `--level sch
  --at 960,-440,2550,90`.
- `node tools/game/frame_bench.ts run --game C:\Games\THUG2-<n> --out <folder> [--build <x64 build>] [--settings <ini>]
  [--levels BO,AU,z_dt,sch,foun] [--seconds 30] [--runs 1] [--samples] [--no-lock] [--owner <name>] [--set S.key=v]...` -
  frame times in the game (`[debug] frame_profile`, src/platform/frame_profile.h): under the workspace's lock (`--no-lock`:
  you hold it), --build deployed (without it the folder's exe), the [Graphics] of --settings (default the main install's
  ini, read only; the window's keys the workspace's own but its ResolutionX / ResolutionY - the size drawn at, the
  user's target: `--set Graphics.ResolutionX=1920` etc. for another) and `--set`'s. Each level is started with `-level` and driven by the automation channel - pushing forward, an ollie and a
  turn every five seconds for --seconds - then quit (the logic is a fixed step a loop: each run is the same). Per run
  `<out>/<level>/run<k>/`: frames.jsonl (a line a loop: drawn, loading, its time, its work - less the pacing wait - and
  each phase's milliseconds), game.log, and with `--samples` samples.txt and samples-named.txt (the main thread's
  samples by function, named with the PDB: over every loop, each busy phase, and the hitches - loops whose work passed
  33 ms - alone). The report (also `report <folder>`): per level and run the drawn frames a second, their spacing (average,
  99th percentile - the "1% low" -, the worst, the hitches over 33.4 ms) and a drawn loop's work and phases, from 120
  loops after the level's loading screen; the size drawn at (from the log); and a present's budget - the measured loops'
  wall time over the frames presented, split into rows that add up to it (the step's work, the 60 Hz wait, the frames'
  recording on the CPU, the waits for the frame slot - the device - and the swap chain, the time outside every phase)
  with the device's span of the frame and its passes' own times beside them. ("A drawn loop"'s phases add up every
  frame the loop presented - its render-only frames too - and its rate counts the steps drawn, not the frames shown.)
  `compare <before> <after>` puts two folders' median runs side by side.
  `--front-end` (round FPSBRIDGE, with `--scenario`): the game started at its front end, no `-level`, the file's commands
  as written - a level reached through its menus, e.g. `tools/game/scenarios/ported_career_bridge_court.txt` (a ported
  career begun by its menu script).
  `--scenario <file>`: the file's automation commands (a line each, `#` comments) instead of the skating, then quit -
  e.g. `tools/game/scenarios/live_settings_soak.txt` (with `--set Graphics.tod=night --set Graphics.tod_cycle=off
  --seconds 330`): the time of day set by hand four times, its clock started, the characters' shading changed six times
  (`console set <key> <value>`: any setting written to the ini and put to use as the Options screen does), then
  two minutes left alone with the clock running.
  `--spots no,ba,bah,tr [--tods noon,night]` (round PERF - the bench every performance round uses): each scene_bias.ts
  spot at each time of day (`[Graphics] tod` from the start: no relight inside the measured frames), the game's random
  sequences seeded, the skater placed and the camera held at the spot's pose, 600 frames to settle (reservoirs, caches,
  Ray Reconstruction), then --seconds measured between two `echo bench measure` marks; per run `<out>/<spot>_<tod>/run<k>/`
  and in the report (its loops from the settled frames on - `report` with `--skip 840`) the device's time a pass over the
  measured frames, own and inclusive, largest first (the log's `gpu pass:` lines between the marks). Use the main
  install's [Graphics] at the size it plays at (`--set Graphics.ResolutionX=2560 --set Graphics.ResolutionY=1440`), with
  no other GPU work running (a shader sweep, another game) - say so beside any number taken with it.
- `node tools/game/soak_check.ts <game.log>` - whether a session stays as fast at its end as at its start: the
  renderer's windows (frame time, uploads, the ray-traced scene's BLAS builds and why they were asked for) over the level
  the session spent longest in, its last third against its first; exit 1 when one grew past 1.5 times (plus a little),
  or when the game stalled: the stall watch's `stall:` lines (always on - a main-loop loop past 1 s with no loading
  screen up, logged with its phase and the main thread's stack as module+0xRVA for `node tools/symbolize.ts`) or the
  device watch's `vulkan: frame N has waited X s for the device`. The guard of the live-settings soak above, and of
  `tools/game/scenarios/college_tod_cycle_soak.txt` (`--levels BO --seconds 900`: a minute in Boston, then College for
  ten minutes, skating and idle, a day every two minutes - the College freeze's scenario).
  `tools/game/scenarios/boston_disk_soak.txt` is the disk-I/O guard (`--levels BO --seconds 700`: ten minutes in Boston,
  a 12-minute day, a screenshot every 30 s) - run it while `powershell -File tools\game\disk_hammer.ps1 -Folder
  <a folder on the game's drive>` keeps the disk busy: the main loop never waits on the disk (the log, the status and
  command files, the screenshots are written by threads of their own), so no frame spacing past 100 ms after the
  load, no `stall:` line, no `log: N lines dropped`.
  Several games on the machine (other workspaces) share its processor and GPU: take `--runs 2` or more and compare
  medians.
- `node tools/game/rt_contract.ts run --game C:\Games\THUG2-<n> [--build <folder>] [--arch x64] [--renderers vulkan,d3d9]
  [--scenarios levels,anteara] [--owner <name>] [--out <folder>]` - ray tracing's contract checked in the game
  (src/devtools/rt_check.h, `[debug] rt_contract_check=1`): under the workspace's lock, --build deployed
  (deploy_build.ps1), then per renderer `levels` (BO with the skater pushed off and riding, then LA, SE and foun loaded in
  turn, riding in foun; the frame record dumped as JSON) and `anteara` (Anteara Mod's BO, loaded from the main menu - with `-level` its start-up never finished - riding). Each run's log and
  `rt-frame-<renderer>.json` go to --out (default `out\rt-contract`); a run fails on any `rt-check: VIOLATION`, no
  frame or draw checked, or a crash. `node tools/game/rt_contract.ts read <log>` reads one log the same way.
- `keys.ps1 -ProcessId <pid> -Keys ...` - the key sender run_game uses (scan codes posted to the window: SendInput
  doesn't reach SDL). Keys: down, up, left, right, enter, esc, `pause` (4 s), `shot`, `hold:<key>:<ms>`,
  `now:<key>`, `ctrl:<key>` (the mouse commands only work with the game in front - not in workspaces).
- `window_shot.ps1 -ProcessId <pid> -Path <png>` - one game window with PrintWindow, also in the background.
  `game_shot.ps1 -Path <png>` - the game's window while it's in front. **Never capture the whole screen.**
- **The demo viewer from a test** (docs/demos.md "The viewer"): `run_game.ps1 ... -Extra -demo,<name>,-viewer` (or
  `-Commands "console demo view <name>"` in a level), then `game_cmd.ps1 -Commands "console viewer seek 300"`,
  `"console viewer status"` (frame, paused / playing / seeking, camera, keys, the last seek's time and rate), `console
  viewer pause | play | step [n] | speed <x> | camera free | free <x> <y> <z> <yaw> <pitch> | key add | export [file] |
  exit`. While the viewer is paused the game's logic doesn't run - and with it the automation channel's own frame - so
  only `console` and `echo` lines run then (the others wait for a frame that runs; `wait <frames>` counts logic frames:
  don't wait while it's paused). A playback's drift is in `thug2-decomp-demos\<demo>.play.run.json` once it reaches the
  demo's end (each seek back starts the run's check again). `console compare on | off | set <key> <value> | status` is
  the split comparison (`[Graphics] compare_split`, `[Compare]`).
- **The simulation check** (docs/design/simulation-rate.md "The proof"): `node tools/game/sim_check.ts --game
  <workspace> [--fps 0,120,144,240] [--load 0,7]` plays each demo in `tools/game/sim_reference` at each `[Graphics]
  max_fps` (ini put back after each run) and compares every frame's simulation state - `<demo>.play.state.txt`: hashes
  of the skater's, the moving objects' and the random streams' bits, the clock, and (since 2026-11-17) every skeleton's
  bones with the animation LOD counters - with the reference, bit for bit. `--load` runs
  each again with `[debug] load_test=N` (a 30 ms stall every Nth loop: late, undrawn steps - "Determinism under
  load"); the report shows each run's late steps. Exit code 0 when every frame of every run matches. `--record` makes the max_fps=0 run the new reference (only from the build the reference is meant
  to be: main before a change). Every run (and --record) is played with the reference's settings set in the ini
  (`REFERENCE_SETTINGS`: `[features] thaw_bmx=0` - THAW's BMX parks a bike, a NOT ORIGINAL moving object, beside the
  skater at the start, so the objects' hash parts from frame 30 -, `anteara_mod=0`, `start_level` / `start_at` /
  `edit_level` empty); the report names those the workspace had otherwise. Ray tracing, the time of day,
  `lod_distance_scale` / `draw_distance_scale` and the scripts mode leave the references equal. Workspaces only, under the lock. The report names the scripts the workspace ran;
  `--scripts qb|ts` refuses a workspace that runs the other (switch with `node tools/qbjs/unpack_game.ts` and
  `[features] ts_scripts=1`, or `--restore`) - a change to the scripts' runtime is checked in both ("QB and TypeScript
  scripts"). `--trace` also writes each run's simulation trace (`trace.txt`: `-demo-trace`, every script command with
  its arguments, every random draw with its script and callers, each check point's moving objects). `--rules
  single,net` (default both): each demo is played under both rules of the objects' dormancy - the single-player rule
  (references `sim_reference/<demo>.state.txt`) and the net game's, the original's dormancy by distance
  (`-demo-net-rule`, honoured only in a test workspace; references `sim_reference/net/<demo>.state.txt`, runs in
  `net-<rate>` folders) - the guard that online / LAN play stays the original's simulation ("Objects' dormancy").
  `--record` records both sets.
- **Two simulation traces compared**: `node tools/game/sim_trace_diff.ts <trace A> <trace B> [--context 8] [--skip
  <regex>]` - the first entry where they part (callers left out of the comparison; `node tools/symbolize.ts --pdb-dir
  <build> <offsets>` names them), e.g. one demo with QB and with TypeScript scripts.
- **A replay checked** (docs/demos.md "Replays as proof"): `node tools/game/verify_replay.ts <demo> [--game
  <workspace>] [--json]` - who recorded it (the skater and its profile hash), when, the build, the level, and its seal
  (intact, none, or what was changed after recording and in which frames); `--game` plays it again in that workspace
  (`-demo <name> -demo-quit`, muted) and compares the run with its recorded check points. Exit code 0 intact (and the
  same), 1 changed or parted, 2 no seal. Workspaces only, under the lock.
- `run_game.ps1 ... -Level <name>` - the game started with `-level <name>`: straight into free skate in that level
  (`foun`, `z_dt`, `BO`, `Load_TR`...; src/game/front_end/start_level.h - also `[features] start_level=` in the
  ini). No keys needed, the overlay untouched. Keys: F8 restart tester; with `debug_mode=1` F9-F12, Home, Tab, T
  (src/engine/sys/debug_mode.h).
- `node tools/game/edit_level.ts [<level>] [--game <folder>] [--list]` - for the user: no level lists the installed
  levels by game (load names and names); a level starts the game with `-edit <level>` (free skate there, intro movies
  skipped, the level editor opened once it's up - also `[features] edit_level=`). Refuses while a game runs from that
  folder; never closes one. Not for agents' test runs (no lock, no workspace handling).
- `node tools/game/try_spot.ts <level> <x,y,z[,heading]> [--game <folder>]` - for the user: the game started with
  `-level <level> -at <spot>`: free skate there, and once the level is up the skater stands still at the spot (on the
  ground below it, facing `heading` degrees: 0 = +z, 90 = +x; src/game/front_end/start_level.h - also
  `[features] start_at=`). `--game` goes before a spot that starts with a minus. `--list collfix` prints the spots in
  `spots.json`'s list `collfix` (in front of THUGPRO's collision overlays in the THPS3 ports)
  with each one's command; `--list collfix <n>` starts the n-th. Refuses while a game
  runs from that folder. In a workspace run, `run_game.ps1 -Level` plus the automation channel's `teleport` does the
  same.
- `node tools/game/apply_layout.ts <layout.txt> | --level <name> [--game <folder>] [--out <folder>] [--dry-run]
  [--install [--allow-main]]` - bakes a level editor layout into a copy of the level's .scn.xbx / .col.xbx / .qb
  (default out\baked\<level>; `--install` writes the game folder's overlay - a workspace; the main install only with
  `--allow-main`, the user's own runs). Lists what isn't baked (level properties, trigger records) and every edit that
  breaks THUGPRO online parity. Header of apply_layout.ts has the record-by-record meaning.
  `--install` first backs up every file it replaces into `<game>\thug2-decomp-bake-backups\<level>\<time>`;
  `--uninstall --level <name>` puts the newest backup back (deleting files that install made) and removes it, so
  repeating it undoes the installs one by one (tools/game/bake_backup.ts).
- `node tools/game/boot_level.ts <level> <folder>` - TEST ONLY, superseded by `-Level`: patches the installed overlay's SKATE NOW to
  load a level in free skate. `make_menu_level.ts --game <folder>` puts the real one back.
- `node tools/game/sky_survey.ts [--game <install>] [--levels AP_Sky,can_sky] [--meshes]` - every sky scene's meshes
  (THUG2's and the data overlay's) read offline and told apart as the renderer's sky does (engine/gfx/sky_parts.h):
  painted sky, glows, clouds and scenery, with each mesh's facts (holes, faint share, standing share, where it lies).
- `load_check.ps1 -Game <folder> -Levels a, b, ...` - run_game -Level for each level in turn, then reads the log:
  `<level> : running after 50 s; responding=True loaded=True CComponent=<in use>/peak <peak>/<count> CStruct=...` or
  the errors (the pools: the log's `script pools in use in <level>` line, written once the level is up -
  src/game/front_end/start_level.cpp; and any `pool ... full` / `80% full` line).
- `start_level_check.ps1 -Game <folder> [-Levels BO,bo,LA] [-Anteara 0,1] [-Runs 1] [-Seconds 90]` - the game started
  with `-level <name>` for each level name (as typed: BO and bo both) and each `[features] anteara_mod` value: each run
  passes when the automation status is in that level, not loading, within -Seconds; else the log's tail is printed and
  the game closed. The scripts as the folder has them (unpacked by tools/qbjs/unpack_game.ts: set `ts_scripts=1`
  yourself). Exit code: the runs that failed.
- A game that hangs (its window stops responding, the loading screen drawn on and on):
  `python -I tools/standalone/first_fault.py <exe> <folder> --seconds 60 --stacks-at-end -- -level <name>` runs it
  under the debugger and, when the time is up, prints every thread's calls (the main thread first) - a 64-bit build.
- `node tools/game/heap_report.ts <log> [<second log>]` - the memory manager's heaps once each level was up (the log's
  `memory heap in <level>:` lines: region, use, peak and blocks of every heap, src/engine/memory/memory_report.h) as a
  table; with two logs (a 32-bit and an x64 build's) side by side - each heap's region and peak in both, the growth
  and the room left; a peak within 10% of its region is marked TIGHT.

Reference sources the agents read (re-fetch anonymously if needed; none of their code is in the repo except where
the THIRD_PARTY_NOTICES.md files - the decomp's, the content pipeline's and the converters' - say): https://github.com/Morten1337/thps-formats (MIT), https://github.com/denetii/io_thps_scene
(no licence: documentation only), https://github.com/Morten1337/thugpro-tools (public; looked at, nothing used).

After every run read `<folder>\thug2-decomp.log` (the run before is `thug2-decomp.prev.log`, up to `.prev3.log`; a crash
also leaves `thug2-decomp-crash-<date>_<time>.txt`, its run's whole log, never overwritten): no EXCEPTION / RUN-TIME CHECK FAILURE / DEBUG CRT REPORT / INVALID PARAMETER / PURE VIRTUAL CALL /
ABORT / BUFFER OVERRUN DETECTED / GAME CRT MESSAGE.

## Changing settings in one launch (bisecting)

Every setting of `thug2-decomp.ini` changes through one path (src/engine/config/settings_live.h) - the console (` key),
the automation channel's `console <command>` and the Options screen alike: looked up in the settings model, its value
checked as the Options screen offers it, written to the ini (the line replaced, added or removed; comments, other lines
and line endings kept), then put to use:

- at once - the effects, the frame pacing, the upscaler, its quality and Ray Reconstruction, `msaa`, `AntiAliasing`,
  `anisotropy`, `ResolutionX` / `ResolutionY` / `Windowed` / `Borderless` (the display is made again before the next
  frame: the back buffer, its samples, the swap chain), PartyMod's drawing keys, the split comparison, the input and
  glyph keys, `mute_audio` (a workspace's game stays muted), the [features] / [debug] switches;
- by loading the level again (`rt_tessellation` and its knobs, `rt_displacement`, `building_relief`, `tess_log`): the
  game's own level load, then the skater put back where he stood, facing the same way; offline only (refused online,
  with the level editor open, in the front end), and the level's run starts again; asked for while paused it waits
  for the game to run;
- at the next start - the few that say why (`restarts` lists them: `renderer`, `ray_tracing`, frame generation and
  Reflex, `vulkan_device`, `vulkan_validation`, `gpu_crash_markers`, `rt_opacity_micromaps`, `dpi_aware`, the start-up
  choices).

Commands (keys as `section/key`, `[section]key` or the key alone; `help` lists them):
`set <key> <value>`, `get <key>` (value, default, in effect or why not, when a change is seen, the values),
`toggle <key>`, `reset <key>` (back to the default: the line removed), `settings [text]`, `restarts`. In one launch:

```
console set upscaler off
wait 120
screenshot
console set upscaler dlss
console set ray_reconstruction 1
wait 120
screenshot
console get msaa
```

Changing a setting never changes the game's simulation (its physics run exactly as the original's).
## twin.ts - an original game and ours side by side

`node tools/game/twin.ts [--game-side thug1|thps4|thps3] [--game <our folder>] [--original <copy>]
[--original-source <install>] [--level <ours>] [--original-level <load script>] [--skater <name>] [--replay <pads>] ...`
starts the original game (THUG1, THPS4 or THPS3 - their PartyMod builds) with the physrec recorder and ours with `-twin`,
both playing one pad in lockstep, each writing a trace (tools/physrec/README.md "Twin sessions"; build the recorder
first: `tools\physrec\build_recorder.cmd`). The original runs from a copy made once from its install (THUG1:
`C:\Games\THUG1-twin` from `C:\Games\THUG1\Game`; THPS4: `C:\Games\THPS4-twin1` from `C:\Games\THPS4\Game`; THPS3:
`C:\Games\THPS3-twin1` from `C:\Games\THPS3`); the install is only read. The copy's partymod.ini is set windowed with our
key and button bindings. Each side's level defaults: THUG1 `nj` / `load_nj`, THPS4 `sch` / `load_sch`, THPS3 `foun` /
`load_foun`; ours skates that game's career skater layer (`--skater-career`, default the side's: thug1, thps4, thps3).
Then compare: `node tools/physrec/twin_compare.ts <copy>\twin\twin-<game>.trace <our folder>\twin-ours.trace` and
`node tools/physrec/twin_bits.ts <same two> 2` (the K lines' float bits frame by frame).

## relit_bake.ts - every level's relit data

`node tools/game/relit_bake.ts --game <folder> [--levels all | BO,TR,...] [--skip-built] [--minutes 20] [--list]` makes
each level's relit data (docs/design/vulkan.md "Relit: the bake taken apart, offline"): one batch run of the game per
level, `thug2-decomp.exe -relit-bake <level>` - straight into the level, muted, windowed and behind the user's windows,
its own settings over the ini (the ini isn't changed) - which writes `thug2-decomp-relit\<scene>.relit` beside the exe
and closes. Every installed level by default (edit_level.ts --list's: THUG2's own, the overlay's, the ported ones) and
`MainMenu`, the front end's own world (Load_MainMenu, levels\mainmenu): for it the game starts no level - the menu's world
is up already - and the bake checks it as any level's (its load script running, its scene the one Levels.qb names).
Refused while a game runs from the folder; a level's run given up (its game closed) after --minutes. Writes
`thug2-decomp-relit\bake-report.txt` (a line a level: its scene, verdict - relit / no sun / no sunlight found -, meshes,
vertices, lamps, the model's sun and lamps' c) and each level's log in `thug2-decomp-relit\logs\`. The game bakes only
the level asked for (its load script running, its world the scene its level structure names - never the main menu's
under its name) and ends with exit code 2 when the level never came up or 3 when another scene did: FAILED in the
report with the log's reason; --skip-built keeps only a level whose log shows it started. A level without data
keeps the original game's lighting (relit, the time of day and the ray-traced lights out of effect there); data made
with other geometry settings (building relief, smoothed curves, `rt_water_geometry`) is out of date: build it again. Needs the Vulkan
renderer's build with ray tracing (a ray tracing GPU, the 64-bit game). Nothing here goes online.

**The archive** (relit_archive.ts): the bake is deterministic, so each finished bake is also kept in
`thug2-decomp-relit\archive\v<data version>\<level>-<inputs>.relit` (+ `.json` with the scene, report line and state row,
+ `.log`). The version is `kRelitDataVersion` read from src/engine/gfx/draft/relit_data.h of the checkout (`--data-version N`
when the exe was built elsewhere); the inputs are a hash of every file under `levels\<level>\` in `Data` and in
`thug2-decomp-data` (names, sizes, contents - not dates). A level whose version and inputs match an archived bake is
**restored** (its data, log, report line) instead of launching the game - the output says `restored from the archive` or
`baked` per level and ends with the counts; `--rebake` bakes regardless (shared textures / graphics settings aren't in
the hash). `node tools/game/relit_bake.ts restore --version N [--levels ...]` puts a version's newest set back as the
live data and remakes bake-report.txt / state-table.txt; refused when N isn't the game's own data version (the game would
report those files out of date). `--prune-keep 3` (with a bake or restore, or alone as `prune --prune-keep 3`) deletes
all but the newest 3 versions (the game's own stays). Tests: relit_archive.test.ts (fake files, no game).

## Crashes
- **The game never shows a dialog** (src/platform/crash.h): every fault - an exception, a Debug run-time check or CRT
  error, an invalid CRT parameter, a pure virtual call, abort() - is logged with the call stack / return addresses and ends
  the process (exit code 3, 0xC0000409 for an overrun, the exception's code when unhandled). Windows Error Reporting
  shows nothing. Not catchable: our own build's /GS failures (fast fail - exit code 0xC0000409, nothing logged; WER may
  still write a dump).
- **The scripts notice a game in trouble** (game_health.ps1): it exited with a code other than 0, a WerFault runs for
  it, it shows a dialog, or its window hasn't responded for `-HangSeconds` (default 45) while idle (a long load works
  the CPU and isn't counted). run_game.ps1 and game_cmd.ps1 then close it (WM_CLOSE, then a kill), print
  `GAME IN TROUBLE: ...` with the log's last lines, append it to `<folder>\thug2-decomp-crashes.txt` and exit 5;
  load_check.ps1 reports it per level and goes on; `game_lock.ps1 -Action release` closes a game still running from a
  workspace first (never in the main install).
- **Then:** read the log, `node tools/symbolize.ts --pdb-dir <the build that crashed> <folder>\thug2-decomp.log`
  (the last report of any kind; a 64-bit build's report the same way), record it in your pending doc, carry on.
- **A dump** (`%LOCALAPPDATA%\CrashDumps\THUG2*.dmp`, written by WER when LocalDumps is on - a crash from before the
  game logged it, or a fast fail): `node tools/game/read_dump.ts <dmp> [--image <build>\thug2-decomp.exe] [--threads]`
  gives the exception, registers and return addresses (checked against the module files: with --image, the build's
  exe whose PE timestamp the dump names - each agent's build dir has one; `?` = not checked); save it to a file and
  `node tools/symbolize.ts --pdb-dir <that build> <file>` names our functions.
- **Testing the handling:** the automation command `crash <kind>` (workspaces only): access, rtc, crterror,
  invalidparam, purecall, abort, fastfail, hang (overrun and crtbox went through the original's C runtime: not caused
  any more).

Anything a player has to judge (does a script fire when skated into, does a menu feel right) isn't verified with
scripted keys: hand it to the user with a list of what to try.

## install_manifest.ts - which version of the game is this?
`node tools/game/install_manifest.ts make` writes `notes/data/install_manifest.json` (the private notes repo): the size and SHA-256 of every file
of the reference install (made from C:\Games\THUG2 when it held the reference build; our files,
Backup, Save and Faces left out). `... check --game <folder>`
compares another install with it - identical / changed / missing / extra, by kind (exe, partymod, game) - and names
the executables by hash: the reference build (the one the source's addresses are for), or the retail
THUG2.exe most installs have (the game built from source needs only the data files). A stock install's Game subfolder is found by itself. Exit code 1 when anything differs or is missing.
