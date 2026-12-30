# thug2-decomp

Readable C++ source for Tony Hawk's Underground 2 (PC), reconstructed by decompiling the game. You build it and play
it with the data files from your own copy of the game. No game files, executables or data taken from them are in
this repository.

> **Not affiliated with or endorsed by Activision, Neversoft or any other rights holder.** A non-commercial fan project
> for preservation, interoperability and education. The reconstructed game code belongs to the game's owners and no
> licence is granted for it; the project's own original work is MIT. See [NOTICE.md](NOTICE.md) and [LICENSE](LICENSE).
> Rights holders: open an issue and it will be dealt with promptly.

## Features

The graphics features are off by default, so the game starts looking as the original did; a few conveniences (live
pause, the screenshot key, the restart tester, mouse menus) are on. Most of it is switched in `thug2-decomp.ini`
(Settings, below) or on the new front end's Options screen. Each line links to its page on the [wiki](https://github.com/CanuckAussieKev/thug2-decomp/wiki).

**Rendering** (the Vulkan renderer; Direct3D 9 is still there)

- [Vulkan renderer](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Vulkan-Renderer) - the default; `renderer=d3d9` for the original's Direct3D 9.
- [Ray-traced shadows, ambient occlusion and bounce light](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Ray-Traced-Lighting) - sun shadows from the level, the skater, peds and cars; darkened corners; one bounce of sunlight.
- [Ray-traced reflections](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Reflections) - shiny surfaces and glass show what is really around them.
- [Relit levels](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Relit-Levels) - a level's baked lighting taken apart and lit again, so a moved or recoloured sun moves its shadows and shade.
- [Per-pixel lighting and surface maps](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Per-Pixel-Lighting) - normal and roughness maps made from your textures (a bump per texture), detail materials up close, and de-lighting of shading painted into the textures.
- [Sky, clouds, sun and fog](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Sky-and-Fog) - a scattered-light sky, volumetric clouds, a real sun disc with light shafts, volumetric fog and haze.
- [Water](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Water) - moving waves with the sky and level reflected, depth, foam and sparkle.
- [Grass](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Grass) - real blades on grass ground, swaying and parting round the skater.
- [Lamp lights at night](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Lamp-Lights) - lamps, neon and lit windows light the level and the skater, with shadows.
- [HDR and bloom](https://github.com/CanuckAussieKev/thug2-decomp/wiki/HDR-and-Bloom) - high dynamic range with tone mapping, exposure, colour grading tables and bloom.
- [Upscaling](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Upscaling) - DLSS (with Ray Reconstruction) or FSR.
- [Tessellation](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Tessellation) - faceted curves rounded off: quarter pipes, rails, pipes, cars.
- [Graphics options](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Graphics-Options) - presets, MSAA, anisotropic filtering, draw and detail distance.

**Art styles** - [the whole look of the game changed](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Art-Styles): toon, cel, comic, sketch, VHS, retro, watercolour, noir, thermal, Fish Eye, Fish Eye + VHS.

**Camera** - [motion blur, depth of field and colour grades](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Camera-Effects).

**Frame rate** - [more frames than the game's 60 ticks](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Frame-Rate) (`max_fps`; the game itself always simulates at the original's exact 60 Hz, so physics, online play and replays are the original's at any frame rate - docs/design/simulation-rate.md), present modes, DLSS / FSR frame generation (`frame_generation`), NVIDIA Reflex and an FPS counter.

**Gameplay and content**

- [Levels from the other games](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Ported-Levels) - 87 levels from THPS2, THPS3, THPS4, THUG, THAW, Project 8 and Proving Ground, converted from your own copies.
- [THAW's BMX](https://github.com/CanuckAussieKev/thug2-decomp/wiki/THAW-BMX) - the bike, rideable in any level.
- [Live pause](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Live-Pause) - in free skate the world keeps moving behind the pause menu.
- [Anteara Mod](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Anteara-Mod) - played from the data overlay.
- [THUGPRO parts](https://github.com/CanuckAussieKev/thug2-decomp/wiki/THUGPRO-Parts) - THUGPRO's extra CAS parts and boards, read from your THUGPRO install.
- [Online play](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Online-Play) - OpenSpy, THUG2's or THUGPRO's online identity.
- [Quality of life](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Quality-of-Life) - skip the intro movies, music that keeps playing, mouse in the menus, any controller as player 1, the loading console, start straight in a level.

**Tools**

- [Level editor](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Level-Editor) - an editor application: move, add and script things in any level, import other games' levels.
- [New front end](https://github.com/CanuckAussieKev/thug2-decomp/wiki/New-Front-End) - the game's menus restyled, with an Options screen for every setting.
- [Demos, replays and videos](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Demos) - record a run, play it back, watch it in the viewer with free cameras, save it as a video, compare settings in a split screen.
- [Console](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Console) - a developer console over the game.
- [Screenshots](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Screenshots) - a PNG with a text file of the game's state beside it.
- Photo mode - F2 (or the pause menu's PHOTO MODE) stops the game and flies a free camera through the level, no HUD and no
  skater in the picture: W / A / S / D and E / Q, the mouse looks, the wheel sets the speed (Shift fast, Ctrl slow); a
  pad's sticks, triggers up / down, shoulders fast / slow. F2, Esc or a pad's B / Start leaves it, the game carrying on
  from the very frame it stopped at.
- Menu camera - Insert on the main menu hides the menus and flies the same free camera round the scene (the shop's pros
  skating on); Insert again keeps it there - the main menu is seen from it from then on, from the first frame of the
  next start too (`[frontend] menu_camera`). Esc leaves it as it was.
- Lights - L in photo mode, Shift+L in the level editor (View > Lights): the level's lights outlined in their colour; point at a
  surface to see its light, click to select it, then GLOWS (tag / untag), COLOUR, BRIGHTNESS, GLOWS FROM (DOWN / UP,
  FRONT / BACK, or INSIDE / OUTSIDE on a shade or globe), SHAPE, ON, SAME LAMP EVERYWHERE and APPLY TO ALL. A click takes
  the smooth part of a fixture round the pointer (PICK: PART with an EDGE ANGLE, or WHOLE PIECE); Shift-click adds a part
  to the selection and its light, Ctrl-click takes one out, Alt-click keeps only that part - the highlight shows what a click takes, and SAME LAMP puts
  the same part on every copy of the fixture. Every edit lights the level at once and is written at once to
  `thug2-decomp-lights\<scene>.json` (marked as a hand edit - redrafts and installs never replace it), UNDO takes back an
  edit. OUTSIDE LIGHT off seals the level from the sun, moon and sky (a windowless hall); LEAK CHECK sends a fan of rays
  from the camera and shows where they escape. In photo mode the cursor points and the right mouse button looks; the panel stays out of
  screenshots.
- [Restart tester](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Restart-Tester) - F8 visits a level's restarts in turn.
- [Collision events](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Collision-Events) - finds broken collision in converted levels.
- [Automation](https://github.com/CanuckAussieKev/thug2-decomp/wiki/Automation) - a command channel for test runs.

## The goal

A game that builds from readable source and keeps getting better, not a byte-for-byte copy of the original program.
The code is rewritten to do what the original does, in C++ you can read, change and debug; how it compiles doesn't
matter. During the decompilation each rewritten function was checked against the original's behaviour, so the
source is a trustworthy base. On top of that base:

- **Bugs get fixed.** Crashes, hangs, memory limits and other faults found in the original are fixed in the source.
- **The game gets better:** PartyMod's fixes are part of it, plus a level editor, a new front end, graphics options,
  levels from the other Tony Hawk games and more (below) - with the original behaviour kept wherever it's what you
  play against: physics, scoring, scripts, online play with other players.
- **Changes are marked.** Code that isn't the original's behaviour carries a `NOT ORIGINAL` comment saying what it
  does and why, so the original stays readable underneath, and most additions can be turned off in
  `thug2-decomp.ini`.

## What's in it

- **The game's code** as readable C++, by subsystem (`src/engine/`, `src/game/` and the backends beside them): engine,
  renderer, script runtime, skater physics, goals, park editor, networking, front end.
- **PartyMod's fixes** ([PartyMod](https://github.com/PARTYMANX/partymod-thug2) v1.0.4 by PARTYMANX, MIT) as part of the
  source: an SDL window and input (SDL 3), controller and keyboard bindings, widescreen, the OpenSpy online service.
- **Additions:** a level editor, a new front end, graphics options, a loading console, a screenshot key with the
  game's state alongside, debugging aids.
- **Level converters** (installed by the [thug2-content-pipeline](https://github.com/CanuckAussieKev/thug2-content-pipeline)
  submodule: one repository per game, on
  [thug2-level-converter-core](https://github.com/CanuckAussieKev/thug2-level-converter-core) and on the converters of
  the games their game is built on - Project 8's on THAW's, Proving Ground's on Project 8's): THPS2, THPS3, THPS4,
  THUG, THAW, Project 8 and Proving Ground levels, generated from your own copies of those games - plus THAW's BMX,
  rideable in any level. What makes them agree with THUGPRO's levels for online play is
  [thug2-thugpro-compat](https://github.com/CanuckAussieKev/thug2-thugpro-compat) (the register and its data).

## Status

The whole game builds from this source: `thug2-decomp.exe` is compiled from `src/` alone, links the libraries the
original linked (D3DX9, the GameSpy SDK, the C runtime) instead of decompiling them, and runs on your copy's data
files - no part of the original program is used. It boots to the main menu and into free skate; it is new, so expect
rough edges in the parts nobody has played through yet, and report them (Tracking down a problem, below).

Next: the QB script interpreter is planned to be replaced by JavaScript (QuickJS) with the scripts decompiled to
readable JS, and the renderer to move off Direct3D 9 one day.

## Optional QB to JavaScript prototype

The optional [`scripting/`](scripting/README.md) target starts the planned QB to
JavaScript path: an offline TypeScript translator emits generators executed in
embedded QuickJS, with typed C++ host calls and frame waits. Synthetic tests
need no game files. This is an optional standalone prototype; the game build
is unchanged. See [the implementation plan](docs/qb-js-plan.md) for the
supported first milestone and remaining work.

## What you need

**Games** (your own copies; nothing from them is ever committed):

| Game | Needed for | Default folder | What the tools read |
|---|---|---|---|
| Tony Hawk's Underground 2 (PC) | Everything | `C:\Games\THUG2` (the game in its `Game` subfolder) | `Data\...` |
| THPS2 (PC) | Porting THPS2's levels | `C:\Games\THPS2` | `ALL.PKR` (the PC version keeps every data file in it) |
| THPS3 (PC) | Porting THPS3's levels | `C:\Games\THPS3` | `Data\Levels\<Lvl>\` (`.bsp`, `.tdx`, `.qb`), `Data\Scripts\` |
| THPS4 (PC) | Porting THPS4's levels, the playable skate shop | `C:\Games\THPS4` | `data\levels\`, `data\scripts\`, `data\models\` |
| THUG (PC) | Porting THUG's levels | `C:\Games\THUG1` | `Data\pre\` (`<LV>scn.pre`, `<LV>col.pre`, `<LV>.pre`, `qb.pre`) |
| THAW (PC, version 1.01) | Porting THAW's levels and its BMX | `C:\Games\THAW` | `data\worlds\worldzones\`, `data\pak\`, `data\skies\` |
| Tony Hawk's Project 8 (Xbox 360 data) | Porting Project 8's levels | `C:\Games\THP8` | `game\DATA\` (`ZONES\`, `PAK\`) |
| THUGPRO (optional) | THUGPRO's additions to the ported levels, and online parity with its players | `%LOCALAPPDATA%\THUG Pro` | Read only, by reference (`thug2-thugpro-compat/thugpro`) |

Every folder you give a tool (`--thug2`, `--thps3`, `--thps4`, `--thug1`, `--thaw`, `--game`, CMake's `THUG2_GAME_DIR`)
may be the install root, with the game in a `Game` subfolder, or the game folder itself; the tools find either
(`thug2-level-converter-core/lib/install.ts`).

**Software:**

| Tool | Version | Used for |
|---|---|---|
| Visual Studio | 2026 (MSVC 14.51) with "Desktop development with C++", x86 tools (x64 tools for the 64-bit build), CMake and Ninja | The game |
| Node.js | 24 or later | Every tool in `tools/` (TypeScript, run directly: `node tools/<x>.ts`) |
| Git | any | Clone with `--recurse-submodules` (`tools/pipeline`, `tools/anteara`) |
| NeverScript | downloaded and built by `tools\build_neverscript.ps1` (docs/neverscript.md) | Compiling / decompiling QB scripts for the level converters |
| Python | 3.13 or later | The crash tools in `tools/standalone` (optional) |

The build downloads its libraries itself at configure time, each pinned and checked against a SHA-256: SDL3 3.2.30,
Microsoft's D3DX9 (the Microsoft.DXSDK.D3DX package), IGN's GameSpy SDK, Dear ImGui 1.91.9b, stb, LZHAM, and the
Inter 4.1 and JetBrains Mono 2.304 fonts (the level editor's UI).

## Build

1. In Visual Studio: **File > Open > Folder...** and pick this folder.
2. Choose the **x86 Debug** configuration in the toolbar.
3. **Build > Build All**. The build makes `thug2-decomp.exe`, the level editor's plugin,
   `plugins\thug2-level-editor.dll`, and its launcher, `thug2-editor.exe`, and puts `d3dx9_43.dll`, `SDL3.dll` and `gamecontrollerdb.txt` next to the exe (a
   Release build also the Visual C++ runtime's `vcruntime140.dll`, `msvcp140.dll` - and on 64-bit
   `vcruntime140_1.dll`); when `THUG2_GAME_DIR` (in `CMakeLists.txt` or the CMake cache, default
   `C:\Games\THUG2\Game`) is a game folder, all of them and the PDBs are copied there too (the plugin into its
   `plugins` folder).

From the command line:

```
npm install                          (once: the TypeScript tools' dependencies, the level converters among them)
tools\build_neverscript.ps1          (once: out\neverscript\ns.exe)
tools\verify_build.cmd               (builds out\build\verify\thug2-decomp.exe; nothing copied)
node tools/ffmpeg/build_ffmpeg.ts    (FFmpeg's DLLs: optional on 32-bit, needed on 64-bit - see "FFmpeg's DLLs" below)
npm run typecheck && npm run lint && npm test
```

The game builds as a 32-bit or a 64-bit program from the same source (docs/design/x64-port.md): the **x64 Debug** /
**x64 Release** configurations (`tools\verify_build.cmd x64`, out\build\verify-x64) make the 64-bit
`thug2-decomp.exe` and its plugin, with the 64-bit DLLs next to it (Running, below). The 32-bit build stays
the reference the 64-bit one is compared with.

More - x64 command-line builds, `THUG2_GAME_DIR=NONE`, the checks, build problems: `docs/building.md`.

Prefer a solution file? `cmake -S . -B out/vs -G "Visual Studio 18 2026" -A Win32`, then open `out\vs\thug2_decomp.slnx`
and build **Debug | Win32**. Builds are Debug: debug-CRT reports and run-time check failures go to `thug2-decomp.log`
with a call stack. The C runtime is a DLL (one heap for the exe and its plugin): a Debug build runs on the debug
runtime Visual Studio installs, so it runs on a machine with Visual Studio; a Release build carries its runtime DLLs.

## Running

The game runs from the game folder of your THUG2 install - the folder with `THUG2.exe` and its `Data` folder:

1. Copy `thug2-decomp.exe`, `d3dx9_43.dll`, `SDL3.dll`, FFmpeg's four DLLs (below), `gamecontrollerdb.txt` and - from a
   Release build - the Visual C++ runtime's DLLs from the build folder into the game folder, and the `plugins` folder
   (`thug2-level-editor.dll`: the level editor - without it the game runs with no editor) beside them, and
   `thug2-editor.exe` (the editor's launcher, below) - the build does it when `THUG2_GAME_DIR` points there - and the
   editor's `editor-tools` folder (Import Level's tools: `node tools/editor_tools.ts` makes it). Keep `thug2-decomp.pdb` with them for readable crash
   reports. `THUG2.exe` stays as it is: nothing of yours is changed.
2. Optional: a `thug2-decomp.ini` in the same folder (Settings, below; every key has a default).
3. Start `thug2-decomp.exe`. It writes `thug2-decomp.log` next to itself - read it when something goes wrong. The
   last three runs' logs are kept as `thug2-decomp.prev.log`, `.prev2.log` and `.prev3.log`, and a crash also leaves a
   copy of its run's log, the report at its end, in `thug2-decomp-crash-<date>_<time>.txt` - never overwritten.
4. Or start **`thug2-editor.exe`** for the level editor on its own (below): it starts `thug2-decomp.exe -editor`
   and passes on what it's given (`thug2-editor.exe -edit BO` opens Boston).

The 64-bit build goes in the same folder the same way, in place of the 32-bit one (the files have the same names, so a
folder holds one build or the other): `thug2-decomp.exe` (+ `plugins\thug2-level-editor.dll`, the PDBs, a Release build's runtime DLLs), and from its own build
folder the 64-bit `d3dx9_43.dll` and `SDL3.dll`, `gamecontrollerdb.txt`, and FFmpeg's four 64-bit DLLs (below). Direct3D 9 comes with Windows; for Vulkan (the default renderer) the 64-bit Vulkan
runtime comes with the graphics driver. Its Vulkan caches are files of their own
(`thug2-decomp-vulkan-shaders-x64.bin`, `thug2-decomp-vulkan-pipelines-x64.bin` and its parts `thug2-decomp-vulkan-pipelines-x64.<n>.bin` - up to 256 MB, the parts the newest runs used -, `thug2-decomp-vulkan-keys-x64.bin`; `thug2-decomp-vulkan-streamline.txt` keeps what DLSS needs of the device, for the next start-up; `thug2-decomp-start-files.txt` keeps which of the game's data files a start-up asked for, so the next one reads them ahead - it may be deleted, the next start writes it again); the ini, the editor's layouts and the
data overlays are the same files for both builds.

### FFmpeg's DLLs

The movies and the sound streams are decoded by FFmpeg's Bink decoders (LGPL 2.1 or later; `THIRD_PARTY_NOTICES.md`). The
Both builds need them (the game's `binkw32.dll` is not used); without them the game starts, with no movies and no music or
sound streams, and the log says why. Build the four DLLs
(`avutil-59.dll`, `avcodec-61.dll`, `avformat-61.dll`, `swscale-8.dll`) from FFmpeg's release source:

```
node tools/ffmpeg/build_ffmpeg.ts --arch x64     (or --arch x86, the default; output in outfmpeg\<arch>in)
```

It needs Linux, or Windows with WSL (an Ubuntu distribution; `--distro` picks another), with the mingw-w64 cross compilers:

```
sudo apt-get install gcc-mingw-w64-i686-win32 gcc-mingw-w64-x86-64-win32 gcc make xz-utils
```

The same DLLs save demos as videos (the MP4 muxer and the h264_nvenc, h264_mf and mpeg4 encoders - no GPL parts; the
build also fetches NVIDIA's encoder headers, nv-codec-headers, MIT). Older decode-only DLLs still play the movies; the
video export then says it can't encode.

The build fetches the release tarball and checks its SHA-256. The CMake build copies the DLLs next to the exe; when you
copy the game by hand, put them there with the other DLLs. They are loaded by name at run time, so any LGPL build of the
same major versions can replace them.

## Playing

Useful start-up switches:

| How | What it does |
|---|---|
| `-level <name>` or `[features] start_level=<name>` | Skips the menus and starts that level in free skate. `<name>` is the level's folder name (`TR`, `BO`, `foun`, `z_ma`...). |
| `-edit <name>` or `[features] edit_level=<name>` | Starts the level editor (as `thug2-editor.exe -edit <name>`) and opens it in that level (without its plugin, `plugins\thug2-level-editor.dll`, the level opens in free skate). |
| `-level <name> -at x,y,z[,heading]` or `[features] start_at=` | Once the level is up, the skater stands at that spot, facing `heading` (degrees, 0 = +z, 90 = +x). |
| `-recommend-settings <ini> [-json <file>]` | No game: finds the GPU and the display the game would use, writes the graphics settings it recommends for them into `<ini>` (renderer, preset, upscaler and its quality, Ray Reconstruction, denoiser, frame generation off, Reflex, max FPS, the display's native resolution, full screen - every other line kept; textures and HD menus untouched) and, with `-json`, a report of each value, its reason and its alternatives, then exits. See [docs/design/settings.md](docs/design/settings.md) "Recommended settings". |
| `node tools/game/edit_level.ts` | Lists every installed level by game; `edit_level.ts <name>` starts one in the editor. |
| `-level <name> -record <demo>` | Records a demo from the level's start; F6 (or quitting) saves `thug2-decomp-demos\<demo>.demo`. In a level, F6 alone restarts it and records; F6 again saves. |
| `-demo <demo>` | Plays the demo back in its level (`-demo-capture <folder>` saves its frames as PNGs, `-demo-every N` one in N, then quits; `-demo-video <file.mp4>` saves it as a video, then quits; `-demo-quit` quits at the end). |
| Pause menu > DEMOS | RECORD DEMO (the level starts again and records; the pause menu's STOP RECORDING saves), PLAY DEMO (a saved demo replayed in its level - any button hands the controls back), SAVE AS VIDEO (`thug2-decomp-videos\<demo>.mp4`; `[demo] video_fps` 60, `video_quality` 80, `video_codec` auto / h264 / mpeg4, `video_scale` 100 %). See [docs/demos.md](docs/demos.md). |
| `-demo <demo> -viewer` | The demo in the viewer: a timeline (play / pause, scrub, frame steps, 0.1x-4x, a loop region), seeking (back: the level loaded again and run on to the frame), cameras (the game's, free, orbit, fixed ones, keyframes - kept in `<demo>.camera.txt`), the HUD on / off and SAVE AS VIDEO of the keyframed path; with `-demo-video <file.mp4>` the path is saved as that video, then the game quits. Also the pause menu's DEMOS > WATCH REPLAY and the console's `demo view <demo>`. See [docs/demos.md](docs/demos.md) "The viewer". |
| `node tools/game/demo_compare.ts --demo <demo> --game <folder> --set A:Graphics.msaa=0 --set B:Graphics.msaa=8` | Renders a demo once per set of settings and puts the frames side by side (`--layout split / wipe / diff`), with a report of any difference in the run. See [docs/demos.md](docs/demos.md). |

### The level editor

`thug2-editor.exe` (or `thug2-decomp.exe -editor`, `-edit <name>`, or `[features] editor_mode=1`). The editor is an
application of its own; the game itself doesn't offer it (its pause menu has no LEVEL EDITOR), but levels edited in it
play in the game (the level select's EDITED LEVELS). It edits in free skate only (never career / story, classic, the
park editor or network games).

- **The editor on its own:** `thug2-editor.exe` starts the editor as an application, **THUG2 Editor**, with its own
  taskbar button and icon. The game's menus never show, nor its music or loading screens: it opens on a Start page -
  recent levels and every installed level with its picture, edited copies included - and **File > Open Level** /
  **File > Recent** switch levels (asking about unsaved changes first); while a level loads a **Loading** box shows
  what is being read. **Play** plays from
  the level's start, **Play from Here** (F5, or Ctrl+P - as bound in File > Preferences > Keymap) from the camera, both in the Scene panel; Esc,
  the same key or **Play > Stop Playing** stops (paused in the pause menu, its LEVEL EDITOR does). In play the pause
  menu has no CHANGE LEVEL or QUIT (the data overlay from `make_menu_level.ts` leaves them out). Escape doesn't leave
  the editor; **File > Exit** or closing the window quits, asking about unsaved changes. The window is resizable, never
  full screen (the ini's resolution and full screen are for the game), and opens where it was left
  (`Game\thug2-decomp-editor-window.ini`, written as each move or resize ends). `-editor -edit <name>` opens that level straight away. Without the
  plugin (or with one the game refuses - built for another version of it), `-editor` says why and closes.

- **Other games' levels:** **File > Import Level...** (also on the Start page) imports levels from your own install
  of THPS2, THPS3, THPS4, THUG, THAW, Project 8 or Proving Ground: **Browse...** to the game's folder (the game is
  told from its files and the folder remembered), tick levels, **Import**. The converters' output scrolls by in the
  window and **Cancel** stops them; afterwards the levels are on the Start page, a section per game, and open like any
  other. They go where the converters put them (the game folder's `thug2-decomp-<game>` and its data overlay; `[editor]
  import_output=` in the ini for another folder); the other game's folder is only read. It runs the tools in
  `editor-tools\` beside the exe - Node.js, NeverScript's `ns`, the content pipeline and its converters, the
  retail-limits DLL (docs/retail-limits.md) - which `node tools/editor_tools.ts` makes (`out\editor-tools`, about
  104 MB; it builds the DLL with `tools\build_retail_limits.cmd`) and `tools/game/deploy_build.ps1` copies in.
  Export to Retail Install puts the imported levels into a THUG2 install of the original game; "Install the limits
  DLL" puts the DLL beside its THUG2.exe with them, for levels too big for the original game's limits.
- **Scripts:** each level's own scripts are kept in Q (NeverScript's text, what THUG2 and THUGPRO modders write -
  `thug2-decomp-layouts\<level>.editor.ns`) and in TypeScript (`<level>.editor.ts`) at once: save either and the other
  is written again from the compiled script - [docs/q-editing.md](docs/q-editing.md); `tools/vscode-neverscript` colours
  Q in VS Code. Edited in the **Script** panel (Alt+S; a Q / TypeScript switch) or in VS Code: typing as in VS Code, completion, a call's parameters as you type
  (Ctrl+Shift+Space), what a word is under the mouse (Ctrl+K Ctrl+I), errors marked as you type. What it knows of the
  game's commands it reads from your game's own scripts the first time the panel opens; it writes `tsconfig.json` and
  `types\` beside the files for VS Code - [docs/qb-ts.md](docs/qb-ts.md) "The level editor's script file". What each
  command does - its fields, values, flags, what it returns, whether it waits - shows in the hover, signature help and
  completion, in the Script panel and in VS Code (JSDoc for TypeScript, `tools/vscode-neverscript`'s hover for Q), from
  [data/script_docs](data/script_docs/README.md).
- **Learning it:** F1 lists every key; **Ctrl+Space** (or F3) searches every action; the status bar shows what the
  mouse and keys do at that moment. Every key is rebindable (File > Preferences > Keymap, saved in `[editor_keys]` of
  the ini). The full list of controls and the editor's modules is at the top of `src/editor/level_editor.h`.
- **Messages and errors:** short messages show on the status bar; **Window > Log** lists every line the game and the
  editor log, searchable, with errors and warnings picked out (Copy puts them on the clipboard). A save, an import or a
  layout that fails, and a level that doesn't open, show a dialog with the reason (**Show Log** opens the Log there).
- **Language:** the editor's own text follows the game's language (`[features] language=` or the game's own). Its
  English is `plugins\editor_text_en.txt` (made by `node tools/editor_text.ts --write`); a translation is a copy named
  for the language - `editor_text_fr.txt`, `_de`, `_es`, `_it`, `_nl`, `_pt`, `_ja` - with each line's second cell
  filled in. A text without a translation stays English.
- **The window:** while the editor is open the game is the **Scene** panel, drawn at the panel's size, with the
  Outliner, the Inspector and the other windows docked around it - drag a tab to move, split, tab or float a panel;
  drag a panel out of the window and it becomes a window of its own on the desktop (on a second monitor, say; the
  Scene panel stays in the main window). **Window > Reset Layout** puts them back. The layout, the panels' own windows
  with it, is kept in `Game\thug2-decomp-editor.ini`. The editor always runs on Vulkan (`[Graphics] renderer=d3d9`
  is the game's alone). Play from here (F5)
  plays in the Scene panel (**Play > Maximise on Play** gives it the whole window); Esc or F5 goes back to editing. With the
  editor closed the game fills the window as ever.
- **Edited copies:** edits never change a shipped level. Saving (Ctrl+S) writes the level's layout,
  `Game\thug2-decomp-layouts\<scene>.txt` (plain text, one record per line), and the level select then has a separate
  entry, **EDITED LEVELS (OFFLINE)** > "<LEVEL> (EDITED)". Layouts are never applied online. Unsaved work is autosaved
  every minute and offered back after a crash; Reset level puts a level back as shipped.
- **Nodes and scripts it makes:** nodes the editor adds (spawns, crowns, flags, lights, rails, ladders, paths,
  triggers, cameras, goals...) go into an extra node array; trigger volumes, rail speed-ups, jump boosts, breakables
  and proximity nodes get small QB scripts generated at run time. Goals use THUG2's own Create-a-Goal records.
- **Moving and turning:** W / E / R pick Move / Rotate / Scale. Scenery and objects turn about any axis (the X / Y / Z
  rings, the outer ring about the view, inside the rings freely; the Inspector's Rotation X / Y / Z) - a tilted piece of
  scenery is a slope to skate on, its rails turned with it; Z / X turn about up by the toolbar's rotation snap (1 to 90
  degrees), Shift+Z / Shift+X by one degree. While dragging, Ctrl snaps (or stops snapping when the toolbar's Snap is on), V holds a vertex
  snap and the angle so far shows by the pivot; Alt+R rotates without holding the mouse (X / Y / Z picks the axis, type
  the degrees, Enter applies, Escape cancels); Shift+drag on a Move arrow moves a copy (Alt
  always means "this alone": a click takes one piece, Alt while moving leaves the carried objects, no rail join). Home frames the whole level; Edit >
  Revert to Original puts the selection back as the level has it (asked first).
- **Baking a layout into a level's files:** `node tools/game/apply_layout.ts --level <name> [--dry-run]` writes a
  copy of the level's files with the layout built in, to `out\baked\<name>`; `--install --game <folder>` puts it in
  that folder's overlay. It warns about every edit that would break online parity with THUGPRO.

### Other games' levels (optional)

Each converter reads your install of that game and writes a staging folder next to THUG2; the menu tool then installs
everything into the data overlay and the level select. The converters are repositories of their own, which `npm
install` puts in `node_modules` (the pipeline's dependencies); `tools\pipeline\run.ts` runs a converter's tool by its
path in its repository:

```
node tools\pipeline\run.ts thps2_levels\thps2_levels.ts convert --thug2 C:\Games\THUG2 --thps2 C:\Games\THPS2
node tools\pipeline\run.ts thps3_levels\thps3_levels.ts convert --thug2 C:\Games\THUG2 --thps3 C:\Games\THPS3
node tools\pipeline\run.ts thps4_levels\thps4_levels.ts convert --thug2 C:\Games\THUG2 --thps4 C:\Games\THPS4
node tools\pipeline\run.ts thug1_levels\thug1_levels.ts --thug2 C:\Games\THUG2 --thug1 C:\Games\THUG1 convert
node tools\pipeline\run.ts thaw_levels\thaw_levels.ts   convert --thug2 C:\Games\THUG2 --thaw  C:\Games\THAW
node tools\pipeline\run.ts thp8_levels\thp8_levels.ts   convert --thug2 C:\Games\THUG2 --thp8  C:\Games\THP8
node tools\pipeline\thaw_bmx\convert.ts         convert --thug2 C:\Games\THUG2 --ns out\neverscript\ns.exe
node tools\pipeline\menu_level\make_menu_level.ts --game C:\Games\THUG2
```

THPS4 must be converted before `make_menu_level.ts` for the playable skate shop. Each
converter's README (`thug2-<game>-level-converter`: its `<game>_levels/README.md`) lists its switches; the THUGPRO compatibility register is
explained in `thug2-thugpro-compat/thugpro/README.md`. `make_menu_level.ts` empties and rebuilds the overlay each run.
`docs/level-port-compromises.md` lists what the ports do differently from the originals, and
[docs/careers/differences.md](docs/careers/differences.md) what the ported careers (THPS3's, THPS4's) do differently from
the source games' careers and what of them is left out. Optional: Anteara Mod
(`tools/anteara/README.md`).

The biggest ported levels need more than the original game's limits (script pools, heaps, the node and rail name
tables). thug2-decomp.exe has them raised; for the original THUG2.exe, `src/retail_limits` builds a DLL that raises
them while it runs - `docs/retail-limits.md`.

## Settings (`thug2-decomp.ini`)

The ini sits in the game folder. Every key is optional; the default applies when it's missing. 1 = on, 0 = off.

**`[features]`** - our additions

| Key | Default | Effect |
|---|---|---|
| `skip_intro_movies` | 0 | Skips the logo and intro movies at start-up |
| `mute_audio` | 0 | Silences all sound from the first frame |
| `mute_unfocused` | 1 | All sound (effects, music, streams, movies) goes silent while the game's window hasn't the focus (alt-tabbed) and returns with it; 0 keeps playing. Combined with `mute_audio`: that one stays silent regardless |
| `continue_music` | 0 | The song playing carries on through level loads (the skate shop, CAS and the park editor included) and run starts instead of being stopped or skipped; the playlist goes on when it ends. Skip, music volume 0, movies and cutscenes still stop it |
| `mouse_menus` | 1 | Mouse control of the menus (`debug_mouse=1` logs each click) |
| `cursor_by_device` | 1 | A controller button hides the mouse cursor and a key, mouse movement or click shows it again (where there is one; the level editor keeps it); the controller doesn't rumble while you play with the keyboard, until a button on it is pressed |
| `single_player_any_pad` | 1 | Outside split screen, every connected controller plays as player 1: the one a button was pressed on last (2-player games keep the controllers' seats) |
| `debug_editor` | 0 | The level editor: 1 logs its picks and moves |
| `start_level` / `edit_level` | (none) | Start straight in a level / the level editor in a level (as `-level` / `-edit`) |
| `start_at` | (none) | With a start level: the skater put standing at `x,y,z[,heading]` once it's up (as `-at`) |
| `screenshots` | 1 | The screenshot key (Print Screen, or F12 if Windows' Snipping Tool takes it): a PNG and a `.txt` of the game's state; `screenshot_dir=` changes the folder. The "Screenshot saved" notice is never in a later picture (it is taken down first); the `.txt` says whether photo mode was on and where its camera was |
| `clips` | 1 | The clip key (F4; `[Keybinds] RecordClip=`): press to start recording, press again to stop - an .mp4 and a `.txt` (the game's state at the start and the stop, a line per frame with the camera) in `Videos` next to the exe. `clip_dir=` the folder, `clip_scale=` the size as a percentage of the game's (default 50), `clip_max_seconds=` (300), `clip_quality=` 1-100 and `clip_fps=` (default: `[demo]` `video_quality` / `video_fps`). A red dot and the time show while recording (not in the clip); a level change ends it. `node tools/game/clip_frames.ts` takes frames out of a clip as PNGs |
| `clip_scale` | 50 | A clip's size as a percentage of the picture's (10-100) |
| `clip_max_seconds` | 300 | A clip stops by itself after this many seconds |
| `clip_quality` | 80 | A clip's quality, 1 (smallest) to 100 (best) |
| `clip_fps` | 60 | A clip's frame rate (1-60) |
| `restart_tester` | 1 | F8 puts the skater at the level's next unvisited restart |
| `live_pause` | 1 | In single-player Free Skate the pause menu doesn't freeze the world: peds, cars, particles, the sky and the level's scripts keep going and every frame is drawn (graphics changes in Options show behind the menu); the skater is held where he was, his score and combo untouched. Career / story, classic, timed and 2-player modes, network games, the park editor and demos pause as ever; 0 = the original freeze everywhere (Options: Gameplay, Pause) |
| `level_select_loading_screens` | 1 | A level's loading screen is its level select picture, with nothing over it (when the overlay was made with `make_menu_level.ts`; 0 = the original loading pictures) |
| `board_wipe` | 1 | How the picture changes when a level loads: a skateboard goes on the menu and is sprayed round until the paint covers it, then comes off onto the loading picture, which melts into the level once that is ready. The level starts when the picture is gone. 1 = a different board each load, 2 = the original (picked up), 3 = kickflip, 4 = rides away, 0 = off: the pictures just change. Not with Direct3D 9 in exclusive full screen; in a network game only the first one, so nobody waits. |
| `board_wipe_twice` | 0 | 1 = a second board wipe from the loading picture onto the level, instead of the picture melting into it (about 0.7 s longer) |
| `loading_console` | 1 | A panel on the loading screen: what is loading, the time since the load began and "last activity N s ago" (orange after 10 s with nothing new: probably a hang); 0 = the original loading screen. (Either way the loading screen stays up over a level's first frames until the renderer is ready - its first light, the pipelines its views need - and the log says "loading screen: the level shown N ms after the original's hide") |
| `debug_mode` | 0 | Neversoft's DEBUG OPTIONS in the pause menu, DEVKIT_ONLY levels, the viewer's free camera (F9) |
| `thaw_bmx` | 0 | Rides THAW's BMX (F7, or the pause menu's RIDE BMX; needs `tools/pipeline/thaw_bmx/convert.ts` and `make_menu_level.ts`) |
| `thaw_bmx_wheels` | 1 | The bike finds the ground under both wheels, as THAW does (0 = the skater's own ground check) |
| `thaw_bmx_shadow` | 1 | The bike drawn into the rider's shadow |
| `anteara_mod` | 0 | Plays Anteara Mod from the overlay (`tools/anteara/README.md`) |
| `ts_scripts` | 0 | The game's script engine: 0 = the `.qb` files (in the `.pre` / `.prx` archives, or loose in an unpacked game), 1 = their TypeScript - each script file from its `.ts` (its scripts) and `.json` (its globals) beside its `.qb`, which needs the game unpacked (`node tools/qbjs/unpack_game.ts --game <folder>`: the archives' files loose, every `.qb` with its `.ts`; either value runs that folder; `--restore` puts the game back as installed) - [docs/qb-ts.md](docs/qb-ts.md) |
| `language` | (the game's) | The game's language over the registry's - `en`, `fr`, `de`: with `ts_scripts=1` the scripts' text from `Data\lang\<code>.json` (English where a table has no text), with `ts_scripts=0` from the French / German archives, or on an unpacked game their scripts' copies beside the English ones (`<name>.qb.fr` / `.de`) |
| `create_100_cas` | 1 | GAME OPTIONS > CREATE 100% CAS |
| `thugpro_parts` | 1 | THUGPRO's extra CAS parts and boards, read from your THUGPRO install by reference (2 also shows them in CAS, 0 off; `thugpro_folder=` another install) |
| `allow_multiple_instances` | 0 | Lets a second copy run (its log is `thug2-decomp-2.log`) |
| `automation` | 0 | The test-automation channel (`tools/game/README.md`); never online |
| `debug_rail_speed`, `debug_collision`, `debug_sprites` | 0 | Extra log lines for those systems |

**`[debug]`**

| Key | Default | Effect |
|---|---|---|
| `collision_events` | 0 | Logs a `collision-event:` line each time the skater's velocity turns round on the ground (the physics path that did it, the face, probes) and shows it on screen for 2 s - for finding broken collision in converted levels; `node tools/game/collision_events.ts <log> [--col <level>]` groups them by spot |
| `jump_log` | 0 | Logs `jump-log:` lines that follow the jump button to the ollie: the pad's press / release and whether the skater was sent it, the skater's state (ground / air / ..., crouched, pose flags, script, input gates, the jump event handlers) at the press, the release and the crouch ending, each check whether the jump was let go, each call of the `Jump` / `Walk_Jump` commands and the check that refused it, the event handler that should start the ollie, and - for 90 frames after a release - each script started on the skater and each command its scripts run. For finding why a crouch is not followed by a jump |
| `balance_log` | 0 | Logs `balance-log:` lines: each start of a manual, grind, lip or skitch balance (its kind, the rail, whether it counted as the same rail, the time, the lean and its speed, the cheese carried), each frame of one its values (time on the rail, the lean gravity, instability rate and instability, the lean and its speed, the cheese) and each wobble the skater's balance animation is given (its five values and where they came from). Also one compact `balance:` line per balance frame (kind manual / grind / lip / skitch, lean, speed, push, cheese, time, rail time, best time, bail angle), a start line (buttons, trick, repeat applied) and an end line (halt or bail, with why). For checking a ported career's balance against its game's |
| `anim_watch` | 0 | Logs `anim-watch:` lines: an object that slides along while its animation stands still, or that stands in its skeleton's bind pose - an animation that went missing. |
| `music_log` | 0 | Logs `music-log:` lines: each `PauseMusic` / `PauseStream` a script runs - its value, the scripts it runs in (innermost first) and the music / streams paused or playing before and after - and each track the music player starts. For finding which script left the music paused |
| `sound_volumes` | 0 | Logs `sound-volumes:` lines: the volume each object sound (`Obj_Playsound`) starts with - its call's dropoff, its wave's, the range used, the distance and the left / right level, or that it was refused as out of range. For finding why a positional sound is or isn't heard |
| `collision_event_screenshots` | 1 | With `collision_events`: a screenshot of each event's frame too |
| `rail_pass_events` | 1 | With `collision_events`: also a `rail-pass:` line (and `rail-pass-detail:`) each time the skater goes through a rail instead of over or along it - a rail node's segment crossed at board or body height while not grinding, or a rail's collision passed from behind (the game's collision is one-sided) - with the rail, its collision across it from both sides, the skater's state and why no grind started; "Through a rail" on screen for 2 s. `collision_events.ts` groups them too |
| `frame_profile` | 0 | Where a frame's time goes: every 5 s a `frame-profile:` breakdown in the log (the drawn frames a second, their spacing and work - average and 99th percentile - and each phase of the main loop, the render's parts and the device's own time; every 300 frames a `gpu pass:` line per renderer pass - its own and inclusive device time a frame, from timestamps at the passes' marks) and a line a loop in `thug2-decomp-frames.jsonl`; 2 also samples the main thread (x64) into `thug2-decomp-samples.txt`. The ray-traced passes' compiled shaders' statistics (registers, code size, local memory - `shader stats:` lines, where the device reports them) are logged when they are made. `node tools/game/frame_bench.ts` runs a fixed scenario per level with it and reports |
| `cold_shaders` | 0 | A measuring run with no shader known to the graphics driver: every pipeline is compiled again while playing, as on the first run after a driver update (the driver's own cache and the game's pipeline cache are left as they are; this run neither reads nor writes the game's). For timing what that costs - `frame_profile=1` beside it. Needs a restart. |
| `window_any_size` | 0 | A borderless window (`[Graphics] Windowed=1`, `Borderless=1`) keeps `ResolutionX` / `ResolutionY` even when no display can show that size (the part past the display's edge isn't seen): a frame of another display's size drawn and measured on this one |
| `gpu_crash_markers` | 1 | (Vulkan) Each pass of a frame marked where it begins and ends on the GPU - NVIDIA's diagnostic checkpoints, else AMD's buffer markers. When the GPU device is lost (a driver reset after a hang, a page fault) the log names the pass the GPU was in, the passes of that frame, the driver's own fault report (`VK_EXT_device_fault`: the faulting addresses and the buffers holding them; a vendor dump saved as `thug2-decomp-gpu-fault-<date>.bin`), each memory heap's budget and use and the settings in effect - then the game quits. 0: no markers (the fault report and the memory stay). Read at start-up |
| `latency_probe` | 0 | Measures input latency inside the game: stand-in input events at random moments, and every 300 a `latency:` line in the log - from the event to the simulation step that read it, to the first frame presented showing any of that step, and to the frame showing all of it (averages and 95th percentiles; docs/design/simulation-rate.md "Input latency") |
| `load_test` | 0 | A test of the simulation under load: N > 0 stalls the main loop for 30 ms every Nth loop, so the next steps run late and aren't drawn - the simulation must come out the same (`node tools/game/sim_check.ts --load N`; docs/design/simulation-rate.md "Determinism under load") |
| `rt_contract_check` | 0 | Checks every call the renderer makes to ray tracing (meshes, materials, each frame's instances, lights and cameras, every world draw against the frame's record) and logs `rt-check:` lines - violations and a summary every 600 frames; the console's `rt summary` / `rt dump [file]` (the frame record as JSON). `node tools/game/rt_contract.ts` runs it across levels and renderers in a workspace |
| `cash_hotkey` | 0 | 1: in a ported career, the cash key (F5; `[Keybinds] CashHotkey=`) adds `cash_hotkey_amount` to the career's cash, saved with it - a test aid. Read at start-up |
| `cash_hotkey_amount` | 1000 | With `cash_hotkey`: what each press of the cash key adds |
| `look_compare` | 0 | 1: while the look-compare key is held (F1; `[Keybinds] LookCompare=`) the other look is drawn in place - Classic over Enhanced, or Enhanced at the level recommended for this machine over Classic - and let go, the look chosen is back; the ini isn't changed. Only what changes at once is swapped (ray tracing, the effects, the image): building relief and smooth curves stay as the level was loaded. Never in a career mode. Read at start-up |
| `own_colours` | 1 | (new lighting) An object model painted by its vertex colours over a plain white or tiny texture - the C-O-M-B-O and S-K-A-T-E letters, cars' tyres and trim - or carrying one vertex colour over the whole material (cars' bodies: the PT Cruiser black) takes its vertex colour as its material's colour, in the raster and the rays alike (`rt: own colour` log lines name each material). 0: off, every vertex colour out of the colour as before - for comparisons. Read at start-up |
| `world_paint` | 1 | (new lighting) A level surface whose texture has almost no colour of its own takes the hue of its vertex colours when they are even, coloured and rare around it, no coloured lamp near explains them, they aren't under the level's water (its colour there is the water's) and they aren't a see-through shade layer (a baked shadow) - signs, painted trim (Foundry's CLEAR / POURING board); the level's own colours are read, never the time of day's, so the choice is the same at any time; their brightness is the original's baked light and is dropped, all but the paint's own darkness against the surfaces around it (an unlit sign stays dark) (`rt: world paint` log lines name each surface). 0: off, every world vertex colour light, as before - for comparisons. Read at start-up |
| `world_paint_regions` | 0 | 1: the log lists every region the world-paint rule looks at, its measures and verdict (`rt: world paint region` lines - what `node tools/game/world_paint_check.ts` reads). Read at start-up |
| `rt_opacity_micromaps` | 1 | (Vulkan ray tracing) The cut-outs' and seen-through surfaces' alpha baked on the GPU into opacity micromaps (`VK_EXT_opacity_micromap`) attached to their acceleration structures, so the rays skip the alpha test where a part of a triangle is wholly drawn or wholly empty - the same picture, faster. Used where the device offers the extension. 0: every candidate hit tested as before. Read at start-up |
| `rt_clutter` | 1 | (Vulkan ray tracing) The clutter's items (`[Graphics] clutter`) in the ray-traced scene: an instance of its kind's mesh per item the camera draws (at any distance, down to half a pixel tall), so they cast ray-traced shadows and block the bounce light, reflections and the fog's light. 0: drawn only, never traced. Read at start-up |
| `rt_particles` | 1 | (Vulkan ray tracing) The particles and the level's billboards (cards turned toward the camera) in the ray-traced scene as they were drawn the frame before - built again each frame: a cut-out one casts by its texture's alpha, a blended one (smoke, dust) lets light through by its coverage, an added one (sparks, glows) is light and never blocks it. Only the first view's; a particle out of view has no shadow. 0: drawn only, never traced. Read at start-up |
| `particles` | 1 | The particles (the particle systems' and the flexible particles' draws: sprays, mist, smoke, sparks) drawn. 0: neither drawn nor in the ray-traced scene - for measuring their own light against the scene without them (their systems still run: the game is the same). Read live |
| `rt_debug_view` | off | (Vulkan ray tracing, a view lit per surface - ReSTIR DI and GI) One term of the light alone in the frame, as UE5's and RTXDI's debug views: `lamps` (the lamps' and emitters' direct light, diffuse), `lamps_specular`, `gi` (the bounce off surfaces), `gi_specular`, `sky` (the sun's or moon's direct light and the light from the sky), `sun` (the sun's or moon's direct light alone), `reflections` (the reflections pass: the game's shine, glass), `fog` (the fog's in-scattered light), `front` (the nearest see-through surface's light), `emission` (none of those: the surfaces' own glow). Every other term's producer writes nothing; the surfaces' own emission stays in every view; the exposure is held at the whole frame's. `sky_seen`: the whole picture with the sky samples the renderer takes away painted - red at a crack of the draws, green behind a blended surface over the world's back - and, blue, the sky left behind faces the draws cull. `sky_drawn`: the picture without that step. `flicker`: the whole picture as a heat map of each pixel's temporal standard deviation over the last 60 frames (display luma: red 5, yellow 11, white 16 / 255 and more). Live: `set rt_debug_view gi` on the console |
| `rt_water_view` | 0 | With `[Graphics] rt_water=1`: the water drawn in colours showing where its reflection came from - red found on the screen, green the sky seen on the screen, blue the level's captured sky |
| `rt_water_materials` | 0 | With `[Graphics] rt_water=1`: a `water:` line for each moving material the level draws - whether it counts as water, its passes and textures (`node tools/game/water_survey.ts` lists them from the level files without running the game) |
| `rt_smooth_normals` | 1 | A level mesh without vertex normals is shaded by the normals its shape describes - a quarter pipe as one curve, not strip by strip; hard edges stay hard (the mesh's vertices repeated there at load, a curve followed from one mesh into the next). `0`: such meshes load and are shaded as before, each triangle by its own facing - for comparing; the level is loaded again |
| `rt_lift_bound` | 6 | How far, in units, a light ray may start over the triangle it leaves where the surface's normals describe a rounder shape than its triangles (the smooth shadow line on curved shapes); what stands nearer a face than this may lose its contact shadow there. 0: no bound. Read at start-up. |
| `rt_smooth_normals_gap` | 6 | With `rt_smooth_normals`: how far, in units, a curve's strips may stand off the round surface they are facets of (a strip's width x its turn / 8, at the curve's median) and still be shaded as one curve; a shape coarser than this - an eight-sided tower, a faceted dome - keeps its flat faces. The level is loaded again |
| `tess_log` | 0 | With `[Graphics] rt_tessellation=1`: a line for every mesh smoothed at load - where it is, its size, the triangles split, its level and how far it moved from the original (`rt_tessellation: mesh at ...`) |
| `thaw_bmx_steer` / `thaw_bmx_wheels` | 0 | A log line each frame for the BMX's steering / its wheels |
| `soft_bounds` | 0 | A play-test aid: an index outside an array is logged once per place (`OUT OF RANGE (soft_bounds: carried on)`, with the calls that led there) and the game carries on with a zeroed element, instead of ending with a report |
| `rt_lights_log` | 0 | With `[Graphics] rt_lights` not 0: a `rt_lights:` line for the lamps each level gives the night lighting |
| `lamp_inventory` | 0 | (The light files' draft tool - ray tracing, a level with relit data from `node tools/game/relit_bake.ts`; nothing of it lights the game) Which 3D objects are lamps, by one rule: each lamp of the level's relit data with its emitting surface (the world triangles the bake confirmed, else the ones it was found from), the objects and materials that surface is on, its measured shape and size, its light node, colour, colour temperature, flux and a confidence; glows with no light and lights with no fixture listed too. Writes `thug2-decomp-lamps\<scene>.json` beside the exe once the level is up (`node tools/game/lamp_inventory.ts` makes the table) and draws every lamp's surface outlined over the frame - in photo mode's picture too: green / yellow / orange a lamp by its confidence, magenta a glow with no light, a red cross a light with no fixture, a cyan line a light away from its surface. Only with this (or `lights_draft`) on does the game read the relit data |
| `lights_draft` | 0 | (The light files' draft tool - ray tracing, a level with relit data from `node tools/game/relit_bake.ts`; nothing of it lights the game) The level's light file drafted from the lamp rules: every lamp of the relit data that shows light as a light of the file - its surfaces by sector, material and texture (with the triangles' centroids where it isn't every triangle of that material), its colour, flux and emitting area, faces, pattern, switch and a note of why it is a lamp; the lights with no surface as `unplaced`, the light cards the rule hides, the level's own sun (its north kept from the draft before). Writes `thug2-decomp-lights-draft\<scene>.json` beside the exe once the level is up (never the live `thug2-decomp-lights\`); `node tools/game/lights_draft.ts` takes drafts into the repo's `data/lights` |
| `viewer_network` | 0 | The model viewer's network port (UDP 10000, for a PC tool that sends it scripts, script files and scenes): 1 opens it while the viewer runs, on 127.0.0.1 only - nothing from another machine reaches it - and what it runs is treated like another player's (the commands a network message may not reach are refused). 0: never opened |

**`[Graphics]`** - from PartyMod, plus ours. The Options screen sets ours from the game (its
Graphics tab: a guided setup - Classic or Enhanced, then a level, then upscaling - and an advanced list: the look, then
each group with its level - Off, Low, Medium, High, Ultra or Custom - and its settings beneath it (Lighting, Shadows,
Reflections, Sky and fog, Surfaces, Scenery, Image; Time and weather, Style, Upscaling and Performance have no levels).
Classic is the original's look at the best its own launcher offered: every effect of ours off (camera effects too), the game's own colours, blur, draw distances and lighting, its high-quality skater shadow (`HQShadows=1`) and its anti-aliasing (`msaa=2`, the original's 2 samples). A group at a
named level (its `level_*` key Off, Low, Medium, High or Ultra) takes that level's values as the game now has them - its
settings' own lines in the ini aren't read (an older build's values never win; the settings report and
`node tools/game/ini_tidy.ts` say which lines a level sets) - and `look=classic` puts every group at Off; only a group
at Custom (or without a `level_*` key) is read from its settings' lines. Changing one of a group's settings makes the
group Custom, written so. Almost every setting changes while the game runs - from the
Options screen or the console (`set`, `get`, `toggle`, `reset`, `settings`, `restarts`): the effects, the
upscaler and its quality, Ray Reconstruction, `msaa`, `anisotropy`, the window's size and mode, the distance scales
at once (the display is made again before the next frame); smooth curves (`rt_tessellation` and its knobs),
`rt_displacement` and building relief by loading the level again and putting the skater back where he stood (offline
only - the level's run starts again); `ray_tracing` at once too, with a short pause (the device is made for ray
tracing wherever it could run, so Classic and Enhanced switch without a restart - from Medium up the switch also loads
the level again, for building relief and smooth curves); the few read only as the game starts - `renderer`, frame
generation and Reflex, the Vulkan device's own, `dpi_aware`, the start-up choices - say why (`restarts` lists
them). Every setting is declared once in the settings model (`src/engine/config/settings_model.cpp`, `docs/design/settings.md`): what each one needs (other settings, the GPU, the 64-bit game, generated data), what turns it on and what works against it. The Options screen greys a setting that isn't in effect and says why ("Needs a ray tracing GPU"), shows the value in use when another setting sets it, and marks conflicts; the log and a screenshot's settings report say the same

| Key | Default | Effect |
|---|---|---|
| `ResolutionX` / `ResolutionY` | 0 | The game's resolution in pixels (in a window: its inside); 0 = the desktop's |
| `dpi_aware` | 1 | On a display scaled above 100%, the window is the resolution's real pixels, sharp; 0 lets Windows scale it up (blurred, as before) |
| `Windowed` / `Borderless` | 0 | Runs in a window / a borderless window |
| `AntiAliasing` | 0 | Multisample anti-aliasing (not under ray tracing - see `msaa`) |
| `HQShadows` | 0 | High-quality shadows |
| `DistanceClipping` / `ClippingDistance` | 0 / 100 | Stops drawing beyond a distance (1-100) |
| `Fog` | 0 | Distance fog |
| `DisableBlur` | 1 | Keeps the motion blur off |
| `OcclusionCulling` | 1 | The original's occlusion culling; 0 draws everything in view |
| `anisotropy` | 0 | 2-16: anisotropic filtering on every sampler |
| `msaa` | 0 | 2 / 4 / 8 samples (the best the device has). Not under ray tracing (`ray_tracing=1`): a ray-traced view is lit pixel by pixel on single-sampled targets, so with `upscaler=off` the upscaler runs instead (`auto`, at `upscale_quality`) - as path-traced games anti-alias. Before, a multisampled ray-traced view fell back to a tier where the skater, peds and cars got no indirect light (black under cover) |
| `renderer` | vulkan | `vulkan` or `d3d9`: `renderer=d3d9` runs the game on Direct3D 9. Without a Vulkan 1.3 device (dynamic rendering, push descriptors) or its loader, Direct3D 9 runs anyway, and the log says why |
| `vulkan_device` | -1 | On Vulkan: the GPU, by Vulkan's numbering (-1: the best, a discrete one first) |
| `vulkan_validation` | 0 | On Vulkan: 1 uses the Khronos validation layer when a 32-bit one can be loaded (its messages in the log) |
| `draw_distance_scale` | 1 | Multiplies the far plane (and a level's DistanceClipping distance) - the only distance anything stops being drawn at: peds, cars, objects, particles and the clutter are drawn wherever they are in view, as far as the far plane (outside net games; in one the original's own distances still hide objects, for fairness with original players) |
| `lod_distance_scale` | 1 | No longer used (round NOCULL): it multiplied the distance objects stopped being drawn at - nothing is culled by distance now |
| `max_fps` | 0 | Frames drawn between the game's 60 Hz ticks: 0 the original (one frame a tick), 60-1000 a cap, `uncapped` as many as fit. The game itself still runs at 60 (the same physics, scripts and replays); each frame shows models, skeletons and the camera blended between the last two ticks, so the picture is up to 1/60 s behind the game. Cuts and teleports aren't blended. Changes at once from the Options screen |
| `frame_generation` | off | On Vulkan (64-bit build): `2x`, `3x` or `4x` frames shown for each drawn one, made between them from their motion - NVIDIA DLSS Frame Generation on an RTX 40 / 50 (3x and 4x on an RTX 50; with Reflex), else AMD FSR 3 frame generation on any GPU (2x). The HUD and menus are kept out of the made frames; under a menu, on loading screens and in the level editor no frames are made. It needs the upscaler's motion: with `upscaler=off` the upscaler runs too (`auto`, at `upscale_quality`). It multiplies `max_fps`'s frames: aim `max_fps` x the multiplier at the display's refresh (60 Hz ticks + 2x for 120 Hz, + 4x for 240 Hz; `max_fps=120` + 2x for 240 Hz); `present_mode=immediate` on a G-SYNC / FreeSync display, or `mailbox` - with `vsync` the display's rate holds the frames back. DLSS-G makes frames only while the game's window has the focus. Adds latency (the drawn frame waits for the made ones before it). `frame_generation_provider=auto` / `dlss` / `fsr` picks one. Read at start-up |
| `frame_generation_provider` | auto | With `frame_generation`: which makes the frames - `auto` (DLSS Frame Generation on an RTX 40 / 50, else AMD FSR 3's), `dlss` (on a GPU without it: FSR's) or `fsr` (2x at most). Read at start-up |
| `reflex` | off | NVIDIA Reflex low latency on its own: `on` or `boost` (also keeps the GPU's clocks up) - the frame starts as late as it can and still be ready in time, cutting the input lag a busy GPU adds. Always on with DLSS frame generation. Read at start-up |
| `present_mode` | vsync | `vsync` (presents wait for the display, the original), `mailbox` (no waiting, no tearing) or `immediate` (no waiting, may tear) where the device offers it. With `vsync` the display's refresh rate caps `max_fps` too. On Vulkan it changes at once; on Direct3D 9 `mailbox` is `immediate` |
| `show_fps` | 0 | 1: a frame-rate counter in the top-right corner - frames drawn a second, the mean frame time, the 1% low and the game's own ticks a second (60 while it keeps up; orange below 57). `[Keybinds] FpsCounter=` (default F3) shows / hides it for the run |
| `look` | enhanced | The Graphics tab's look: `classic` (the original's - every group at Off) or `enhanced`. Written by the Options screen; the settings' values decide (an ini with every group at Off reads Classic whatever this says) |
| `level_lighting` / `level_shadows` / `level_reflections` / `level_sky` / `level_surfaces` / `level_scenery` / `level_image` | custom | Each group's level in the Graphics tab: `off`, `low`, `medium`, `high`, `ultra` or `custom`. Written by the Options screen; the level is read from the group's settings (`thug2-decomp.ini` from before these keys gets its levels worked out), this key only decides between levels that share their values |
| `ray_tracing` | 0 | On Vulkan: 1 turns on ray tracing where the GPU has every extension it needs (the effects below need it). Changes while the game runs (a pause of a moment): the device is made ready for it wherever it could run |
| `rt_shadows` | 0 | On Vulkan with `ray_tracing=1` (a GPU with ray queries, the 64-bit build): 1 adds ray-traced sun shadows - in a view lit per surface the sun's or the moon's visibility at each pixel (round LD2: every ray-traced level is lit that way - no relit data needed) |
| `rt_shadow_strength` | 0.5 | No longer used: one shadow model - every lit pixel takes the sun's visibility from the ray-traced shadow (a relit level's in place of the one its light was written with; the skater and the objects lose their direct light's share) |
| `rt_shadow_softness` | 0 | No longer used (round S): a shadow's soft edge is the light's own disc - the sun 0.53 degrees across, the moon 0.52 - and an overcast's softness comes from the sky's light, not a wider sun |
| `rt_shadow_rays` | 1 | Rays a pixel over the light's disc (1-16): 1 traces its centre (hard edges), more sample the real sun's or moon's penumbra. Changed in round S: the default is 1 (what `rt_shadow_softness=0` traced) |
| `rt_shadow_objects` | 1 | 1: the skater, pedestrians and vehicles cast ray-traced shadows too, and their own blocky shadows are hidden while the sun's are drawn (a level with no sun keeps them); 0: only the level casts, the skater keeps the game's shadow |
| `rt_ao` | 0 | On Vulkan with `ray_tracing=1`: 1 adds ray-traced ambient occlusion where a view isn't lit per surface (cel shading, MSAA) - it shades the light that comes from all around, never the sun's; a view lit per surface takes its indirect light's visibility from ReSTIR GI |
| `rt_ao_strength` | 0.6 | No longer used: occlusion shades only the light that comes from all around (the sky's and the bounce's), never the sun's or a lamp's - fully occluded, that light is gone |
| `rt_ao_radius` | 48 | No longer used: the occlusion reaches as far as the level's light probes don't (128 units); farther things are in the probes' light already |
| `rt_ao_rays` | 4 | Rays a pixel each frame (1-16); the denoiser adds up the frames |
| `rt_ao_denoise` | 1 | 0: each frame's rays as they are (noisy - to see what the denoiser works from) |
| `rt_ao_characters` | 1 | No longer used: the skater and the peds take occlusion by the same rule as everything else |
| `rt_gi` | 0 | The light bounced onto the surfaces, traced per pixel, where a view isn't lit per surface (cel shading, MSAA) - its hits lit by the lighting state's sky and sun; a view lit per surface takes its bounce from ReSTIR GI. On in the Ultra preset |
| `rt_gi_strength` | 1 | No longer used: the bounce light is added whole (and on a level with its light built, the bounce on the skater and the objects is the level's light itself) |
| `rt_gi_rays` | 4 | Bounce rays a pixel each frame (1-8; the denoiser averages them over frames) |
| `rt_gi_distance` | 600 | How far a bounce ray looks (world units) |
| `rt_gi_denoise` | 1 | The bounce light's temporal and spatial filters (off with `ray_reconstruction`) |
| `rt_lights` | auto | On Vulkan with `ray_tracing=1`: `auto` lights each lamp while the daylight where it shines is under its own light - outdoors from dusk to dawn (with `tod` the clock's, without it the level's own time), indoors always; 1 always, 0 never. The lamps are the level's light file's (`thug2-decomp-lights\<scene>.json` beside the exe - drafted per level into the repo's `data/lights`, installed by `tools/game/deploy_build.ps1`): its emitting surfaces glow and light the ground, the walls and the skater around them with ray-traced shadows (ReSTIR DI in a view lit per surface). A level without a light file has no lamps - the log says so |
| `rt_lights_strength` | 1 | How much of the lamps' light is added (0-8; the Options screen offers 0.35 / 0.6 / 1 / 2) |
| `rt_lights_shadowed` | 4 | The brightest lamps at each pixel traced for shadows (1-8); the others' light follows their share |
| `direct_light` | auto | No longer used (round LD2): a view lit per surface takes its lamps' light from ReSTIR DI - the lamps pass's tier is gone |
| `indirect_light` | auto | No longer used (round LD2): a view lit per surface takes its sky and bounce light from ReSTIR GI - the relit store's stored light and its passes are gone |
| `rt_lights_max` | 64 | Lamps a view lights with at most (1-256): the nearest and brightest |
| `rt_lights_emissive` | 1 | x the lamps' brightness - their fixtures' glowing surfaces (0: none) |
| `rt_reflections` | 0 | On Vulkan with `ray_tracing=1`: 1 adds ray-traced reflections - what is really around a surface, mirrored - to water, glass and the surfaces the game draws shiny, and with `rt_pbr=1` to every surface whose material is smooth enough (metal, glazed tiles, polished floors). How much each reflects is its material's: little looking straight at it, more toward grazing angles, blurred as its roughness says |
| `rt_reflection_strength` | 0.5 | No longer used: how much a surface reflects is its material's (its F0 and roughness), by the angle you see it at |
| `rt_reflection_fresnel` | 1 | No longer used: reflections always depend on the angle you see a surface at, as real ones do |
| `rt_glass_roughness` | 0.05 | No longer used: glass is as smooth as real window glass (the material table's) |
| `rt_reflection_surfaces` | 1 | No longer used: with `rt_pbr=1` every surface reflects as its material says; `rt_reflections=0` leaves them their own lighting's estimate |
| `rt_water` | 0 | On Vulkan (no ray tracing needed): 1 turns the levels' water into real water - waves moving with the wind, the sky and the level reflected along them, the bottom seen through shallow water and deep water darkening, foam where it meets the shore, sparkles where the sun catches the waves. Only flat water that faces up (not waterfalls); everything else is drawn as before. All the `rt_water` keys change at once in the Options screen |
| `rt_wind` | auto | The weather's wind, in metres a second 10 m up (auto: the air's - 5 in clear air, 3 when hazy, 1.5 in mist, `rt_fog_air`). The one wind everything moving with the air reads (round W): each body of water's waves (bigger the further the wind has blown over open water and the deeper it is), the grass's and clutter's bend, the falling snow's drift, the rain's slant, the clouds' drift. Where a thing is, the wind is the level's own air transport: worked out from its geometry when it loads (glass, walls and roofs keep air out; fences and gratings let it through), so a room's air is still, a doorway's draught fades inside, a puddle under a roof stays still. No longer needs `rt_water` |
| `rt_water_waves` | 1 | No longer used: the waves follow the wind, each water body's size and depth and its shelter (`rt_wind`) |
| `rt_water_wind` | 1 | No longer used: `rt_wind` |
| `rt_water_wind_heading` | auto | No longer used: the wind blows one way for everything it moves |
| `rt_water_clarity` | 1 | With `rt_water`: how far you can see into the water, times the level's own (0.5 murky, 2 clear) |
| `rt_water_foam` | 1 | With `rt_water`: how much foam there is where the waves break along the shore and on whitecaps (0 none, up to 2; still water has none) |
| `rt_water_tint` | auto | With `rt_water`: the water's colour - auto (its own colour as the game draws it) or r,g,b (0-1 each, e.g. 0.1,0.45,0.45) |
| `rt_water_screen_reflections` | 1 | No longer used: with ray tracing the water reflects what its waves face, traced and denoised with the rest of the light; without, the level's sky |
| `rt_water_geometry` | 1 | With `rt_water`: the water's surface itself rises and falls with the swell (its meshes are split into a fine grid as a level loads - switched on later, it waits for the next level load; calm water stays flat). 0 keeps the flat sheet, the waves only in its shading |
| `rt_glass_reflectance` | 0.2 | No longer used: glass reflects as real glass does (4% face-on, a mirror at grazing angles) |
| `rt_hdr` | 0 | No longer used: on Vulkan the world is always drawn in linear light in floating point - the game's colours turned into light where they are drawn, every effect adding and blending light, nothing clipped - and the camera below (exposure, the tone curve) shows it on the screen once, before the HUD. 0 had clipped the fog's, the sky's and the water's light at white and screened the bounce and the lamps: it changed the lighting, not only the picture. An HDR display's output is to come as a setting of its own |
| `level_looks` | 1 | With `ray_tracing=1`: each level's own look - the time, air, exposure, colours, weather and water its light file (`thug2-decomp-lights\<scene>.json`, `look`) gives it - goes over your own settings while you play it; 0: your settings everywhere. Made in the game with the Look panel: F5 (`[Keybinds] LookPanel=`) while you skate or in photo mode, View > Look in the level editor - every visual setting as a slider, seen as you move it, for this level or for every level |
| `rt_exposure` | 0 | On Vulkan: stops of light (+1 twice as bright, -1 half) |
| `rt_exposure_adapt` | 1 | On Vulkan: the camera's auto exposure, on (1) or off (0). It meters the picture's light as Unreal Engine 5's histogram auto exposure does (changed in round EX - it was a centre-weighted average): a centre-weighted histogram of the luminance, its darkest and brightest tenths left out (a black corner or a few lamp bulbs don't move it), the rest's average put at middle grey (0.18) - EV100 by the reflected-light meter's calibration (ISO 2720, K 12.5) - times an exposure compensation curve by the scene's luminance (the eye's incomplete adaptation as the CIE's colour appearance model CIECAM02 gives it - a scene's brightness falls with its light: a 0.24 cd/m^2 hall's average is shown at 13 % of a day's grey, a moonlit field's at 4.6 %; one curve for every level), within a camera's range: EV100 -0.03 (the exposure that curve gives an 18 % world under the full moon - a place lit less is not brought further up, so it is shown darker) to 21 (f/16, 1/8000 s, ISO 100). Colours are what a sensor records at every light level (no eye model - no rod greying, no blue shift: changed in round L); the white balance is `rt_white_balance`'s (auto since round U0b). It adapts in about half a second (darker) and a second (brighter). 0: a fixed camera at the reference day's exposure (night nearly black). `rt_exposure` stays your exposure compensation on top. Changed in round S: it was a number of stops (0-3, default 2); any number above 0 is now on |
| `rt_local_exposure` | 1 | On Vulkan: local exposure (added in round EX), as Unreal Engine 5 ships it with a new project's settings: the picture's large-scale contrast is brought in toward middle grey (a bilateral grid of its luminance blended with a wide blur, highlight and shadow contrast 0.8, the fine detail kept), so lamp-lit walls keep their detail at night while the dark keeps its shape; sharp edges aren't haloed. 0: off. Not applied while the camera is set by hand (`pt ref`) |
| `rt_white_balance` | 1 | On Vulkan (added in round U0b): the camera's auto white balance. It balances to the colour of the light falling on what you see - the light the lighting itself puts on the visible surfaces (the sun's, the lamps', the sky's and the bounce's), not the picture's average, so a green sign's light stays green - put on the black-body (Planckian) locus within a camera's range, 2 700 - 10 000 K (a low-pressure sodium street stays orange), and adapts over about two seconds like a camera's AWB; the correction is CIE CAT16 to the display's D65 white, in linear light before the tone curve. 0: a fixed daylight (D65) white balance, as before (moonlight slightly warm, lamps as a daylight-balanced camera records them). Not applied while the camera is set by hand (`pt ref`) or with `rt_exposure_adapt=0`; a view the ray-traced lighting doesn't light (the original look) keeps daylight white |
| `rt_tonemap` | 2 | On Vulkan: the tone curve. 2 (the default since round EX; was 0) ACES - its reference rendering and sRGB output transforms (Hill's fit), the curve Unreal Engine 5 and Unity HDRP use: middle grey shown at about 36% of white, highlights rolled off over six stops above it; 0 keeps the game's colours and rolls off only the brightest toward `rt_white_point`; 1 a quick ACES fit (Narkowicz's) scaled so `rt_white_point` is white |
| `rt_white_point` | 1.25 | On Vulkan, with `rt_tonemap` 0 or 1: the brightness shown as pure white (1-8); 1 clips at white as the game does. ACES (2) has its own white |
| `rt_saturation` / `rt_contrast` | 1 | On Vulkan: colour (0 grey, above 1 stronger) and contrast (a power about mid-grey; above 1 more) |
| `rt_grade_lut` | (none) | On Vulkan: a colour-grading table (a `.cube` 3D LUT) in the game folder, or a full path, applied last |
| `rt_sun_source` | level | No longer used (round S): the sun is the level's own (the one its lighting was made with), or with `tod` the clock's. The game's sky sun and the per-level opt-outs are gone; the console's `rt sun source` still sets a fixed direction for a run |
| `tod` | level | The time of day (any renderer; round S: all of its light physical - the full moon about 0.25 lux, a moonless night 0.002, clouds dimming the sun by their own optical depth, lamps switched on by photocells below 50 lux): `level` - each level at its own time: nothing changed without ray tracing; with it the level is lit physically at its own time of day like any other (its light file's sun, else the sun the game shows, else a default day's 45 degrees up - with traced shadows for the level, the skater and the props alike; a file's `"outside": "none"` means no sun, moon or sky); `dawn`, `morning`, `noon`, `afternoon`, `dusk`, `night` or a clock time `HH:MM` - the sun (and the moon, its phase from `tod_moon`) moves along a real path over the level, its own lighting being one time of that day; the game's own day and night (its four time-of-day states: the light colours, fog, the skater's light, night lamps and headlights) blended to the hour; on Vulkan with the effects one light lights everything: the sky (`rt_sky`), its stars and moon, the level (every ray-traced level is lit physically - its light file's lamps and the sun, moon and sky) and by the same light where they stand the props, doors, hydrants, the skater, peds and cars and the particles, the clouds, the reflections, the shadows, the lamps (`rt_lights` - off by day, on at night: on its own with `auto`, the default) and the exposure (the camera's meter, `rt_exposure_adapt`, exposes the night as any view). A level loaded at night shows its loading picture until its night is ready. A career level that runs its own time of day keeps it. Each level's compass - where its north lies, so where the sun rises and sets over it - follows its own sun (its light file's) unless its light file gives a `north` (College's turned so the morning sun rises behind the clock tower seen from the plaza: `tod=06:10`) |
| `tod_cycle` | off | `on`: the clock runs - sunrise, day, sunset, night (paused with the game) |
| `tod_cycle_minutes` | 24 | With `tod_cycle=on`: minutes of game time for a whole day (1-1440) - paused with the game, slowed with slow motion. Online the time of day lights the level only: the level's own day and night objects stay as every player has them |
| `tod_moon` | full | With a time of day: the moon's phase when the clock starts - `new`, `first` (quarter), `full`, `last` (quarter) or its age in days (0-29.5); a running clock ages it a day each game day. The moon's light is the sun's reflected at that phase (a quarter moon about a tenth of the full moon's light; a new moon's night is lit by the night sky alone) |
| `tod_levels` | (none) | A time for some levels of their own: `<level>:<tod>` separated by commas, the level as its scene is named (`NO:night,AU:dusk`) |
| `rt_shadow_match_bake` | 1 | No longer used (one shadow model: the bake's own shadows are taken out of a relit level's colours) |
| `rt_shadow_covered` | 0 | No longer used (one shadow model) |
| `rt_shadow_sky_rays` | 5 | No longer used (one shadow model) |
| `rt_fog` | 0 | On Vulkan with `ray_tracing=1`: 1 makes the air hold light - the level's fog becomes a real mist (as thick as its distances say: it is gone at the fog's end; lit by the sun or moon, the sky and every lamp - halos round street lights where the fog is thick) and the light streams through it in shafts: the sun past buildings, through trees and through gaps in the clouds (`rt_clouds`), the moon at night, street lights in cones and pools under them (`rt_lights`). It follows the time of day (`tod`). Levels without fog get a haze for it: `rt_fog_haze`. Replaces the old screen-space `rt_shafts` |
| `rt_fog_air` | clear | The weather - how clear the air is, as a visibility: `clear` (40 km - a clear day's haze), `hazy` (10 km - a hazy summer day), `misty` (2 km at the ground - a mist in a layer about 100 m deep under the clear day's haze). One air everywhere: the sky (`rt_sky` - a hazier sky is whiter, its sun dimmer and redder near the horizon) and the level's air (`rt_fog`, `rt_fog_haze` with `rt_sky_model`: distant buildings fade toward the sky, sunbeams where something shades the low sun) are made of the same haze, its light the sun's scattered by the same physics. Rain and falling snow add to it. Needs `rt_fog`, `rt_sky` or `rt_sky_model`. Options "Air" (Clear / Hazy / Misty). An older ini's `cinematic` is `hazy` |
| `rt_fog_god_rays` | 1 | God rays: looking toward the sun (or the moon), the shadows in the light the air scatters near it - past trees, towers and roofs - are found at the screen's resolution, so branches and gaps between buildings break it into fine streaks; the light itself is the air's own (nothing is added: unshadowed it is the same light the air's march gives). 0 off, 1 on (an older ini's 2 is on). Needs `rt_fog` and relit lighting. Options "God rays" |
| `rt_fog_strength` | 1 | No longer used: the air's light is physical (the weather - `rt_fog_air` - decides how much there is) |
| `rt_fog_quality` | 1 | The air is held in a grid of cells that follows the view (froxel volumetric fog, as Frostbite and Unreal Engine draw it): 0 low (cells 16 pixels across, 48 deep, 1 light sample a cell a frame, 2 lights tried a sample, a 512-texel shadow map of the air round you), 1 medium (16, 64, 2, 4, 1024 - about 160 x 90 x 64 cells at 2560 x 1440), 2 high (12, 64, 2, 8, 1536): finer shafts and shadows in the air, steadier light from lamps and glowing signs. Each cell's light is averaged over its last 32 frames. Every lamp and glowing surface of the level lights the air - the same lights the rest of the picture is lit by |
| `rt_fog_mode` | 0 | 0: the volumetric fog replaces the level's own; 1: the level's fog kept as it was, only the sunlit shafts added over it |
| `rt_fog_density` | 1 | How thick the fog is against the level's own (0-8; 1 the same) |
| `rt_fog_height` | 0 | World units over which the fog thins going up from the camera's height (0: even everywhere; e.g. 800 for ground fog) |
| `rt_fog_anisotropy` | 0.75 | No longer used: the air's phase is its haze's (`rt_fog_air`) |
| `rt_fog_steps` | 0 | The fog grid's depth in cells (16-128, rounded up to a multiple of 8): fewer is faster, more gives finer shafts along the view; 0 takes `rt_fog_quality`'s |
| `rt_fog_haze` | 1 | With `rt_fog` (its pass draws it), in a level with no fog (most of them, unless `DistanceClipping=1` and `Fog=1`): 1 adds the air that only shows where light shines through it - the weather's air (`rt_fog_air`): shafts, a glow toward the sun, faint halos round lamps in a mist; 0 leaves such levels alone. With `rt_sky_model=1` it is the atmosphere's own air: the weather's haze (`rt_fog_air`) and the air itself, thinning with height as the sky's does - distant buildings fade toward the sky's colour, the light the low sun scatters toward you as bright as real haze makes it, beams only where something shades it. Under the time of day (`tod`) a relit level's air is this weather's air alone, whatever this says - the time of day's own fog is left out |
| `rt_fog_haze_density` | 0.3 | No longer used: the haze is the weather's (`rt_fog_air`) |
| `rt_fog_haze_height` | 600 | No longer used: the haze's height is the weather's (`rt_fog_air`) |
| `rt_sun` | 0 | On Vulkan: 1 draws the sun itself - the real sun, 0.53 degrees across, as bright as the air lets it through (white and blinding by day, dim and red low over hazy air) - instead of the game's sun sprite and lens flare (both hidden); with `rt_sky` it is in the sky, behind the clouds. The glow round it is the sky's own haze, the glare on the lens `rt_bloom`. A level with no sun at all keeps the game's |
| `rt_sun_size` | 1 | No longer used: the sun is its real size |
| `rt_sun_colour` | auto | No longer used: the sun's colour is the air's (warm when low, white when high) |
| `rt_shafts` | 0 | No longer used: the light shafts are `rt_fog`'s now - volumetric, for the sun, the moon and street lights, `rt_fog_air` how they look (an older ini's `rt_shafts` line does nothing) |
| `rt_shaft_strength` | 0.8 | No longer used: `rt_fog_strength` |
| `rt_bloom` | 0 | On Vulkan (no ray tracing needed): 1 lets bright light glare into what is round it - the sun, lit sky, bright windows - as much as an eye's (a camera's) own scattering does: a few percent of all the light, spread wider the further it goes. It only moves light, never adds it; left alone when a level turns on the game's own bloom |
| `rt_bloom_strength` | 0.05 | No longer used: the glare is the eye's (`rt_bloom`) |
| `rt_motion_blur` | 0 | On Vulkan (no ray tracing needed): 1 streaks whatever moves across the screen - the world past a fast camera, a spinning skater - as a film camera would. Nothing is blurred across a cut (a respawn, a teleport, a camera jump), under a menu or while a level's own screen blur (`DisableBlur=0`) is on. With `max_fps` above 60 each frame blurs over its own, shorter time - a faster camera |
| `rt_motion_blur_strength` | 0.5 | The shutter: the share of each frame's time it is open (0-1; 0.5 is a film camera's 180 degrees) |
| `rt_dof` | 0 | On Vulkan (no ray tracing needed): 1 draws the view through a real camera lens focused on the skater - a lens on a 35 mm full-frame camera with the game's field of view (the skater camera's is a ~19 mm wide angle) - so what is far behind, and anything close in front of the camera, goes as soft as it would in a photo. Rain and snow are focused by the same lens. Off in menus, the level editor, and wherever the camera isn't following a skater |
| `rt_dof_strength` | 1.4 | The lens's f-number (0.7-32): lower is a wider aperture, softer away from the focus. The skater camera's wide angle keeps even a wide-open lens's blur modest, as a real one would. The Options screen's steps: Low f/2.8 (barely there), Medium f/1.4 (a soft distance), High f/1, Max f/0.7. An older ini's 0.2 / 0.4 read as Low / Medium (its 0.7 and 1 are f-numbers now: Max and High) |
| `rt_grade` | off | On Vulkan (no ray tracing needed): a colour grade over the finished picture (after the art style, before the HUD) - `neutral` (no colour change: the vignette and grain only), `warm`, `cool`, `filmic`, `bleach` (bleach bypass), `skate_video` (a 2000s skate video: punchy colour, deep blacks), or `level` (each level's look from `rt_grade_levels`) |
| `rt_grade_strength` | 1 | With `rt_grade`: how much of the look is laid over the picture (0-1) |
| `rt_grade_vignette` | 0 | With `rt_grade`: how dark the picture's corners get (0-1). An art style with its own (noir, thermal) keeps that one |
| `rt_grade_grain` | 0 | With `rt_grade`: film grain, strongest in the mid-tones (0-1). An art style with its own grain (noir, thermal, comic, sketch) keeps that one |
| `rt_grade_levels` | (none) | With `rt_grade=level`: each level's look, as `scene:look` pairs - e.g. `BO:warm,BA:filmic,SC:skate_video`; a level it doesn't list is `neutral` |
| `rt_sky_model` | 0 | On Vulkan with `ray_tracing=1`: 1 gives the level's sun the colour a real sky would (warm low, white high) and turns `rt_fog_haze` into the atmosphere's own air; the bounced light and the fog's sunlight take the sun's colour |
| `rt_lens_dirt` | 0 | With `rt_bloom` or `rt_sun`: 1 shows faint dirt on the lens where bright light blooms |
| `rt_sky` | 0 | On Vulkan (no ray tracing needed): 1 replaces the level's painted sky dome with a real sky - the light of the air scattered once and many times, bright round the sun, pale at the horizon - driven by the time of day (the sun's height and its reddened light; at night the moon's sky), the same atmosphere in every level; how cloudy it is is the weather's (`rt_cloud_coverage`), never the painted dome's. The haze of `rt_fog_haze` fades distant buildings into this sky |
| `rt_sky_match` | 0.8 | No longer used: with `rt_sky` the sky and the clouds are the atmosphere's at every time of day, never tinted toward the level's painted sky (the original sky is `rt_sky=0`) |
| `rt_clouds` | 0 | With `rt_sky`: 1 adds volumetric clouds, lit by the sun (bright edges toward it), drifting slowly with the game clock; the level's painted cloud cards are left out then |
| `rt_cloud_coverage` | auto | How much of the sky is cloud: `auto` - the weather's typical cover for the air (`rt_fog_air`: clear 1/8 of the sky, hazy 2/8, misty 6/8 - the observers' oktas; before, it was read from the level's painted dome); or 0-1 - about that share of the sky (0 clear, 0.5 half, 1 overcast). Snow and rain raise it to their own deck. Round S: the clouds light the level - the sun's light kept by their optical depth, the rest scattered down as the deck's grey light (with a time of day) |
| `rt_cloud_speed` | 1 | No longer used (round W): the clouds drift with the wind (`rt_wind`) - the weather's wind at the top of the boundary layer, turned by the Ekman spiral |
| `rt_cloud_quality` | 1 | 0 quarter resolution (fastest), 1 half, 2 full |
| `rt_cloud_shadows` | 0 | With `rt_clouds`: 1 lets the clouds' shadows drift over the level - and over the air: with `rt_fog`, light columns through the gaps in the clouds and shadow shafts under them (without it neither the ground nor the air is shaded by the clouds); faint by moonlight |
| `rt_tessellation` | 0 | Any renderer: 1 rounds off the levels' and objects' faceted curves - quarter pipes, rails, pipes, car bodies, round props - when a level loads (more triangles that follow the curve; flat walls, hard edges, see-through and cut-out surfaces, skaters and peds stay as they are). The skater still rides the original surfaces: the drawn ones stay within `rt_tess_max_deviation` of them. Takes effect from the next level loaded |
| `rt_tess_level` | 3 | The most pieces a curved edge is cut into (2-8; each mesh gets as many as its curves need, up to this) |
| `rt_tess_max_deviation` | 2 | How far (world units, an inch each) a smoothed surface may move from the original one - the largest gap between the wheels and what is drawn |
| `rt_displacement` | 0 | With `rt_tessellation`: how far (world units) a surface's height map raises and lowers it, inside `rt_tess_max_deviation`; thin meshes (rails) never move. Needs height maps - none are there yet (`rt_tess_test_heights=1` shows a test pattern of ridges) |
| `rt_tess_smooth` | 0 | With `rt_tessellation`: 1 tells the edges meant to be round from those meant to be sharp with more than their angle - rails, pipes and poles of 5-7 sides get round cross-sections, a mesh's own normals smooth its shared edges up to 85 degrees and keep its split ones (bevels, chamfers) crisp, a box's corners stay sharp - and cuts curves finely enough that their outlines read round. The collision is unchanged; the drawn surfaces stay within `rt_tess_max_deviation` of the original. Takes effect from the next level loaded |
| `rt_tess_smooth_strength` | 1 | With `rt_tess_smooth`: how far toward the round the facets are pulled (0.5 - 1) |
| `rt_tess_test_heights` | 0 | With `rt_displacement`: 1 gives every surface a test height map (ridges) - to see the displacement work until real height maps are there |
| `building_relief` | 1 | On Vulkan: the building fronts' windows, frames, sills and floor bands - painted flat on the walls - are built as real geometry when a level loads (windows set into the wall, sills and ledges standing out; they cast shadows and catch ray-traced occlusion). The collision is unchanged. Needs the facade files made from your textures first: `node tools/pbr_maps/building_relief.ts make --game <folder>` (`remove` takes them away); without them, or at 0, the walls are as before. Takes effect from the next level loaded |
| `building_relief_strength` | 1 | With `building_relief`: how deep the windows go and how far the sills and bands stand out (0.5 - 1.5; capped at 12 units in, 4 out) |
| `rt_relit` | 0 | No longer used (round LD2): every ray-traced level is lit physically - its light file's lamps (`thug2-decomp-lights\`) and the sun, moon and sky of the time of day; nothing of the original's baked lighting lights it. `relit_bake.ts` remains the light files' draft tool (`thug2-decomp.exe -relit-bake <level>` - its relit data read only by `[debug] lights_draft` / `lamp_inventory`) |
| `rt_relit_sky_rays` / `rt_relit_sun_rays` | 24 / 4 | No longer used (round LD2): nothing is traced again per vertex as the light moves |
| `rt_cel` | 0 | No longer a switch: cel shading is `rt_style=cel` (an older ini's `rt_cel` line does nothing; the `rt_cel_*` knobs below still tune it). Cel shading, on Vulkan, draws the game light in a few flat bands with crisp edges, shadows in a cool tint, a rim of light round skaters and peds, ink outlines (thick round characters and objects, thin over the level), flatter textures and a banded sky (with `rt_sky`). The level's baked light is banded (round LD2: the relit decomposition it banded is gone); with `ray_tracing=1` the characters' and objects' bands take hard ray-traced shadows. Any other `rt_style` turns it off. All the `rt_cel` keys change at once |
| `rt_cel_bands` | 3 | With `rt_style=cel`: how many steps of sunlight (2-4, the shadow among them) |
| `rt_cel_shadow_colour` | 0.62,0.66,0.86 | With `rt_style=cel`: the shadows' tint, `r,g,b` (0-1 or 0-255) or `#rrggbb` |
| `rt_cel_rim` | 0.5 | With `rt_style=cel`: how bright the rim light round skaters and objects is (0: none) |
| `rt_cel_outline_width` | 1 | With `rt_style=cel`: how thick the ink outlines are (0: none) |
| `rt_cel_flatten` | 0.5 | With `rt_style=cel`: how far texture detail is flattened into colour (0-1) |
| `upscaler` | off | On Vulkan (64-bit build): `dlss` (NVIDIA RTX), `fsr` (AMD FSR - any GPU) or `auto` (DLSS on NVIDIA, else FSR) draws the world at a lower resolution and rebuilds it at the window's - faster, smoother edges; the HUD and menus stay sharp. Multisampling (`msaa`, `AntiAliasing`) is off while it is on. `off` changes nothing |
| `upscale_quality` | quality | With `upscaler`: how much is drawn - `quality` (67%), `balanced` (58%), `performance` (50%), `ultra` (33%). Full size is `dlaa` |
| `dlaa` | 0 | With `upscaler`: 1 draws everything at full size, the upscaler only anti-aliasing (over `upscale_quality`). Up to half Quality's frame rate for a picture hard to tell from it: for fast GPUs at low resolutions. `upscale_quality=dlaa` without it is read as `quality` |
| `ray_reconstruction` | 0 | With ray tracing and DLSS upscaling (`upscaler=dlss`, or `auto`, on an RTX GPU): 1 lets DLSS Ray Reconstruction clean up the ray-traced effects' noise (`rt_ao`, `rt_gi`) instead of their own filters |
| `denoiser` | auto | With ray tracing: what cleans up the ray-traced lighting's grain - `auto` (DLSS Ray Reconstruction where it denoises the view - the lighting goes to it directly, the built-in denoiser doesn't run in front of it; the built-in denoiser everywhere else: upscaler off, FSR, DLSS without Ray Reconstruction, Ray Reconstruction unavailable or failed, split-screen and split views), `rr` (Ray Reconstruction only - without it the lighting stays grainy), `ours` (the built-in denoiser always; with DLSS, Ray Reconstruction isn't used). Changes while playing |
| `upscale_sharpness` | 0 | With `upscaler=fsr`: 0-1 sharpening after the upscale |
| `fsr_version` | 0 | With `upscaler=fsr`: 0 the newest FSR the GPU runs (FSR 4 on the GPUs that have it), 3 FSR 3.1 |
| `rt_pbr` | 0 | On Vulkan (no ray tracing needed; best with it): 1 lights surfaces per pixel - the textures' bumps and cracks catch the sun, shiny ones get highlights, and skaters and objects are lit per pixel. Needs the surface maps made from your textures first: `node tools/pbr_maps/pbr_maps.ts make --game <folder>` (or `unpack_game.ts --pbr-maps classical`); `remove` takes them away |
| `rt_pbr_specular` | 1 | No longer used: how much a surface reflects is its material's (its F0 and roughness - the material table), lit by one light model |
| `rt_pbr_normal_strength` | 1 | No longer used: the surface maps' bumps are drawn as the maps hold them |
| `rt_relief` | 0 | With `rt_pbr`: 1 gives brick, cobbles, stone, gravel, tiles and wood planks real depth up close (parallax occlusion mapping: the texture shifts with the view as if carved, and the sun casts little shadows in the gaps). Smooth asphalt, concrete, metal, glass and water stay flat; it fades out with distance and at grazing angles. Only the surface's look changes - edges and silhouettes stay flat |
| `rt_relief_strength` | 1 | No longer used: the relief is as deep as its material's (a brick wall's raked joints, a sett's, a plank's gap) |
| `rt_pbr_objects` | 1 | 0: only surfaces with a map are lit per pixel (skaters and objects keep the game's own lighting) |
| `rt_detail` | 0 | With `rt_pbr`: 1 gives each surface its real material - a high-resolution detail layer (grain, bumps, roughness) up close that fades out with distance, and the roughness, reflectance and metal tint of asphalt, concrete, brick, stone, metal, wood, dirt, grass, tiles, plaster and gravel. Needs the material library: `node tools/detail_materials/detail_materials.ts fetch` (CC0 scans from Poly Haven, ~130 MB) then `pack --game <folder>` (writes `thug2-decomp-materials.t2dm`; `remove` takes it away). Without it, surfaces still get their kind's material from the surface maps' classes |
| `rt_detail_strength` | 1 | No longer used: the detail layer is drawn whole where its texels are large enough to show |
| `rt_delight` | 0 | No longer used: retired (the offline relit data replaces it) |
| `rt_delight_strength` | 0.5 | No longer used (`rt_delight`) |
| `rt_characters` | 1 | With `rt_pbr`: gives the skaters, the CAS parts and the peds surface maps of their own and shades them as skin, cloth and hair - skin takes the light softly round its edges with a warm red where it turns into shade (and glows faintly at the edges when lit from behind), cloth and denim get a soft sheen at grazing angles, hair a streak of highlight along its strands; leather, rubber and metal get their own gloss. Needs the characters' maps: `node tools/pbr_maps/pbr_maps.ts make --game <folder> --models` (or `--models-only`; `unpack_game.ts --pbr-maps` makes them too). Without the maps nothing changes; 0: the characters as before, whatever maps there are |
| `rt_characters_skin` | 1 | No longer used: skin is shaded as skin (its light spreading under the surface by how far light travels in skin) |
| `rt_characters_cloth` | 1 | No longer used: cloth's sheen is its material's |
| `rt_characters_hair` | 1 | No longer used: hair is shaded as hair fibres (their reflections along the strands) |
| `rt_style` | off | On Vulkan (no ray tracing or HDR needed): an art style for the world - `toon` (flat paint, a few soft-edged shades, dark ink lines round objects and along their edges), `cel` (cel shading - see `rt_cel_*`: the light itself in flat bands as the world is drawn, not a filter), `comic` (an early-2000s skate-zine comic: bold black ink, halftone dots in the shadows, flat bright colour), `sketch` (pencil on paper: cross-hatching that thickens in the dark, graphite outlines), `noir` (high-contrast black and white - or two colours of your own - with film grain and a vignette), `thermal` (a heat camera: skaters, peds, cars and rails glow, the sky is cold), `vhs` (a 90s camcorder skate video), `retro` (a 32-bit console), `watercolour` (a wash painting on paper), `fisheye` (Fish Eye: the game filmed through a 90s fisheye adapter - the camera's view widened and bent round the edges, the skater in the middle at the same size, dark lens corners, colour fringes and softness toward the edges; works with motion blur, depth of field and `rt_grade` - try `skate_video`) and `fisheye_vhs` (Fish Eye + VHS: that lens with the `vhs` tape over it - every `rt_style_vhs_*` knob but `rt_style_vhs_fisheye`, the real lens replacing the tape's own bend; REC stays straight) - their knobs `rt_style_vhs_*`, `rt_style_retro_*`, `rt_style_watercolour_*`, `rt_fisheye_*`. An older ini's `rt_fisheye` line does nothing (logged). The old 0 / 1 still read as off / toon. The HUD and menus are left as they are. All the `rt_style` and `rt_cel` keys change at once in the Options screen's Style tab, each style's knobs listed while it is picked |
| `rt_style_strength` | 1 | With `rt_style`: how much of the look is laid over the game's picture (0-1; `fisheye_vhs`: the tape's, not the lens) |
| `rt_fisheye_strength` | 0.75 | With `rt_style` fisheye, fisheye_vhs: how strong the lens is - the bend and how much wider the camera sees together (0-1: 0.5 equidistant, 0.75 equisolid, 1 the strongest). Menus, the HUD, the level editor and split screen are left as they are |
| `rt_fisheye_vignette` | 0.5 | With `rt_style` fisheye, fisheye_vhs: how dark the adapter's corners get (0-1) |
| `rt_fisheye_circle` | 0.5 | With `rt_style` fisheye, fisheye_vhs: the lens' frame (0.5, the default: rounded black corners, the 90s adapter look): 0 fills the screen, 1 a round porthole touching the top and bottom, in between rounded corners |
| `rt_style_smooth` | 4 | With `rt_style` toon, comic, sketch: how far the paint smooths texture detail away (pixels of a 720-line picture, scaled with the window; 0 keeps the textures) |
| `rt_style_bands` | 5 | With `rt_style` toon, comic: how many shades of light and dark each colour gets (0: smooth shading) |
| `rt_style_outlines` | 1 | With `rt_style` toon, comic, sketch: how dark the ink lines are (0: none). They thin out into the distance; the sky has none |
| `rt_style_outline_width` | 1 | With `rt_style` toon, comic, sketch: how thick the ink lines are (pixels of a 720-line picture, scaled with the window; comic's are twice as bold, sketch's half) |
| `rt_style_saturation` | 1.15 | With `rt_style` toon, comic: how strong the colours are (1 as they are) |
| `rt_style_comic_halftone` | 5 | With `rt_style=comic`: how far apart the halftone dots are (pixels of a 720-line picture; 0: no dots) |
| `rt_style_sketch_hatch` | 5 | With `rt_style=sketch`: how far apart the pencil strokes are (pixels of a 720-line picture, 2-16) |
| `rt_style_sketch_wash` | 0.35 | With `rt_style=sketch`: how much of the world's colour shows under the pencil (0: grey pencil only, 1: full wash) |
| `rt_style_paper` | 0.5 | With `rt_style` comic, sketch: how warm and aged the paper is (0: white) |
| `rt_style_grain` | 0.5 | With `rt_style` noir: the film grain; thermal: the sensor noise; comic, sketch: the paper's fibre (0: none, 1: heavy) |
| `rt_style_vignette` | 0.5 | With `rt_style` noir, thermal: how dark the corners get (0: none) |
| `rt_style_noir_contrast` | 1.8 | With `rt_style=noir`: how hard the contrast is (0.5-4; the blacks crush as it rises) |
| `rt_style_noir_dark` | 0,0,0 | With `rt_style=noir`: the shadows' colour (r,g,b 0-1; teal 0.04,0.16,0.2 with an orange light makes the orange / teal look) |
| `rt_style_noir_light` | 0.95,0.92,0.84 | With `rt_style=noir`: the lights' colour (r,g,b 0-1; warm paper; orange 1,0.62,0.3) |
| `rt_style_thermal_focus` | 0.6 | With `rt_style=thermal`: how much hotter things standing in front of what's behind them glow - skaters, peds, cars, rails (0: brightness and nearness only) |
| `rt_style_vhs_fisheye` | 0.35 | With `rt_style=vhs` (a 90s camcorder skate video): how much the tape's own fisheye bends the picture and darkens its corners (0-1; 0: a flat lens). Not with `fisheye_vhs`: the real lens replaces it |
| `rt_style_vhs_bleed` | 1 | With `rt_style` vhs, fisheye_vhs: how far colour smears and fringes to the right of edges (0-2) |
| `rt_style_vhs_wobble` | 1 | With `rt_style` vhs, fisheye_vhs: the tape's line jitter, slow bend and the tracking band that rolls down now and then (0-2) |
| `rt_style_vhs_noise` | 1 | With `rt_style` vhs, fisheye_vhs: the tape's grain (0-2) |
| `rt_style_vhs_scanlines` | 0.5 | With `rt_style` vhs, fisheye_vhs: dark lines between the tape's 480 lines (0-1; they fade out in small windows) |
| `rt_style_vhs_saturation` | 0.7 | With `rt_style` vhs, fisheye_vhs: how strong the tape's colours are (0-2) |
| `rt_style_vhs_overlay` | 1 | With `rt_style` vhs, fisheye_vhs: the camcorder's display - a blinking REC and a tape counter running with the game's clock (0: none). The game's own HUD is never filtered |
| `rt_style_retro_lines` | 240 | With `rt_style=retro` (a 32-bit console's look): the low-resolution picture's rows (60-720; square pixels) |
| `rt_style_retro_bits` | 5 | With `rt_style=retro`: bits a colour channel (2-8; 5 is 15-bit colour) |
| `rt_style_retro_dither` | 1 | With `rt_style=retro`: the ordered dither between the few colours (0-1) |
| `rt_style_retro_snap` | 1 | With `rt_style=retro`: how far the world's vertices jump to the low-resolution grid - the wobbling polygons (0-1) |
| `rt_style_retro_affine` | 1 | With `rt_style=retro`: how much textures and shading warp across polygons as they did without perspective correction (0-1) |
| `rt_style_watercolour_bleed` | 1 | With `rt_style=watercolour` (a wash painting on paper): how far the paint runs within each colour region (0-2) |
| `rt_style_watercolour_flow` | 1 | With `rt_style=watercolour`: how far the paint strays from the shapes, as if painted by hand (0-2) |
| `rt_style_watercolour_granulation` | 1 | With `rt_style=watercolour`: the pigment settling in the paper's grain (0-2) |
| `rt_style_watercolour_edges` | 1 | With `rt_style=watercolour`: the dark rims where colour regions meet (0-2) |
| `rt_style_watercolour_paper` | 0.6 | With `rt_style=watercolour`: bright parts washed out to the paper's colour (0-1) |
| `rt_style_watercolour_outlines` | 0.35 | With `rt_style=watercolour`: a light pencil line along the paint's edges (0-1) |
| `grass` | 0 | On Vulkan (no ray tracing needed): 1 grows real blades of grass where a level's ground is grass (its collision's grass terrain - Boston's common, Skatopia, the parks). They take the colour and light of the lawn under them, sway in the wind, part round the skater and peds, grow fewer and wider with the distance (the lawn covered as far as it is seen) and never grow through ramps, rails, paths or anything standing on the lawn. Only the picture: the lawn rides as before. All the `grass` keys change at once in the Options screen |
| `grass_density` | 1 | With `grass`: how many blades (1: about 240 a square metre; 0.25-4) |
| `grass_height` | 1 | With `grass`: how tall the blades are (1: about 3-9 inches; 0.25-3) |
| `grass_distance` | 50 | No longer used (round CULL2): grass is drawn as far as it is seen (blades under half a pixel left out), fewer and wider with the distance |
| `snow` | 0 | On Vulkan (no ray tracing needed): 1 covers every outdoor level in fresh snow - on the ground, roofs, ledges, benches, stairs and car tops that are open to the sky, thinning up ramps and banks to a light coat on a quarter pipe's face, none on walls, under roofs, bridges and trees, or on water (with ray tracing each surface's own view of the sky decides; without it the level's collision seen from above); lit like the rest of the level, by day and at night, under a grey winter sky when the time of day lights the level. The skater's board cuts a trail through it with snow banked up at its sides, feet leave footprints, cars leave tyre tracks; carves and landings kick up spray. The trails stay for the whole session and slowly fill in while it snows. Only the picture: you ride on the level as before. Out of effect in indoor levels. All the `snow` keys change at once in the Options screen |
| `snow_depth` | 8 | With `snow`: how deep the snow is, in inches (1-24): the trails' depth. (The default was 4 before the snow's second round) |
| `snow_trail_quality` | 2 | With `snow`: the trails' detail and how far round you they are drawn (1: 3-inch texels, about 29 m across; 2: 2-inch, 33 m; 3: 1.5-inch, 39 m) |
| `snowfall` | 1 | With `snow`: snow falls (never under roofs) - flakes in the world, big and soft close by, tiny far off, carried by the wind, lit by the sun or the moon and the lamps (dark in shade, glinting toward the light), fading into a snowy haze in the distance; the trails fill in while it does (a full trail in about three minutes) |
| `rain` | 0 | On Vulkan: rain over every outdoor level, as a rate in millimetres of water an hour (Options: Light 1, Moderate 4, Heavy 12, Downpour 40; any rate up to 150) - everything else follows from it as physics says: the drops' sizes (Marshall-Palmer) and how fast each falls, slanted by the wind (`rt_wind`), how much they veil the distance (the volumetric fog's air: about 4.5 km of visibility at 4 mm/h), the sky overcast. Drops fall in the world around you - streaks of their own motion, lit by what is behind them, the sun or moon and the lamps (bright under a street lamp at night) - and splash where they land; none under roofs, overhangs or indoors, and a rain shadow behind walls in the wind (with ray tracing; without it the rain reaches everywhere). The ground gets wet over minutes: porous surfaces darken, films and puddles form on level ground (and reflect, with `rt_reflections`), rings spread on the puddles; it dries in about three hours after the rain stops. Entering a level while it rains, the ground is already wet. Only the picture: the game plays as before. Out of effect in indoor levels. (The clouds don't yet dim the sunlight on the level: the sun's light under an overcast is a later round) |
| `paint_trails` | 0 | On Vulkan (no ray tracing needed): 1 turns free skate (one or two players, and the online lobby's free skate) into a paint session - every skater's board leaves a line of paint in its colour wherever it rides: the ground, ramps, a stripe along each rail you grind, the walls you wallride. Just riding, the line is as wide as the board; once a combo is going it widens and splatters as the combo grows, so the paint shows your combo as you build it. The paint stays for the whole session, bails included, and is lit like the level. No score: only the picture. The script command `PaintTrailsClear` wipes it. Online, other players' lines stay slim (their combos aren't sent between players) and splash where they land one. All the `paint_trail` keys change at once in the Options screen |
| `paint_trail_scale` | 1 | With `paint_trails`: the lines' width and how far the splatter flies (0.5-2) |
| `paint_trail_colour` | (empty) | With `paint_trails`: your paint's colour - `pink`, `cyan`, `lime`, `orange`, `yellow`, `violet`, `red`, `white` or `#RRGGBB`; empty: by player (player 1 pink, 2 cyan, 3 lime, 4 orange...). Other players' lines keep their player's colour |
| `rt_decals` | 0 | On Vulkan (no ray tracing needed): 1 lays street wear over the levels - cracks, stains, oil spots and tyre marks on asphalt, gum on sidewalks, wet patches in dips and gutters, grime at the foot of walls - read from each level's collision (the same every time you play it). Never on ramps, quarter pipes, ledge tops, steps or under rails. With `rt_reflections`, wet patches reflect like puddles. Only the picture |
| `rt_decals_density` | 1 | With `rt_decals`: how many marks (0.25-4) |
| `clutter` | 0 | On Vulkan: 1 scatters small things - leaves, paper, cans and weeds along kerbs and walls, pebbles on dirt and gravel; leaves and weeds sway in the wind. Never on the skate lines, no collision: you ride through them |
| `clutter_density` | 1 | With `clutter`: how much (0.25-4) |

**`[Miscellaneous]`** - from PartyMod

| Key | Default | Effect |
|---|---|---|
| `UsePS2Controls` | 1 | PS2 controls (spine transfer, acid drop, break vert as on PS2); 0 = the Xbox layout |
| `UIControls` | 1 | PartyMod's menu-controls option |
| `PreferGlyphs` | 0 | Shows controller button glyphs even when playing with the keyboard |
| `GlyphStyle` | 1 | The button glyphs shown: 1 = PlayStation, other values = Xbox |
| `OnlineDomain` | `openspy.net` | The online service's domain (see Online play) |
| `OnlineGameName` / `OnlineGameKey` | (empty) | The online identity: empty = THUG2's own; `thugpro` = THUGPRO's lobbies (see Online play) |
| `Debug` | 0 | Opens a console window with the game's debug output |
| `[Graphics] compare_split` / `compare_divider` / `compare_labels`, `[Compare]` | 0 / 0.5 / 1, empty | A split comparison: the screen-space effects with `[Graphics]`'s settings left of a divider (A) and with `[Compare]`'s values over them on the right (B - e.g. `rt_ao=1`); the divider dragged with the mouse or Alt+Left / Right; the demo viewer's Compare panel sets them too. What can't differ per side (renderer, ray_tracing, the upscaler - off while split -, rt_tessellation, msaa) is drawn the same on both. The console: `compare on / off / set <key> <value>` - [docs/demos.md](docs/demos.md) "The split comparison" |
| `[demo] video_fps` / `video_quality` / `video_codec` / `video_scale` | 60 / 80 / auto / 100 | A demo saved as a video (SAVE AS VIDEO, `-demo-video`): frames a second (1-60, the game's own 60 at most), quality 1-100, the encoder (`auto`: NVIDIA's H.264, else Windows' H.264, else MPEG-4; `h264`; `mpeg4`), the size in % of the game's picture (10-400). Video only, no sound - [docs/demos.md](docs/demos.md) |
| `[career] source_input_rules` | 0 | Ported careers (THUG1, THPS4): 1 tests the triggers as the career's own game did - both triggers for the acid drop, breaking out of vert and the spine transfer, whatever `UsePS2Controls` says; 0 follows your THUG2 layout (with `UsePS2Controls=1` either trigger). A twin session turns it on by itself |
| `[online] thugpro_peer` | 0 | Chat and server info with THUGPRO players (on by itself with `OnlineGameName=thugpro`) |
| `[frontend] respect_locks` | 0 | The new front end's Free Skate level select: 0 every level, 1 only the ones unlocked (a ported level as its own game locked it: open once its career unlocked it, a secret level hidden until then) |
| `[frontend] menu_camera` | (empty) | The main menu's camera, saved by its key (Insert, `[Keybinds] MenuCamera=`): on the main menu it hides the menus and flies a free camera round the scene (W / S / A / D, E / Q up / down, the mouse looks, the wheel the speed, Shift fast, Ctrl slow; a pad's sticks, triggers and shoulders); Insert again (a pad's A or Start) saves it here as `x y z yaw pitch fov` and the menus come back seen from there, Esc (B) leaves it as it was. Used wherever the main menu's own camera is - at start-up, back from a level or a submenu; not on screens with their own camera (Create-a-Skater, the selects) or in the careers' menus. Empty: THPS4's own main-menu camera (the console's `menucam clear`) |

**`[Keybinds]`**, **`[Gamepad]`**, **`[Logging]`**

| Key | Default | Effect |
|---|---|---|
| `[Keybinds]` (PartyMod's keys) | PartyMod's | Keyboard bindings (SDL 2 scan codes, as PartyMod wrote them - they still mean the same keys); plus `Screenshot=`, `RecordClip=`, `ThawBmx=`, `DemoRecord=`, `PhotoMode=` (photo mode, default F2), `MenuCamera=` (`[frontend] menu_camera`, default Insert) and `LookCompare=` (`[debug] look_compare`, default F1) (an SDL key name or scan code) |
| `[Gamepad]` (PartyMod's keys) | PartyMod's | Controller bindings by button number: 0 A, 1 B, 2 X, 3 Y, 4 Back, 5 Guide, 6 Start, 7 / 8 left / right stick, 9 / 10 left / right shoulder, 11-14 d-pad up / down / left / right, 15 Misc1 (Share, Capture, Mic), 16-19 paddles (right 1, left 1, right 2, left 2), 20 touchpad, 21 / 22 right / left trigger, 23-27 Misc2-Misc6 (extra buttons some controllers have); -1 none |
| `[Gamepad] MovementStick` / `CameraStick` | left / right | Which stick moves and which turns the camera |
| `[Logging] Level` | 2 | How much goes into the log |

**`[editor]`** - remembered by the level editor; set from its toolbar, menus and Preferences window (Ctrl+,)

| Key | Default | Effect |
|---|---|---|
| `families` | all | The Outliner's family chips (which node kinds show) |
| `pick` | 7 (all) | The toolbar's Pick filter: 1 nodes, 2 objects, 4 scenery |
| `pick_pieces` | 0 | The toolbar's Groups / Pieces: 0 a click on scenery selects its group (an Outliner group, a placed prop pack, a family of pieces named for one; click again for the piece), 1 always the single piece |
| `overlays` | all | The Overlays menu's choices |
| `collision` | 0 | The collision view (C) |
| `triggers` | 1 | Trigger volumes shown (T) |
| `carry` | 1 | Objects and nodes standing on scenery move with it |
| `shared_collision` | 1 | Moved pieces take their faces from shared collision objects with them |
| `palette_grid` | 1 | The Add palette as a thumbnail grid (0 = a list) |
| `trail_record` | 1 | Records play-test trails |
| `fly_speed` | 800 | Camera fly speed |
| `fly_accel_ms` | 0 | Time to reach full fly speed |
| `look_pct` | 100 | Mouse-look sensitivity (%) |
| `invert_y` | 0 | Inverts mouse-look up / down |
| `gizmo_pct` | 100 | Gizmo size (%) |
| `gizmos_behind` | 1 | Rails and trigger volumes behind geometry (View > Gizmos Behind Geometry): 0 X-Ray, 1 Faded, 2 Hidden |
| `rail_range` | 4000 | Distance at which rails, ladders and paths have faded out |
| `split_layout` | 0 | The Scene panel's views (View > Layout, or a view's corner menu): 0 Single, 1 Two side by side, 2 Two stacked, 3 Four (Top, Front, Left, Perspective). The view under the mouse is the one you work in; F11 maximises it |
| `split_maximised` | 0 | The active view fills the panel (F11) |
| `split_view1`..`split_view4` | | Each view's type and view mode (type + 16 x mode; written by the editor) |
| `play_sound` | 0 | Music and sound effects while playing (Play / Play from Here); the editor itself is always silent |
| `script_outside` | 0 | The Inspector's Edit Script opens the level's script in your own text editor (`script_editor`) instead of the Script panel (Window > Script, Alt+S) |
| `script_editor` | (empty) | The program Open Outside (and `script_outside=1`'s Edit Script) opens the level's script with; empty: the file's own edit program, else Notepad |
| `script_lang_<level>` | (none) | The language the Script panel edits that level's script in, `q` or `ts` (its Q / TypeScript switch writes it); none: Q when the level has only a `.ns` or the game runs QB scripts (`[features] ts_scripts=0`), else TypeScript |
| `stay_above_ground` | 0 | Flying the camera stops above floors instead of going down through them (up through a floor from below still works) |
| `ui_scale_pct` | 0 | UI scale (%); 0 = automatic for the window size |
| `autosave_s` | 60 | Seconds between autosaves |
| `snap_move` | 25 | Grid size for snapped moves |
| `snap_turn` | 15 | Angle step for snapped turns |
| `accent` | 0 | The UI's accent colour: 0 orange, 1 blue, 2 green, 3 purple, 4 red, 5 teal |
| `wasd_flies` | 0 | 1 = WASD always flies; 0 = fly while the right mouse button is held |
| `speed_by_selection` | 0 | Fly speed scaled to the selection's size |
| `pad` | 0 | Controller mode |
| `tips_seen` | 0 | The first-run tips have been shown |

**`[memory]`** - the script pools' sizes (bigger than THUG2's so big converted levels fit - `src/engine/memory/memory_sizes.h`)

| Key | Default | THUG2's |
|---|---|---|
| `component_pool` | 184000 | 86000 |
| `struct_pool` | 49600 | 19800 |
| `vector_pool` | 19000 | 9500 |
| `pair_pool` | 1600 | 800 |
| `array_pool` | 16000 | 7000 |
| `symbol_pool` | 45000 | 12500 |
| `script_pool` | 1200 | 300 |
| `script_cache_pool` | 1200 | 300 |
| `string_heap` / `string_count` | 1 MB / 28000 | 190000 bytes / 7000 |
| `hash_item_pool` | 40000 | 10000 |
| `script_heap_extra_mb` | 16 | Extra megabytes for the script heap (0-256) |
| `node_hash_slots` | 65536 | Slots in the node-name hash table |
| `original_sizes` | 0 | 1 puts every pool back to THUG2's size |

## Online play

Online goes through OpenSpy (`OnlineDomain=openspy.net`), the community replacement for the closed GameSpy service. By
default the game uses THUG2's own identity and lobby. `OnlineGameName=thugpro` (key left empty) joins THUGPRO's lobbies
instead; joining THUGPRO players' sessions may not work, as their scripts and DLL differ. The ported levels keep online
parity with THUGPRO's ports where both players must agree (spawns, crowns, flags, gaps, geometry they collide with):
that's what the compatibility register in `thug2-thugpro-compat/thugpro` records, edit by edit. Level editor edits and
edited levels are never used online. Online play is only ever tested by hand: no tool, script or automation joins,
hosts or enters a lobby.

## Tracking down a problem

1. **Read the log** (`thug2-decomp.log` in the game folder; the run before is `thug2-decomp.prev.log`, and a crash's
   own copy `thug2-decomp-crash-<date>_<time>.txt`). A crash is an `EXCEPTION 0xC0000005 at ...` report with
   registers and return addresses; debug-CRT reports and run-time check failures come with a call stack. `pool <name>
   full` means one of the game's fixed pools ran out (usually a converted level that's too big; see `[memory]`).
2. **Name the functions:** `node tools/symbolize.ts --pdb-dir <build folder> <path to thug2-decomp.log>` turns the
   last crash's addresses into function names and source lines, for any module of the report that has its file (and PDB)
   in that folder - a 32-bit or a 64-bit build alike. The PDB must come from the same build.
3. **Without a log line:** `python tools/standalone/first_fault.py <exe> <game folder>` runs the game under the
   debugger API and reports its first fault with registers, the stack and symbol names (a 32-bit or a 64-bit exe: the
   file's machine decides; `--watch <rva> [--watch-size 1|2|4|8]` reports each write to an address).
4. **Report it with the screenshot key:** it saves a PNG and a `.txt` with the level, mode, skater and camera
   positions, the editor's state and the log's last lines.

A level that crashes on load in only one ported game is usually a converter problem (`thug2-<game>-level-converter`).

## Contributing

The rules for changes - where code may come from, changing the engine rather than patching symptoms, what a
new setting needs, the checks before a pull request - are in `CONTRIBUTING.md`; builds and checks in detail in
`docs/building.md`.

Code from Morten1337's THUGPRO repositories is used with his permission for insight only, never copied as is, and
each borrowed idea is credited where it's used.

- **Changing the game:** the original's behaviour is the default. A change that differs from it carries a
  `NOT ORIGINAL` comment saying what it does and why, and an ini switch where a player might want the original back.
  The `// 0x...` comment above a function is the original's address it was decompiled from - handy with a
  disassembler open on your own copy of `THUG2.exe`.
- **Checks before a commit:** the game builds (`tools\verify_build.cmd`), `npm run typecheck`, `npm run lint`,
  `npm test`.
- **Tools** are TypeScript (Node 24, no build step; conventions in `docs/typescript.md`); Python only for the crash
  tools.

## Layout

| Path | Contents |
|---|---|
| `src/` | The program, in layers (each a CMake library; `docs/architecture.md`): `base` (checksums, formatting, maths), `platform` (the window, crash reports, the GameSpy glue), `formats` and `wire` (the game's files and network messages), `engine` (memory, files, assets, scripts, objects, the renderer, audio, network transport, pad input, the original's screen elements), `game` (skating, the rider, goals, parks, saves, the online session, the game's script commands), `frontend` (the new front end), `editor` (the level editor: a plugin DLL the exe loads, `plugins\thug2-level-editor.dll`), `devtools` (screenshot key, test-automation channel) |
| `src/render_pc/`, `gpu_d3d9/`, `audio_dsound/`, `media_ffmpeg/`, `input_dinput/`, `fs_win32/`, `net_winsock/`, `script_qb/` | The backends behind the engine's interfaces: Direct3D 9, DirectSound, FFmpeg's movie decoders, DirectInput, Win32 files, Winsock, the QB script interpreter |
| `src/retail_limits/` | Not part of the program: `dinput8.dll` for the original THUG2.exe, raising its limits for large levels at run time, and its offline check (`docs/retail-limits.md`) |
| `src/app/` | The program's start-up (`main.cpp`, WinMain, the main loop, the command and component tables) and its extension list; `thug2-decomp.exe` |
| `src/tests/` | The offline checks (file formats, maths against D3DX, number parsing, printf-style formatting) |
| `tools/` | The crash tools, symbolize, NeverScript's build, the script-table extractors |
| `tools/game/` | The scripts that run and drive the game for tests, the layout baker, the level editor's offline tools |
| `tools/pipeline/` | Submodule: the data overlay and menus, HD art, THAW's BMX; its dependencies are the level converters and their core (with the THUGPRO compatibility register) |
| `tools/anteara/` | Submodule: Anteara Mod, stored as edits to the game's scripts |
| `docs/` | The script runtime, the GameSpy SDK notes, the level ports, the ported careers' differences (`docs/careers/differences.md`), tool conventions, the front end's design |

## Glossary

| Term | Meaning |
|---|---|
| QB / QB script | Neversoft's compiled script format (`.qb`); NeverScript compiles and decompiles it |
| CFunction | A script command implemented in C++ (1254 of them) |
| Node array | A level's list of nodes: restarts, rails, triggers, objects, paths... |
| Sector / scene | A piece of a level's drawn geometry; the scene (`.scn.xbx`) holds them all |
| Collision (`.col.xbx`) | A level's collision objects (faces with flags: skatable, vert, wallride, trigger...) |
| `.pre` / `.prx` | Neversoft's packed archives (LZSS) |
| Data overlay | `Game\thug2-decomp-data`: our menus and ported levels, read before the game's own `Data` folder |
| Edited copy | A level with a level editor layout on top, offered separately as "<LEVEL> (EDITED)"; offline only |
| Reference build | The build of `THUG2.exe` whose addresses the `// 0x...` comments give |
| TP-n / TPN-&lt;game&gt;-n / PC-&lt;game&gt;-n | The THUGPRO register's entries: THUGPRO's hand edits, THUGPRO's own content, our own deviations |

## Legal and credits

You need your own copies of the games; no game files, executables or data extracted from them are in this
repository, and the level converters generate everything from your installs at conversion time. Third-party code and
assets are credited in `THIRD_PARTY_NOTICES.md`: PartyMod (MIT, PARTYMANX), Morten1337's thps-formats (MIT) and the
libraries the build downloads.
