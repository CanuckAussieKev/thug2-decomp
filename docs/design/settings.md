# The settings model

Every setting of `thug2-decomp.ini` the README documents is declared once, in `src/engine/config/settings_model.cpp`,
and read through one resolver. The renderer, the engine's graphics options, the Options screen, the screenshot's
settings report and the log all ask it; none of them decides on its own whether a setting is in effect.

## A declaration

Each setting has its `[section]` and key, its kind (a switch, a choice, a number or text), its default, its Options
screen tab, name and help line (`settings_text.h` holds every word), whether a change is seen at once or at the next
start (and, for a live renderer setting, the part of the renderer it changes - `Effect`), and its rules:

- **needs** - what it needs to be in effect: conditions over other settings' *effective* values (`is`, `is_not`,
  `all`, `any`, `negate`, across tabs), capabilities (`has(Cap::...)`: Vulkan, ray queries, the 64-bit game, NVIDIA, an
  RTX / RTX 40 / RTX 50, surface maps, the material library, height maps, a level without fog), or a computed test (the time of day running, more frames than the display shows). A setting out of
  effect takes its `off` value (a switch's 0), so whatever needs it is out of effect too.
- **choices** - a choice may have needs of its own and a choice that stands in for it (`3x` frame generation needs an
  RTX 50: on an RTX 40, `2x`; `upscaler=dlss` needs an RTX: elsewhere `fsr`; `renderer=vulkan` without a Vulkan GPU: `d3d9`).
- **forces** (`forces()`) - a value one setting sets on another while a condition holds. The target's needs still
  apply.
- **conflicts** (`conflicts()`) - settings that work against each other; both stay in effect, each row says so.
- **limits** (`limits()`) - a setting kept in effect but only in part while a condition holds; each row says so (the
  Options row's note, the settings report's `[limited: ...]`, the log). The time of day in a network session
  (`Cap::kNetworkGame`, the session a fact the simulation's clock publishes): its lighting only, never the level's own
  time-of-day states - their scripts make and remove objects every player shares (`engine/gfx/day_clock.h`).

## The resolver

`config::resolve(Inputs)` - the ini's values, the machine's `Capabilities` and the level's facts - gives each setting:
the value asked, the effective value, whether it is in effect, whether a force set it, the reason when it isn't what
was asked (short, for the player: "Needs a ray tracing GPU", "On - needed by Frame generation", "Off while upscaling"),
its conflicts, and which of its choices are possible here. It is a pure function (`thug2_options_check` runs it on six
machines). A reason is given at the root: Shadow darkness on a GPU without ray queries says "Needs a ray tracing GPU",
not "Needs Shadows".

At run time (`settings_state.h`): `app/settings_capabilities.cpp` probes the Vulkan device (whatever renderer the ini
picks), the build and the game folder's data once at start-up; `running()` is the ini as it is now for the live
settings and as it was at start-up for the ones read once (the device was made for them); `current()` is the ini as it
is now (the Options screen's view, the settings report's). When the Options screen changes a live setting, the running
resolution is made again and every renderer part whose settings' effective values moved is read again - the key's own
and any another rule moved with it. The look - the members of the graphics groups with levels (`settings_levels.h`) -
changes as one and at once (round LIVELOOK): no member is read only at start-up (`check_tables` holds it). The Vulkan
device is made for ray tracing wherever the game could run it, and `ray_tracing` installs or releases it while the game
runs (`Effect::kRayTracing`: render_pc's record forgets its meshes and materials, the backend waits for the GPU and
frees the structures and the passes - Classic then draws as on a device without ray tracing; turned on again, the next
frame records the world as a new world's first). What is made as a level loads (building relief, tessellation) changes
with the level loaded again. (Round CLASSICLOOK's hold - the whole look kept until the next start while `ray_tracing`
waited - is gone with the reason for it.)

A group at a named level reads that level's values as the game now has them (round LIVELOOK, `follow_levels`): the
ini's own lines for its settings aren't read, so an older build's values for a level never win; `look=classic` puts
every group at Off. Only a group at Custom is read from its lines. Every reader goes through it (`current_inputs`, the
Options screen, the settings report's "isn't read" notes, `ini_tidy`'s "set by a level" list via
`thug2_options_check --follow`), and the one writer (`settings_live::write` -> `change_settings`) writes the level's
values and makes the group Custom when one of its settings is changed.

Changing a setting while the game runs (round CS, `settings_live.h`): one path for the console's `set` / `get` /
`toggle` / `reset` / `settings` / `restarts`, the automation's `console <command>` and the Options screen - the key
looked up in the model, its value checked as the screen offers it, the ini written by the one writer (`ini_set` /
`ini_remove`: other lines, comments and line endings kept), then put to use by its `Apply`: `kLive` - the setting's
`Owner` (each has one applier the game installs: `app/settings_appliers.cpp` - the renderer's part, the display made
again before the next frame through the device's reset, PartyMod's drawing keys, a switch, `kSelf` for an owner that
reads it again at its next use through `build_info::LiveInt`); `kReload` - the level loaded again where the player
stands (`game/front_end/level_reload.h`; offline only); `kRelaunch` - only for what nothing short of a new process
changes, each saying why (`Setting::restart`). The options check holds every live setting to an owner and every
start-up one to a reason.
## The rules (what is enforced)

- `ray_tracing` needs the Vulkan renderer, a ray tracing GPU and the 64-bit game. Shadows, occlusion, bounce light,
  lamps, reflections, volumetric fog, the relit mode, the sky model and Ray Reconstruction need ray tracing.
- Vulkan only: every `rt_*` effect, grass, decals, clutter, water, the art styles, the camera effects, HDR, the
  upscaler, frame generation, Reflex, `vulkan_*`, `compare_split`. Any renderer: the time of day, smooth curves,
  the frame pacing, anisotropy and msaa, the distance scales.
- The upscaler and frame generation need the 64-bit game; Reflex an NVIDIA GPU; DLSS an RTX; DLSS frame generation an
  RTX 40 / 50, its 3x / 4x an RTX 50 (FSR's makes 2x).
- Frame generation with no upscaler: the upscaler on (`auto`) at its quality step. DLAA is its own switch
  (`dlaa`): nothing else turns it on, and while it is on `upscale_quality` is out of the player's hands. DLSS frame generation: Reflex
  on. A sun other than the level's (`rt_sun_source`) or a running time of day: the relit mode on - and its knobs in
  effect with it. `OnlineGameName=thugpro`: `thugpro_peer` on.
- The time of day's sun replaces `rt_sun_source=game`; a fixed direction beats the clock (a conflict). Online the time
  of day is lighting only (a limit). Frame generation
  under V-sync, and `max_fps` times the multiplier past the display's refresh rate, are conflicts.
- msaa and `AntiAliasing` are off while upscaling; `AntiAliasing` is out while msaa picks the samples. The AO and
  bounce denoisers are out while Ray Reconstruction cleans up. FSR's sharpening and version need FSR upscaling (or
  `auto` off an RTX).
- `rt_pbr` needs surface maps; its knobs, `rt_relief`, `rt_detail` and `rt_characters` need it. (`rt_delight` is
  retired; `rt_reflection_strength`, `_fresnel`,
  `rt_glass_roughness` and `rt_reflection_surfaces` too: a reflection's weight is its material's.)
- (the offline relit data - vulkan.md "Relit: the bake taken apart, offline") The level's facts say what it is lit
  from (`LevelFacts::light`, render_pc/rt_relit_world.cpp at each new level): `rt_relit` needs its relit data built
  (`Cap::kLevelLightData`), made from the level's meshes as they are (`kLevelLightCurrent`) and sunlight in its bake
  (`kLevelSunInBake`) - the reasons name the build step (tools/game/relit_bake.ts). With ray tracing on, the time of day
  (`tod`, `tod_cycle`, `tod_levels`) needs the same; without it the original's own time of day runs. The lighting passes
  (`rt_shadows`, `rt_ao`, `rt_lights`) need `rt_relit` and turn it on (a Force): none ever stacks on a bake. `rt_gi`,
  `rt_relit_detail`, `rt_relit_cache` are retired.
- The haze is the volumetric fog's (it needs `rt_fog`) in a level without fog; its density and height need the haze and
  the sky model. The sun's colour needs the sun, its rays, the bloom or the sky model; the lens dirt the bloom or the
  sun; clouds the real sky.
- The grade's vignette and grain are out under an art style with its own; each art style's knobs need that style; the
  grade's strength needs a look other than neutral; per-level grades `rt_grade=level`.
- Smooth curves' knobs need `rt_tessellation`; the smoothing strength needs smooth shapes; displacement needs height
  maps or the test pattern.
- Building relief (`building_relief`, on by default) needs the Vulkan renderer and the facade files
  (`Cap::kReliefMaps`: a `.relief` beside a level dictionary); its strength needs it.
- Each effect's knobs need its switch; `start_at` a start level; `language` the unpacked scripts; the BMX's knobs
  `thaw_bmx`; `collision_event_screenshots` and `rail_pass_events` `collision_events`.

## Adding a setting

Declare it in `settings_model.cpp` (its words in `settings_text.h`), add its README row (the check compares the
tables with the model, defaults included), and read it through the resolution (`running()` / `current()`), never
`build_info` directly. A live renderer setting names its `Effect`; `app/renderer_choice.cpp` reads that part. Then
`thug2_options_check`: the model's checks (every rule's key and value exist, no cycle, reasons for compound
conditions, defaults among the choices) and the rules' checks run on every declaration.

## Recommended settings

`thug2-decomp.exe -recommend-settings <ini> [-json <file>]` (src/app/recommend_settings.cpp) decides the graphics settings
for the machine it runs on - what an installer offers first. It opens no window and loads nothing of the game: it asks the
Vulkan device the renderer would pick (the renderer's own probe, `<ini>`'s `vulkan_device`) for its name, vendor, device
id, memory and ray tracing, and SDL for the display a full-screen window would open on (`WindowDisplay`, `dpi_aware`):
its native size, refresh rate and modes. The choice is data (src/engine/config/settings_recommend.cpp):

- **The GPU's class** (entry, low, mid, high, top): its name against a table of families (the longest that matches; a
  laptop's one class lower), else by its memory - conservatively; without ray tracing (or in the 32-bit game) entry;
  little memory caps the class (under ~4 GB entry, ~8 GB low, ~12 GB mid). The anchor is an RTX 5070 Ti ("high"): Ultra
  with DLSS Quality and Ray Reconstruction at 2560x1440, near 120 FPS without frame generation.
- **The output band** by the display's pixels: 1080p (up to 1920x1200), 1440p (up to 3440x1440), 4K.
- **The plan** (class x band): the preset and the upscaler's quality - e.g. high: Ultra + Quality at 1080p and 1440p,
  Performance at 4K; entry: Original, no upscaler.
- **The upscaler** by capability: an RTX DLSS with Ray Reconstruction (the denoiser on auto); any other ray tracing GPU
  FSR and our denoiser.
- Always: frame generation off, Reflex on (where the model has it), max FPS the display's refresh rate up to 120 - the project's target (60 Hz or less:
  the original's 60), the native resolution, full screen. `texture_set` and `hd_ui` (removed settings) are never written.

The settings model judges every value: the rows are resolved on the machine - a choice it replaces is taken as it
replaces it (no Vulkan 1.3: Direct3D 9), a row whose setting isn't in effect there is left out, a preset the machine
can't run whole steps down - and the finished set is resolved again: each value written must be the effective one
(else nothing is written, exit code 2). Each row's alternatives are the values the model allows on that machine.
thug2_options_check checks the tables and fake machines (an RTX 5070 Ti at 1440p, a 4090 at 4K, laptops, AMD, Intel,
no ray tracing, the 32-bit game, no Vulkan).

## The graphics levels (the Options screen's Graphics tab)

The Graphics tab has two ways in, over one set of values (src/engine/config/settings_levels.h, its tables in
settings_levels.cpp; the screen is src/frontend/new_frontend_options.* and the Menu / draw code beside it):

- **Guided setup** - the first row of the tab. Step 1 Classic or Enhanced; Classic writes the original's values and
  ends. Step 2 (Enhanced) one level, Low to Ultra, the one recommended for this GPU marked
  (`recommended_level` in settings_recommend.cpp: no ray tracing GPU Classic; entry class Low, low Medium, mid High, high
  and top Ultra). Step 3 upscaling (Off, Native, Quality, Balanced, Performance; the plan's quality for the GPU and display
  marked; DLSS with Ray Reconstruction on an RTX, FSR elsewhere - the step is left out without Vulkan or in the 32-bit
  game). The first time Options is opened with an ini that has no graphics choice (no `look`, `ray_tracing`,
  `graphics_preset` or `upscaler` key) the setup comes up by itself.
- **Advanced** - the look, then each group with its level and, opened, its settings beneath it. A group's level is
  a *set of values* (one row per setting, one column per level; null: nothing at that level); the level shown is
  the one whose every value the settings have, else Custom. Choosing a level on the group writes its column (and the
  group's `level_<group>` key); changing one setting writes that setting and sets the key to the level found (Custom).
  Classic is every group at Off - the Off column is the original's look (every effect off, `rt_tonemap=0`,
  `DisableBlur=0`, scales 1, `anisotropy=0`, `building_relief=0`...) - plus the groups without levels at their
  original values (no upscaler, no art style, the level's own time of day, no snow or rain, no frame generation).

The ini stays the truth: `look` and each group's `level_*` are written by the screen and read only to choose between
levels that share their values (Reflections' High and Ultra do). An ini written before them, or by hand, works: its
levels are worked out from its values. `graphics_preset` is no row of the screen; the installer's recommendation still
writes through it.
