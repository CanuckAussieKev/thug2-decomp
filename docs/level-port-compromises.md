# Level ports: state and compromises

What the THPS3, THPS4, THUG1 and THAW level ports in THUG2 bring over, what they don't bring over exactly as the
original, and what an authentic copy still needs. State of main as of 2026-10-19 (all four "scripts, peds, vehicles"
branches merged; all 56 levels installed in C:\Games\THUG2). THPS2 (2026-10-21, phase 1: geometry, collision,
restarts, rails) is section 9.

The goal ("exact assets"): the original game's own models, particles, sounds and animations, with THUG2's behaviour
only where the original's logic is engine code that can't run.

**Sources:** the converters (`tools/<game>_levels/`, shared `thug2-level-converter-core/level_port/`) .

How to read the tables:
- **Original**: the original's own data, converted.
- **Stand-in**: a THUG2 asset or behaviour in its place.
- **Static**: there, but doesn't move or react.
- **Missing**: not brought over.

## 1. Status per game

| | THPS3 | THPS4 | THUG1 | THAW |
|---|---|---|---|---|
| Levels | 14: Foundry, Canada, Rio, Suburbia, Airport, Skater Island, Los Angeles, Tokyo, Cruise Ship, Warehouse, Burnside, Roswell, Tutorials, Skate shop | 11: Alcatraz, Carnival, Chicago, Shipyard, Kona, London, San Francisco, College, Zoo, Skate shop, Motocross | 16: NJ, NY, FL, SD, HI, VC, SJ, RU, SE, SC, DJ, PH, VN, HN, SC2, NJ skate shop | 15: Chicago, The Mall, Minneapolis, Kyoto, Santa Cruz, The Ruins, Vans Park, Hollywood, Beverly Hills, Downtown, East LA, Santa Monica, Skate Ranch, Casino, Oil Rig |
| Converter | `thug2-thps3-level-converter/thps3_levels` | `thug2-thps4-level-converter/thps4_levels` (+ `thps4_scripts.ts`) | `thug2-thug1-level-converter/thug1_levels` (+ `thug1_port.ts`) | `thug2-thaw-level-converter/thaw_levels` (+ `thaw_scripts.ts`) |
| Static-only switch | (none) | `--no-scripts` | `--static` | `--static` |
| Every level loads in free skate | Yes | Yes | Yes | Yes |
| Played by a person | Geometry, glass, grinds; scripts / peds not yet | Not yet (scripts, peds, vehicles) | Not yet | Glass; scripts / peds not yet |

The agents' game runs only loaded each level and let it run (about 10-60 s each, nobody skating), so gaps, peds, cars
and moving objects have mostly not been seen working. The "what to try" lists are in the pending records above.

## 2. Across all four games

