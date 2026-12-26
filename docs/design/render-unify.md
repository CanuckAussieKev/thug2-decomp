# One lighting and denoising path for every surface (round UNIFY - a design)

Status: **design; U0, U0b and U1 done** (2026-12-03). The rounds in section 6 carry it out, each mergeable and measured
on its own; U1 (layer 1 on the one path) is in - section 6 says what it changed against the plan. Companion to
`docs/design/vulkan.md` (the rounds named here - FL, SQUARES, SQUARES2, STILL, DENOISE, FIREFLY, DENOISE2, PT-B, OM, PT4d,
BIAS, U1 LAYERS - are its sections).

The principle this design serves: **as few alternate code paths as possible - one lighting and one denoising path for
every surface kind; every branch that remains is a named exception with its reason.** Physically based; a compromise
only where 2026 games make the same one, and then by its name. No per-level or per-object values. The simulation is
untouched (rendering only).

Why now: the last six rounds each fixed one surface kind's private route - the front layer's own ReSTIR, its reuse, its
a-trous filter and history (SQUARES, SQUARES2, STILL, FIREFLY), the opaque surfaces' denoiser (DENOISE, DENOISE2), the
water's reactive share, the particles' colour flag - and each fix had to be made again for the next route. Glass windows
and water are still raw path-traced noise with `denoiser=ours` (the user's Barcelona night shots, upscaler off: per-pixel
standard deviation p99 25, p99.9 45 display levels over 4 still frames on the windows and the pool; under 1 on the
opaque wall). The cause is structural: those pixels reach the output through routes no denoiser is on.

---

## 1. Inventory: every route light takes to a pixel today

The full ray-traced tier (a relit level, ray tracing on, `indirect_light` / `direct_light` auto = ReSTIR). Frame order
(`engine/gfx/rt_scene.h` `ViewOrder`): prepass and light inputs 60 -> sun shadows 100 -> (AO 200, one-bounce GI 300:
other tiers) -> ReSTIR DI 349, lamps 350, ReSTIR GI 351 -> **our denoiser 380** -> decals 390 -> front layer 391 ->
surface shading 392 -> rain mask 395 -> **reflections 400** -> snow 440, clutter 445, grass 450 -> fog 500 -> sun disc /
bloom 600 -> meter 940 -> upscaler / Ray Reconstruction 950 -> tone map 972 -> art style, grade -> HUD (display space).

### 1.1 Routes by surface kind

