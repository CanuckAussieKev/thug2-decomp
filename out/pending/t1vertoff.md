# Round T1VERTOFF - stepping off the board in vert air (THUG1 twin, session 20261223-194954, epoch 2 / file epoch 1)

Branch `worktree-agent-a28838055a72fad1f` (base f2e694fb9); pipeline submodule branch `t1vertoff` (e9f3590).
REPLAY PENDING: the twin replay never got going. See "Game runs" below.
THUG2 modes are unchanged. Everything sits behind EngineDifferences that only THUG1's career sets.

## The divergence (read from the user's traces, copied to out/t1vertoff/session)
- Frames 1182-1183: black (0x10000, step off) held in vert air going up a wall (x 2468.64, v.z 117.486, v.y through 0).
  Both games ran the same scripts at 1183. F1184: THUG1 v=(72.43, -65.81, 151.46); ours (0, -65.81, 0).
- THUG1's get_begin 0x00467270 (= ours FootMovement::get_begin, already T1WALK's kWalkRotateUprightOnDismount) starts
  the upright turn and adds initial_vert_vel_boost along the turned forward row: +(72.43, 0, 33.97), length 80. Ours
  does the same. That is why ours' `fwd` row turns every frame from 1184: it is the upright turn, which is THUG1's too.
  (The user's THUG1 recorder writes no fwd=, so this was checked by reading 0x00467270, not from the trace.)
- The real difference is in the walker's air steering, the next step. THUG2 0x00526850 (ours steer_jump): with no push
  and the jump not "unsteered" (+0x1958, set only when begun outside vert air), the speed along the jump goes to 0 at
  once, and the side is eased to 0. So the boost and the ramp speed are wiped in one frame. THUG1 0x00462CF0 has no such
  branch and no unsteered flag. The speed along the jump is kept when it is faster than the push asks, and with no push
  the target is 0, so it is kept. That matches THUG1's constant (72.43, 151.46) afterwards.
- Script 0x8fa6efd9 = Car_Accel01 (with 0x70b7268f): a traffic script on a ~885-frame cycle (294, 1179...). It is not
  the skater's. Every car / ped object script in the epoch starts one frame early in ours from the epoch's start
  (0x8763e2be / 0x7c76c039 at 14 vs 15, Car_Accel01 294 vs 295, 1179 vs 1180). It is a constant level-object phase
  (the known ped / object noise), not caused by the step-off. I did not look into it further.

## Code
- career_physics.h / .cpp: `kWalkAirSteerKeepsSpeed` ("walk_air_steer_keeps_speed").
- walk_movement.cpp: `FootMovement::steer_jump` (after the shared delay countdown) hands off to `steer_jump_source()`:
  THUG.exe 0x00462CF0 with its roundings, read from the disassembly. Each dot product and target is stored as a float.
  jump_accel_factor x frame is stored before each ease. The side is always eased. The forward speed is kept unless
  target < 0 or speed <= target; pushing back from ahead is target + speed. The parts are stored, then summed.
- walk_moves.cpp get_begin: under kWalkRotateUprightOnDismount, the vert boost's x / y products are rounded first, as
  THUG.exe 0x004674CA-0x00467523 does. THUG2's unrounded x / y path is kept otherwise.
- pipeline menu_level/career_physics.ts: ENGINE_FACTS `walk_air_steer_keeps_speed` (THUG1, addresses), the name list,
  and the withEngineFacts("thug1") test.

## Game runs (THUG2-4 under the lock + C:\Games\THUG1-twin3) - no result
- Exe: out/build/tvo-x64/thug2-decomp.exe (x64 RelWithDebInfo of f2e694fb9 + this change), deployed with
  deploy_build.ps1 -NoEditorTools (it also installed 1 light file into the workspace's lights).
- Overlay: make_menu_level could not run on THUG2-4. The workspace was unpacked by the old unpack_game: no
  Data\pre\*.files.json lists, archives in thug2-decomp-backup. So I used the main install's thug2-decomp-data
  (19:43) and thug2-decomp-thug1 (19:29), copied in, with the new flag added by hand to the copy's
  scripts\game\Levels.qb (`0x16 e90e1c43` after walk_uber_frig_stops in THUG1's engine struct). Levels.ts / .json were
  remade by tools/qbjs/sync_scripts.ts (ts_scripts=1). The workspace's own overlay folders went to
  out\t1vertoff\ws-backup.
- Four twin starts (ray_tracing 1, 0, 1) and one plain `-level nj`. Each one stuck in the main loop's first loop.
  Its log shows "per-surface lighting: view N" climbing (10800 views, "prepassed so far" growing with no level shown).
  The process grew to 35 GB / 23 GB (the lead killed them). The first one died in bad_alloc inside
  CrashMarkers::mark's vector (vulkan_crash_markers.cpp:351), which is where memory ran out, not necessarily the leak.
  Copies: out/t1vertoff/leak-run.log, thug2-decomp-crash-2026-12-23_20-12-10.txt / _20-15-57.txt. Per the lead this is
  the base's renderer (93396604f / d07e7b7e0), not this change (70 walk lines, no allocation). The same exe without
  this change was not run.
- Before the lead's "leave THUG2-4 as it is", I had already removed the copied main overlay folders and moved the
  workspace's own thug2-decomp-data / -thug1 back from out\t1vertoff\ws-backup. The lock is still held by t1vertoff
  (not released, as asked). The ini still has ts_scripts=1 / ray_tracing=1 (as acquired). The lock's release restores
  the rest.

## Checks
- x64 RelWithDebInfo build out/build/tvo-x64 (THUG2_GAME_DIR=NONE, offline deps from t1w-x64, -j3): OK.
- npm run typecheck OK; npm run lint OK (2 warnings already there); npm test 1129/1129 and 1035 (+6 skipped) / 0 fail.

## For the replay (lead)
- Needs an overlay with walk_air_steer_keeps_speed in THUG1's engine list (make_menu_level with pipeline e9f3590).
- Expect F1184 v = (72.43, -65.81, 151.46) in both, and the horizontal kept frame to frame after it.