| What | THPS3 | THPS4 | THUG1 | THAW |
|---|---|---|---|---|
| Level geometry, textures | Original | Original (vertex colours halved to THUG2's scale) | Original | Original, from the online (`_net`) version (see 6) |
| Mip levels | Made (THPS3 ships one level): 2 x 2 averages down to a shorter side of 4, as THUG2's own | Original | Original | Original |
| Z bias of layers on other surfaces (decals, dirt / light layers) | Made from the geometry (THPS3 has none; thug2-level-converter-core/level_port/overlay_bias.ts) | Made from the geometry (THPS4 has none) | Original | Original |
| Collision, rails, restarts, kill zones | Original | Original | Original | Original (2 face flags dropped) |
| Where the camera goes through (face flag 0x80: THUG2's "camera passes through"; THPS3 / THPS4's "camera collides") | Original (flag inverted) | Original (flag inverted) | Original (kept; inverted in DJ, PH, SC and the skate shop, which THUG1 shipped with the old meaning) | Original (kept) |
| Level scripts (gaps, triggers, moving things) | Original, translated | Original, translated | Original, translated (node array nearly whole) | Original, translated |
| Gap checks that test how you landed (TriggerType) | Translated to THUG2's form | Translated to THUG2's form | Translated to THUG2's form | Translated (THAW's Smack / Natas / AcidDrop / STALL: no THUG2 event, left out - false) |
| Peds: model | Original (THPS3's own models, `thug2-thps3-level-converter/thps3_levels/thps3_peds.ts`); pros and crowds: THUG2 stand-ins (`--thug2-peds`: all stand-ins) | Stand-in (THUG2 people) | Original profile where THUG2 has it, else a random THUG2 one | Original (THAW's own profiles, skins, skeletons and animations - `thug2-thaw-level-converter/thaw/thaw_peds.ts`) |
| Peds: where they stand or walk | Original | Original (walkers only; others stand) | Original | Original; ambient "life node" spots get a standing ped each (all of them) |
| Peds: AI and animations | THUG2's ped AI playing THPS3's own animations on THPS3's skeletons (each animation it asks for: THPS3's of that name or role) | Stand-in | THUG2's ped AI (THUG1's is its predecessor); THUG1-only animations dropped | THUG2's ped AI playing THAW's own animations on THAW's skeletons (each animation it asks for: THAW's of that name or role, else THAW's idle) |
| Story and goal peds | Missing | Missing | Missing | Original (made when THAW makes them: a node flag or a script) |
| Crowds | Stand-in (THUG2 standing peds) | n/a | Missing (SJ's MonsterPed crowd) | n/a |
| Animals | Stand-in (THUG2 pigeons, seagulls, sharks); flying birds missing | Pigeons as THUG2's own (Chicago, London, San Francisco: THPS4's script is THUG2's Pigeon_Generic); the rest missing (Zoo's among them) | Missing (dogs, sharks crash THUG2's ped AI) | Original (THAW's pigeons, wolves...: own skeleton and animations, no ped AI, THAW's own scripts) |
| Traffic cars: model | Stand-in (THUG2 look-alike) | THUG2's car of the same name, else a sedan | Original (THUG2 ships most of THUG1's cars) | THUG2's car of the same name, else a sedan |
| Traffic cars: driving | THUG2's Car_Generic01 on the original roads | Same (only the skate shop and Chicago have any; College none) | Same | THAW's own Car_Generic01 (as THAW_Car_Generic01) on THAW's roads |
| Other vehicles (trains, trams, boats, rides) | Original models | Original models; skinned ones body only (no wheels, orientation guessed) | Original where THUG2 has the model and skeleton | Santa Monica's ferris cars: original (THAW's model, its rails); story vehicles missing |
| Moving objects (fans, doors, presses) | Original models, moved by their scripts | Original | Original | Original (now drawn at their nodes, not the origin) |
| Bouncy objects (cones, trash cans, boxes) | THUG2 rigid bodies (THPS3's BouncyObjects as THUG2's Bouncy level objects): knocked about by the skater; their scripted bursts (BouncyObj_Go) as the rigid body's RigidBody_SetVelocities - THPS3's velocity, its spin and bounce sound THUG2's | Static (as level objects) | Original, with physics | Original, with physics; story-only props missing |
| Collision on moving objects and vehicles | Missing (skater passes through) | Where the original had collision | Original | Where the original had collision |
| Ride cars locked to a head (Obj_LockToObject) | n/a | Missing: they stay put | Missing | Original: Santa Monica's ferris wheel turns, its cars hang upright (THAW's no_rotate, added to THUG2's lock) and carry their grind rails |
| Proximity areas (things that appear or switch near you) | Original (THUG2 node, as THUGPRO has them; THPS3's lifecycle - ProximAlwaysLive: nothing runs as it's made, Kill / Create leave it) | Original (THUG2 node: in and out by the camera, `if Inside` the engine's command; THPS4's lifecycle - ProximAlwaysLive, as THPS3's) | Original (THUG2 node) | Missing |
| Ladders and ledges (hang, climb) | n/a | n/a | Original | Missing (ClimbingNode) |
| Skitching | n/a | n/a | Original (THUG2's cars) | Missing |
| Particles (smoke, steam, sparks, fire) | Original: the level's particle systems (its .bsp) as THUG2 particle objects with their own textures; switched on and off by the level's scripts. THUG2's box-shaped spread stands in for the cone | Missing (emitters left out) | Original where THUG2 has the texture | Converted (those there at the start); THUG2 texture of the same name or a stand-in |
| Sound effects | Missing | Missing | Mostly original (THUG2 ships THUG1's level sounds; 29 missing) | Missing (glass: HitGlassPane2x, which THUG2 has too) |
| Ambient sound emitters | Missing | Missing | Original | Missing (Casino's EmitterObjects) |
| Music, ambient streams | Streams the scripts play: original (stream pack); music: THUG2's soundtrack | Streams the scripts play: original (stream pack) | Missing | Missing |
| Goals, career, pickups (letters, tapes, stat points) | Network games: THUGPRO's goal scripts where it has any (TP-73); free skate: none, as THPS3's (its pick-ups' scripts end outside the career) | Network games: THUGPRO's goal scripts (TP-73): generic score goals, Jnk / Sch letters and combos; free skate: none | Network games: THUGPRO's goal scripts (TP-73): the goals THUGPRO kept (SD race, SJ competition...); free skate: none | Network games: THUGPRO's goal scripts (TP-73) but those naming its goal peds; free skate: none |
| Cutscenes, panels, skater-state scripts | Missing | Missing | Missing | Missing |
| Object variables (Obj_Var*) | Original (the engine has them on every object) | Original (the engine has them on every object) | (not used) | (not used) |
| Lighting | Original (THPS3's lights) | Original | Original; LevelLights missing | Stand-in (THUG2's default; THAW's time of day not converted) |
| Sky | Original | Original | Original | Stand-in (one shared sky for every level) |

**THUGPRO's edits act in network games only** (the user's decision, 2026-12-31). Free skate's levels are the source game's
own - what a conversion with `--compat none` makes -, except that kill zones and restarts follow THUGPRO there too. A
converter converts its levels a second time for this (`--compat free-skate`) and writes what a network game has different
as the files' network variants beside the level's own: `levels/<L>/<L>_network.qb`, `<L>_network.col.xbx`, the scene,
textures, collision trees, a model (`thug2-level-converter-core/level_port/mode_layers.ts`). In a network game the engine
reads a file's network variant in its place, whatever the file (src/engine/file/data_overlay.h). THUG2's own levels the
same way (TP-42, `tools/pipeline/thug2_levels/thugpro_apply.ts`): outside network games they are THUG2's own but for two
kill-zone entries (Barcelona's 23 trigger scripts, one of Boston's), and those not in story or classic mode. `--one-view` leaves the levels as a network game has them, in
every mode.

**In a ported career the levels are the source game's own** (the user's decision, 2026-12-18): none of THUGPRO's edits
(node flags, setup states, moves, renames, removed and added nodes, rail terrains, collision face edits, its own content)
reaches a career level, its kill zones and restarts neither. A converter that writes a career converts its levels a
second time from the source game alone (`--compat none`) and makes the difference the career's layer:
`thug2-level-converter-core/level_port/career_source.ts` - career nodes in the changed nodes' places (THUGPRO's own
nodes made bare GenericNodes), the source's scripts and globals in the career's .qb, and the source's collision as
`levels/<L>/<L>_career.col.xbx` (+ THPS3's `<L>_career.rwtree.xbx`), which the engine loads in a ported career
(`WorldScene::load_collision_file`). Not split per mode: what every mode shares - the models' collision files (THUGPRO's
collision format) and the level's scene (its z-fighting fixes follow what is there at the start); the counts are in the
converter's report. `--no-career-source` leaves the career with the profile's edits. THUG1 has no ported career yet.

## 3. Workarounds for THUG2 crashes (each one costs something)

Each of these was found in a game run and is fixed in the data we write, not in the engine. The decomp may let some go
back: the crash is in THUG2's code, which we are rewriting.

| Crash | Where in THUG2 | What the converters do now | Cost |
|---|---|---|---|
| A TrickObject / Cluster on geometry with no drawn sector | ParseNodeArray | Strip the marking (all games) | 2-89 nodes per THAW level aren't trick objects |
| Visible / Kill / Shatter of collision-only geometry | CFunc_Visible 0x5A5050 | Retired: the engine looks the sector up checked (node_object_cfuncs.cpp checked_scene_sector) - kept as the source wrote them, THPS3 / THPS4 / THUG1 since round REACH6, THAW / THP8 / THPG since round LEFTOUTNX | None |
| THUG2's Car_Generic01 on a LevelObject | its member calls on missing components | Traffic made a real THUG2 Vehicle | THPS3 cars are THUG2 look-alikes |
| TriggerType with a bare name | 0x004349B2 | Made THUG2's array form (script_port.triggerType, every game); a form it can't make: left out (false) | THAW's four THUG2-less flags |
| IsAlive / other commands naming a missing node | CFunc_IsAlive | Parameters naming nodes the level lacks are checked | Statements left out |
| Too many script components | THUG2's script component pool | THUG1's shared node parts made global structures again | None (NJ 58k -> 40k) |
| An animation the ped's set hasn't | 0x00482BA0 | All object animation commands left out; animal peds left out | THUG1 anims, animals |
| A skeleton THUG2 doesn't load | 0x004A3D30 | Vehicles needing `car_6` left out | HI's bus, VC's 6 trucks |
| FetchMarker of a THUG1 flag number | 0x005844C0 | Flag commands left out | THUG1 story flags |
| An endless loop that lost its waits | hang | `Wait 1 frame` added to such loops | One frame per loop |
| A gap script that isn't defined (gap scan) | ForEachScriptCall 0x0045C950 | Empty scripts defined for the kept models' gap scripts | Car-hop gaps of THUG1 models do nothing |
| A shader pass blending on an unwritten register | THUG2's ps.1.1 builder 0x004DD2C0 | A third pass blending like the second is dropped | One Santa Monica material |
| Particle boxes not there at the start | LoadQBData, Kyoto (cause unknown) | Left out | JA 9, SZ 1, SV 1, BH 14 boxes |
| Peds / cars added to THPS4 College | CNodeManager::HashNodes (cause unknown) | College has no THUG2 walkers or cars | College traffic |
| An object following a path in a network game (no path manager there: THUG2's Levels.qb / ReloadScene call AllocatePathManMemory only `if ! InNetGame`, Cleanup frees it, and the motion component's 0x00423FC0 adds to a path group unconditionally - THUG2 itself never makes a path follower online: they're all AbsentInNetGames, as THUGPRO's Tokyo trains and planes) | 0x004695D0 from Obj_FollowPathLinked | nodes.absent_in_net_games: CreatedAtStart path followers get AbsentInNetGames (all games) | Tokyo's shinkansen, College's blimp, Alcatraz / SF objects absent online |
| More paths than the path manager's groups (THUG2's load_level makes 200; a level of another game numbers more by THUG2's rule - THPS3's LA 242, THUG1's NJ 230, Proving Ground's DC 210, Philadelphia 507, the whole world 2553; THPS3 had no path manager, THUG1's had 300 groups) | 0x00469620 add_to_path from Obj_FollowPathLinked (THPS3 LA's TRG_Ped_Arco02, path 206) | The engine: every numbered path has a group - the paths past the allocated ones get groups of the same size (path_manager.cpp number_paths) | None (THUG2's own levels stay under 200) |
| A pedestrian in a network game (THUG2 loads no ped animations there) | 0x00482BA0 from the anim controller's PlayAnim | The same pass: CreatedAtStart peds and vehicles get AbsentInNetGames (as THUG2's own levels) | No peds or cars online (THPS4's skate shop guy) |
| A restart whose own script "kills" (respawn loop) | a restart's TriggerScript runs when the skater is put there | nodes.is_kill_call: camera animations (KillSkaterCamAnim) and other "kill" names that aren't kills don't count; add_kill_restarts never gives a restart a kill | THPS4 skate shop's start point and THAW BH's Gap14 restart lose their (camera / goal) scripts |
| No Multiplayer restart (single-player levels) | a network game's spawn | nodes.net_restarts: Player1 restarts also Multiplayer and Horse (as THUG2's skate shop) | None |
| A restart over nothing (THAW's shop interiors: separate zones) or over a kill zone (respawn loop / under the world) | the kill's nodename= restart, a network spawn | nodes.ground_restarts (after the collision is written, all games): no network spawn there; kills sent there go to the nearest grounded restart | East L.A.'s freeway kill no longer goes "into" the CAS shop; Hollywood's hill kills skip the sign restart; Suburbia's hell box |
| A ported level named in a network game (2026-10-19) | OnlinePlay::Hub::GetMapName 0x005369A0 (THUG2's list only) | Fixed in the engine (batch 122): the ported lists are searched too | None |

## 4. THPS3

**Rendering**
- Vertex colour wibbles (animated vertex colours) not converted.
- 23 materials' second passes not converted. (The env-mapped passes - uv flag 0x80, the *_reflect overlays - are
  THUG2's env passes since 2026-10-21; before, their uv wibble scrolled them over the ramps.)
- Reflection overlays (PS2 blend 0x8) drawn as additive: an approximation that fixed Foundry's black halfpipe.
- THUGPRO's invisible collision overlays (Suburbia's 5 `*_collfix`, Foundry's 3 `*_coll`) left out by default: the user
  tried every spot by hand without them (2026-10-21) - THPS3's own collision is enough there; THPS3's picnic box is
  back (`--collfix` keeps THUGPRO's).
- Warehouse: the dark set (SkWare_Dark_*) dropped. THPS3 flickers between the lit and dark sets; we keep the lit one, always
  shown (the flicker script's Invisible of the lit set left out - with no dark set under it, half the room went black).
- **A network game's world is THUGPRO's where THUGPRO rewrote a level script (TP-41); free skate's is THPS3's own** (the
  user's decision 2026-12-31; from 2026-10-21 until then free skate had it too). In a network game: Foundry's GENERATOR 1
  CORE doors open (the generator room reachable) and the five valve booths cleared; Subway's houses unboarded, blockers
  gone, open rails, dish turned, curtain lit; Skater Island's cannon trigger not made at the start; Shipyard's helicopter
  made and flown off at the start. What THUGPRO's rewrites kill that is the level's life (Subway's Thin Man, Shipyard's
  ambient boats, Foundry's bucket) stays in ours.
  Not matched: THPS3's visibility culling (Rio's Sul bowl, Skater Island's inside / outside, Shipyard's sections,
  Tokyo's areas, Foundry's generator: hidden from where they can't be seen and shown on entering), which THUGPRO
  emptied - drawing only, collision the same.
- Free skate's start state follows THPS3's own free skate (PC-THPS3-16): what only a career / goal / multiplayer
  branch of a start script makes (Tokyo's secret buildings and destroyed sign, Skater Island's cannon-damage set,
  Airport's tickets, LA's car-fall triggers) isn't there at the start any more. THPS3's multiplayer, goal and career
  states otherwise aren't brought over: no goals, no career flags. Collision-only pieces (invisible walls, blockers,
  trigger planes) follow THPS3's scripts' Create / Kill since PC-THPS3-17 (before, they stayed as the level loaded
  them: Shipyard's ramp and anchor-chain collision THPS3 kills in free skate stayed solid).

**Scripts** (THPS3's own, translated; a called script gets its caller's parameters as in THPS3). Statements left out,
counts across all levels:
- SetParticleSysVisibility: none since round LEFTOUT34 - written as Visible / Invisible of the system's particle object.
- Sound commands (IngestSound, Obj_PlaySound...); the stream commands (PlayStream, Obj_PlayStream, StopStream) are kept and THPS3's streams converted (streams\thps3).
- `<command> Links` (Create / Kill / SendFlag on the running node's links: 237 statements) are made one statement
  per linked node (THUG2's node commands ignore Links); a script nodes with different links run is copied per node.
  In a shared script no node of the level runs (13 per level: other levels' nodes run them) the statement is left
  out - there are no links to name.
- Translated, not left out: BouncyObj_Go (191) - THPS3's world velocity in inches a second (FLAG_MAX_COORDS: Max's
  axes, -x -z y) as THUG2's RigidBody_SetVelocities vel= on the bouncy object's rigid body; the spin THPS3 picks at
  random, its bounce sound and its "Bounce" exception are the rigid body's own (`thps3_levels/thps3_bouncy.ts`).
- (TriggerType lip checks and DuplicateTrigger are translated.)
- Clump animations (Obj_PlayAnim) (Obj_ApplyScaling is kept: THUG2's model component reads THPS3's x= y= z=; Obj_SetGroundOffset
  too since round BATCH12 - an engine member added for THPS3's cars: the model drawn that far up, feet unless `inches`).
- Skater state and cutscenes (MakeSkaterGoto, SpawnSkaterScript, PlaySkaterCamAnim), panels.
- The tutorials' lessons and goals.

**Life**
- Peds are THPS3's own people (models, skeletons, animations) on THPS3's places
  and paths, driven by THUG2's ped AI; the pros and the crowds are THUG2 people (the pros THUG2 has as its own
  PedPro_ models). `--thug2-peds`: THUG2 people everywhere, as before.
- Resting birds are THUG2 pigeons / seagulls (fly up within 15 ft); flying birds missing (Canada 55, Suburbia 8,
  Skater Island 23). Sharks are THUG2's.
- Traffic: THUG2 look-alike cars (police -> veh_cop, vans / buses -> veh_van...). THPS3's spare cars, made by its car
  scripts, missing (Burnside 44, LA 1). THPS3's vehicles (THPS3Wheels on the node) turn their wheels by THPS3's
  formulas - spin by speed, steer toward the path's turn, the body never tilted - and meet the skater by THPS3's box
  contact, a knock-down re-armed only once the skater is on the ground or falling (THPS3's skater +0x8390; round BATCH12).
- Other vehicles (bullet trains, planes, boats, snowmobiles, karts) use their THPS3 models.
- Foundry's bucket collides with THPS3's own drawn shape (PC-THPS3-15; THUGPRO's smaller bucket collision left out, 2026-10-21); Tokyo's bullet trains are THPS3 Vehicles with THPS3's box contact (the user's decision 2026-12-14). THUGPRO's Vehicle forms (TPN-THPS3-3: Tokyo's cars, planes and trains, Suburbia's truck and plane) only in network games - all of them AbsentInNetGames, so left out: THPS3's own everywhere; THUGPRO's invisible carplant_collision boxes on Rio's cars and Suburbia's ice-cream truck are not brought (inert here: their trigger runs a THUGPRO script).
- Skinned game objects missing (Suburbia 2, LA 1).

## 5. THPS4

- The skate shop's door is open (2026-10-19, the user's request): port changes PC-THPS4-1 / PC-THPS4-2 (thug2-thugpro-compat/thugpro/thps4_levels.json port_changes) leave out the shop-side face of InvisColl01, the invisible box THPS4 put round the skate park outside its menu shop, and the shop's (Object10's) two invisible faces that closed the doorway (the fence's gap at the end of the halfpipe stays closed); the fence piece there, SSO_Fence05, is created at the start (port change PC-THPS4-3: THPS4's menu killed it and its practice run created it again); the street is skateable collision, its far edges may have no walls.

**Rendering**: vertex colours halved (THPS4's PC files are 255 = full, THUG2's 128). Without it every level drew twice
as bright.

**Scripts**: statements left out:
- Sounds (the stream commands are kept; the streams the scripts play are in the stream pack).
- Goal manager, panels, screen elements, flags.
- MakeSkaterGoto, Printf.
- DuplicateTrigger, setup_ped_speech.
- Obj_LockToObject: Carnival's coaster and train cars stay put while the head moves.

**Vehicles**
- Traffic cars (Car_Generic01): THUG2's cars. Only the skate shop (2) and Chicago (2) have any.
- Other vehicles keep their THPS4 model. Skinned ones (with a skeleton) keep only the body: wheels missing (bones not
  converted), orientation a guess.
- 8 vehicles have no model found (Carnival 4, London 4).

**Peds**
- Walkers use THUG2's ped AI on their THPS4 paths. Other peds stand, with a THUG2 profile chosen from the THPS4 type
  (pros, guards, workers, women...).
- Skate shop pros: the ones THUG2 has (Burnquist, Koston, Mullen, Hawk) skate the halfpipe with THUG2's ped AI.
  Bam Margera is left out (his vert loop looked broken). The places of pros THUG2 lacks get random skateboarders
  standing.
- Goal peds and objects never created in free skate: left out (22-143 per level).

**Also missing**
- Animals.
- Particle emitters.
- Goal objects (money, letters, icons, tapes, combo letters).

## 6. THUG1

THUG1 is THUG2's predecessor: its node arrays use THUG2's classes, so they're kept nearly whole and checked against
what THUG2 has. Peds, cars, bouncy objects, emitters, proximity nodes, ladders, ledges and particles are THUG1's own
nodes, run by THUG2's code.

**Left out**
- LevelLights, goal nodes, CAS submesh nodes.
- Skinned sectors, plus two skinned level objects (NJ 1, SE 1).
- Vehicles and game objects whose model THUG2 lacks: NJ 22, FL 64 (goal pickups and THUG1's own flags), RU 35 + 4
  vehicles, VC 2 vehicles. Vehicles needing the `car_6` skeleton (HI's bus, VC's 6 trucks).
- Particle objects whose texture THUG2 lacks.
- Animal peds (dogs, sharks, SJ's MonsterPed crowd).

**Peds**
- Where THUG2 lacks a ped's THUG1 profile, a random THUG2 one is used: NJ 80, NY 51, FL 43, SD 49, HI 34, VC 22,
  SJ 91, RU 74, SE 8, VN 5, HN 1, SC2 5.
- All object animation commands and THUG1's own animation lists (drunk, bum, drug dealer...) are dropped; THUG2's
  defaults play.

**Scripts**
- Goal manager calls (and conditions on them: false - but GoalManager_HasWonGoal, THUG2's own, kept), panels, printf, cutscene cameras, MakeSkaterGoto / KillSkater.
- THUG1 level / career flags (FetchMarker, SetFlag...).
- 29 IngestSound calls of sounds THUG2 lacks. Music and voice streams.
- Classic levels: DuplicateTrigger gap sectors get the trigger script of the node they link to (as THUG1).

**Drivable cars** (THUG1's "Press ... to drive" cars, unlocked by story goals)
- THUG2 ships its driving scripts empty (`player_controlled_vehicle.qb`, `misc\car_scripts.qb`) but keeps the engine
  side (Vehicle / VehicleCamera / VehicleSound components, the skater's SetDriving) and the scripts calling into it.
  PC-THUG1-22 installs THUG1's two files in the data overlay (made from the user's THUG1 at conversion, in their THUG2
  form: THUG2 renamed the proximity events - ObjectInRadius / ObjectOutofRadius -, RunScriptOnObject + Block hangs, the
  player's car needs a Motion component; thug2-thug1-level-converter/thug1_levels/driving.ts) and
  makes every drivable car drivable in free skate, as a finished THUG1 save has them (the user's decision): a node
  whose TriggerScript reaches SetupDrivableCar is a car, and the GoalManager_HasWonGoal goals of the ifs around its
  Create count as won (thug1_levels/drivable_cars.ts, from THUG1's data - no list). 9 cars: NJ's rally car, NY's
  Impala, FL's police car, SD's gardener's cart, HI's El Camino, VC's leaf blower and limo, RU's Lada, Hotter Than
  Hell's baja. Free skate has THUG1's own scripts and flags for all of them (THUGPRO's edits - 8 scripts that cut a car's way, the
  baja not made at the start, its goals in place of the ones that make Moscow's Lada - are in the network games' files).
- With Anteara Mod on, its own copies of the two files (THUG1's car scripts - given the same THUG2 edits by
  make_menu_level -, its own vehicle setups with LimoCar) are used instead.
- The prompt and help texts keep THUG1's button codes (`\m5`, `\b3`...), which THUG2's font shows as other glyphs.

**VC <-> SJ** (PC-THUG1-21): as THUG1 - no transition arrows (THUGPRO's, which change level with its own LoadZone),
and VC's SJ kill zone (trp_death_SJ) kills, sending you to TRG_Restart_SJ.

## 7. THAW

**Which version of each level**
- The converter reads each level's online (`_net`) archive, not the story one. Story-only pieces aren't there:
  - 12-15 props per level (shop shelves, parking meters, planters, roof edges);
  - bouncy props: Chicago 79, Santa Cruz 40, Vans Park 78, Santa Monica 82;
  - story peds, goal peds and story vehicles;
  - nodes the story creates from its own flags.

**Moved**
- Levels whose collision reaches beyond 20,000 units are moved to the origin: The Mall, Kyoto, Santa Cruz, Beverly
  Hills, East LA, Santa Monica, Skate Ranch, Casino, Oil Rig.
- Positions written literally inside scripts aren't moved. None were seen in the scripts that were kept.

**Rendering**
- Lighting is THUG2's default. THAW's time of day isn't converted, and night-only sectors (lamps, glows) are dropped.
- One shared sky for every level.
- LOD copies dropped. Glows (billboards, 9 in all) dropped.
- Pass features THUG2 lacks are dropped: texture animation (0x800), 0x80, 0x80000.
- Blend modes above 13 become plain blend.
- Guesses in the material reader: double-sided, z bias, uv wibble (12 floats down to 8).
- Santa Monica: one material's third pass dropped (section 3).

**Collision and nodes**
- Collision face bits 0x4000 and 0x8000 dropped (0x2000, not taggable, kept).
- Collision-only geometry loses its TrickObject / Cluster marking (section 3); statements naming it are kept (round LEFTOUTNX).
- The Mall: an invisible story blocker across the entrance doors removed (Z_MA_Mall_First_Rail_Blocker).
- Node flags (pieces THAW makes from `CreatedFromVariable=NODEFLAG_...`): THAW's non-story values, and in a
  network game 30 flags as THUGPRO's table has them (free skate has THAW's own since 2026-12-31 - TP-40,
  thug2-thugpro-compat/thugpro/README.md): Skate Ranch has the dino head instead of its bare mound, the telescope, the crane's
  top and the camper corner's props; Oil Rig has its derrick and grate pieces before they were taken (not the
  wrecked derrick and the grate's 16 grind rails); Beverly Hills' exit to Skate Ranch is fenced and blocked and
  Rodeo's awning rails are gone; Downtown's Chinatown green is unbroken (no "after" rails); East LA has the roof
  couch, the hood park shack and the "before" statues and metro HQ rails; Hollywood's El Capitan doors are open, the
  metro work site (scissor lift, barriers, 17 rails) and the roof boards are gone; Santa Monica's pier telescope is
  gone. `--compat none`: THAW's own values.
- How THAW closes the open ends of the LA areas in online mode: not checked.

**Scripts** (THAW's own; its token stream is THUG2's plus an inline structure token). Left out:
- RailAccelerate (THAW's rail speed-ups) is ours, from THAW's; its parameters (the rails' rate=) passed on to the loop as THAW's do (`params=<...>`). Its trigger check is THUG2's rail event, grind + onto (`TriggerType [3, 13, -1]`), not THAW's land + onto: THUG2's TriggerType needs every listed event, and a THUG2 rail never trips land (until thaw-railspeed2 the loop never ran - only THUG2's own landing boost was felt).
- TriggerType with THAW's Smack / Natas / AcidDrop / STALL (false: THUG2 has no such event); IsCreated (THAW's reads its first unnamed name) becomes THUG2's IsAlive name= for converted nodes, false for a name the converted level has no node of (and no script gives an object); GetNodeFlag is answered from the level's node flags (nothing in the port changes them: ChangeNodeFlag is left out); THP8 / THPG's GMan_* goal tests as a goal manager with no goal (none is added);
  InManual becomes THUG2's state tag (GetSingleTag state = Skater_InManual).
- `object:member` calls.
- Goal commands, screen elements and panels, flags, slow motion, IGC cameras.
- Renamed to THUG2's: SpawnScriptLater/Now -> SpawnScript, ShatterFromSkater -> Shatter.

**Glass and gameplay**
- Breakable glass and fences run THAW's own scripts (THUG2 has ShatterAndDie and BloodSplat too), with THUG2's
  breakable-glass face flags. Only for glass that has visible geometry in the online version (0-98 per level).
- Skitching, ladders (ClimbingNode) and Casino's EmitterObjects missing.
- Santa Monica's ferris wheel (2026-10-21): as THAW - the wheel turns at THAW's 15
  degrees a second (its SM_FerrisWheelRotation), the 12 cars are THAW's own model (converted, PC-THAW-14) locked to it
  with THAW's `no_rotate` (THUG2's lock always took the target's orientation: src/engine/objects/lock_obj.cpp adds the flag),
  so they hang upright, and each carries THAW's two lip-able grind rails (its model's node array, moved by the car's
  rail manager). Left out: the rails' TriggerScript (SM_FerrisCarBalanceReset, a goal helper easing lip balance) and
  the wheel's loop sound. **Network games keep THUGPRO's frozen wheel**: THAW itself doesn't turn the wheel in a
  multiplayer game (`if NOT InMultiplayerGame`) and has the cars AbsentInNetGames; THUGPRO keeps its cars there, frozen,
  with 24 static rails (TP-8) instead of the model's. Ours: no cars online (THAW's flag, also THUG2's rule for
  vehicles), and TP-8's static rails made only in network games (PC-THAW-15, by a ghost object's script) - so both
  sides grind the same rails online, and offline the static rails don't hang in the air where the cars were at the
  start. Split screen: the wheel stands still too (THAW's check), the cars stay at their nodes with their own rails.

**Life**
- Peds are THAW's own people (its profiles' parts, skeletons, animation sets; random profiles as 6 variants per
  level), walking THAW's waypoints or standing with THUG2's ped AI. Every one THAW places is made, when THAW makes it:
  at the start, from a node flag, or by a script (goal and story peds too). A node of THUGPRO's names a THUG2 profile.
- THAW's "life node" spots get a standing ped each (all 148, made at the start as THAW's PedlifeSpawner makes them -
  Num_Objects is 1 on every one -, absent in network games, where THAW's spawner doesn't run; THUGPRO taking Vans
  Park's 10 off at the start changes network games only - round BATCH12). The mission peds' profiles
  (scripts\mission_peds.qb: M_Ped_SkateClub, M_Pro_Trujillo...) are THAW's own too.
- Animals (pigeons, wolves...) and parked bikes: THAW's own, on their own skeletons, with THAW's own scripts.
- Cars: THUG2's car of the same name, else a sedan; those whose script drives follow THAW's paths with THAW's own
  Car_Generic01 (brought as THAW_Car_Generic01), the others parked.
- The props' bounce bursts (dirthit01 / dirthit02): THAW's own particle systems.
- Game objects with THAW models (chairs, tables, barricades, goal letters) missing.
- Particle boxes there at the start are converted, with THUG2's particle texture of the same name or a stand-in.
- THAW's own sounds are silent, except the bouncy objects' and the sounds the level's scripts play by name that THAW's
  sound files have - its cars' CarLoop / Car_Tire_Rolling_Loop (global_sfx; round BATCH12).

## 8. What an authentic copy needs

### Where the originals' assets are

Formats marked "not identified" haven't been looked into yet.

| | THPS3 (`C:\Games\THPS3`) | THPS4 (`C:\Games\THPS4`) | THUG1 (`C:\Games\THUG1`) | THAW (`C:\Games\THAW`) |
|---|---|---|---|---|
| Engine family | RenderWare 3.1 + Neversoft plugins | Neversoft's own (THUG2's ancestor) | THUG2's direct predecessor | Later engine (GH3 family) |
| Models | `Data\Models` (.dff; 339 .skn skins); ped folders Pedestrian_A-D, Pedfem_A-F, PedPro_* | `Game\data\models` (.dat: mdl / tex / col) | `Game\Data\models` (.mdl, .skin, .tex, .col) | `Game\data\models`, inside .pak.wpc archives |
| Skeletons, animations | `Data\Anims` (958 .ska; pedestrian_a, Pedfem_a) | `Game\data\skeletons` (34 .ske), `Game\data\anims` | in the .pre archives (format close to THUG2's) | `Game\data\anims`, in archives |
| Sounds | `Data\Sounds` (495 .wav) | `Game\data\sounds` (506 .wav) | `Game\Data\sounds` (720 .snd); THUG2 already ships most | `Game\data\sounds`, likely the two .wad files (490 MB, not identified) |
| Music, ambient streams | `Data\Streams`, `Data\music` (.mp3, .mus) | `Game\data\streams`, `Game\data\Music` | `Game\Data\streams` | `Game\data\streams` |
| Particle definitions | the .bsp's particle systems (converted) | script-driven emitters (reader needed) | THUG2's node format already | particle boxes (converted); textures in archives |

### The work, in order

1. **Particles.** THAW's own particle textures (a format conversion we already do for levels). A reader for THPS4's
   particle systems (THPS3's: done). THUG1 only needs the textures THUG2 lacks.
2. **Sounds.** One sound converter into THUG2's format, installed in the data overlay: THPS3, THPS4, THAW, and THUG1's
   29. This brings back IngestSound / EmitSound statements now left out, THAW's glass sound and the ambient emitters.
   Per-level ambient streams come with it.
3. **Cars.** The original models in THUG2's car setup. First check whether each game's car models have separate
   wheels. If so it's renaming parts; if not, splitting off the wheel geometry by position. The same work fixes
   THPS4's wheel-less skinned vehicles and THUG1's `car_6` vehicles (ship that skeleton in the overlay).
4. **Peds and animals.** The original models with their own skeletons and animations: one skeleton and animation
   converter per game (THPS3, THPS4, THAW; THUG1's are probably close to THUG2's). THUG2's ped AI then plays the
   original animations through a name map. This brings back THUG1's animation lists, crowds, animals and flying
   birds. The biggest job.
5. **Gameplay gaps.**
   - Collision on THPS3's moving objects.
   - THAW's proximity areas (THPS3's, THPS4's and THUG1's approach: THUG2's own ProximNodes).
   - Linked ride cars (Obj_LockToObject: THPS4, THUG1) - kept since translator-fixes; not seen working yet.
   - THAW's ladders, skitching, rail speed-ups (RailAccelerate) and EmitterObjects.
   - Object variables (THPS3, THPS4) mapped to THUG2's tags.
   - Each workaround in section 3 that costs content, once the crash is understood in the decomp.
6. **THAW's story content.** Read the story archive alongside the online one for the missing props, peds and
   vehicles.
7. **Lighting and skies.** THAW's time of day, night sectors and per-level skies; THUG1's LevelLights. THPS3's
   vertex colour wibbles and Warehouse's dark set.
8. **Music.** Each game's soundtrack and level streams.
9. **Goals and pickups.** A project of its own (porting career mode), outside free skate.

## 9. THPS2 (phases 1 - 3, 2026-10-21 / 22)

Converter `thug2-thps2-level-converter/thps2_levels` (README there). All ten levels - Hangar, School II,
Marseille, NY City, Venice Beach, Skatestreet, Philadelphia, The Bullring, Chopper Drop, Skate Heaven - from THPS2's own
ALL.PKR, as `thps2_<name>` in a THPS2 level select section (THUG1's remakes of Hangar / School II / Venice / Philly stay
in THUG1's). Every level loads in free skate (agents' load checks only - 2026-10-22, all fifteen again after the glow / cloud fixes; nobody has skated them yet).

| What | THPS2 |
|---|---|
| Level geometry, textures | Original (the PC version's newtex BMPs where there is one, else the PlayStation texture) |
| Vertex colours | Original (THPS2's 128 = neutral is THUG2's 128 = full) |
| Mip levels | Made (2 x 2 averages, as THPS3's) |
| Collision | Original faces; vert from THPS2's surface flag; wallride on every steep face (THPS2's own wallride flag not found); invisible walls kept (camera passes), trigger planes and the invisible walls on vert lips left out |
| Texture mapping | Original: uvs as texel numbers over the size, repeating textures wrap-addressed (phase 2 - phase 1 clamped them into stripes); each face lying on another given a z bias above it, exact duplicate triangles left out (THPS2 has no depth buffer: its ordering table drew them in turn); the strips' stray join triangles (the user's z-fighting) gone since phase 3 |
| Terrain sounds | Original numbers (THPS2's 16 terrains as the nearest THUG2 terrain: metal pole and metal both smooth metal); rails concrete / metal / wood from their flags |
| Restarts, rails | Original (Player1 / Player2 as the start node names them; 2P / HORSE / generic by name); restarts with no floor at all left out |
| Gaps | Original triggers and gap numbers; **stand-in names and scores**: "GAP <number>", 250 points (THPS2's gap table is in its executable - encrypted in the PC release; gap_table.ts reads it from a readable one, `--thps2-exe`); StartGap with CANCEL_GROUND for every gap |
| Kill zones | Original (KillBruce triggers, back to the restart they pulse) |
| Other trigger commands | Original (phase 3): pulses, signals, kills (loud ones shatter: glass), SendVisible, pulse budgets, the start's commands as the level's start state; missing: career-only blocks (free skate runs none), sounds, visibility boxes (THPS2's draw culling), camera, fog / sky colours |
| Moving / breakable objects (the _o models) | Static, bouncy and spinning platform objects as LevelObjects of THPS2's models (bouncy ones not collided with: THPS2 knocks them about); scripted ones (phase 3) with their scripts translated - waits, signals, velocities, spins, paths of script points, shattering, dying (Hangar's propeller and door, glass, roof debris; Chopper Drop's boats and planes); gravity left out (Skate Heaven's thrown rocks fly straight), random velocities at their middle, sounds / sparks left out |
| Semi-transparency | Faces with flag 0x40 in the PlayStation blend mode of bits 8-9 (half or added); whole faces (the PC's textures have no per-texel bit) |
| Sky | Original: BackgroundCreate's panorama models as THUG2 skies (Hangar, Skatestreet: none - black); SetSkyColor / SetFadeColor not decoded |
| Backdrops (Hangar's / Philadelphia's dark spiky shapes) | Original: world objects THPS2 draws and collides with (flag 0x2000 marks large objects, not backdrops) - kept as they are |
| Lighting | THUG2's default |
| Peds, cars, music, goals | Missing (no peds; the cars - Car_* objects, C_*.psx models - not converted; music is Bink audio) |
| Level select signs | Pictograms of our own |

## 10. THP8 (phase 1, 2026-10-21; phase 2, 2026-10-22)

Converter `thug2-thp8-level-converter/thp8_levels` (README there). Tony Hawk's Project 8's Xbox 360 data
(the user's own, as the fan-made recompilation installs it in C:\Games\THP8\game\DATA - only the data is read). THP8's
world is one streamed city; each of its zones is a level here (the whole city is ~10 times what THUG2's memory takes):
the eleven city zones (Suburbs, School, School inside, Shops, Slums, Factory, Capitol, City park, Skate park, Fun park,
Parking - sign names ours), Training, the Cartoon world, the skate shop and the bedroom, as `thp8_<zone>` in a
"TONY HAWK'S PROJECT 8" level select section (numbers 110-124). All fifteen load in free skate (agents' load checks
only - 2026-10-22, all fifteen again after the glow / cloud fixes; nobody has skated them yet).

| What | THP8 |
|---|---|
| Level geometry, textures | Original (each zone's own scene; instanced pieces - MasterName nodes - baked in at their places) |
| Materials | Original layers: the terrain templates' passes (up to four) as THUG2 passes blended by alpha - each layer's mask baked into its texture's alpha (or, with a uv field of its own, the vertex alpha: one layer a material); pass colours as THUG2's pass colours (tints, the layers' opacity). Environment maps: the cube map of the reflective templates as THUG2's env pass (a 2D map made from it, a fixed moderate strength: RemapX x the mask's brightness x 0.5; water a flat body colour under a reflection). Missing: normal and specular maps, the tilings (float4s not applied), the water's waves / refraction, Fur shaders |
| Lighting | Original light maps, baked: THP8's ambient map (x 1.5) + the zone's sun colour (its tod_manager, halfway to white - THP8 desaturates its frames after drawing) x shadow map (x 0.6) into the vertex colours; interiors (..._InteriorLighting techniques, or a real ambient map with the white shadow stand-in) ambient map x 6 / (1 + 4 x). The scales are ours (THP8's shaders weren't read); lit triangles split where the maps vary inside them, within a triangle budget - shadows softer than THP8's per-pixel maps, coarse on big triangles once the budget is spent. THUG2's level lights for the skater from the zone's tod_manager |
| Mip levels | Made (the Xbox packs its small levels into one tile: not read) |
| Collision | Original (Havok meshes; boxes as boxes, cylinders / capsules / spheres as 8-sided prisms); face flags and terrains THP8's (its terrain numbers as THUG2's nearest) |
| Space | THP8's metres x 39.37 (inches); each zone moved so the middle of its collision is at the origin |
| Restarts, rails | Original (the skate shop has none: one made over its floor) |
| Kill zones | Original where the trigger script calls a kill-skater script (0-4 per zone), also through the skater (`Skater:KillSkater`); THP8's trigger volumes (faces 0x20 + non-collidable, the Capitol's lake) as THUG2 trigger faces, named after the collision-only node whose Pos is in them |
| Gaps, scripts | Original (phase 2): the geometry's and rails' trigger scripts and what they call (thaw_scripts' translator: THP8's tokens are THAW's plus 0x4B "$" - dropped, the plain name - and 0x4C wide strings); gap names from THP8's English text. Left out: goals, chalk gaps, SoundEvent, particles, cameras; an endless loop whose waits the translator left under never-true conditions is emptied (the slums' pipe boxes hung the game); RunScriptOnObject of a script that isn't there made harmless (crashed the fun park) |
| Restarts | Original; THP8's network spawns also single-player restarts (most zones have one Player1 restart) |
| Grid pieces | Missing: THP8's Vehicle nodes are its grid pieces (kickers, quarter pipes its grid scripts place) - left out |
| Moving objects | Original LevelObjects (the gym's roof fans...) where THUG2 can (thaw_scripts.PortedNodes), sectors in their own space |
| Node flags | THP8's non-story values (game_progress_set_non_story_mode_nodeflags: gates open, barriers down); nodes left not made are left out of the scene and collision |
| Network barriers | Original (z_online_<x>'s walls, for the areas that are one zone), collision only |
| Sky | Original clouds (THP8's default sky), faded out towards the horizon (cutting them there left the dome showing through as grey spikes); its atmosphere domes (a shader) as a stand-in clear-sky gradient |
| Glows, light shafts | Stand-in blend: drawn adding, picked by their sectors' names (THP8's blend mode in the material's parameter block not found yet), at the strength of the material colour's alpha where the block has one |
| Billboards | Missing (camera-facing quads, as THAW's) |
| Props | Original models (GO_ physics props) as THUG2 bouncy LevelObjects: collision and contacts a box of the model's size, THAW's bouncy coefficients (THP8's Havok shapes and profiles not read); the scripted pendulum left out |
| Peds, vehicles, particles, sounds, music, goals | Missing: THP8 spawns its peds and traffic from its grid / ped systems at run time (no Pedestrian / car nodes made at the start - shops' two peds are story ones), its particles (.pfx, CreateGlobalFlexParticleSystem) and sound events have no THUG2 counterpart |
| Level select signs | THP8's own English area names (zone_info: SUBURBIA, MAIN STREET, THE CAPITOL, HILL TOP...; ours for training, the cartoon world, skate shop, bedroom); our own pictograms (mailbox, school bell, lockers, traffic light, bricks, gear, flag, bench, bowl, coaster, parking sign, target, cloud, skate tool, bed) |
