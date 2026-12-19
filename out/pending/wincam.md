# Round WINCAM - THPS4 career goal-success camera framed an empty street (2026-12-19)

Brief: notes/docs/pending/round-wincam-brief.md. Worktree .claude/worktrees/agent-abe99412fae2d60cc (branch
worktree-agent-abe99412fae2d60cc, main merged at batch 56 0688b9980). Converter clone C:\Dev\scratch-wincam\t4, branch
wincam, rebased on thps4 v1.76.0 (tag fetched from the local clone C:\Dev\scratch-lions\t4 - offline). Workspace
C:\Games\THUG2-3 (lock owner wincam).

## Mechanism (one sentence)
The converter never brought the scripts that THPS4's camera animations start from their script keys, so London's goal
success cameras played on a scene their scripts never set up.

## Evidence
- The camera itself is right. London's G_COLLECT_CameraSuccess (THPS4 Lon\G_COLLECT_CameraSuccessska.da, 94 bytes):
  one bone, one rotation key q = (0.136, 0.530, 0.0857) (w = 0.833), one translation key (5574.2, -174.3, 123.7), duration
  0.033 s. The screenshot's camera is exactly that position, and its view (0.859, -0.317, -0.401) is -(q* . z).
  THPS4.exe does the same: the camera movie's update 0x0049E170 conjugates the key's quaternion (0x00479D80 negates x,
  y, z) and builds the matrix from it (the same formula as 0x0049F100); a non-virtual camera anim is in world space (only
  `targetID` - virtual_cam - moves it, 0x0049EEE0). An older screenshot (2026-12-18 19:38, G_TS4_CameraStart) framed its
  pro with the same rule. So no axis / quaternion / units difference: position and orientation match THPS4.
