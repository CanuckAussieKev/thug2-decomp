# EDCONTENT3 - other levels' bouncy sets in the Game Library

Branch `worktree-agent-a976e51f904610be7` (f65682c36, then a merge of main 39979ccde - rebuilt, checks 101/0). Pipeline changes in the clone
`out\pipeline-edcontent3`, branch `edcontent3`, commit 4b817e1 off 7495ba1 (tools/pipeline's pointer NOT moved - the
lead releases it).

## Mechanism (why the library found 0 sets)
- Every bouncy thing of the game's levels is a `LevelObject` with no model field: MeshInstanceModule::set_up_mesh draws
  it with the scene sector of its Name (init_from_sector -> render::engine::look_up_sector), ContactShapeModule takes
  its collision from that sector's hit body, and parse_node switches the world copy of that sector off. The sectors are
  in the object's own frame (BO_Bouncy_Ball01: bbox -8,-12,-8..8,12,8 at Pos -1685,139,-284).
- content_rules::kind_of gave `kNone` to a node without a model field, so the Game Library left every LevelObject out
  (EDCONTENT2's "0 sets in 110 levels").
- Found on the way, same root: a COPY of a LevelObject (Ctrl+D, the Place palette's in-level "Bouncy set") got a new
  name and no sector of that name - drawn by nothing, and its collision set-up read through a null sector.

## Rule (from the data, no names)
A LevelObject is drawn by the sector of its name (`NodeFacts::drawn_by_sector` = Class is LevelObject). Every
LevelObject the editor makes gets a sector of its own name, a copy of its source's (scenery::sector_for_object: the
level's own sector, or an object pack's), switched off as parse_node leaves a level object's sector. Bouncy ones group
into sets by their name stem (EDCONTENT2's set_stem), placed whole.

## Files
- src/editor/level_editor_content_rules.h/.cpp - drawn_by_sector, `make ... pack=<id>`, sector_from.
- src/editor/level_editor_scenery.h, level_editor_scenery_state.cpp - sector_for_object (clone_sector_named, live off).
- src/editor/level_editor_objects.h/.cpp - make_copy / make_from_node give a LevelObject its sector (or refuse, logged).
- src/editor/level_editor_library.h/.cpp - definitions keyed by level+node for these things; another level's set waits
  for its object pack (`Cutting out <name> from <level>...`, automation `ok pending`), then places; reopen reloads it.
- src/editor/level_editor_content.h/.cpp - ask_object_pack / object_pack_id, the `extract-objects` job; the Prop Packs
  folder leaves object packs out. level_editor_props.h/.cpp - manifest `kind objects`.
- tools/game/layout_file.ts (`pack=`), apply_layout.ts (bake: a sector + collision named as each new LevelObject / copy
  of one, from its pack or its level; layoutPacks; manifestSources).
- Pipeline (clone): prop_packs/pack.ts (object packs, readLevelFrom / gameLevelDirs / gameLevels - overlay first, then
  Data; readLevel reads THUG2 random tokens' weights - every ported level failed "list index out of range" before),
  prop_packs.ts (`extract-objects`, `objects` census), prop_packs.test.ts.
- src/editor/editor_text_en.txt - "Couldn't cut it out of its level".

## Counts (prop_packs.ts objects --game C:/Games/THUG2-2: the overlay's levels + Data)
- Before: 0 sets placeable from the Game Library (kind_of kNone).
- After: 109 levels, 6268 LevelObjects, 3191 bouncy, 622 sets, 3189 placeable. Stock Data only: 915 bouncy / 178 sets /
  913 placeable.
- Refused, with reason (2): NO `g_grv_collision_00`, `g_grv_collision_01` - collision only, an invisible collider,
  nothing to draw.

## Tests
- thug2_editor_check content rules: check_drawn_by_sector (68 pass; with drawn_by_sector forced off 2 fail - "a bouncy
  LevelObject without a model: bouncy", "a LevelObject without a model or a path: an object").
- apply_layout.test.ts "bake: (EDCONTENT3) things drawn by their sectors" (pack sector, own level's, a copy, a missing
  source warns).
- prop_packs.test.ts: set stems, the census on a synthetic level (refusal), an object pack's sectors / collision /
  manifest (12/12). Real cut: BO_Bouncy_Ball01-03 -> pp_bo_bo_bouncy_ball_objects, 3 sectors, 90 triangles, 1 texture.
- x64 RelWithDebInfo thug2 + thug2_editor + thug2_editor_check built; npm run typecheck / lint pass; npm test 1210 pass
  after `node tools/editor_text.ts --write` (the new text).

## Game run - NOT run in the game yet
Not made: the machine was not free (the user's own game in the main install, a THUG1 conversion in THUG2-5, 1.5-9.7
GB free commit). The lead said skip. I acquired THUG2-2's lock, deployed the build and set ts_scripts=0, then released
it unrun. The release restored the ini (ts_scripts=1) and the exe.

Exact steps for the lead's proof (THUG2-2, under the lock):
1. Build: x64 RelWithDebInfo, targets thug2 + thug2_editor, `-DTHUG2_GAME_DIR=NONE`. Make the editor tools with the
   new prop_packs: copy `out\editor-tools` and drop in `out\pipeline-edcontent3\prop_packs\*.ts` (or, once the
   pipeline is released, run `node tools/editor_tools.ts`). Then:
   `tools\game\deploy_build.ps1 -Game C:\Games\THUG2-2 -Arch x64 -BuildDir <build> -EditorTools <that folder>`.
   The cut needs editor-tools\ (THUG2-2 has none of its own), so do not use -NoEditorTools here.
   Set `ts_scripts=0` in the ini.
2. `tools\game\run_game.ps1 -Game C:\Games\THUG2-2 -Arch x64 -Seconds 1500 -Extra '-edit','BO'` (background), then
   send each line with `tools\game\game_cmd.ps1 -Game C:\Games\THUG2-2 -Commands '<line>'`:
   - `fe editor make list Bouncy TR` - note the index <i> of a TR set (e.g. "Bouncy set WH_TB_Foldingchair", 4 members;
     or TR_Ware_2X4_01, 9). A set label is "Bouncy set <stem>".
   - `fe editor make place <i> -2585,130,-1150 0` -> `ok pending Cutting out ...`. The log shows the extract-objects
     job, then the placement. Then `fe editor make made` must list the members, each with `pack=pp_tr_..._objects`.
   - The in-level bug check: `fe editor make list Bouncy BO`, place a BO set the same way (`ok <id>` at once). Then
     Ctrl+D one of them (`fe editor actions` lists the action names for this). The copies must be drawn (take a picture).
   - `fe editor play`, then `teleport -2885 140 -1150 90 board air 600` and `trace 120 objects`. The chairs' rows must
     show velocity after the skater hits them (they bounce). Heading convention: if the skater misses, try 270.
   - `fe editor stop`, `fe editor save`, `fe editor open BO edited` (reopen) -> `fe editor make made` lists them again.
     Check the log for no "no sector" lines.
3. Close the game, then bake:
   `node tools/game/apply_layout.ts --level BO --game C:/Games/THUG2-2 --install`. The report must say "things drawn by
   their sectors: N sectors added for them".
4. `tools\game\run_game.ps1 -Game C:\Games\THUG2-2 -Arch x64 -Level BO -Seconds 300`. The set must be there at the
   spot, and bounce (teleport + trace as above).
5. `node tools/game/apply_layout.ts --uninstall --level BO --game C:/Games/THUG2-2`, then release the lock.

## User's checklist
1. `-edit BO`, Game Library, a TR set (e.g. the warehouse folding chairs): "Cutting out..." then the set appears.
2. Skate into them: they bounce. Ctrl+D a bouncy thing in BO itself: the copy shows and bounces too.
3. Save, reopen BO: the set is back. Bake (apply_layout --install), free skate the baked BO: the set is there, bounces.
