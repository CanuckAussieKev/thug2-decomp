# Lights as authored data (round LIGHTDATA - a design)

Status: **design, for the user's approval** (2026-12-04). No renderer change was made with it. Companion to
`docs/design/render-unify.md` (the one lighting path) and `docs/design/vulkan.md` (the rounds named here: U0b, LAMPS to
LAMPS6, U1, U2, MATALB, BIAS).

The decision (the user's): **a level's lights are data** - a light file per level that says which surfaces emit, their
colour and their brightness - drafted once by a tool from today's rules, then corrected by the user in the game. The
renderer is plain physics on that data plus the sun, moon and sky of the time of day; it reads nothing of the original's
vertex lighting as light. This is how a remaster of legacy content works in 2026: RTX Remix keeps the game's legacy
lights only as a starting point and ships *replacement lights* authored in a layer over the game's assets, keyed by the
assets' hashes; UE5 and Frostbite levels are lit by placed, authored lights, never by inference at load. LAMPS1-6
inferred the lights from the bake every time a level loaded; that inference leaves the runtime and becomes the draft tool.

---

## 1. Diagnosis: what lights the user's four shots

Poses: `thug2_2026-12-04_16-14-54` (Training, photo mode) and `16-16-08 / 10 / 12` (Barcelona's cistern, the same pose
2 s apart), night, full moon, DLSS Quality + Ray Reconstruction, 1920 x 1080 drawn at 1280 x 720, auto white balance.
Reproduced in a workspace synced to the main install (the same build, the same v34 relit data, the same settings). Each
term alone with `rt_debug_view` (the exposure held at the whole frame's), each region identified with `rt probe`
(what the camera ray hits) and `rtprobe` (a ray between two points: visibility from a lit surface to each listed lamp,
and fans of 96 rays over the whole sphere for openings), the lamps named from the lamp inventory (`[debug]
lamp_inventory`, `tools/game/lamp_inventory.ts`).

### 1.1 Training (indoors)

| Region | Term that lights it | Source |
|---|---|---|
| The bright chain-link rectangle | **emission** (in every term view: it is a surface's own glow) | Lamp **#164**: light node `36ed8862` took one triangle of the chain-link fence (sector `1ef53cb3`, material `EDC9CA04`, texture `9F12FAD0`, a blended see-through quad 3.4 x 1.9 m, 8.9 m^2) as its fixture's head - the wire's bright texels counted as lamp texels. Modelled as a "high-bay" at 25 000 lm, it emits from that triangle through the emission map: the bright wire pattern. |
| The hard-edged bright patch on the wall behind the fence | **lamps** (ReSTIR DI) | The same lamp #164: an 8.9 m^2 emitter a few units in front of the wall. The patch's edges are the triangle's edges. |
| The ceiling (the wood planks, 25 m up) | **lamps** (direct); the bounce is ~0 at this exposure | Rays from three ceiling points to every lamp of the level: unoccluded only toward **#164** (the fence, 25 000 lm), **#153** (a 4.7 m^2 lamp-texel strip modelled as a "high-bay line", 25 000 lm, no evidence of its own - `model`) and **#249** (a light node's bulb, 855 lm). The hall's troffers (41 000 - 75 000 lm) are occluded from the ceiling by their own housings. |
| Moon / sky | 0 (`sun`, `sky` views black) | **Training is sealed**: 288 rays from three points in the hall (the user's camera, `trq`, the hall's middle) over the whole sphere - none escapes to the sky. No leak. |
| Camera | EV100 3.1 - 3.3, metered 0.36 cd/m^2; white balance 4 360 K | - |

**So nothing in Training's shot is a leak or a bake term: two of the three lights on the ceiling are inferred lamps that
are not lamps (#164 certainly, #153 most likely).**

### 1.2 Barcelona's cistern (underground)

| Region | Term | Source |
|---|---|---|
| The hard white light from the upper left, sharp pillar shadows | **lamps** (ReSTIR DI) | Lamp **#229**: a 10.6 m^2 lamp-texel panel at (61, 619, 1 373), modelled as a "white street light" at 30 000 lm (`model` - no evidence), **~127 m away**, seen from the lit pillar through the cistern's one opening (a fan of 96 rays from the cistern: one escapes, toward +z). A small, distant source through an aperture: hard shadows. |
| The green on the right pillar and the left pillar's foot | **lamps** | Lamp **#411**: a green "sign or lit window" (1 300 lm) at (2 369, 209, -1 318), ~48 m away through the same opening. |
| The soft fill on the ceiling and walls | GI (ReSTIR GI) | The bounce of #229 and #411. |
| Moon / sky | 0 | The opening does not face the moon; no moonlight reaches the pose. |
| Camera | **EV100 -2.6, +17.8 stops**, metered 0.004 cd/m^2 | The cistern is lit at about 0.1 lux - moonlight's level - and the auto exposure brings it to middle grey. The "strong" white light is ~0.1 lux from a lamp 127 m away, made bright by the camera. |

**The shimmer.** A 60-frame still series at the user's pose (held camera), the green pillar (1160, 400, 280 x 380):

| Series | per-pixel std (display levels) | 16 x 16 block std | mean |
|---|---|---|---|
| whole frame, world running | 4.69 | 4.64 | 95.6 |
| `lamps` alone, world running | 4.86 | 4.72 | 91.5 |
| `gi` alone | 0.21 | 0.14 | 23.9 |
| `sky` alone | 0.00 | 0.00 | 0.0 |
| whole frame, **world frozen** (`console measure on`) | 3.69 | 3.60 | 95.2 |
| `lamps` alone, world frozen | 5.70 | 5.57 | 97.7 |

The flicker is the lamps term, and it stays with the world frozen: **not physical motion** (no water, no moving
geometry, nothing in the light changes) but **ReSTIR DI's estimate wandering**. The block std equals the pixel std: the
error is low-frequency (patches drifting brighter and darker), which Ray Reconstruction keeps as signal. Cause: the
pillar sees two of the level's 931 emitting triangles, both small, far, and through one narrow opening; ReSTIR DI picks
its candidates by power and distance from the light grid without knowing visibility, so almost every candidate is
occluded and the reservoirs that do hold #229 / #411 are few and spread - the temporal and spatial reuse then moves
them from pixel to pixel frame to frame. The exposure's +17.8 stops makes a few-percent error visible. Fixing the data
(#229 is no street light) removes most of it here; the estimator's weakness stays for any light seen through a small
opening (section 6, round LD5).

Pictures (kept, PNG): `out/lightdata/pictures/tr_terms.png` (user's shot | full | lamps | GI | sky | sun),
`out/lightdata/pictures/ba_terms.png` (user's shot | full | lamps | GI | sky | the cistern's ceiling looked at from
below), and the single frames beside them.

### 1.3 What this says about the design

None of the four complaints is a bake *light term* reaching the picture: under ReSTIR GI the light store's environment
(the bake's sky K, bounce B and residual) already has weight 0 (`ff_shaders.cpp`, relit branch, `surface_li.b` = 0
where GI lit the pixel), and the albedo is the material's, never the bake's tint (round MATALB). **All three wrong lights
are inferred lamps** - a fence, a strip, a far panel - each a reasonable reading of daylight-baked vertex colours by one
of LAMPS1-6's rules, and each wrong. That is the case for authored data: no further rule can tell a chain-link quad
with bright texels from a lit panel in a daylight bake; a person can, in one click.

---

## 2. Inventory: what the runtime takes from the original's lighting today

Line counts of today's source (`src/`). "Draft" = moves to the offline draft tool (it runs once a level, writes a light
file, is never read by the game). "Delete" = goes when the renderer reads the light file.

| What | Where (lines) | Used at runtime for | Verdict |
|---|---|---|---|
| The bake's light model fit: sun / sky / bounce / floor per level, the edges' fit, tints, residual split, object tints | `rt_relit.cpp` 1 - 2 707 (2 707), `rt_relit.h` 1 - 435 (435), most of `relit_bake.cpp`'s fit half | the store's environment (weight 0 under ReSTIR GI), the passes tier, the light field; **not** the albedo (MATALB) | **Delete** (the albedo never needed it) |
| De-lit albedo (the tint) | the same | nothing - the store's tint word holds 1 (`kRelitStoreTint`) | **Delete** - the brief's "keep the albedo" turns out to be keep nothing: the albedo is texture x the material's calibration already |
| The lamp inference: candidates, cards, pools, fixtures, nodes' heads, twins, paint rule, energy, colour evidence (U0b), photometry | `rt_relit.cpp` 2 708 - 5 115 (2 408), `rt_relit.h` 436 - 1 000 (565), `relit_bake.cpp` (2 924, its lamp half and the bake driver), `light_cards.cpp/h` (556), `rt_sun.cpp/h` (552 - the bake's sun fit) | which triangles emit, their flux and colour, which cards hide, the level's own sun | **Draft** (its output becomes the file) |
| Fixture models (kinds, nominal flux, CCT, luminance limits) | `lamp_fixtures.cpp/h` (333) | the model's flux where no evidence | **Draft** + the editor's presets |
| The relit data file (per-vertex tint, sun, sky, bounce, lamp links, emitting vertices, lamp list) | `relit_data.cpp/h` (903), `thug2-decomp-relit\*.relit` (4.5 - 13.7 MB a level) | everything above | **Delete** (replaced by the light file, ~10 - 100 KB) |
| The relit world at runtime: per-vertex sun / sky retrace and three bounce passes as the light moves, the light stream (5 words a vertex), the light field (128-unit cells), unlit object colours, first-light hold | `rt_relit_world.cpp/h` (2 941), `rt_light_field.cpp/h` (695), `rt_cel.cpp/h` (530) | the emission word (kept as data), the vertex sun visibility fallback (`v_cel_tint.a`, only where no traced visibility), the environment (weight 0), objects / particles outside ReSTIR GI | **Delete** but for a small writer of the emission word from the file (~200 lines); retrace, rebounce and the field go (their CPU and ray cost with them) |
| The relit shading branch's environment / residual | `ff_shaders.cpp` (~25 lines: `env = v_cel_light + v_cel_residual`, the vertex sun fallback) | the passes tier only | **Delete** with the passes tier (U6) |
| Lamp switches (open-sky photocell, interiors always on, game light nodes switched by scripts) | `rt_lights.cpp/h` (1 094; ~250 of it the switch) | on / off per lamp | **Keep** the switch (it reads the clock and the game's node state, not the bake); the rest (game lights as lamp models) **Draft** |
| Emission maps (a texture's lamp texels, flux kept at every mip) | `rt_emission_map.cpp/h` (250) | a lamp drawn in a texture emits where its texels are bright | **Keep** (the file's `pattern: texels`) |
| Light list scan (emitting triangles with power) | `vulkan_light_list.cpp` (1 209) | ReSTIR DI / GI / fog | **Keep** (reads the emission the file sets) |
| Lamp inventory + its overlay | `lamp_inventory.cpp/h` (1 139), `tools/game/lamp_inventory.ts` | debug | **Keep**, turned into the editor's overlay of the file's lights |
| The original's own lighting (scene lights, time-of-day colours, the D3D9 look) | `scene_lights.cpp` (623), `pc_lights.cpp` (384), `tod_manager` | the original renderer (tier A / E8) | **Keep** - untouched |
| Check programs for the inference | `vulkan_rt_relit_check.cpp` (3 918) | - | **Draft**'s tests (the lamp rules), the rest deleted |

**Totals:** about **10 500 lines leave the runtime** (fit 3 150, relit world / field / stream 4 150, data format 900,
shading 25, the inference's runtime readers), about **6 800 move to the draft tool** (inference 5 800, fixture models,
light cards, the bake's sun), and the runtime **gains ~1 200** (the light file reader and writer ~400, the emission
writer ~200, the editor's Lights panel ~600, in the level editor plugin). The relit data folder (~75 MB for the seven
test levels) is replaced by light files of a few KB to ~100 KB each.

---

## 3. The light file

### 3.1 Where

- **In the repo**: `data/lights/<scene>.json` (scene = the level's main scene checksum, 8 hex, as the relit data names
  it today; `index.json` maps scene to level name). Committed: it holds checksums, numbers and positions - no texture,
  mesh or text of the game's (the same as a layout file or a THUGPRO register entry).
- **Beside the game**: `thug2-decomp-lights\<scene>.json`, installed by `deploy_build.ps1` / the install manifest from
  `data/lights`. The editor saves there; `node tools/game/lights_sync.ts --game <folder>` copies the user's edits back
  into the repo (a diff the user can read and commit).
- A level with no file has no lamps (sun, moon and sky only) and the log says so - every shipped level gets a drafted
  file, so this only happens for a new port before its draft is made. Its sun is the one the game shows (the level's
  own sun sprite), else the default day's, 45 degrees up - for the world, the shadows and the objects alike, in every
  time-of-day mode ("One lighting state", 3.4). No lamp is invented: a file-less interior is dark but for what comes
  in from outside.

### 3.2 Keys that survive our own reconversions

A light names its surface by what the level's data calls it, not by memory addresses or vertex order:

- `sector` - the mesh's node checksum (the level file's sector name; the inventory's first column). For a placed
  object: its model checksum + `instance` (its node's checksum), or `"every"` for all its placements.
- `material` and `texture` - the material checksum and its first texture's checksum.
- `triangles` - optional: which of that sector's triangles with that material, given as their **centroids** rounded to
  1 unit (a fixture is 1 - 20 triangles; the fence's would be one). Absent: every triangle of that material in that
  sector (the usual case: a lamp's lens or tube has a material of its own).
- `shape` - optional: a hash of the fixture mesh invariant under a move and a turn about the vertical (today's twin
  transform, `relit_twin_transform`): lets the editor find "the same fixture" again after a reconversion.

Matching at load: by sector + material + texture; then triangles by centroid within 2 units. An entry that matches
nothing, or matches fewer triangles than it lists, is **stale**: logged ("lights: 2 of 41 entries in Training no longer
match the level - open the editor"), drawn in the editor in red, never silently dropped. This is RTX Remix's model
(replacements keyed by asset hashes, the toolkit flags hashes that no longer appear) with keys that are the level
format's own names, so a reconversion with the same names keeps its lights; a renamed sector is reported, not lost.

The centroids are the drawn triangles'. A change of what is drawn loses them: files drafted while curved surfaces were cut
into smaller triangles named the pieces, and 66 lamps in five levels lost some or all of theirs when the cutting went.
`tools/game/light_triangle_audit.ts` finds such lights from the level's file and, with `--fix`, names the whole triangle
each piece was cut from; the release tool runs it and fails on a lamp set by hand. Drafts are only listed: some had taken a
piece of a window or a wall for a lamp, so each is looked at before it is lit again.

### 3.3 What a light is

An **emissive surface** - the fixture's own triangles - with:

```json
{
  "version": 1,
  "scene": "4b7e41e2",
  "level": "tr",
  "sun": { "toward": [-0.752, 0.656, -0.065], "from": "draft: the bake's sun fit" },
  "lights": [
    {
      "id": "hall-troffer-03",
      "surface": { "sector": "a23778be", "material": "155f0711", "texture": "20f23e10",
                   "triangles": [[239, -309, -4069]], "shape": "9c1e44a0" },
      "colour": { "kelvin": 5400 },
      "flux_lm": 42000,
      "faces": "front",
      "pattern": "texels",
      "switch": "always",
      "draft": { "source": "pool card + identical fixture", "confidence": "medium" }
    }
  ],
  "cards": { "hide": ["7f51d464"] },
  "seals": []
}
```

- `colour`: `{ "kelvin": K }` (a black body, 1 000 - 12 000 K - white lights) or `{ "rgb": [r, g, b] }` (a chromaticity
  in linear Rec. 709, normalised - signs, neon, coloured lights).
- **Brightness as luminous flux** (`flux_lm`), the unit a lamp is sold by and UE5 / Frostbite / RTX Remix all offer for
  local lights; the editor shows the resulting luminance (nits) beside it. The radiance is the flux over pi x the
  emitting area x the faces that emit x the pattern's mean (today's photometry, `relit_lamp_photometry`, unchanged).
  `luminance_nits` may be given instead (a screen, a lit sign whose size is what matters).
- `faces`: `front` / `back` / `both` - which side emits. Today two-sided materials emit both ways, which lit
  Training's ceiling from hanging panels; a troffer emits down.
- `pattern`: `texels` (emits where the texture's lamp texels are - the emission map) or `whole` (the surface uniformly).
- `switch`: `always`, `dark` (on under the open sky's photocell level - today's rule), or `{ "node": "36ed8862" }`
  (follows the game's light node, which the level's time-of-day scripts turn on and off).
- **Shaping (a cone, an IES profile): not in version 1.** The light leaves real geometry: a recessed fixture's housing
  and a street lamp's head already shape it, as an emissive mesh does in RTXPT or UE5's path tracer. Add `shaping` only
  if a level needs a spot whose original geometry is a flat card (stadium floods); measured first.
- `draft` is the draft tool's note (why it thinks this is a lamp); the game never reads it; the editor shows it.

**Sun, moon and sky stay physical** from the time of day (rt_daylight: the sun's and moon's irradiance, the sky
model, clouds) and are not in the file - except the level's **own sun direction** (`sun.toward`), which the clock needs
to place the level's own day and which today comes from fitting the bake's shading (`rt_sun.h`). It becomes a drafted,
editable number like the rest. A file without it doesn't take the sun away (3.4): only `"outside": "none"` does.

`cards` lists the original's light cards (additive glows and pools drawn as cards) that are hidden while the level is
lit by its lights - today a rule decides (`light_card_hidden`); the draft writes the rule's answer, the user can keep a
glow card the rule hid.

### 3.4 One lighting state (round ONESUN)

The file says three things about the outside, and each has one meaning for every consumer:

| The level's data | The sun | Who gets it |
| --- | --- | --- |
| no light file | the sun the game shows (its sun sprite, above the horizon), else the default day's (45 degrees up) | everyone |
| a file with `sun.toward` | the file's | everyone |
| a file without `sun` | as with no file - the file gives no direction, it doesn't say "no sun" | everyone |
| a file with `"outside": "none"` | none - no sun, moon or sky | no one |

"Everyone" is one published state a frame (`engine/gfx/rt_daylight.h` `DayLight`, `light_source`): the time of day's
clock makes it where it drives (`tod` other than `level`, or the clock running), and wherever the light model lights
the level and the clock doesn't - `tod=level`, the front end's level, a career level running its own day - it is the
same model stopped at the level's own time (`day_clock.cpp publish_own`: `fit_native_day` for the level's
time-of-day state now, the light `day_light_at` gives then, the weather's clouds over it). Nothing else works a sun
out: the scene's sun the shadows, ReSTIR, the reflections and the air trace toward is that state's light
(`rt_sun.h resolve_scene_sun`), the lit world's sun and sky are that state's (`rt_light_world.cpp
publish_world_light` - which only copies it), the objects' key light reads the lit
world's, the sky, the clouds, the lamps' photocells, the meter and the frame's pre-exposure read the state itself.
A direct light nothing traced is no light, for an object as for a world surface (`ff_shaders.cpp`).

One fact of the state is not light: `own_time` - the state is the level's own time's, so the game's own
time-of-day state still stands. The level's fog is the level's there (kept as a medium, lit by the state's sun and
the lamps); where the clock drives, the fog the game's time-of-day scripts would have set gives way to the weather's
air (`vulkan_rt_fog.cpp` `clock_air`).

Before, `tod=level` published no state, and three places answered "is there a sun" apart: the scene's sun came from
the file alone (no file, or a file without `sun`: none - so no shadow pass, no direct sun on the world, the original's
projected skater shadow back), the lit world's sun was worked out in `publish_world_light` from the level's own day
with a default sun (so the objects' key light had a sun the world didn't - and an object
whose key nothing traced took it whole: a white skater in a dark hall), and the lamps' photocells read a third copy
kept with the emitters. The frame's pre-exposure exists only with a state, so at `tod=level` it was 1 and every
display-referred colour (a glow card, a crowd sprite) took the whole camera factor - x 604 in a dark shop: white
blobs. All of it went with the one state; `tod=level` without ray tracing publishes nothing, as before (the original's
lighting exactly).

What `tod=level` shows that it didn't: traced sun shadows and direct sun in levels without a file's sun (a shadow
pass now runs there), the level's own evening or night state as the model's evening or night (a low sun, the moon,
the lamps' photocells), the weather's clouds over the level's own light.

---

## 4. The editor

**In the level editor's ImGui** (the plugin already has picking, an Inspector, an Outliner, saving per level and its
own free camera), a **Lights** panel; photo mode gets the same panel on a key (`L`), drawn over the picture and left
out of screenshots, so the user can fix a light while framing a shot. One implementation, two entry points.

- Point at a surface (the camera ray's hit, `rt probe`'s code): the panel shows its light or "no light" and the draft's
  note ("light node 36ed8862 took this fence as its head - lamp texels").
- **Glows** on / off. **Colour**: a Kelvin slider (warm 2 700 - daylight 6 500) or a colour picker. **Brightness**: a
  lumen slider on a log scale with presets (bulb 800, tube 2 500, street light 12 000, high bay 25 000, flood 60 000).
  **Lights up**: down / up / both. **Shape**: lit parts / whole surface. **On**: always / at night / with the level.
- **Same lamp everywhere**: every copy of the fixture (the shape hash) highlighted; apply to all.
- **Lights** list: every light of the level, sorted by brightness or by draft confidence, with a jump-to; stale entries
  in red. Overlay: the inventory's outlines (green = light, magenta = glows without light, grey = off).
- **Save** writes `thug2-decomp-lights\<scene>.json`; **Undo** per edit. Every edit applies at once - the light list is
  rescanned each frame and the emission writer rewrites the touched sector's emission words - and `lights reload` on the
  console (and saving) reloads the file without restarting the level.
- **Cards of a level without a draft** (round REMASTER): console `lights cards` lists the level's light cards by the
  draft's rule (an additive first pass whose texture doesn't move - `rt_record::light_card_material` -, and the light
  volumes), `lights cards hide` puts them all in the file's `cards.hide` as one edit (one UNDO). A level authored by
  hand from nothing (Slam City Jam: no draft ever ran) gets the halo and glow cards out with it; a card the user wants
  back goes in `show` as before.
- **Blocked lights** (round REMASTER): console `lights blocked` lists the lights whose light never leaves their own
  fixture. Each light's triangles send a fan of rays off the face they emit from (`light_file.h way_out_rays`: the
  normal and six at 60 degrees round it); a ray leaves when nothing opaque stops it within 3 m (farther than a shade, can or housing reaches). A
  light with under 5 % leaving is tagged on the wrong side (a closed bulb sending inward - Training's hanging cans had
  their cord tagged, `faces: back`) or behind its own lens (Slam City Jam's pendants tagged as the shade's inside, the
  lens disc closing it). Such a light is never reached by next event estimation: ReSTIR DI's `lamps` view is black round
  it and what light there is arrives by the rare path that hits the emitter - dim, and speckled. Run it after tagging.
- `rt probe` names the sector of the mesh it hit (`light store: ...; sector 10d638ee`): what a light's `surface` is
  keyed by, for a piece the pick passes through (a see-through lens disc under a ceiling).
- Short copy, skate-game voice: LIGHTS, GLOWS, COLOUR, BRIGHTNESS, GLOWS FROM, PICK, PART, WHOLE PIECE, EDGE ANGLE, SAME
  LAMP EVERYWHERE, OUTSIDE LIGHT, LEAK CHECK, UNDO.

### 4.2 Part of a fixture (round LD4c)

A fixture is often one mesh: a pendant's shade, its lens and its cap are one joined piece, a street light's head and its
pole too. The light file already names a light's triangles by their centroids (`surface.triangles`), so any part of a
piece is data the format holds; the editor picks it.

- **Pick by region.** A click takes the smooth region round the triangle under the pointer: the triangles reached from it
  across shared edges (two corners at the same place) where the faces turn by at most the EDGE ANGLE (40 degrees by default,
  1 - 179) - `light_file.h smooth_region`. Practice: Blender's *Select Linked* delimited by sharp edges, the smoothing groups
  of modelling tools; the emissive mask of RTX Remix / UE5 (the part of a mesh that emits is chosen on the mesh). PICK:
  WHOLE PIECE takes everything joined (LD3's selection). On a light's triangle a plain click still selects that light.
- **Shift / Ctrl.** Shift-click adds the region to the selection - and, when the selection is a light, to that light's
  triangles on that mesh (a surface of its own on another mesh); Ctrl-click takes it out (a surface that named every
  triangle of its mesh is first spelt out; the last part can't be taken - GLOWS off does that). Each is one edit: saved at
  once, marked `"by": "hand"`, one UNDO step. The hover shows exactly what a click would take: the light's triangles
  (yellow, no modifier), the region to add (green) or to take out (red).
- **Alt: ONLY THIS.** Alt-click makes the clicked part (region or whole piece) the light's only emitting triangles on that
  mesh (its other meshes keep theirs; Shift-click adds more afterwards). On a surface with no light yet it just selects the
  part. Same save / `by: hand` / one UNDO step; the hover shows the part in blue; SAME LAMP applies it to the copies.
  Console `lights pick <across> <down> only`. Practice: Blender's select linked + invert, RTX Remix's emissive mask.
- **GLOWS FROM.** The light's faces (LD3) named by the light's shape: a shell (its faces point out of - or into - its
  middle more than they point one way: a shade, a globe) gets INSIDE / OUTSIDE / BOTH (inside: the faces turned to its
  middle); a flat panel DOWN / UP / BOTH; an upright one FRONT / BACK / BOTH.
- **SAME LAMP EVERYWHERE** matches whole pieces (the fixture the selection is in, `light_shape`) and puts the selected part
  on each copy by its place in the fixture - `light_file.h map_fixture_part`: the turn about the vertical through the
  fixtures' centres that lays one copy's triangles on the other's, each part triangle the nearest of the copy's there.
  APPLY TO ALL gives each copy's light (or a new one) that part and the selected light's settings. A mirrored copy isn't
  found (no turn lays it).
- **What a part looks like - one face rule for the draws and the rays.** The draws showed a light's glow on the wrong face:
  the game culls its clockwise faces and the Vulkan draws take clockwise as their front, so the face a one-sided material
  shows is Vulkan's *back*, and the emission test (`gl_FrontFacing` = the light's front) put the glow on the face its light
  doesn't leave (Training's pendant: `faces: back` - light out of the opening - drawn glowing outside; `front` - light out of
  the outside - drawn dark). Fixed in ff_shaders.cpp; the rays' `emitter_faces` was right. And a surface is drawn from every
  face its light leaves: a mesh whose light sends from the back of a one-sided material (an open shade lit inside) is
  drawn from both faces (`rt_light_world.h emits_from_back`, pc_mesh_render.cpp) - the inside the game never showed is
  where the glow is seen from.
- Not done: a part's edge shares its corners with the triangles beside it, and the light store is a vertex's (LD2), so a
  part's light fades across the next triangles' corners (the photometry counts it). Exact edges need a triangle's own
  emission (the primitive's id in the draws and the rays) - a store change for a later round if parts show it.

### 4.1 Where hand edits live and how they ship (round LD4b)

A hand lighting edit is permanent level data, not a draft's guess. The rules:

- **Written at once.** Every editor edit (both entry points - one implementation) is written to
  `thug2-decomp-lights\<scene>.json` the moment it is made; UNDO steps back and writes again. Nothing lives only in memory,
  so a level reload or a restart can't drop an edit (the panel says SAVED AS YOU GO; `lights save` writes once more).
  The editor's `emitting_m2` measure (the area a touched light is drawn over) is written a frame or two later, once the
  world has matched the edit.
- **Marked.** A light the editor creates or changes carries `"by": "hand"`. GLOWS off doesn't delete a light: it stays in
  the file as `"off": true` (matched and picked as before, grey in the marks, sending nothing - `light_luminance` is 0),
  so no redraft can bring the lamp back. The level's `"outside": "none"` (below) is hand data too.
- **The repo's `data/lights` is the source of truth.** Installs (`lights_draft.ts install`, which `deploy_build.ps1` runs)
  put it beside a game; a file the game folder changed since its install is kept ("changed in the game" - the editor
  saved there), and `--force` still merges the game file's hand lights, `outside` and `look` into what it installs - it never
  takes a hand edit away. Each install also keeps the installed text in `thug2-decomp-lights\.installed\` (the base).
- **Sync.** `node tools/game/lights_sync.ts status|pull --game <folder>` brings a game folder's saved files back into
  `data/lights`, three-way against that base: a file changed in the game only is taken - its changed lights marked
  `"by": "hand"`, and a light the old editor deleted comes back as a hand-marked `off` light (files saved before LD4b carry
  no marks); a file changed on both sides is merged per light (the hand light wins, the game's `outside` wins) or, where
  both changed a light that isn't a hand edit, reported and left. A second pull changes nothing (the merge is compared
  by structure, not text). The lead runs it on the user's install and commits the result.
- **Redrafts.** `lights_draft.ts collect` merges a fresh draft around the repo file's hand lights (`light_merge.ts`): a
  draft light with a hand light's id, or sharing triangles with it, is dropped for it (the hand light takes its place);
  hand lights the draft doesn't touch are kept at the end; the repo's `outside` stays. The "full redraft at the end" is the
  same collect - it can't replace or remove a hand edit.
- **The installer** (THUG2-DECOMP's: the player picks their THUG2 folder, everything is converted) is not built yet. It
  applies `data/lights` after converting, as an install with the game folder fresh: the files copy as they are, hand
  lights included - they are part of the level's data, never regenerated from the player's files.

**Outside off (`"outside": "none"`).** A sealed interior - a windowless hall: the sun, the moon, the stars and the sky
light nothing in this level, and a ray that escapes it sees black. The practice is a UE5 / HDRP interior with no
directional light and no sky light (UE5: the Directional Light and Sky Light removed from the level; HDRP: the sky's
exposure and the sun off in the volume). One path, no per-level branch: the level's file says it, the clock's published
light has the sun, the moon and the sky's light stripped (`rt_daylight.h set_outside_none` - everything reads
`day_light()`), so the lit world's sun and sky, copied from it, are zero (`rt_light_world.cpp publish_world_light`), the
scene sun resolves to none (`rt_sun.h resolve_scene_sun`: `outside_none` is one of its inputs), and the sky passes'
exposure is 0 (the atmosphere's table, the drawn sky, the clouds, the sun's
disc). Lamps are lit as before. The Lights panel's OUTSIDE LIGHT toggle writes it (console `lights outside on|off`).

**Leak check.** The panel's LEAK CHECK (console `lights leaks`): from the camera a fan of 16 384 rays over the sphere and
one through each cell of a 768 x 432 grid over the picture; cut-outs count as what they are (a grate's holes let a ray
through) and only the opaque level geometry stops a ray (instance mask 0x01 - what the shadows and the sun use: glass and
halo cards don't seal a hall). The panel prints how many rays escape - hit nothing - whole and in view, as counts and
fractions, and where the gaps are (a ring of rays a third of a degree round an escaping ray hits the surfaces the gap is in:
their mean, in 120-unit cells, the biggest first), and draws a sample of the escaping rays as orange lines (and dots) from
where the check was made - move the camera and the lines run through the gap. Measured at Training (afternoon, the user's
three poses, 348 160 rays): 84 of 348 160 (0.024 %, all from the sphere's fan, none through the picture) at the crack's
pose, 1 at the grate's, 2 at the ceiling lamp's. **The user's wall-foot crack and grate are not escapes**: no ray from the
camera - nor a ray from a seen point toward the sun or six toward the open sky (tried, 331 776 points, 0 reach it) - gets
out past them; the ceiling (y 984) is solid world geometry. Their glow is the lighting's: with `"outside": "none"` it is
gone (the sun, the moon and the sky light nothing). The check finds real openings; a hall whose light comes through no
opening a ray can find needs the renderer's light paths looked at, not a seal. Seals (a light-only blocker in `seals`) are
the follow-up.

---

### 4.3 Judging a level: the sample set (round REMASTER)

One spot that looks right says nothing about the next room. A level's lighting is judged at its **sample set**
(`data/light_samples/<level>.json`, `tools/game/light_samples.ts`): places derived from the level itself - its
collision's floor on a 120-unit grid, flood-filled from the restarts (a step up of at most a cell, any drop, nothing solid
in the way), then spread by farthest-point sampling so every room, ramp, stand and back corridor has a place before
any area has two - each with four views (the longest sight line, the opposite way, across, up at the roof and the
lamps). `plan` writes the automation commands that capture the set with the world frozen, `report` gives per view the
metered luminance and EV100, the picture's mean, its near-black and clipped shares and its lone bright pixels, worst
first with a verdict, and contact sheets to look at. The same set is captured again after every lighting or renderer
change; `motion_error.ts --samples <set>` takes any `<place>_<view>` as a spot for the error in motion against the
reference. What the rule can't reach (a ledge more than a cell above everything round it, a place only a gap or a
spine transfer leads to) is not sampled: the report says so.

## 5. Leaks: lamps-only interiors

Measured, not assumed:
- **Our rays already treat every triangle as two-sided** (`VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR`
  on every instance, every ray) - the setting RTX Remix ships by default (`rtx.enableCullingInSecondaryRays` off) for
  geometry that was never watertight. A single-sided wall seen from behind already blocks light.
- **Training is sealed** (288 rays from three hall points, 0 escapes): its indoor problems were lamps, not leaks.
- **Barcelona's cistern** has one opening (1 of 96 rays escapes) - a real one; the light that came through it was a
  wrong lamp and a sign.

So sealing is a tool, not a system: a **leak check** in the editor (the fan of rays from the camera, escaping
directions drawn as lines, and the fraction printed) and, where it finds a gap that is not an opening in the level's
design (a missing roof panel the original hid with its bake), a **seal**: a box or quad in the file's `seals` list that
only light rays see (not drawn, no collision, its own instance mask so the camera, reflections and the skater's
collision ignore it) - UE5's shadow-only proxy (a mesh with *Visible* off and *Hidden Shadow* on), the practice for
fixing light leaks through geometry that wasn't built for it. A seal is an authored fix the user can see and remove,
never inferred.

### 5.2 Glazing and seals (round GLAZING)

**Glazing: painted windows that pass light.** The originals drew many windows as panes painted on a wall's texture - an
opaque material. A level's file can name such a window and which of its texels are glass; those texels then pass every
ray and every draw - the sky is seen through the panes and daylight comes in - by the path a cut-out already takes
(alpha test in the raster, opacity micromaps and the any-hit test for rays): the practice of a game's glazed windows
drawn as alpha-tested cut-outs where the glass itself isn't drawn.

```json
"glazing": [
  { "id": "window-f953ecf7", "material": "950a972b", "texture": "f953ecf7",
    "glass": { "rects": [[0.1875, 0.125, 0.375, 0.375], ...] }, "draft": { "rule": "..." } }
]
```
- `material` (the checksum), `texture` (optional: the material's own first texture; none - any).
- `glass`: `rects` (u0, v0, u1, v1 in the texture, 0 - 1: a texel whose centre is inside one is glass) or `key`
  (`[r, g, b]`, 0 - 255) and `within` (the largest RGB distance from it). `"by": "hand"` keeps a hand entry through
  redrafts; `draft` is the rule's note.
- At run time (`src/render_pc/rt_openings.h`) a named material's texture is replaced, the first time the ray tracer
  records it, by a copy whose glass texels have alpha 0 (the others 255; its smaller levels keep the glass's share -
  alpha-to-coverage-preserving mips) and its alpha reference raised to at least 128: the raster, the rays and the opacity
  micromaps all read the same material. The file changing (the editor, a reload) re-glazes; a material that was not
  alpha-tested before is only re-masked in the scene at the next level load.

**The rule that drafts it** (`node tools/game/glazing.ts survey|draft`): a window texture has glass texels (blue: blue
20 over red and not under green) in panes - runs filling their box (80 %), two or more of a size, together 10 - 80 % of
the texture; and it is an interior's window when, at sample points over its triangles, one side is a room (roofed, a
wall across, both facing into it - from inside a hollow facade's building a ray meets their backs) and the other side
the outside. A facade's painted windows are listed and left painted: glazed, they would open a hollow shell to view.
Measured over THUG2-2's levels (THUG2's and the ported ones, 2026-12-11): 126 window textures, 9 an interior's - foun
f953ecf7 (2 537 m^2, 9 panes, 26 of 28 samples), BE f8151d28, SE 1ec0b98c, kyoto 7b1eead1, sc2 28bc0db0, tok 97ab31ca,
vc 16e96824, z_ho 1b572a47, z_sv2 52da32e4. Only Foundry's is in a light file so far (a level's glazing is applied by its
file, when its round looks at it).

**Seals: light-only blockers.** A `seals` entry is a planar polygon (world units, three corners or more, a fan from the
first) that only light rays see:

```json
"seals": [ { "id": "gable-south", "polygon": [[-2950.5, 1856, -2525.5], ...], "by": "hand" } ]
```
- Its own instance mask (0x10, `kLightOnly`): every light-visibility ray (the shadow and light rays' one
  `ray_blocked`, the sun's map, the bounce and GI traces, the reference path tracer's bounces) adds it; the camera's
  rays, reflections, the front layer and the eye's sight don't. It has no collision and isn't drawn. A seal blocks as
  an opaque black surface (it reflects nothing). The leak check counts it.
- Foundry's two open gables (z -2525.5 and 4692.3, between the wall tops at y 1856 and the roof's ridge) are sealed:
  the open triangles the original's bake never let light through - and the top of the north end's bay (x -4650 ..
  -3450, out to z 4853), open to the sky at its walls' height: the afternoon sun came in over it under the gable's seal. With them and the glazing, Foundry's file no longer
  says `"outside": "none"`: daylight comes through its windows only.

### 5.3 Placed fixtures (round REMASTER2)

A light is a surface of a lamp that is there (3.3): where a level has no lamp, nothing lights the place. Some rooms the
original lit only in its bake have no fitting at all - Slam City Jam's exit vestibules, beyond each concourse corridor's
door. A level's file can place fittings there: real geometry, drawn, traced, reflected and shadow-casting like the
level's own, and lit by a light entry like any other - no invisible fill light exists in this design.

A placed fitting is a copy of one the level has (round REMASTER3; before, a shape the game built - a "batten" - which
no level's art had drawn): the same meshes, materials and textures, the same size, so a placed lamp is the level's own
lamp wherever it stands.

```json
"fixtures": [
  { "id": "concourse-west-1", "kind": "copy", "of": ["c2160c9c"], "at": [-5252.5, -743.645, -292.079], "by": "hand" }
],
"lights": [
  { "id": "concourse-west-1", "surface": { "fixture": "concourse-west-1", "material": "a0ecd179", "texture": "0e34b714" },
    "colour": { "kelvin": 4000 }, "flux_lm": 9000, "emitting_m2": 1.65, "faces": "front", "pattern": "whole",
    "switch": "always", "by": "hand" }
]
```
- `kind`: `copy` - the only one; a file with another is refused.
- `of`: the sectors of the level's scene the fitting is made of (their names' checksums, as a light's surface names a
  sector): each is copied whole - every mesh, with its material and textures as they are. One fitting is often one
  sector (Slam City Jam's four-tube fluorescent fitting: its mount, reflector, end plates and tubes are five meshes of
  one sector); a fitting drawn as several sectors lists them all, and they move as one.
- `at`: where the middle of those sectors' box goes (the box as the level's scene has it: `lights` shows a sector's);
  `turn`: degrees about the up axis, from +z toward +x (absent: as the source stands). To hang a copy from a ceiling of
  the source's height, keep the source's own height in `at`: the mount then meets the ceiling as the source's does.
  Written to a thousandth of a unit.
- A light names a material of the copy as it names any surface, with the fixture in place of the sector:
  `"surface": { "fixture": "<id>", "material": ..., "texture": ... }` (`"part": n` for the n-th sector of `of`, from 0).
  A light on a fixture the file doesn't place, or on a part it hasn't got, is refused, as are two fixtures of one id.
  The copy's lamp is the source's: the same surface, colour and `emitting_m2`; its flux is the room's to set.
- At run time (`src/render_pc/light_fixtures.h`): each source sector is copied within the level's scene by the engine's
  own sector copy (what the park editor's pieces and the level editor's copies use: buffers of its own, the level's
  materials), named `light_fixture_<id>` (`light_fixture_<id>_<n>` from the second), then turned and moved to its
  place. From there on it is a sector of the level: the same draws, the same ray-traced instances, the same light
  store, the one light path (`rt_light_world` matches the light to it by sector and material as it matches every
  other); a rule that names the material (`cards.show`) holds for the copies as for the sources. No game data is in
  the build: the geometry is read from the loaded level. A source the level hasn't got (or one that is an instanced
  model, not the level's own meshes): the fixture isn't placed and the log says which
  (`fixtures: "<id>" is a copy of sector ..., which the level hasn't got - not placed`). The file changing (the editor,
  a reload) places them again; the level unloading removes them.
- No collision: the copy's collision, where the source has any, is never put in the scene's grid and is switched off.
  Place them out of the skater's reach - under a ceiling.
- The tools carry them like seals: authored, never drafted, the existing file's kept through a redraft, a three-way
  merge taking the side that changed them (`tools/game/light_merge.ts`).
- Checks: `thug2_light_file_check` - the entry read, written and refused; where a source's point stands in the copy.

Slam City Jam's six exit vestibules (each a funnel from its corridor's width to 12 m at the exit doors, 17 m long, no
lamp in the original): three copies of their own corridor's fitting each, all along the corridor's direction - two side
by side in the wide end, one on the corridor fitting's line in the funnel - at 9 000 lm against the originals'
10 000 lm: what keeps the vestibules at a mean of 200 lx by `lights lux` (three at 10 000 lm: about 222 lx).

**Look for the level's own fittings first.** Slam City Jam's corridors were reported as having no lamp (round
REMASTER); each has one - a four-tube fluorescent fitting on its ceiling, whose tubes are an additive material
(`a0ecd179`) the light-card rule took for a glow card and `lights cards hide` hid with the real cards. A lamp drawn
additively is still the lamp: such a surface goes in `cards.show` and gets a light. Before placing a fixture, list
what hangs in the room (`rt probe` up at the ceiling; the materials `cards.hide` names).

Hiding a glow can switch off its lamp: Slam City Jam's floodlight rack kept its lamp faces as an unlit picture when its
glow sheet was hidden. `tools/game/lamp_card_audit.ts` lists such lamps - a hidden card no light of the file is in, over
a surface of its own outline whose picture is of lit lamps, or a surface inside it drawn with its own picture (the EXIT
signs there). They are candidates: bright marble or a painted panel passes
too, so look at the surface before giving it a light.

**Measured illuminance.** Console `lights lux <x> <y> <z> [<nx> <ny> <nz>]` gives the light the level's lamps put on a
point (facing up by default), in lux: direct - every lit light's triangles cut into pieces small against their
distance, each piece's ray to the point traced (`light_file.h illuminance_samples`: luminance x cos x cos x area /
distance^2, the point method of lighting practice) - and the first bounce (192 cosine-spread rays, each surface's own
direct light x its albedo). The lamps alone: no sun or sky, no light after the first bounce - a floor of what the
renderer shows. A level's fluxes are set from it: choose each area's target (EN 12193 for sports floors, EN 12464-1
for circulation and work areas), measure a grid of its floor, scale the lamps that light it.

Two limits of the measures, for a surface whose picture emits in part (`pattern` `texels`) or repeats across it: `lights
lux` takes the whole triangle as emitting, so it reads such a light too bright by the share of it that is dark; and the
area a `flux_lm` is spread over is read at 36 points a triangle, which miss or repeat a picture that tiles many times
(the rack: 4.0 m^2 read, 23.2 m^2 drawn). Give such a surface its `luminance_nits`: its lamps' flux over pi x their
drawn area.

### 5.1 Leaks the renderer made (round SKYLEAK)

Training in daylight showed light the leak check couldn't find (it has no geometric opening on those paths): a white
glow along a wall's foot, a grate's holes bright, smears along the hall's vaulted roof - all gone at night and with
`outside: none`. Term by term (`rt_debug_view`), three mechanisms, each fixed where it lives:
- **The crack: the sky under the horizon.** `sky` showed the glow, `sun` didn't - GI's samples that saw the sky. A fan of
  rays from the glowing wall point (`rtprobe`) escaped only downward: through a sub-unit gap between a ramp's deck and
  the wall, into nothing under the level, where the sky's grid gave the atmosphere table's lower half (the horizon's
  haze giving way to the model's far ground - bright at noon). Under the horizon a ray that leaves the world meets the
  ground the level stands on, so the lighting's sky (the grid every miss and every sky sample reads -
  `vulkan_light_list.cpp kSkyGridGlsl`) is black there - UE5's sky light with *Lower Hemisphere Is Solid Color* (black),
  as our even sky always was. The drawn sky keeps its haze (the far world seen past the level's edge). Round HEADS met
  the same light coming up through Training's pit.
- **The roof: the air's sun map.** `fog` showed the smears, and they moved with `rt sun`. The froxels read the air's sun
  map (rays traced down the light's way, a texel each) with a two-texel bias and bilinear weights: under a roof that is a
  single sheet of triangles the air along it was lit through it - a shadow map's leak through thin occluders. The map
  now answers only where it is sure (before or past all four texels' first hits by a texel); in between the light's
  ray is traced (`vulkan_rt_fog.cpp map_light_seen`). And a froxel sample within 5 % of its pixel's surface is kept only
  if the eye's ray reaches it (a sample just past the roof had passed the depth test - the depth's pixel is not the
  sample's ray).
- **The grate:** behind it a closed box; with the crack fixed its holes read the same at noon and at night (`gi` view,
  `rt tod night`): what remains is the hall's lamps' bounce, not daylight.
`rt_fog_check` holds a room of single sheets seen from under its roof: its air 0 (0.00021 of the open air's before).

---

### 5.4 Daylight an interior's picture showed without a leak (round REMASTER3)

Slam City Jam has no opening in its hall or concourse (`lights leaks`: 0), yet two things drew white there by day and
not by night. Both are the renderer meeting geometry that is one sheet of triangles thick, with the open day beyond it
- some 500 times the interior's light at the interior's exposure - and neither is a level's fault.

- **No sky behind a surface the draws show** (round REMASTER4; round REMASTER3's rule was "the sky only where the
  eye's ray leaves the world"). The draws cull back faces; the rays take every triangle as two-sided (5). The sky's
  composite draws wherever the depth kept its far value, and that happens for three reasons, told apart by a ray
  along the pixel (`vulkan_rt_sky_pass.cpp`, the sky-seen step; over the sky's samples only, while the scene is
  traced; the ray is the pixel's own segment from the near plane to the far plane, what the draws clip to):
  1. *Only what the draws cull lies there* - backs of one-sided faces: the camera behind a wall or under a floor, the
     back of a facade past the level's edge. The game shows the sky through them, and so does the step: **what the
     draws cull stays invisible.** Round REMASTER3 painted these black - every sky pixel of a camera under Boston's
     plaza, slabs at Slam City Jam's street end.
  2. *A blended surface is drawn there with the world's back behind it.* A blended draw keeps no depth where it
     shows what is behind it (drawn alpha 0.85 - 0.9: 10 - 15 % of the pixels), and behind Slam City Jam's passage
     floor is the escalator pit, its walls seen from the back and culled: the sky, white at the interior's exposure.
     No light of the sky comes that way (the light's rays are blocked by those walls). The test: a blended surface the
     draws show from the eye's side as a surface (`drawn_kept`, the camera rays' own test: an alpha blend at least
     half covering - not glass's clear part, a filter, an added card or a cut-out's hole) with a surface of the solid
     kinds behind it, whichever way that one faces. Black: the unlit back of the world.
  3. *A crack of the draws* (a vertex on another triangle's edge): the ray meets a solid surface the draws show from
     the eye's side (its material two-sided, or its front - `rt_scene.h` kFrontFaceSign). Black.
  Left as the draws give it: glass or a thinly covered pane with culled backs beyond it (it was sky, and the pixels
  beside the pane are sky by 1), an alpha-tested surface's kept texel (the draws' own test let the pixel through:
  their texel is the mip's, a ray's is not), a camera outside the world looking at it through its culled faces - at
  an interior's exposure that sky is white, as the daylight is. `[debug] rt_debug_view=sky_seen` paints the samples
  the step takes (red 3, green 2) and, blue, the sky it leaves where round REMASTER3's rule took it;
  `tools/game/sky_seen.ts` counts them over a level's sample places (street level, under the floor, behind a wall,
  above the roofs).
- **A light ray from a surface the eye sees starts back along the eye's own ray.** Every such ray started off the point
  along its normal (1 unit and more for the sun's shadows, 0.02 + 2e-5 x the coordinate elsewhere). A face that meets
  a one-sheet ceiling - a conduit's upper side along a wall top - lies within that offset of the ceiling over a strip
  beside the contact, and its ray started above the ceiling: in the open, in the sun. Now the same clearance is taken
  back along the eye's ray (at most four times as far along it): that segment is known to be free, and it is where
  the point's own error lies (a depth's). The sun's shadows, the front layer, the forward-shaded see-through
  fragments, ReSTIR GI's rays from the primary surface (`local_light_origin`, `ray_start`). Not changed: rays
  from a path's later points (a hit knows no free segment but the ray that reached it: the same rule would apply with
  that ray; their offset is the small one), the path reference, and **ReSTIR DI's lamp rays - open**: with the same
  start there, the lit glow shapes at New Orleans' balcony spotlights shrank at night (a view from 600 units), away
  from the reference's picture, which the normal's start matches; why was not found (their rays go through
  `ray_light_leaving`, which takes the surface's normal for the side the ray leaves by). So a lamp's light still
  starts along the normal: a face within the offset of a one-sheet wall with a lamp behind it could show that lamp.

## 6. Rounds

Each round mergeable and measured (the acceptance measures the recent rounds use: `scene_bias` against the 512-spp
reference, the still series' per-pixel std, `motion_error`, `frame_bench`, the check programs, `npm` checks).

**LD1 - the light file and its reader (no look change).** The format (3), its reader and writer, the stale report; the
emission writer from the file (sector + material + triangles -> the emission word and the emission map pattern, faces,
switch); card hiding and the level's own sun from the file. The draft tool: today's bake lamp half, run offline
(`thug2-decomp.exe -lights-draft <level>`, `tools/game/lights_draft.ts` for many), writes files for the seven test
levels (TR, BA, AU, BO, nj, NO, sch) from the v34 rules, the `draft` notes filled from the inventory. The game reads
lights only from the file; the relit data still supplies nothing else at runtime but what LD2 deletes.
- Accept: at the test spots (tr, tru, trq, ba, bas, ban) the picture equals v34's within the sessions' spread
  (`scene_bias`, a still series' mean); every lamp of the v34 inventory present in the file with the same flux and
  colour (a table); a reconversion of one ported level keeps its file's matches (or reports the stale ones); a hand
  edit of the file changes the light after `lights reload`.
- **As built (round LD1, 2026-12-04).** `engine/gfx/light_file.h` (the format, its reader and writer, pure;
  `thug2_light_file_check`), `render_pc/rt_relit_world.cpp` (the file read when the level arrives and on the console's
  `lights reload`; each world mesh's surfaces matched - sector or object, material, texture, triangles by centroid within
  2 units; the light store's emission words written from the file's lights; the level's lamps for the lamps pass and
  the rain from the file; the stale report), `engine/gfx/day_clock.cpp` (the level's own sun), `render_pc/lamp_inventory.cpp`
  (the draft), `tools/game/lights_draft.ts` (collect, install, table), `data/lights/` (the seven drafts, `index.json`).
  Which lights a level uses: its file when `thug2-decomp-lights\<scene>.json` is there - then the relit data's lamps
  light nothing -, else the relit data's (LD2 deletes that path). No setting: the file's presence decides, per level.
  Where it differs from the plan above:
  - **The draft is the game's lamp inventory written as a file** (`[debug] lights_draft=1`, any run - not a batch mode
    of its own): the relit data's v34 lamps as they show light, so the drafts are today's rules exactly. A level's
    lighting states show different meshes (the night's), so each level is drafted at noon and at night and the two
    drafts merged by the game (a lamp's surfaces, the union of its triangles).
  - **A light may have several surfaces** (`"surfaces": [...]`; one is `"surface"`) - one fixture over two sectors, the
    same lamp's copies.
  - **`emitting_m2`** beside `flux_lm`: the surface's emitting area as drawn (its triangles x the faces it emits from x
    its pattern's mean - what the relit bake's photometry divided the flux by). The draft writes the v34 lamp's own
    (flux / (pi x its luminance)), so a drafted light shows exactly the radiance the relit data showed. The editor (LD3)
    measures it again when a light's surface, faces or pattern change.
    **Round PHOTOMETRY:** the game no longer takes the luminance from it. Where a light is matched the renderer measures
    the area it is drawn over (`rt_light_world.cpp` measure_entry / sum_lights: each triangle with a corner of the light
    - its area x the share of its corners that are the light's, as the store interpolates a vertex's emission - x the
    faces it emits from x its emission map's mean over it in the light's colour) and shows flux_lm / (pi x that) - the
    world sends the file's lumens. The drafts' emitting_m2 was the v34 lamp's area, not the one the store draws: Training's
    troffers sent half their flux (one face drawn, two counted), the fence #164 1.4 x, Training as a whole 0.69 x its
    538 000 lm. emitting_m2 stays in the file (the draft's / editor's number); the log's `lights: photometry` lines give
    each light's drawn area against it.
  - **Triangles, not vertices.** The relit data marked a lamp's emitting *vertices*; the light store interpolates a
    vertex's emission over every triangle it is a corner of. The file names triangles (all their corners emit). A lamp
    whose vertices make whole triangles of its own is drafted with those (most lamps: the same vertices, the same
    picture). A lamp with none (its vertices on triangles it shares - Training's fence #164, a corner of one big quad)
    takes the triangles with two of their corners its own, else one; its emitting area then differs from what the store
    drew, so the draft scales its luminance by the data's drawn share (area x the corners' share) over the file's - the
    lamp's flux kept. Before that correction Training's trq spot was 3.2 x brighter with the file (the fence's whole
    8.9 m^2 quad at the luminance of a third of it).
  - **`faces`** is read and kept, but the renderer still emits from the faces its material draws (two-sided both, else
    the front - `emitter_sides`, a material flag the shaders read); a light whose faces differ is reported. Per-light
    faces is LD3's (the troffer that lights the ceiling).
  - **Cards**: the rule (`light_card_material`, `light_volume_mesh`) still decides first - `hide` adds, `show` keeps a card
    the rule hides. The draft lists the rule's hides (a material, or a light volume as `sector:material`) for the editor.
    A card the draft never saw (an object's halo, another state's) still follows the rule.
  - **Objects** are keyed `"object": true` + material + texture + their triangles' centroids where they stand (no model
    or node checksum reaches the relit world's meshes); a moved object's light is reported stale.
  - **`unplaced`**: the relit data's lamps that show light but whose surface neither draft met (Boston 3; Training,
    Barcelona, New Orleans 1 each) - kept for the editor, lighting nothing (the relit data lit them only where their
    mesh was shown, which neither the noon nor the night draft saw).
  - **Matching** is by the level data's names, so a reconversion that keeps a level's sector, material and texture names
    keeps its lights; none of the seven test levels is a port, so LD1 did not run that case.

**LD2 - nothing of the bake as light.** Delete the runtime's relit world (retrace, rebounce, the light stream's light /
residual / sun words, the light field, unlit object colours), the relit data's runtime reader, the relit shading
environment and the vertex sun fallback; with them the passes tier (render-unify U6) - it is the only reader of the
environment. Objects, characters and particles are already lit by the inputs (ReSTIR DI / GI, layer 1). Ray tracing no
longer needs relit data; it needs a light file (or lights nothing but the sun and sky).
- Accept: no runtime reader of `.relit` (grep); the same pictures as LD1 at the test spots within spread; frame time at
  `frame_bench` tr / ba equal or lower (the retrace and rebounce gone); the CPU time of a level load lower; options_check
  with the removed settings' rows; README notes.

- **As built (round LD2, 2026-12-04).** One runtime path: `render_pc/rt_light_world.h` (it replaces
  `rt_relit_world`). Every world mesh the game draws - the level's own and the objects standing still - gets a light
  store of two words a vertex (`engine/gfx/light_store.h`: the flags - has a store, hidden, the lamp-texel code - and
  the emission); the light file's surfaces are matched as in LD1, each light's vertices emit its radiance while its
  switch has it on, and nothing else is in the store. The level is lit whenever ray tracing records it - no relit data,
  no verdict, no "level keeps the original's lighting": the lit world's sun and sky (`rt_cel.h CelWorld`) are the
  clock's, else the level's own day's (`rt_light_world::level_own_day` - `rt_daylight.h fit_native_day` from the light
  file's sun, physical; since round ONESUN the published lighting state's in every mode - 3.4); the lamps pass's, fog's and rain's lamp records are the file's lights; a level without a file
  has no lamps (logged). Hidden from rays and draws: the file's `cards` (the rule - `light_card_material`,
  `light_volume_mesh` - only drafts them now) and the bake's shadow drawn as geometry. The level's compass moved from
  `rt_relit_levels.json` to the light file (`"north"`; School's 105.6).
  - Deleted from the runtime: the relit world (per-vertex sun / sky retrace, the three bounce passes, the light stream's
    light / tint / lamps / sun / sky / colour words, write pacing, the first-light hold on a relight), the light field
    and its window, the unlit
    objects' and billboards' field ratio, the objects' one light's ambient / fill / back (the key - the sun or moon - is
    the lit world's; their indirect light is ReSTIR GI's), cel shading's banding of the relit decomposition (cel shading
    bands the original's colours), the snow's relit-tint key, the shading branch's store environment and vertex sun
    visibility (`ff_shaders.cpp`: a store surface is the sun by its traced visibility + the lamps + ReSTIR GI + its
    emission), `hit_world_light` (the reflections pass's world hits: the sun, the emission, the lamps), the relit
    settings and status, the console's `rt relit`, the levels' relit facts in the settings model.
  - The passes tier is gone: `direct_light` and `indirect_light` retired with `rt_relit`, `rt_relit_sky_rays`,
    `rt_relit_sun_rays` (README rows say so; the Options screen had no rows for them). A view lit per surface is ReSTIR
    DI's and GI's; `rt_ao`, `rt_gi` and the lamps pass remain for the views that aren't (cel shading, MSAA) - their
    store reads gone.
  - Moved to the draft tool (`engine/gfx/draft/`: `rt_relit` - the fit and LAMPS1-6 -, `relit_data`, `lamp_fixtures`,
    `light_cards`; `render_pc/draft/`: `relit_bake`, `lamp_inventory`, `relit_draft_world` - the relit data matched with
    the world). Nothing in a game run reads `thug2-decomp-relit\` but `[debug] lights_draft` / `lamp_inventory` (the
    draft's two settings) - `relit_draft_world.h draft_wanted`. The bake's own scan for lamp candidates (glows,
    self-lit and textured triangles, the light cards' texels) and its sun fit still live in `rt_record.cpp`, run only by
    `-relit-bake`.

- **As built (round LD2b, 2026-12-05) - no baked vertex colour as light anywhere a view is lit per surface.** LD2 left
  three kinds of world draw taking the original's vertex colour (the bake) as their light once the store's colour word was
  gone: Barcelona's fountain showed a bright blue caustic pattern and the square beside it went dark. One rule now
  (`ff_key.h kVertexNeutralColour`, given by `vulkan_surface_light.cpp surface_light_finish`): a draw whose light is the
  light inputs' takes the game's neutral vertex colour (0.5 - light 1; its alpha kept), so its program makes its material
  under white light, and its light comes from the inputs:
  - a world draw with a store lit per pixel (its store's vertices without words - animated ones - lit the same way, no
    emission: before, their vertex colour was their environment's light);
  - a filter - a draw that multiplies what is under it (the game's modulate and multiply-colour modes, `filters`; the
    rays' `kSeenThrough` for the same modes): never lit, its colour a factor on the lit surface under it. Before, a store's
    filter was lit per pixel without inputs - ~0 at night, the surface under it multiplied towards black;
  - rt_water's water reading the front layer: its colour the program's under the neutral light, lit by layer 1's light -
    its own, or where layer 1 is a see-through surface in front of it (the fountain's mist, a sheet above) that surface's
    (the nearest see-through surface's light, the particles' rule; the lighting volume's job once U3 takes particles out of
    layer 1); its sun glitter by layer 1's disc visibility. No layer 1 there: no light.
    Such water is never lit by the surface path as well (rt_pbr's surface map had made some of the fountain's sheets lit
    per pixel without the inputs: black at night under the water shader - the square right of the skater, 0.72 of LD1's).
  - Cost (LD2's "+1.9 ms at TR"): not the device's - base / after / after / base at Training at night, 2560 x 1440 drawn
    (DLSS from 67 %), device span 13.85 / 13.62 - 13.86 / 13.58 - 13.67 / 13.65 - 13.99 ms. It was the main thread: since
    LD2 the lit world's sun and sky are the clock's, published every frame, and a running clock moved them by a millionth a
    frame - ReSTIR GI's sky grid (its alias tables built on the main thread, ~9 ms) and the light table were made again
    every other frame (27 frames drawn a second where LD1 drew 38). Their keys now take the light in 1/32-stop steps and
    the direction in 1/1024 (`vulkan_restir_gi.cpp mix_light`, `mix_direction`).
  The original's vertex colours still reach the picture as light only where a view is not lit per surface (no ray tracing,
  multisampled targets, a target other than the view's, cel shading - which bands the original's light by design), in a
  colour lit already that the per-pixel lighting can't take (`kLightShare`: a program reading no stage-0 coordinates,
  point sprites - their colour x the inputs' shares), rt_water's water in a view without a front layer (ReSTIR GI off),
  and a surface without a store lit per pixel (unlit objects, billboards - the colour's indirect share x the indirect
  visibility, which is 0 wherever ReSTIR GI lit the pixel).

**LD3 - the editor.** Section 4, in the level editor plugin and photo mode; the leak check; `lights_sync.ts`.
- Accept (the user's): turning lamp #164 (the fence) off and #229 off takes under a minute each and survives a reload;
  a troffer set to "lights up: down" stops lighting Training's ceiling; "same lamp everywhere" finds the hall's
  troffers; saving writes a readable diff.

- **As built (round LD3, 2026-12-05).**
  - **Faces are the light's own - one rule.** The light store's flags carry a vertex's light's faces (`light_store.h`
    kStoreFacesShift, the flags' green: 1 front - the face the game draws one-sided -, 2 back, 3 both), written on the
    light's vertices and on the other corners of its triangles so a triangle's corners agree. Every reader of an
    emitter's faces takes them from there: the rays (`vulkan_rt_scene.cpp emitter_faces` in hit_surface; the light list's
    power and picks; ReSTIR DI's candidates, records and splats) and the draws (`ff_shaders.cpp`: the emission shown on
    gl_FrontFacing against the code). The material's sides decide nothing (`emitter_sides` deleted);
    `rt_light_world.cpp measure_entry` counts the light's faces. Training's high-bays were drafted `front` = down: they
    no longer light the ceiling over them (the LD1 / LD2 material rule sent their light both ways); the photometry's drawn
    areas halve where the material was two-sided, so their luminance doubles, their flux kept.
  - **The editing path.** `rt_light_world.h edit_light_file`: the edited file replaces the one in memory; the lights
    whose surfaces, faces, pattern or colour changed are matched again (the world meshes of their keys - match_entry,
    measure_entry, write_store, as at a reading), the rest keep their match (remapped by id); each store is written for
    its own lights' state (entry_state), so an edit rewrites only the stores of the lights it touched. `save_light_file`
    writes `thug2-decomp-lights\<scene>.json` (light_file.cpp's writer: a stable order - an untag is a removed block, a
    tag an added one at the end, ids `tag-<n>`); `lights reload` reads it again.
  - **The Lights mode** (`render_pc/lights_mode`, reached through `engine/gfx/lights_mode.h` by the editor's plugin -
    `editor/level_editor_lights`, View > Lights or L - and by photo mode - L): one implementation. Marks over the view
    (each light's triangles tinted and outlined in its colour, grey when off now, labels near, through everything);
    the pointer's hit traced with `probe_later` (rt probe's ray) - the light or NO LIGHT and the draft's note; a click
    selects (`surface_hit`: the light's triangles in the mesh, or the untagged piece - triangles joined by shared
    corners; round LD4c: the smooth region - 4.2). The panel: GLOWS, COLOUR (Kelvin 1 800 - 10 000 or a picked colour), BRIGHTNESS (log 10 - 200 000 lm,
    BULB / TUBE / STREET LIGHT / HIGH BAY / FLOOD, the luminance and drawn area beside it), LIGHTS UP (DOWN / UP / BOTH by
    the light's front normal; FRONT / BACK / BOTH on an upright surface), SHAPE (LIT PARTS / WHOLE), ON (ALWAYS, AT NIGHT,
    WITH THE LEVEL for a light node's), SAME LAMP EVERYWHERE (`fixture_copies`: pieces of the same material and texture
    whose shape - `light_file.h light_shape`, invariant under a move and a turn about the vertical - matches) and APPLY TO
    ALL (one undo step), the lights list (brightest first, stale red, a click jumps the camera there), SAVE, UNDO
    (64 steps). A new light: a 2 700 K bulb, 800 lm, both faces, always on. SAVE measures the edited lights'
    emitting_m2 again (their drawn area). Photo mode: the cursor shown, the camera looks while the right button is held;
    the panel and marks are left out of screenshots (`ext::picture_wanted` - the picture waits for a frame without them).
    The console's `lights select | pick | glows | up | lumens | kelvin | same | apply | save | undo` (and `lights mode on |
    off` in photo mode) run the panel's operations - the automation channel's way in.
  - Not in LD3: the leak check and `lights_sync.ts` (follow-ups). SAME LAMP matches whole pieces: a light that is part of
    a joined piece of its material finds its tagged copies, not untagged parts of pieces.

**LD4 - the drafts corrected (the user's round, see 7).** The seven test levels gone through by the user; the draft
rules fixed only where a fault repeats across levels (e.g. "a blended see-through surface is no lamp's head" - the
fence), then drafts for every level.
- Accept: the user's sign-off per level; the inventory's "glows, no light" and "lights" counts as the user left them.

**LD5 - lights seen through small openings (the shimmer).** ReSTIR DI's candidates guided by the visibility of the
last frames' samples - UE5 MegaLights' visible-light hash: per light-grid cell, which lights were found unoccluded
recently, sampled with a share of the candidates - one path, every light kind, no per-level switch. And the decision in
section 8 on the exposure's range at night.
- Accept: BA cistern pillars (the green pillar rect), world frozen, `lamps` per-pixel std 5.7 -> under 1.5 under RR and
  natively, block std likewise; `scene_bias` within spread at ba / bas / trq; `motion_error` not worse; cost <= +0.3 ms
  at ba.
- **As built (round LD5, 2026-12-05).** `gpu_vulkan/vulkan_restir_di.cpp` (kVisibleKeep, kVisibleGlsl, the cells pass,
  the candidates, the reuse). MegaLights' visible-light hash kept a cell of ReSTIR DI's light grid (128 units), not a
  screen tile: what each pixel's shading ray found of its chosen light - reached or blocked - is kept 8 frames (512-bit
  masks of the lights reached and of those blocked, the rays' counts, an inbox of each frame's brightest finds), and the
  cells pass makes from it a guide table (the 16 seen lights that brought the most, its density the cell's own weights
  over them). One path for every light the list holds - a light file's emitting triangles, any emitter, the analytic
  lamps; the sun's and moon's disc are not ReSTIR DI's. No setting, no per-level number.
  - The target: the unshadowed light's x its expected visibility from the cell - 1 seen lately, 1/128 blocked lately and
    seen by no ray of the cell, the cell's share of rays that reached their light for a light no ray tried.
  - The candidates: 2 of 8 from the guide table, 6 from the cell's slots; each weighed by the balance heuristic over both
    (a fixed count from each technique) - a defensive mixture: unbiased.
  - The reuse: the spatial step's weights the balance heuristic over the taken surfaces' targets (each by its own cell's
    record; was 1 / Z), the temporal step's 1 / Z but for a light whose factor changed since last frame.
  - Check: `thug2_vulkan_restir_check` "a far lamp seen through a hole in a roof" (48 bright lamps hidden over it): guided
    and unguided within 2 % of the exact light; each pixel's variation x 0.10 of the unguided.
  - The reuse's weights across cells: pairwise MIS (Bitterli 2022 - the pixel's reservoir canonical, each neighbour paired
    with it by the balance heuristic); within one cell 1 / Z as before.
  - Measured (BA cistern, the green pillar, world frozen, 300 frames, display luma): per-pixel std under Ray
    Reconstruction 1.78 / 1.74 -> 0.89 (block 1.71 / 1.65 -> 0.78), natively 0.87 / 0.93 -> 0.50 (block 0.78 / 0.85 ->
    0.43). The brief's 5.7 was before round ADAPT's exposure and the light files. scene_bias within spread (ba 0.922 ->
    0.914 over three runs each; bas, trq within 0.01); motion_error not worse (BO p1's turn 6.30 -> 6.21 moving, 3.54 ->
    3.27 30 frames after); cost +0.35 ms of device time at BA night, 2560 x 1440 (over the +0.3 asked).

**LD6 - only if measured: seals and shaping.** A seal where the leak check finds a design-unintended gap in a corrected
level; `shaping` if a level's floods need it.

**Order:** LD1 -> LD2 -> LD3 -> LD4 (the user) -> LD5. LD5 is independent of the data and may run beside LD3.

### What gets deleted, in order
- LD1: the inference's runtime readers (the game no longer runs `relit_adopt_game_lights`, twins, the paint rule...:
  they run only in the draft tool).
- LD2: `rt_relit_world` but the emission writer, `rt_light_field`, the light stream's light / residual / sun words,
  `relit_data` at runtime, the relit settings (`rt_relit`, `rt_relit_sky_rays`, `rt_relit_sun_rays` and the retired
  rows), the passes tier (U6) - ~10 500 lines.
- After LD4: the relit bake's fit half (2 700 + 435 lines) - the drafts no longer need it; the draft tool keeps the lamp
  half until every level has a corrected file, then it is frozen (kept for new ports).

---

## 7. The user's part

1. Approve this design (or change it).
2. After LD3: open each test level at night (Training, Barcelona, Australia, Boston, New Jersey, New Orleans, School)
   and once in daylight for interiors; walk the **Lights** list from the brightest down: turn off what is not a lamp
   (the fence, the far panels), fix colour and brightness by eye, add the lights the draft missed - the daylight bakes
   hold no evidence of night-only lights (LAMPS6: nj has none, Australia 3, Boston 11), so those are added by hand.
   Estimate: 30 - 60 minutes a level.
3. Commit the files (`lights_sync.ts pull`, then a commit - or hand the diff to the lead; 4.1).

---

## 8. Risks and open questions

- **Keys after a reconversion**: a converter that renames sectors or merges materials makes entries stale. Mitigated by
  the stale report and the shape hash; a converter change that renames on purpose regenerates the draft and the editor
  shows what moved.
- **Daylight drafts miss night lights**: the user adds them; the draft can propose light nodes with no fixture as
  "unplaced" entries (today's dark lamps) for the user to attach to a surface.
- **Moving fixtures** (Barcelona's cable cars, vehicles' lamps): keyed by model + instance, emitting with the object as
  it moves - the light list already scans moving instances each frame.
- **Night geometry made by scripts** (meshes created at night): keyed by sector checksum, found when they appear.
- **Effort**: the editor round is UI work; the user's correction pass is the real cost (7 levels x ~45 min).
- **Exposure at night (open question for the user)**: the cistern is drawn at +17.8 stops - a camera's auto exposure,
  not an eye's. Shipping games clamp auto exposure per area (UE5's Min / Max EV100 in post-process volumes) so dark
  places read dark. Proposal for LD5: a minimum EV100 at night from the scene's average luminance (a dark-adaptation
  floor, the same for every level), so a place lit at moonlight levels stays dark-looking. Decide: keep the full
  camera, or a floor.
  **Decided and built (round PHOTOMETRY):** a floor, the same for every level - the camera's least EV100 is the
  exposure the meter gives an 18 % world under the full moon overhead (-0.55: moonlight, the brightest natural night,
  shown as the compensation curve shows it; a place lit less is shown darker, never brought up past it - the cistern,
  metered at EV100 -2.6 before, ~2 stops darker: worked out, not measured) - and a metering mask (the sky and the void
  beyond the level don't move the exposure). The chain lumens -> cd/m^2 was checked end to end
  (thug2_vulkan_restir_check's photometry case: +0.1 % of Lambert's) - there was no absolute scale error; Training's
  hall reads 0.16 cd/m^2 where the view is its upper walls (the troffers hang at 11.6 m in a hall 44 m high and light
  down) and 3.4 cd/m^2 on the floor under them (~35 lux: 538 000 lm over its 11 000 m^2).
  **Round ADAPT:** the compensation curve is CIECAM02's brightness (vulkan_hdr.h "The metering"; docs/design/vulkan.md
  "Round ADAPT") - the hall view's average shown at 13 % of a day's grey (Krawczyk's 17 %), the floor re-derived through
  it at EV100 -0.03 (was -0.55).
- **Losing "what the original meant"**: accepted by the user's decision - the original's vertex colours remain only in
  the draft tool's evidence and the Direct3D 9 renderer.
- **Photo-mode term views**: one session's photo-mode `lamps` view at Barcelona came out without lamps #229 / #411
  right after a level load (not reproduced in the next session, nor with the camera held) - LD3's work in photo mode
  should check that the lamps' switch state survives photo mode's held frames.

## The level's look (round LOOK, 2026-12-31)

`"look": { "tod": "18:30", "rt_exposure": "0.3" }` - [Graphics] settings the level has for itself, over the player's while it is
played with the Enhanced look (`level_looks=0` leaves them out). Made in the game's Look panel (F5, photo mode's F5, the level
editor's View > Look - src/engine/gfx/look_panel.h) and only by hand: a draft never writes it, a redraft and an install keep the
game's. What a level may have is the table in src/engine/config/settings_look.cpp (artistic settings; switches and quality stay
the player's); anything else in the file is left out and logged.
