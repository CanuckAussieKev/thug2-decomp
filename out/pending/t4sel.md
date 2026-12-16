# Round T4SEL - THPS4 skater select: Caballero crash, select at the Edit Skater place (D-126)

## 1. The crash
- Log: `anim: no animation 0x1CA1FF20 in the set 0x76EE012A` = `Default` in the set `si_generic`; next step FrameIndex
  (0x00482BA2) reads through null. THUG2's original crashes there too.
- Mechanism: THPS4's shop skater script (thps4_set_SkateshopAI) runs TurnOnSSGuitar for Caballero ->
  CreateSpecialItem guitar_skateshop_details (skeletonName=si_generic, animName=animload_SI_Generic,
  model specialitems/guitar/guitar.skin, TriggerScript guitar_skateshop_Script). The trick set brought the structure
  but nothing it names: THUG2's si_generic skeleton, no animation set under it (THUG2 finds an object's anims by
  ReferenceChecksum else skeleton name; THPS4 by animName), no THPS4 model. The animblender's first play of Default
  found no frame.
- Class: all 12 THPS4 special-item structures (guitar, guitar_skateshop, boombox, basketball, pistol, hulahoop, mpc,
  ferret, bloodyguts, grapplehook, bustedboard_jump, pizzabox) - every THPS4 special trick prop would have crashed the same way.
- Rule: a career's special items (Type=SpecialItem structures its trick set brings) are its game's own: the game's
  converter (THPS4: Thps4Animals.specialItem) makes the skeleton THPS4_<skel>, the skin on it, the set loaded under the
  skeleton's name (animload_THPS4_<set>); the structure names ours; the sets load once with the career
  (load_thps4_special_items, run at the end of the career's skater load script - as THPS4's startup load_special_items);
  and the scripts the items run (their TriggerScript, specialItemScripts) are brought like the career's other scripts
  (thps4_set_guitar_skateshop_Script...). Without the scripts the guitar lay at his feet in its rest pose.
- Result: 12 structures, 6 skeletons, 11 models, 43 animations, 0 unconverted. Game run: every pro of the THPS4 career
  (21 steps, both directions of the wrap) and the THPS3 career (17) scrolled: no crash, 0 `anim: no animation`,
  Caballero holds and plays his guitar (pics/side_by_side.png).

## 2. D-126 - Select Skater at THPS4's Edit Skater place
- THPS4 scripts (skateshop.qb): skateshop_create_cas_menu -> `skater:Obj_MoveToNode name=TRG_SS_Appearance orient`;
  edit_skater_create_main_menu -> `PlaySkaterCamAnim name=SS_Appearance play_hold` (part pages SS_Appearance_Face /
  _Torso / _Legs / _Feet). Its select (launch_select_skater_menu) and career menu: TRG_SS_SkaterChoosing / SS_SkaterChoosing.
- Checked in THPS4 (phys6 copy, physrec_inject muted, keys posted to its window, PrintWindow): Career Mode > Continue >
  Clothes and Gear: Edit Skater inside the shop (pics/thps4_edit_skater.png); its select outside (thps4_select_*.png).
- Implementation: career_menu.ts PLACED_AS { THPS4: { skater: [appearance, casMain] } } -> career_front_end.ts takes the
  node from the appearance screen and the clip from the Create-a-Skater main page; and `front_end_shop_place` (THUG2's
  SkateshopAI, run again on each skater shown) now goes to `<id>_front_end_screen_skater`: the open screen's node
  (`<id>_front_end_screen` set by front_end_place), else the menu's - before, each skater change put him back at
  TRG_SS_SkaterChoosing (outside the door).

## Commits (none pushed / tagged)
- thug2-thps4-level-converter (clone out/repos/thug2-thps4-level-converter, branch t4sel): 99d2e88 - Thps4Animals.specialItem + export.
  NEEDS: version bump + tag, then the pipeline's pin moved (worktree node_modules was patched by hand for the test).
- thug2-content-pipeline (tools/pipeline, branch t4sel): f9180be3.
- decomp (worktree t4sel): the submodule pointer + this record.

## Notes
- An ns decompile loop wrote 173 .ns into the phys6 THPS4 copy's data\scripts by mistake; all moved out (out/t4sel/ns/all), folder clean.
- Small difference left: THPS4's Caballero holds his board in the select; ours has it on the floor (the select's board handling, not this round's).
