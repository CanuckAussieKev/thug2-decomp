# Round T1BRING - THUG1 career: scripts still left out

NOT run in the game beyond the TOD check below. Branches: worktree-agent-a8508941592cbf07f (engine); pipeline submodule
`t1bring` (52309ca); C:\Dev\scratch-t1bring-thug1 `t1bring` (4c6ff28); C:\Dev\scratch-t1bring-core `t1bring` (348b538).
The clones are based on T1VEHSETUP / T1GAP6, older than main's pins (thug1 09177f0, core 6e35107): rebase / merge them,
then re-pin (the deps.test "one copy of each repository" fails until then: the thug1 clone has its own compat copy).

## Mechanisms (class, not cases)
1. timeofday.qb / levels.qb were in CAREER_UNBROUGHT_FILES -> 52 instant_tod_change + 40 script_change_tod dropped. Now brought.
2. Level-script conditions `if (TOD_ENABLED)`, `if (Fog_on)`, `if (Rain_on)`: a source global read only inside an `if`
   expression was never declared (core `condition` now runs `assignedGlobals`), so the condition was false and
   script_change_tod set no scene colour / fog / weather. Fixed in core (348b538, test added).
3. SetDynamicLightModulationFactor (set_level_lights): kept in the career (CAREER_KEPT_IN).
4. Killskater: kill nodes' TriggerScripts are not roots of free skate's translation, so the career re-translated them
   as ANY_OBJECT, where the skater command SK3_KillSkater is not kept (FL_Water02Script ended empty). The runner is now the
   node's (`runsBy`), as free skate's kill pass does.
5. THUG1 SetFlag / UnsetFlag / GetFlag (level flags 0..255 per level) were left out because THUG2's flag words are indexed
   by a level a ported level hasn't. Now PortedCareer_Set/UnSet/GetLevelFlag, a per-level, career-held store (engine,
   ported_career.cpp; key = pending_level()). Not written on each set: saved with the next career write.

## Left-out statements per career level (13 sets, order as converted)
before (T1GAP6 + this round's start): 82 98 158 131 141 89 85 83 13 89 4 2 4
after:                                35 48  40  38  41 40 40 44  6  2 2 2 4
careers/thug1.json left_out entries: 70 -> 44. The killskater (~270) and TOD (~92 + set_tod_* "value not available") classes: 0.

## Still left out (44 entries), causes
- Decisions (unchanged): set_current_theme 24, load_boardshop_textures_to_main_memory 16, launch_boardshop_menu 8,
  boardshop_create_main_menu 8, unlock_all_sponsor_decks 8 (new front end replaces THUG1 menus); SetGameType /
  SetCurrentGameType 13 (T1CUT2); launch_face_menu 2 (Xbox-only); playmovie 8.
- Cross-level script names (statements only run in their own level; correctly absent elsewhere): NJ_FlyChecker,
  NJ_Goal_Gaps4_DogChecker, NJ_UnlockTrainStation, NJ_Car_Drivable, NJ_Race6_*, NY/SD_Null*_PreScript, FL_GOAL_RACE_Outro...
- Engine gaps (commands THUG2 lacks): AllowPause 8, SwitchToReplayIdleMode 8, ParticleExists 5, CreateParticleSystem 2,
  DestroyParticleSystem 3.
- Runtime-id object calls the translator only allows on ANY_OBJECT: PlayerVehicle:Vehicle_MoveToRestart / Vehicle_Wake,
  PlayerVehicleCamera:VehicleCamera_Reset, GoalEditor:FlagGoalAsWon (8 each; driving goals + goal success).
- Runner lacks components: SkaterAvoidGoalPed, TurnOffSpecialItem, GetSkaterState, EnableCarShadow, Die, EnablePlayerInput.
- Obj_PlayAnim 12 / Obj_WaitAnimFinished 2 (kept only when the animations are loaded); condition uses something left out 18;
  nodes IC_CharlesCollision, SE_JO_DrumCol not converted.

## Questions for the user (port decisions)
1. Engine gaps AllowPause / SwitchToReplayIdleMode / particle-system commands: implement them (recommended: as THUG1 does) or leave out?
2. Runtime-id object calls (PlayerVehicle:, GoalEditor:...): extend the translator to resolve a runtime id to its object (recommended - they are driving-goal logic).

## Checks
- thug1 clone: typecheck, biome, npm test 82 pass. Core clone: npm test 321 pass, biome clean.
- worktree: typecheck clean; lint clean (warnings pre-existing); npm test 1071: 1069 pass after the net_origin fix; the
  remaining failure is deps.test (pins, see above). Build (x64 RelWithDebInfo) was done before the net_origin table line
  was added - that line (a table entry) was NOT rebuilt.
- make_menu_level: overlay names 0 problems. career_resolution --check: pass (scripts 0 different, value problems 0).

## Game runs (THUG2-2, muted, diagnosis only)
- TOD: NJ via the THUG1 career, `run script_change_tod tod_action=set_tod_nj_night` -> the scene goes dark with night sky
  (t1c_b_night); `instant_tod_change current_tod=day` returns it (t1c_d_day). Before the global fix (the first runs) day and night
  were identical.
- Kill: NOT proven in the game. Teleporting to the river kill node's position left the skater standing on the water
  (no kill, no respawn); running the script by name did not move it either. Proven only in the converted output:
  nj_career.ts TRGP_KillSkater_RiverScript = SK3_Killskater_Water({Nodename: TRG_Restart_BeforeBridge01}).

## For the user to check
1. NJ: stage changes (set_tod_*, weather) change sky/fog/light; night looks like THUG1's.
2. Fall into a river / water in NJ, FL etc.: the skater is killed and respawns at the node's restart.
3. Flag goals: FL Counter3, NY JPIN, SD gaps (level flags).
4. Reconvert all levels after merging.