| # | Surface kind | Visibility / coverage | Direct light | Indirect light | Reuse | History / denoiser | What reaches the upscaler | Albedo / colour source |
|---|---|---|---|---|---|---|---|---|
| R1 | Opaque world, objects, skater | prepass depth (`vulkan_surface_light.cpp` prepass); rays find it by `trace_drawn` (ReSTIR DI's PASS_PRIMARY, `SharedPrimary`) | lamps and emitters: ReSTIR DI (ReGIR cells, presampled pool). **Sun / moon: the shadow pass's visibility (`vulkan_rt_shadows.cpp`, 1 ray by default) x the relit sun term in the shading (`ff_shaders.cpp` kSurfaceRelit branch)** | ReSTIR GI (one BRDF-sampled path, radiance cache `cache_lookup_whole` / `cache_may_end`, continued on a miss) | DI, GI: temporal (permutation sampling) + spatial, boiling filter; GI specular reuse off in game (`kSpecularReuseInGame`) | ours (ReLAX on SVGF, `vulkan_denoise.cpp`) on the lamps (diffuse) and specular inputs; then RR under `auto` with DLSS. **The sun's visibility is not denoised** (only RR / an upscaler's history smooth it) | colour + guides (albedo, specular albedo, normal / roughness, depth, motion, GI's specular hit distance) | material texture x scalar albedo scale (`material_albedo`); vertex colours never albedo (round MATALB) |
| R2 | Alpha-tested (cut-out) | prepass alpha test (kLightDepthOnly); rays: opacity micromaps + `cutout_rays_glsl` | as R1 | as R1 | as R1 | as R1 | as R1 | as R1 |
| R3 | Blended surface that writes depth (laces, fence edges, fading sheets) | **by its larger part** (round RR2, `engine/gfx/rt_coverage.h`): above a half the surface is the pixel's - the prepass's, its inputs and guides - and what is behind it shows by 1 - alpha through one continued camera ray from its fragment; a half or under it is drawn over the shaded surface behind by its alpha (no depth, no guides). Round SKIN's stochastic coverage only under `rt dev coverage_by_chance 1` | as R1 where it is the pixel's surface; its part a half or under by the fragment's own rays (as R5's forward rays); the surface behind its own part: the light list's sample and the key light's ray at the hit | as R1 where it is the pixel's surface; none on the surface behind its own part (named compromise) | as R1 | as R1 | as R1 | as R1 |
| R4 | Decals, painted overlays lying on a surface | layer test (`kLayerLift`), written into the surface's material (DBuffer, kLightLayerWrite) | the surface's | the surface's | - | the surface's | composite material in the guides | composite |
| R5 | **Front layer**: nearest see-through surface - glass (its own diffuse), nets, grilles, lit overlays, the water's rest surface, the nearest particle | its own depth prepass (`surface_light_front_prepass`), in front of the opaque by > 1 % | **its own** ReSTIR DI: 2 list candidates + last reservoir, one traced; the disc by its own ray (LL_NO_DISC) | **its own** ReSTIR GI on a traced cosine bounce (`traced_bounce`, cache at the hit) + SHaRC update tiles | **its own** temporal + spatial (4 neighbours, 16 px), its own boiling filter | **its own** 64-frame + fast history with anti-lag (the shared `denoise_history_glsl`) and **its own** SVGF a-trous (2 passes) - not ours, not RR | under RR: the transparency layer (no guides, no motion; RR composites it undenoised, with the jitter - DENOISE2 item 5); otherwise in the colour | draw's texture; the layer gives light only (`kLightFrontGlsl`) |
| R6 | Particles at / behind the front layer | particle depth into the layer where covered (`covered`, alpha >= 1/255) | the front layer's light read at or in front of them (`light_front_find_behind`, `share_front`) | same | the layer's | the layer's | transparency layer under RR | own vertex colour (round STILL; rays: `kOwnColour`) |
| R7 | Second see-through layer (a pane behind a pane), any see-through fragment with no front layer | none | **one sample in the forward fragment shader**: the sun's ray (`kSurfaceSunGlsl`), RIS over 8 lamp candidates + 1 ray (`kSurfaceLampsGlsl`) | jittered cache read at its point, a traced bounce on a miss, one sky sample (`kSurfaceIndirectGlsl`) | none | **none** (one sample a frame) | colour or transparency layer | texture |
| R8 | **Reflections of glass, mirrors, shine (the "in-place" classes)**, water without `rt_water` | the depth (a see-through pane writes none: the pass shows the pane's reflection only where its own copy is drawn over the depth) | at the reflected hit: `list_hit_light` / `hit_lit` (one list sample + disc ray + cache) | cache at the hit | none | **none**: a 3 x 3 tent on rough pixels; **added at ViewOrder 400, after our denoiser (380)** | in the colour; guides describe the surface under it (no reflection hit distance, no virtual motion) | material F0 / roughness (`kGlass` roughness from the material table) |
| R9 | **Water with `rt_water`**: reflection, refraction, bottom | the front layer (rest surface); up-facing (n.y >= 0.82) | at the mirror's and the "behind" ray's hits: `hit_lit` (one sample) | cache at the hits | none | **an 8-frame moving average** (`REFLECT_FRAMES`, mirror-image reprojection; `tail_finish`) - no variance, no spatial filter. Not facing up: a 22-step screen-space march over a copy, or the sky capture | water's reactive share in motion.z (FSR's reactive mask, DLSS's bias hint) | texture mean x tint, `water_extinction` |
| R10 | Water body, foam, glitter | front layer | front layer's (R5) | front layer's | front layer's | front layer's; glitter by the disc's visibility (16 frames, unfiltered) | colour | texture mean, `water_deep_reflectance` |
| R11 | Additive / multiplied draws: glows, light cards, flares, grime multiplies | none | **none: the vertex light store / emission as drawn** | none | none | none | transparency layer under RR; reactive mask otherwise | draw colour |
| R12 | Grass, clutter | grass: its own draws, not in the acceleration structure; clutter in it (mask 0x08) | `foliage_light`: light-store probes + one sun ray | light-store probes | none | none | colour, depth, motion; **no guides** (defaults 0.5 / 0 / 0) | material table leaf |
| R13 | Snow layer, snowflakes, rain drops and splashes | snow layer: a draw over a copy of the shaded ground; flakes / drops: compute | `rt_brdf` on the copy + the sun's traced visibility; flakes / drops: their own light | - | none | none | colour + reactive | own |
| R14 | Sky, clouds | far plane | sky model, clouds ray-marched | - | - | **its own** temporal pass (3 x 3 clamp) | colour, guide defaults | sky model |
| R15 | Fog, haze, light shafts | froxels | the same light list (sun map / ray, lamps by RIS) | sky by a ray | - | **its own** froxel history | colour (before the upscaler) | medium |
| R16 | HUD, 2D | after the upscaler and tone map | - | - | - | - | never | display |

**Count: 16 routes** in the full ray-traced tier, of which **6 light surfaces with their own lighting code** (R1, R5, R7,
R8, R9, R12 - plus R13's own) and **8 temporal accumulators** (ours, RR, the front layer's history, the front layer's
a-trous, the water tail's EMA, the sky's, the fog's, the upscalers'; the passes tier's AO denoiser makes 9). Glass and
water alone reach the output by **four** routes (R5 diffuse, R7 behind a pane, R8 reflection, R9 water tail), and two of
them (R8, R9's tail) are on no denoiser - the user's GLASS shots.

### 1.2 Alternate tiers and modes (each a whole second pipeline)

| Tier / mode | Chosen by | What differs |
|---|---|---|
| A. The original renderer, ray-traced passes over the colour | ray tracing off; or a level without relit data, cel shading, MSAA, no TLAS (`vulkan_surface_light.cpp` `view_can_be_lit`) | vertex-baked light; shadows / AO / lamps / reflections multiply and add over finished colours (each pass's `surface_inputs(state) == nullptr` branch: `vulkan_rt_shadows.cpp`, `vulkan_rt_lights.cpp`, `vulkan_rt_effects.cpp`, `vulkan_rt_reflections.cpp`) |
| B. Per-surface "passes" tier | `indirect_light=passes`, `direct_light=passes` (any mix of the two: 4 combinations) | lamps pass instead of DI (`vulkan_restir_di.cpp` `wanted`), AO + the light store's environment instead of GI (`restir_gi_chosen`), reflections pass for all specular, **no front layer** (`front_on = can && restir_gi_chosen` - glass, water and particles keep the vertex bake) |
| D. Old one-bounce `rt_gi` | `rt_gi=1` | only in views with no light field (check programs) - effectively dead (`vulkan_rt_effects.cpp` `record_effect`) |
| Denoiser modes | `denoiser=auto/rr/ours` x upscaler off / FSR / DLSS SR / DLSS + RR | ours only; RR only (`auto` and `rr` where RR denoises the view - round RR1; before it `auto` ran ours, then RR); **none** (`rr` without RR: raw ReSTIR) |
| Transparency routing | RR active or not (`vulkan_surface_light.cpp` `transparency()`, `layered`) | see-through draws in RR's transparency layer, or blended into the colour |

### 1.3 Branch points (where the kinds diverge)

- `vulkan_surface_light.cpp` `view_can_be_lit` (tier A or not) and `own.front_on = can && restir_gi_chosen(state)`
  (everything of R5, R6, R9, R10).
- `vulkan_surface_light.cpp` `surface_light_finish`: water as kLightFront only with the front layer; coverage
  (kLightDepthHalf); additive / multiplied draws return early (R11); kLightInputs / kLightShare; guides; `overlay` and
  `particle` -> kLightFront; **kSurfaceSunTraced** (R7's one-sample route); kLightLayer (R4).
- `vulkan_surface_light.cpp` `transparency()` / `layered`: the RR transparency layer.
- `vulkan_surface_light.cpp` `surface_light_front_prepass`, `depth_pipeline` (`covered` for particles).
- `vulkan_front_layer.cpp` `record_front_layer_pass` (light, bounce, reuse, filter, tail passes);
  `queue_tail` (`REFLECT_LEAST_UP`: only up-facing layers get a mirror / behind); `tail_finish`.
- `ff_shaders.cpp` `fragment_shader_glsl`: `share_front` -> `light_front_find_behind`, else kLightFront ->
  `light_front_find`; the key-light block (`light_front_at` overrides the inputs); `!light_here() && !light_front_at &&
  surface_rays_kept` -> the one-sample route; `SURFACE_GI_LIT` -> `surface_indirect_traced` or the store environment.
- `water_shader.cpp`: `light_front_behind_at` (traced vs the screen copy), `light_front_reflect_at`,
  `rt_water_screen_reflections` (the march), `water_moving` (reactive share).
- `vulkan_rt_reflections.cpp` main: the class switch (`CLASS_WATER` / `CLASS_GLASS`), the weight zeroed for
  `CLASS_SURFACE` / `CLASS_COAT` when GI owns them, `MIRROR_PIXELS` cone test, `kRoughRays = 1`; the apply pass.
- `vulkan_denoise.cpp` `wanted` (any `denoiser != rr`, a GI-lit view); virtual motion for the opaque specular only.
- `vulkan_upscale.cpp` (guides, `reactive = clamp(drawn.z, 0, 0.9)`), `vulkan_upscale_dlss.cpp` (transparency layer
  tag), `vulkan_upscale_fsr.cpp` (reactive only).
- `vulkan_restir_di.cpp` `wanted`, `vulkan_restir_gi.cpp` `restir_gi_chosen` (tier B).

### 1.4 Diagram: today

```mermaid
flowchart LR
  subgraph opaque["Opaque / cut-out / decal / coverage (R1-R4)"]
    P[prepass depth] --> DI[ReSTIR DI] & GI[ReSTIR GI + cache]
    SH[sun shadow pass<br/>not denoised] --> S
    DI & GI --> DN[our denoiser 380] --> S[surface shading 392]
  end
  subgraph front["Front layer (R5, R6, R10)"]
    FP[layer depth] --> FDI[own DI] & FGI[own GI bounce] --> FR[own reuse] --> FH[own history + a-trous] --> FS[kLightFront draws]
    FH --> PT[particles: share_front]
  end
  subgraph raw["No denoiser"]
    OS[second pane: one sample<br/>in the fragment shader R7]
    RF[reflections pass 400<br/>glass, mirrors R8]
    WT[water tail: 8-frame EMA<br/>or screen march R9]
    AD[glows: vertex bake R11]
    GR[grass: probes R12]
  end
  S --> C[colour]
  FS --> C
  OS --> C
  RF --> C
  WT --> C
  AD --> C
  GR --> C
  C --> FOG[fog froxels, own history] --> UP[upscaler / RR 950]
  FS -. under RR .-> TL[RR transparency layer<br/>composited undenoised]
  PT -. under RR .-> TL
  TL --> UP
  UP --> TM[tone map 972] --> HUD
```

---

## 2. Colour: every conversion per route, and the green / teal question

### 2.1 Conversions

| Conversion | Where | Routes | Same everywhere? |
|---|---|---|---|
| Display <-> linear transfer | `engine/gfx/rt_display.h` `linear_from_display` = x^2.2, `display_from_linear` = x^(1/2.2), and their GLSL twin `kDisplayTransferGlsl` | every route | yes - one transfer; **a pure 2.2 power, not the sRGB piecewise curve** (no 12.92 / 0.04045 anywhere) |
| Texture upload | `vulkan_formats.cpp` `plan_format`: every format UNORM (no `*_SRGB`), filtered and mipmapped in display space | all | yes (raster and rays both decode after filtering) |
| Texture decode, raster | `ff_shaders.cpp` `surface_finish` (`surface_texel = linear_from_display(...)`), `fragment_linear_output` | raster | yes |
| Texture decode, rays | `vulkan_rt_scene.cpp` `hit_texel_at` (+ `vulkan_rt_reflections.cpp`, `vulkan_rt_effects.cpp`, `vulkan_rt_lights.cpp`) | DI / GI / cache / reflections / path reference | yes |
| Albedo scale | `vulkan_rt_materials.cpp` `material_albedo`: one scalar, `min(linear x scale, 1)` | raster and rays | yes, achromatic |
| Vertex colour as baked light | `ff_shaders.cpp`: x2 in display space then decode (bake path); `255 / 128` (relit no-store) | raster only | 2.0 vs 1.992: 1.7 % in linear, the same on all channels |
| Particle colour | raster `share_front` (colour x layer light); rays `hit_own_colour` (`linear_from_display(display_from_linear(c) x 2 v0)`) | particles | consistent (rounds STILL, FIREFLY) |
| Lamp colours | `render_pc/relit_bake.cpp` (own colours: `linear_from_display` of the display-referred emitter / game-light colour x intensity); `engine/gfx/rt_relit.cpp` `relit_lamp_models` (evidence colour = **the lamp's light solved from the bake per channel**), `relit_lamp_photometry`, `lamp_fixtures.cpp` (Kelvin, Rec.709-normalised blackbody) | lamps in DI / GI / list / path reference | one source; **its hue is the bake's per-channel solve** |
| Sun, sky, moon | `engine/gfx/rt_sky.h` (Rayleigh 5.802 / 13.558 / 33.1 e-6, ozone 0.65 / 1.881 / 0.085 e-6 at 680 / 550 / 440 nm); `rt_daylight.cpp` (the moon's 0.22, blue); the relit world's sun (`rt_relit_world.cpp` -> `cel_world().sun`) is the one the shading's sun term and the light list's disc both read (`vulkan_light_list.cpp` `scene_lighting`) | all | yes (checked: opaque and the list share `world.sun`) |
| Fog / aerial | `vulkan_rt_fog.cpp` (`sun_tint`: light colour x sky's sun colour / Rec.709 luma); fog colour decoded with 2.2 in raster and froxels | fog | yes |
| Luma weights | Rec.709 nearly everywhere; **Rec.601** in the relit fit and light picking (`rt_relit.cpp`, `relit_bake.cpp`, `rt_relit_world.cpp`, `rt_record.cpp`, `rt_light_field.cpp`, `light_cards.cpp`, `rt_surface_class.cpp`, `vulkan_rt_lights.cpp` pick weight) | bake, picking | scale / pick only, never a tint |
| Denoiser demodulation | GI / DI guides store sqrt(albedo), the denoiser squares it; remodulates with the same albedo | ours | self-consistent |
| RR / FSR guides | `ff_shaders.cpp` writes `display_from_linear(guide_albedo)`; `vulkan_upscale.cpp` decodes with 2.2 | upscalers | self-consistent |
| Water | `water_shader.cpp`: hue = tint / max channel, squared in `water_deep_reflectance`; `water_extinction = (3 / clarity)(0.2 + 1.6 (1 - hue))` - red absorbed first; foam (0.9, 0.93, 0.95) | water (raster and path reference alike) | its own model |
| Exposure, tone map | `vulkan_hdr.cpp` `tone`: exposure (linear) -> 2.2 encode -> saturation (1) -> contrast (1) -> ACES (Hill's fit, per channel through its AP1 matrices) -> LUT -> clamp; the meter on Rec.709 luma | all, once | yes |
| Output | swapchain `B8G8R8A8_UNORM`, SRGB_NONLINEAR; one encode in the tone map | all | yes, no double encode |

**No route treats colour differently from another**: one transfer, one albedo rule, one sun, one lamp list, guides
consistent with the shading. The colour question is therefore about **what the one path's inputs are**, not about a
route that converts differently. (The routes do differ in *noise*: see 1.1.)

### 2.2 Suspects for the green / teal shift (to be settled with data, round U0)

Ranked by how much of the frame they can move and how systematic they are:

1. **Lamp hues solved from the bake per channel** (`rt_relit.cpp` `relit_lamp_models`: the evidence colour is the solved
   light when solved). The bake's light is fitted channel by channel (sun, sky, bounce, then each lamp); any channel's
   fit error becomes a lamp's hue, and every surface it lights takes it. Training's grey concrete under "warm" lamps
   measures 0.30 / 0.35 / 0.35 (r, g, b share of the user's frame) - a warm lamp on a grey surface cannot give that
   unless the lamp or the surface is not what it looks like. First measure.
2. **Blue sky / moon light on yellow-green albedos.** The physical sky (and the moon's blue tint) is bluer than the
   original bake's ambient, which the artists painted near neutral. Blue x yellow-green = teal. Physically right if the
   albedos are right; it reads as a shift against the original. Measure: the same view in the Direct3D 9 renderer, the
   512-spp reference and real time, channel by channel.
3. **Albedo saturation through the bounce.** The radiance cache carries every further bounce: light that bounces n
   times is tinted by albedo^n, so a level whose textures lean green saturates toward green in its indirect light.
   Physical, but only if the decoded albedo is right - which makes 4 and 5 matter more than they seem.
4. **The 2.2 power instead of the sRGB curve.** Below display 0.04 the power decodes darker than sRGB (up to ~2x at
   0.01): in a dark texel the smaller channels lose more than the largest, so dark albedos come out more saturated
   toward their dominant channel, and 3 multiplies it. Small per bounce, systematic. The game's textures were authored
   on sRGB displays.
5. (The seedvr2 texture set - removed, round NOUPSCALE.)
6. **Water's hue model** (`water_deep_reflectance`, `water_extinction`): the tint normalised by its largest channel and
   squared, red absorbed first - water is teal by construction. The reference uses the same model, so it can't validate
   it; compare with water's measured absorption spectrum.
7. **ACES (Hill's fit) per channel**: hue shifts on saturated highlights (orange -> yellow); not a green bias by
   itself, but worth a grey-and-primaries chart.
8. **Already explained, not a bug**: Training's grate steam is the authored dark-green absorber (54, 78, 52 -> 19, 33,
   20) lit by orange lamps - it keeps green and takes red and blue (round FIREFLY section 3); Barcelona's scaffold net
   is green and its square has a green lamp - part of BA's 0.48 green share is authored.

Not suspects (checked): texture filtering in display space (hue-neutral), the vertex x2 vs 255 / 128 (achromatic),
Rec.601 vs 709 (scale only), the denoiser's and upscalers' demodulation (self-consistent), the swapchain (one encode).

### 2.3 Measured (round U0 COLOUR, 2026-12-03)

Linear r / g / b shares (each channel over their sum) of the user's two views at 1280 x 720 - Training's floor (the
09-54-36 pose, `scene_bias` spot `tru`) and Barcelona's shop front at night (15-20-58, `ban`) - in the Direct3D 9
renderer (its PNG decoded with 2.2), the realtime frame and the 512-spp reference (`tools/game/colour_balance.ts`):

| View | Direct3D 9 | realtime before | reference before | realtime after | reference after |
|---|---|---|---|---|---|
| TR floor (left third) | 0.380 / 0.350 / 0.270 | 0.332 / 0.352 / 0.316 | 0.331 / 0.352 / 0.317 | 0.466 / 0.316 / 0.218 | 0.466 / 0.316 / 0.218 |
| TR, the frame below the HUD | 0.355 / 0.356 / 0.289 | 0.307 / 0.349 / 0.344 | 0.307 / 0.349 / 0.344 | 0.442 / 0.319 / 0.239 | 0.441 / 0.319 / 0.239 |
| BA night, below the HUD | (no night: its day 0.403 / 0.376 / 0.221) | 0.254 / 0.579 / 0.167 | 0.253 / 0.579 / 0.169 | 0.244 / 0.586 / 0.170 | 0.243 / 0.586 / 0.171 |
| BA at its own time (day) | 0.403 / 0.376 / 0.221 | 0.428 / 0.341 / 0.231 | 0.425 / 0.341 / 0.234 | 0.428 / 0.341 / 0.231 | - |

The realtime frame is the reference's within 0.002 of every share, at both views and both times: **no route of the one
path turns a hue** (DI, GI, the cache, the denoisers, the upscaler). The grey-card cases agree: a neutral grey under
neutral light comes out with r = g = b to 0.000 % through ReSTIR DI and GI with the cache (and the reference), our
denoiser changes each channel's mean by the same factor, the three tone curves keep greys within 5e-6. The shift is in
the inputs. Each suspect's share at TR / BA:

1. **Lamp hues - the cause at Training.** The high-bays over Training's floor are lamps the bake couldn't tell; their
   colour was their drawn light cards' (`relit_lamp_models`: a modelled lamp took its own colour when it lay within
   0.03 uv of the Planckian locus) - a pale cyan, 7 860 K at +0.010 Duv. Their light at the floor (flux / d^2-weighted,
   `thug2_vulkan_rt_relit_check --lamps <file.relit> --near x,y,z`) was 0.300 / 0.353 / 0.347: the user's frame's
   0.30 / 0.35 / 0.35 exactly. The bake's own light on that floor (Direct3D 9 over our albedo) is 6 570 K +0.009 Duv.
   The solved lamps were off the locus too (Training's high-bays 3 650 - 12 900 K, +0.011 Duv; Barcelona's 20 100 K
   ceiling panel): the per-channel solve's error. Fixed at the root (rt_relit.h kWhiteLightLeastKelvin, relit data
   v27): a white lamp's light is a black body's - a solved one's at its measured temperature when that is a white
   light's (1 700 - 7 040 K, ANSI C78.377's range), a modelled one's at its kind's temperature as the level's solved
   lamps measured it (their median; Training's high-bays 4 887 K), never its drawn surface's; the level's own lights
   (point lights, light nodes) and coloured lights (signs, neon) keep their colour.
2. **Blue sky / moon on yellow-green albedos: 0.** Training is lit indoors by its lamps (night and its own time give
   the same shares). The camera is daylight-balanced (D65, round L), so the full moon (red 1.17 / blue 0.73 of the
   sun's) records warm: Barcelona's moonlit wall is 0.516 / 0.396 / 0.089.
3. **Albedo saturation through the bounce: away from green.** The levels' textures lean red, not green (texel-weighted
   linear means: TR 0.373 / 0.331 / 0.296, BA 0.383 / 0.334 / 0.284, AU 0.379 / 0.329 / 0.291, BO 0.365 / 0.332 /
   0.303), so albedo^n saturates toward orange.
4. **2.2 vs the sRGB curve: < 0.001.** The four levels' texture shares are the same to three decimals either way;
   the texel-weighted saturation of the textures' means rises 0.005 - 0.007 with the power (3 - 6 % of texels have a
   channel under display 0.04). Not worth a second transfer.
5. (The seedvr2 set - removed, round NOUPSCALE.)
6. **Water's hue model: 0** - no water in either view. (The model takes its hue from the authored tint, red absorbed
   first as in water's absorption spectrum; not measured here.)
7. **ACES (Hill's fit): amplifies what is there.** Greys stay grey (5e-6); a dark colour (exposed 0.02 - 0.1) gains
   0.02 - 0.14 in its dominant share, a bright one desaturates. Training's floor: the linear 0.307 / 0.349 / 0.344 is
   shown 0.302 / 0.353 / 0.345 (before) - a teal it was given, not one it made.
8. **Authored: Barcelona's night green.** The shop front's light is green signs and the game's own green light nodes
   (0.16 / 0.62 / 0.22, Duv 0.059 - a coloured light), up to 20 000 lm each; the lamp fix leaves it (0.579 -> 0.586).
   Training's steam (round FIREFLY) likewise.

After the fix Training's floor is warmer than Direct3D 9's (+0.086 red share): the level's high-bays measure 4 887 K
by their solved median, shown by a daylight-balanced camera, where the original's art painted that hall's light near
display white (6 570 K). Two follow-ups for the user to decide: a modelled lamp's colour from the bake's light where it
shines (local, the pool's), and whether the camera should keep a fixed daylight white balance.

### 2.4 One rule for a lamp's colour, the camera's white balance (round U0b LIGHT COLOUR, 2026-12-03)

Both follow-ups decided (the user: no half-and-half; the camera auto-balanced). docs/design/vulkan.md "Round U0b LIGHT
COLOUR" has the whole; in short:
- **Lamps (relit data v28):** every lamp's colour from the bake's light where it shines (rt_relit.h RelitLampEvidence):
  each vertex's colour over its luma is the share-weighted mix of its lights' hues, the lamps' hues the least-squares
  solution of all the mixes at once (overlapping lamps told apart by where each is more or less of the light; a lamp
  lit in the bake but never told apart takes its pool's light). A white light is the black body at that temperature
  (ANSI C78.377's range), a coloured light keeps its authored colour; with no evidence (off at the bake's time) a light
  node its authored temperature, a found emitter its fixture's nominal one. No per-channel hue, no level median, no card
  colour. Conversion added to 2.1's list: none - the lamps' light is still linear Rec. 709 in the global unit.
- **Camera:** the conversion list gains one step after the exposure: CIE CAT16 from the black body at the adapted
  temperature to D65 (linear Rec. 709, before local exposure and the tone curve). The temperature is the camera's AWB
  estimate of the light falling on the visible surfaces (the sun per N.L x its visibility + the lamps input - no albedo:
  not grey world), its CCT on the Planckian locus, 2 700 - 10 000 K, adapted over 2 s. Identity under the manual camera
  (the reference comparisons in 2.3 are unaffected) and with `rt_white_balance=0`.

**Measured** (round U0b, v28, 1280 x 720, below the HUD; auto white balance against Direct3D 9): Training at night 0.372 / 0.325 / 0.303 (D3D9 0.361 / 0.357 / 0.282; U0's daylight-balanced 0.431 / 0.314 / 0.256), its floor 0.410 / 0.326 / 0.264 (0.380 / 0.350 / 0.270; U0 0.466 / 0.316 / 0.218); Barcelona at night 0.328 / 0.464 / 0.208 (the green kept), by day 0.390 / 0.354 / 0.257 (0.402 / 0.377 / 0.221 - by day the camera balances the sun to neutral: a little cooler than the original's warm-painted sunlight). The light itself (before the camera) is the reference's within 0.003 of every share at TR, BA, AU (0.014 at BO's night spot). The whole table in vulkan.md.

---

## 3. The target: one path

### 3.1 The idea, named

**A layered G-buffer lit and denoised by one code path** - UE5 Lumen's Front Layer Translucency *as Lumen builds it*:
the same final gather and the same denoiser run a second time on a second G-buffer, not a parallel implementation. Here:

- **Layer 0** - the nearest opaque surface per pixel (opaque, cut-out, a blended depth-writing surface above a half (round RR2), decal-composited - R1 to R4
  as today), or, where layer 1 is a dielectric interface with **refraction**, the surface the refracted ray meets
  (**primary surface replacement for transmission**, NVIDIA's PSR as in Portal RTX / RTX Remix).
- **Layer 1** - the nearest see-through surface in front of layer 0: glass, nets, grilles, lit overlays, the water's
  surface. Its G-buffer (depth, normal - the waves' for water -, albedo, roughness, F0, coverage alpha) is written by the
  same prepass machinery the front layer's depth uses now.
- **One ReSTIR DI, one ReSTIR GI, one radiance cache, one denoiser** run on both layers: layer 0 over every pixel,
  layer 1 over the pixels that have one (a compacted pixel list, indirect dispatch - no branch in the shaders, one call
  site per path: round PERF3's lesson). The passes take a layer index; the reservoirs, histories and guides are images
  per layer. The denoiser's **specular signal with ReLAX's virtual motion** (already in `vulkan_denoise.cpp`) is what
  makes a reflection on layer 1 - glass, water - converge and move with what it shows; that is the job PSR does for a
  mirror, here done without replacing the primary because THUG2's glass is a thin pane (no refraction offset) and its
  water is drawn as a thin interface.
- **Composite**: layer 0 shaded; layer 1 shaded from its own denoised inputs and blended over it by its coverage and
  Fresnel (glass: F x its reflection + (1 - F) x T x layer 0; water: the same with the water medium's Beer-Lambert on
  layer 0 and its single scattering as the body); then the particles (3.2 E3); then fog. Under Ray Reconstruction layer 1
  is drawn into the colour RR resolves with its material laid over the guides (the decals' composite, round DECAL; the
  unmerged RRLAYER commit 2164bde0b is this piece), and our denoiser has already run on both layers (`auto` = ours then
  RR, as DENOISE2 made it).

The path reference (`vulkan_path_reference.cpp`) already takes every surface by one path - blended surfaces by their
coverage, glass by Fresnel reflection and straight transmission, water as a dielectric with a medium; the real-time
picture converges toward it when both layers go through the same estimator.

### 3.2 Every branch that remains, named

| # | Exception | Reason | 2026 practice |
|---|---|---|---|
| E1 | Two layers, not N: a see-through surface behind layer 1 (pane behind pane, glass seen through a net) is lit from the **lighting volume** (E3) and attenuated by layer 1's transmittance | per-layer lighting cost grows with depth complexity; layers behind the first contribute little (SQUARES2 measured nothing at four spots) | UE5: Front Layer Translucency for the first layer, the translucency lighting volume for the rest |
| E2 | (replaced by round RR2) Blended surfaces that write depth are their pixel's surface above a half and blended over it otherwise (R3, `rt_coverage.h`); stochastic coverage is the comparison switch only | a pixel kept or dropped by chance changes depth, motion, normal and albedo at once - every guide the denoiser reads; Ray Reconstruction alone shows the dither as a dot mesh in motion (Slam City Jam's lobby floor), and no pattern removes it | the dominant surface owns the pixel's guides and the rest is composited - how DLSS-RR / NRD integrations treat translucent surfaces (guides from the opaque or dominant layer, translucency composited) |
| E3 | **Particles, rain drops, snowflakes and E1's layers are lit from one lighting volume** - the fog's froxel grid, which is already lit by the same light list, the same sun and sky, with its own history - not per pixel | thousands of overlapping sprites; per-pixel ReSTIR on each was what lost the device (SQUARES diag) and what made the fountain's mist the costliest layer | Frostbite / UE / Cyberpunk: particles lit from the froxel / translucency lighting volume; the volume's own temporal filter is their denoiser |
| E4 | Emitters drawn as light (glows, light cards, flares, lamp lenses): emission only, not lit; in RR's transparency layer under RR | they are light sources, not surfaces; the light list already samples them as emitters (round BIAS) | Streamline's transparency layer is for "particles or other similar transparent effects" |
| E5 | Sky and clouds: their own pass and temporal filter | the sky is the light source at the end of every ray, not a surface; the clouds are a medium | every engine |
| E6 | Fog / haze: the froxel volume with its own history | a medium; E3 makes it the particles' light too (one volume, two uses) | volumetric fog (Wronski 2014, Hillaire 2015) |
| E7 | Grass: not in the acceleration structure (casts no ray-traced shadow, takes no ray), but written into layer 0's G-buffer and lit there by the one path (ReSTIR's "the depth's own surface" exists for this) | millions of blades in a BVH cost more than they show | UE5 / most RT titles keep dense foliage out of the ray-traced scene or use proxies |
| E8 | The original renderer (no ray tracing, or a level without relit data) | the game's own look on hardware without ray tracing; the reference for parity | - |
| E9 | HUD / 2D after the tone map | display-referred by design | every engine |
| E10 | Water's medium as an analytic Beer-Lambert + single-scatter on the body, not a ray-marched volume | a water body in a skate game is shallow and calm; the reference uses the same medium | analytic water shading in every 2026 title |
| E11 | Refraction offset (bending) not drawn: glass and water are thin interfaces; **PSR for transmission** is the named route if bending is ever wanted (water) | today's look has none; adding it is a feature, not a fix | RTX Remix PSR (reflection and transmission) |

Everything else - which light, which estimator, which reuse, which history, which denoiser, which guides - is the same
code for every surface.

### 3.3 Diagram: the target

```mermaid
flowchart LR
  P0[layer 0 G-buffer<br/>opaque, cut-out, coverage, decals, grass] --> L
  P1[layer 1 G-buffer<br/>glass, nets, grilles, water surface] --> L
  L[ONE ReSTIR DI incl. the sun's disc<br/>ONE ReSTIR GI + radiance cache<br/>per layer, compacted] --> D[ONE denoiser<br/>diffuse + specular, virtual motion<br/>per layer]
  D --> S0[shade layer 0] --> S1[composite layer 1<br/>Fresnel, coverage, medium]
  V[ONE lighting volume<br/>fog froxels: same list, sun, sky] --> PA[particles, drops, flakes,<br/>panes beyond layer 1]
  V --> FOG[fog]
  S1 --> PA --> FOG --> UP[upscaler / RR<br/>one signal + guides;<br/>transparency layer: particles, emitters]
  UP --> TM[tone map] --> HUD
```

### 3.4 The sun into ReSTIR DI

Today the sun's (or moon's) direct light on layer 0 is the shadow pass's visibility (one ray to the disc's centre by
default: a hard shadow; with more rays, a static spiral) times the relit sun term, and nothing denoises it; on the front
layer it is a separate disc ray (LL_NO_DISC). Target: the disc is one of ReSTIR DI's lights (it is already in the frame's
light list), sampled at a point of its cone like any area light, with a fixed candidate share for it (RTXDI's infinite /
environment light candidates); its penumbra is then the denoiser's diffuse signal like any lamp's. The shadow pass, the
sun visibility input and `rt_shadow_rays` go. (NRD's SIGMA - a separate shadow denoiser - is the alternative 2026
engines use when the sun stays outside ReSTIR; one estimator and one denoiser is the simpler path here.)

### 3.5 What reaches the upscaler

One colour (both layers composited, particles over them), one set of guides (layer 0's, layer 1's material laid over by
coverage as the decals' are), one motion (layer 0's; layer 1 pixels' from their own depth - the glass moves with its
frame), the reactive mask from what remains blended in the colour (particles, emitters) and the water's share. Under RR
the transparency layer holds particles and emitters only (E3, E4). Our denoiser always runs on the lit view; RR, when
chosen, after it.

---

## 4. What gets deleted

| Code | Lines (approx.) | Replaced by |
|---|---|---|
| `vulkan_front_layer.cpp`: its own DI reservoir, bounce reservoir, reuse pass, boiling filters, a-trous filter, history packing, update tiles; the water tail (mirror / behind rays, `tail_finish`, mirror-image reprojection) | ~1 700 of 2 283 (GLSL ~1 400, host ~300); the layer's depth prepass stays as layer 1's G-buffer writer | layer index in `vulkan_restir_di.cpp`, `vulkan_restir_gi.cpp`, `vulkan_denoise.cpp` |
| `ff_shaders.cpp`: `kSurfaceSunGlsl`, `kSurfaceLampsGlsl`, `kSurfaceIndirectGlsl` (R7), `share_front` / `light_front_find_behind` (R6), the `kSurfaceSunTraced` key bit and ray queries in fragment shaders | ~350 + the key bit (every ray-query fragment variant out of the `ff_shader_check` sweeps) | layer 1 inputs (kLightFront reads the layer-1 denoised inputs like kLightInputs); particles read the volume |
| `water_shader.cpp`: screen-space march, the copy behind the water, `light_front_reflect_at` / `light_front_behind_at` | ~250 | layer 1 specular + layer 0 through the medium |
| `vulkan_water.cpp`: the copy of the colour and linear depth at the first water draw, the kept-back opaque water draws | ~200 | layer 0 is drawn before layer 1 by construction |
| `vulkan_rt_reflections.cpp` (the reflections pass, its apply, its hit lighting) | ~2 500 (whole file) | GI's specular on both layers (rough), denoised with virtual motion |
| `vulkan_rt_shadows.cpp` in lit views, the visibility input's sun channel, the relit sun term's visibility | ~1 000 | the disc in ReSTIR DI (3.4) |
| `vulkan_rt_effects.cpp`: AO pass, its denoiser, one-bounce `rt_gi` | ~2 000 | ReSTIR GI (tier C is the only per-surface tier) |
| `vulkan_rt_lights.cpp` lamps pass as a surface light (tier B) | ~600 (the fog keeps its lamp choice through the list) | ReSTIR DI |
| Every pass's "over the colour" fallback for ray tracing without relit data (tier A with RT) | ~400 across files | ray tracing requires relit data; without it, the original renderer (E8) |
| Grass's `foliage_light` probes (+ scatter's share) | ~300 | layer 0, E7 |
| Snow layer's own lighting on a ground copy; rain's / snow's compute lighting of drops / flakes | ~400 | snow as a material layer (DBuffer, round DB); drops / flakes from the volume (E3) |
| `vulkan_upscale.cpp` / `vulkan_surface_light.cpp` transparency routing for lit see-through draws | ~150 | layer 1 in the colour (RRLAYER's composite guides) |
| **Settings** | | |
| `indirect_light`, `direct_light` (passes), `rt_gi`, `rt_ao`, `rt_reflections`, `rt_water_screen_reflections`, `rt_shadow_rays`, `denoiser=rr` (RR without ours), the retired `rt_reflection_*` / `rt_pbr_specular` rows | README rows, Options rows, `options_check` cases, `settings_report` lines | `denoiser` becomes "Ray Reconstruction after ours: on / off" |
| **Check cases** | `thug2_vulkan_rt_effects_check` (AO, GI), most of `rt_reflections_check`, `rt_lights_check`'s front-layer internals and one-sample pane cases, `water_check`'s copy / march cases | rewritten as layer-1 cases of `restir_check`, `restir_gi_check`, the denoiser's case, and new grey-card cases (U0) |

Roughly **9 000 - 10 000 lines out, 1 500 - 2 500 in**; ~10 settings and two whole tiers gone; one fragment-shader
key bit (and its ray queries) gone from the shader space.

---

## 5. Costs

Measured today at 1920 x 1080 / 1280 x 720 drawn (rounds SQUARES2, STILL, DENOISE, DENOISE2):

- the front layer's passes: 0.9 - 2.7 ms (TR grille - BA net); our denoiser ~1.9 ms native, ~0.9 ms at 1280 x 720;
  ReSTIR DI ~3.9 ms, GI ~8.4 ms at 1920 x 1080 native (the user's BA sidecar).

Expected after:

- **Layer 1 through DI / GI / denoiser**: proportional to layer-1 pixels. With particles moved to the volume (E3), layer
  1 is panes, nets, grilles and water - 5 - 30 % of a frame at the test spots. Estimate: +0.6 to +3 ms where layer 1
  fills a large part of the view (BA harbour, the scaffold), against the front layer's 1 - 2.7 ms removed -> roughly
  neutral to +1 ms. The fountain's mist (the front layer's costliest case) leaves layer 1 entirely.
- **Reflections pass removed**: its cost returns (it traced a camera ray and a reflected ray per pixel of the classes).
- **Sun in DI**: one more candidate stream and the disc's shadow ray inside DI's one traced ray; the shadow pass's ray
  is removed -> about neutral; better penumbrae for the same rays.
- **Particles from the volume**: cheaper than the front layer's per-pixel light on the mist (the volume is lit anyway
  for the fog).
- **Memory**: per-layer reservoirs, histories and guides for layer 1 - at most a second copy (~150 MB at 1440p; less if
  layer 1's images are allocated for the compacted list).
- **Shader space**: the ray-query fragment variants leave `ff_shader_check`'s sweeps (fewer, smaller fragment shaders).

---

## 6. Migration plan (each round mergeable and measured)

Acceptance measures, as the recent rounds use them: still-camera stability (`speck_count.ts` per-pixel std and 16 x 16 /
64 x 64 block std, `blobs.ts`) at **BA scaffold net (bas), BA windows and pool (the user's 15-20-5x poses), BA fountain
(ba), TR grille (trg), Training (trn)**, native ours / FSR + ours / DLSS + RR; `scene_bias` against the 256-spp reference
(three sessions a side); `motion_error.ts` noise in motion against the 512-spp reference; sharpness (mean |Laplacian|);
`frame_bench` cost on a quiet machine; the check programs.

**U0 - COLOUR (independent; may run beside U1).** No look change unless a bug is found.
- Grey-card / white-furnace cases in the check programs: a neutral albedo under a neutral light stays neutral (each
  channel within 1 %) through DI, GI, the cache, the front layer (now) / layer 1 (later), the denoiser, the tone map.
- The user's views (BA night, BA net, TR) channel by channel: Direct3D 9 renderer, real time, 512-spp reference.
- Lamp hues: the solved evidence colour vs the emitter's own colour vs its fixture's Kelvin, per lamp, Training and
  Barcelona.
- The transfer: 2.2 vs sRGB piecewise on the albedos' bounce (a reference render each way).
- Accept: every suspect in 2.2 shown as cause or not, with numbers; any fix at the root (a decode, a fit), not a grade.

**U1 - LAYERS (the core).** Layer 1 as a second G-buffer of the one primary structure (`SharedPrimary` with a layer
index, written by the front layer's depth prepass grown into a G-buffer); ReSTIR DI / GI / the denoiser dispatched over
layer 1's compacted pixels; `kLightFront` draws read layer 1's denoised inputs. Delete the front layer's own DI, GI,
reuse, filter and history. RRLAYER's composite guides for layer 1 under RR. Skater: ReSTIR's temporal reuse by the
motion vectors (DENOISE2's leftover) - in the same round, since the layer passes are being touched.
- Accept: bas / trg / ba stability at or below FIREFLY's numbers (native ours, FSR, RR); the net under RR no longer
  moving with the jitter (DENOISE2 item 5: 1.75 / 0.99 -> at the floor's level); scene_bias within spread; cost within
  +0.5 ms of today's front layer at bas / ba / trg; `rt_lights_check` front-layer light cases (pane 0.99 x, card 0.98 x)
  passing on the new path.
- **Done (round U1 LAYERS, docs/design/vulkan.md "Round U1 LAYERS").** As planned: layer 1's G-buffer from the front
  layer's depth prepass (now at ViewOrder 61, before ReSTIR DI) and a classification pass; ReSTIR DI, ReSTIR GI and the
  denoiser run once a layer, the same pipelines, layer 1 over a compacted tile list; `kLightFront` reads layer 1's
  denoised lamps input; the front layer's own DI, bounce reservoirs, reuse, boiling filters, history and a-trous gone;
  RRLAYER taken in; the skater's temporal reuse by motion in ReSTIR DI and GI. Against the plan: (1) compaction by 8 x 8
  tiles (indirect dispatch), layer 0 through the same list (every tile), and layer 1's surfaces cleared each frame so an
  unlisted tile is no surface; the per-pixel state is full size, not compacted (~0.87 GB at 1080p - a leftover); (2) not
  a `SharedPrimary` layer index in the shaders but a set of buffers per layer (the same code); (3) layer 1's primary is
  the depth's own surface (a white diffuser) - its material's specular waits for U2; (4) ReSTIR DI's history cut to 2 x
  a frame's candidates for both layers (RTXDI's maxHistoryLength 20 -> 2): the long history's correlated error was the
  drift on the net and on the opaque floor alike; (5) layer 1 always denoised by ours, `denoiser=rr` included, and ReSTIR
  DI lights layer 1 in the passes tier too, until U6; (6) particles stay in layer 1 until U3 - under the upscaler's
  jitter the nearest particle changes per pixel per frame and their light flickers in RR's transparency layer (TR's
  steam: worse under RR than before, better natively) - U3's volume is the fix; (7) the radiance cache's update paths from
  layer 1 points dropped (no path reads those cells). The reference no longer draws BA's net opaque at bas (its ratio
  ~0.96 base and after) - nothing to fix there first.

**U2 - GLASS AND WATER.** Layer 1's reflection is its specular signal: ReSTIR GI's specular sample at the glass / water
point (the material's roughness; the waves' normal), demodulated by F, denoised with virtual motion on the interface;
water's transmission is layer 0 through the medium; delete the water tail, the screen copy and march, and the reflections
pass for the in-place classes (glass, water).
- Accept (the GLASS brief): BA windows and pool per-pixel std p99 25 -> within 2 x the opaque wall's, natively with
  ours, and under FSR / RR; reflection sharpness against the 512-spp reference >= 90 %; motion error not growing; the
  windows' and pool's scene_bias cells toward 1. Re-check DENOISE2's "missing AA" reading of the fountain.
- **Done (round U2 GLASS AND WATER, docs/design/vulkan.md "Round U2 GLASS AND WATER").** The user's windows were layer
  0 (glass painted into the walls' textures), so the plan's "layer 1's specular" became "every in-place class's
  specular, on both layers": glass and water lay their material on the surface as round SHINE's coat did
  (`rt_surface_class.h` `in_place_material`, the rays' `hit_surface_at` and the raster's `surface_coat_layer`), ReSTIR
  GI's specular sample and the one denoiser carry their reflection, and the reflections pass leaves them where GI lit
  the view. Layer 1's surface is the triangle at its depth (a seen-through one or water; water's normal its waves'
  facet); `kLightFront` and the water read layer 1's specular input. Found on the way: a smooth lobe's lamps can't come
  from light samples - below roughness 0.2 the lobe's own ray owns the emission (MIS weights 1 / 0 by roughness). The
  tail, the screen march and screen sky deleted; the frame copy kept as the forward pass's read of layer 0 (named
  exception); particles in layer 1 hide the water's ray-traced reflection until U3.

**U3 - PARTICLES INTO THE VOLUME.** The fog's froxel grid lights particles, drops, flakes and panes beyond layer 1
(E1, E3); delete R6, R7 (the one-sample fragment route, kSurfaceSunTraced), the drops' / flakes' own light.
- Accept: BA mist and TR steam per-cell scene_bias vs the reference within the current spread (the path tracer lights
  particles by their colour since FIREFLY); stillness of the mist <= today's; `ff_shader_check --light / --surface`
  smaller and clean; cost <= today at ba.

**U4 - THE SUN IN DI.** 3.4. Delete the shadow pass in lit views and `rt_shadow_rays`.
- Accept: TR / AU noon shadow sharpness against the reference (penumbra width), still-camera stability at noon,
  scene_bias noon within spread, cost neutral.

**U5 - REFLECTIONS PASS GONE.** Shiny opaque surfaces' reflections are GI's specular already wherever GI runs; port
`rt_reflections_check`'s mirror cases to the GI specular + denoiser; if a mirror-smooth case can't converge there, PSR
for roughness below a bound is the named addition (E11's sibling), measured before it is added.
- Accept: mirror sharpness vs the reference, still-camera, cost.

**U6 - TIERS AND SETTINGS.** Delete tier B (passes), `rt_gi`, AO, `denoiser=rr` without ours, ray tracing without
relit data, the settings in section 4; grass into layer 0 (E7); the snow layer as a material layer. README notes for
every removed setting (the Options screen loses rows, defaults change).
- Accept: `options_check`, README, every check program, frame_bench at the six spots.

**Lamps from their fixtures (round LAMPS2, docs/design/vulkan.md "Round LAMPS2"; relit data v30).** Beside the plan: the light list's analytic lamps are now only the level's authored light nodes that found no glowing fixture (a small light at the node's place); every other lamp's light is its fixture's emitting triangles - ReSTIR DI's mesh lights. Deleted with it: the pool cards' mounting, the pool lamps, the glow heads' radius search, a light card as a light's head, the analytic light of a lamp with no surface.

**Every light from a fixture (round LAMPS3, docs/design/vulkan.md "Round LAMPS3"; relit data v31).** No new light kind: the same emitting triangles. A lamp's own triangles are found on the level file's triangles (smoothed meshes' lamps had none), drawn-lit is one piece of evidence (unshaded, indoor luminaires, a pool under a pane), every card for one fixture sums onto it (pools add, the rest the largest; lamps on one head join), the energy against the bake's evidence is in the bake's log.

**Evidence from the light itself (round LAMPS4, docs/design/vulkan.md "Round LAMPS4"; relit data v32).** No renderer change: the realtime picture at Training's hall (trq) was half the reference's because the reference saw a wall's graffiti emit at 40 000 lm - a lamp only by LAMPS3's indoor-luminaire rule, which named no evidence of light. Deleted: that rule (a candidate the bake calls dark is dark indoors too). A light off when the original was baked takes no fitting the bake drew lit (daylight's look); the found emitters cluster in the order of what they are (the bake gives the same lamps every run); the bake's log lists where its lamp light is unexplained.

**What glows is what lights (round LAMPS5, docs/design/vulkan.md "Round LAMPS5"; relit data v33).** No renderer change: the glow and the light already came from one emitter (the store's emission is ReSTIR DI's emitting triangles) - the wrong surfaces were lamps. A surface drawn in a shaded texture is paint for every fixture (no lamp, no light's head, a card near it or not); identical fixtures (one mesh placed again) get one answer - an instance without evidence takes its fixture's, a copy with no lamp is lit as its fixture.

**Round LD2 (docs/design/lights-data.md "As built (round LD2)").** Tier B (passes) is gone with the relit world:
`direct_light` / `indirect_light` retired, a view lit per surface is ReSTIR DI's and GI's, every ray-traced level is lit
(no relit data needed - tier A's "the level isn't relit" case gone), the light store is the light file's emission and
flags. Left for U6: `rt_ao`, `rt_gi` and the lamps pass in the views not lit per surface (cel shading, MSAA), the VEIL
pane path reachable only when ReSTIR GI fails, grass's layer 0 (E7 - its probe is the open sky's until then), and
`thug2_vulkan_rt_lights_check`'s per-surface cases (round V, DB, DECAL, CPU2, EQUAL) written for the passes tier - (round
LD2b) rewritten: their expected pictures worked out from the light inputs read back (ReSTIR DI's and GI's), every frame
drawn after `restart_light_sequence_locked` (the light passes' histories and random sequences from a fresh start) so two
renders of one scene are the same to the bit. Round LD2b also lit the last draws that took the original's vertex colour as
light (lights-data.md "As built (round LD2b)").

**Lights as authored data (round LIGHTDATA, docs/design/lights-data.md - a design for the user's approval).** The four shots that started it: every wrong light was an inferred lamp (a chain-link fence quad, a far lamp-texel panel), not a bake term or a leak. Proposed: a per-level light file drafted from LAMPS1-6's rules and corrected by the user in the editor; the renderer reads nothing of the original's bake as light; the passes tier goes with it (U6).

Order: U0 beside U1; then U2 (the user's current complaint), U3, U4, U5, U6. U1 is the largest; it can be split in
two (layer-1 G-buffer + DI first, then GI + denoiser) if it does not fit a round.

---

## 7. Risks

- **Register pressure and code size** (round PERF3): ReSTIR GI's passes already sit at their register limit; a layer
  index must not add a second inlined call site. Mitigation: layer 1 as a separate dispatch of the same pipeline over a
  compacted list (the layer only changes which images the passes bind), not a branch inside.
- **Layer 1 appearing and disappearing** (a net edge, a particle-free pane): its history starts where layer 1 begins;
  the denoiser's disocclusion handling (SVGF's spatial variance, ReLAX's history fix) already covers it; the anti-lag
  must not mistake a layer change for a light change.
- **Water's waves move layer 1's normal every frame**: reservoirs and the specular history keyed by the rest surface's
  plane (as the front layer is now), the wave normal only in the shading and the specular sample - or the waves' motion
  in the virtual motion; measured in U2.
- **The volume's resolution for particles** (E3): lamp light on a particle a few units from the lamp is softer than per
  pixel - the named trade; the froxel grid near the camera is fine (its depth slices are exponential).
- **Losing tier B** removes a cheaper ray-traced mode; the cost lever becomes resolution and the upscalers, not a
  second lighting pipeline. A decision for the user.
- **RR**: layer 1 drawn into the colour RR resolves was smeared once (round RG moved it out); RRLAYER measured the
  composite-guides form within 2 x the floor alone. Re-measure in U1.
- **The reference**: draws BA's scaffold net opaque (SQUARES, SQUARES2: bas ratio ~1.8) - the net's class must be
  fixed (`rt_surface_class.h`) before bas's scene_bias can judge U1.
- **Shader sweeps**: each round that changes `ff_shaders.cpp` keys needs `ff_shader_check --light / --surface /
  --water`; U3 shrinks them.