- The file's custom keys: kind 1 (field of view, 1.257) and kind 4 with 0x2542EA95 = G_COLLECT_CameraSuccessFrame0.
  THPS4.exe 0x0045D9A0 runs every custom key whose frame the movie passes on the movie's camera object (+0x14 of the
  movie, built by 0x0045DCA0); THUG2 does the same (src/engine/gfx/custom_anim_key.cpp: kind 4 = ScriptKey,
  launch_script; anim_movies.cpp fire_events). THPS4's Lon.qb: `script G_COLLECT_CameraSuccessFrame0 {
  Lon_CopperHat_Success }`, `script G_GAP2_CameraSuccessFrame0 { Lon_Stompy_Win }`; Lon_Scripts.qb defines both:
  Lon_CopperHat_Success kills and creates TRG_Lon_Ped_Cop02 and runs Lon_CopperHat_CopperFret on him (the copper looking
  for / knocking his hat - what the camera looks at); Lon_Stompy_Win kills the pickets, creates TRG_Lon_Stompy_Win*
  (Stompy and two protesters) and spawns Lon_Stompy_WinFrig (they go after 4 s).
- None of these four scripts was in any converted London (batch 55 main install, batch 54/55 THUG2-3, and the backups):
  nothing names them but the .ska, and the level / career translations take roots only from nodes, goals and named
  engine scripts. Not a regression: they were never brought. Batch 56 (thps4 v1.76.0: rides only) doesn't touch it.
- The Stompy screenshot (camera (127.8, 72.2, 978.8)): 6.9 s after the win, so G_GAP2_CameraSuccess (no_play_hold,
  4.03 s) had ended; the view is the skater's camera with the skater still removed and "Press Space to continue" up.
  The success camera itself (4720.9, -162.3, -4536.5) showed the empty street for its 4 s.

## Class count (every THPS4 level camera: 360 files under data\levels, 358 float-key; 817 kind-1 keys, 5 kind-4)
| camera | script key | THPS4 script | before | after |
|---|---|---|---|---|
| Lon G_COLLECT_CameraSuccess | frame 0 | G_COLLECT_CameraSuccessFrame0 -> Lon_CopperHat_Success | missing | brought |
| Lon G_GAP2_CameraSuccess | frame 0 | G_GAP2_CameraSuccessFrame0 -> Lon_Stompy_Win | missing | brought |
| Sch G_COLLECT_CameraStart | frame 4 | Sch_testCamanimplay1 (CPF_Scripts.qb, empty) | missing | brought |
| Sch G_COUNTER_CameraStart | frame 60 | Test_Cam_Script (printf) | missing | brought |
| Sch G_COUNTER_CameraStart | frame 120 | Test_Cam_Script2 (printf) | missing | brought |
Before 0 / 5, after 5 / 5 (the conversion report's `camera script keys:` line per level). THPS3 has no camera
animations (one .ska named *Camera* - a ped's PhotoCheckCamera). No special case found or added; no names in code
(the diff check is clean - names only in comments as facts and in tests).

## Rule and fix (thug2-thps4-level-converter, branch wincam, commit 3cf3173 on v1.76.0)
- thps4_cameras.ts `scriptKeys(data)`: the kind-4 custom keys' scripts of a float-key camera (custom keys after the
  keys: i32 frame, u32 kind, u32 size incl. its 12-byte header, data); LevelCamera.scripts; `cameraScripts(cameras)`.
- thps4_levels.ts: the level's cameras are read before its scripts; their script-key scripts go to
  thps4_scripts.ts convert as `options.engineRoots` - roots of the level translation with no object (THPS4 runs them on
  the camera), brought where translator.canBring. The report says `camera script keys: N, brought ...`.
- The career needs nothing more: the level's .qb is loaded in the career too, and a level script free skate translated
  with a statement left out is translated again by the career (droppedLevelScripts) as before.
- Tests: thps4_cameras.test.ts (scriptKeys on THPS4's layout and on the widened THUG2 one, non-float, cut short;
  cameraScripts). typecheck, lint (no new findings), npm test 195 pass / 0 fail.
- No engine change, no pipeline change (the lead: version / tag the converter, move the pins).

## Game run
C:\Games\THUG2-3 (lock owner wincam, muted, automation), the wincam-x64 build, London converted with the fix (clone
3cf3173), overlay remade and unpacked. THPS4 career begun, London loaded, then `run thps4_goal_play_cam_anim` with
each success camera:
- G_COLLECT_CameraSuccess: camera (5574.2,-174.3,123.7) looking (0.859,-0.317,-0.401) - the same pose as the user's
  screenshot - now frames the copper (TRG_Lon_Ped_Cop02, created by Lon_CopperHat_Success) standing on the walkway.
  Picture: out\pending\wincam_shots\lon_collect_success.png.
- G_GAP2_CameraSuccess: camera (4720.9,-162.3,-4536.5) looking (0.354,-0.061,-0.933) frames Stompy with the two
  protesters and their signs (TRG_Lon_Stompy_Win*, created by Lon_Stompy_Win). Picture:
  out\pending\wincam_shots\lon_stompy_success.png.
The camera poses were right all along: what was missing was the scene the camera's script key builds.
Not run: a real goal win, College's start cameras (their scripts are empty / printf only).

## Audit
tools/game/goal_cameras.ts now lists each goal camera's script keys (worktree commit 56d454188). Main install (batch
55): 4 cameras with script keys, 4 with a script missing. Workspace after (only London reconverted): London 2/2
converted, College still missing (not reconverted there). The scratch conversion of College brings its 3.
The tool's LoadCameras check also looked only in <l>_career.ts and read every camera as missing since LoadCameras
moved to <l>.ts - fixed (220/220 converted on the main install).

## Not done / open
- The Stompy screenshot also shows "Press Space to continue" and the hidden skater 2.9 s after the camera ended -
  THPS4's goal_play_cam_anim destroys speech_box_anchor and adds the skater back once SkaterCamAnimFinished; why ours
  kept them is not looked into (a separate question).
