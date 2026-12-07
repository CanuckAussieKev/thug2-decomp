# The install engine

Turns a vanilla THUG2 install into a thug2-decomp install in a **new folder**, headless and resumable. The setup wizard
only drives it. The source install is only read: the engine hashes every file of it before and after the run and fails
if one differs.

```
node tools/installer/install.ts plan   --source <THUG2> --dest <folder> --payload <build> [choices] [--json]
node tools/installer/install.ts run    --source <THUG2> --dest <folder> --payload <build> [choices]
node tools/installer/install.ts status --dest <folder>
```

`run` writes JSON lines on stdout, `{"step", "status", "done", "total", "message"}` (status: start, progress, log, warn,
done, skipped, blocked, not-yet, failed, finished). Exit code 0 finished, 1 failed, 2 usage, 3 unfinished (a step
blocked offline, or waiting on one). The options are listed in install.ts's header.

## Steps

In order; each has its inputs, a `done` test of its outputs and an idempotent `run`. The tools are run as child
processes with the same Node that runs the engine (`process.execPath`), from the tools root.

| step | what it does | tool |
|---|---|---|
| check-source | the folder is a THUG2 install; SHA-256 of every file; compared with a manifest: a missing file the game needs is an error, a changed one an error only with `--strict-source`; extra files, files the game doesn't need and an unknown exe are warnings ("What the game needs" below) | tools/game/install_manifest.ts (compare) |
| copy | the whole source to the destination (THUG2.exe unmodified); resumable per file | |
| deploy | our build's files from `--payload` (payload.ts, kept equal to game_exe.ps1's lists by a test) | |
| ports-<game> | the converter's `convert` for each `--port <game>=<folder>` (`--levels <game>=a,b`, else its defaults), `--compat thugpro\|none`; the player's own game only (no THUGPRO new content) | tools/pipeline run.ts, import_levels.ts (detect, list) |
| thaw-bmx | with `--thaw-bmx` and a THAW port | tools/pipeline/thaw_bmx/convert.ts |
| ui-upscaler (network) | with `--ui-upscale` (default off): fetches Real-ESRGAN's pinned release once, into `<tools root>\out\hd_textures` (the install's own tools folder; nothing in the game folder); offline it is blocked unless already there | tools/pipeline/hd_textures/fetch.ts |
| overlay | the data overlay, Anteara Mod always in it (`anteara\`; the ini gets no `anteara_mod` line: the game's default, the player toggles it; the step fails when `tools/anteara` is not beside the pipeline in the tools root). `--hd-ui 0` without `--ui-upscale` (no network), `--hd-ui 4` with it (ini `hd_ui=1`; else `hd_ui=0`) | tools/pipeline/menu_level/make_menu_level.ts |
| unpack | scripts as TypeScript and loose files (`ts_scripts=1`), after the overlay; `--no-unpack` skips it | tools/qbjs/unpack_game.ts |
| surface-maps, building-relief | the renderer's maps, on by default (`--no-surface-maps`, `--no-building-relief`; `--map-levels` limits the levels) | tools/pbr_maps |
| detail-fetch (network), detail-pack | with `--detail-materials`: the CC0 scans (done without the network when `--detail-cache` holds them all), packed | tools/detail_materials |
| lights | the levels' light files | tools/game/lights_draft.ts install |
| ini | thug2-decomp.ini: the steps' own keys, then `--settings <json>` (section -> key -> value) over them | |
| textures | planned with `--textures <model>`, reports "not built yet" | (later round) |
| verify-source | the source hashed again from its files and compared | always runs |

Changing `--ui-upscale` later re-runs the overlay and the steps after it (the unpack refreshes: it puts the archives back and
unpacks again, which removes the maps it recorded, so the two map steps follow); the copy, the ports, the lights are
not touched, and switching it off needs no network.

## What the game needs

With a manifest of a vanilla install (`--manifest`), the check calls a file needed when the manifest marks it kind `game`
and it lies under `Data\` (the archives, levels, movies, fonts, sounds: the game reads them), and an executable must be
there. Not needed, so only warnings: PartyMod's `SDL2.dll` and `gamecontrollerdb.txt` (ours ships its own SDL3 and
controller database), `binkw32.dll` (the movies go through FFmpeg), anything outside `Data\`, and the demo movies
(`demo_*.bik`: not in the manifest, so only ever "extra"). A needed file that is missing stops the run before the copy;
the source manifest is written only after the check passes, so the next run checks again.

## State and resume

`<dest>\thug2-decomp-install\` holds state.json (each finished step with its **key**: the hash of its inputs and of its
dependencies' keys), the source's SHA-256 list, the copy's log of finished files and a lock. A run that is killed - or
fails - is resumed by running the same command again: finished steps whose key still matches and whose outputs are
there are skipped; a step killed in the middle runs again from its start (the copy continues at the file it was on;
files are written as `.part` and renamed). A changed choice changes the keys of the steps that read it and of those after
them. A folder that has files but no state is refused, as a folder of another source or inside the source.

## Disk space

Each step estimates the bytes it writes (steps.ts `ESTIMATE`); `plan` shows them, `run` adds a 1 GB reserve to the steps
still to run and refuses when the destination's drive has less free. Measured with THPS3 (3 levels) on a THUG2 install of
2.4 GB: ports about 14 MB a level, overlay 78 MB (without the HD art - not measured), unpack 230 MB of archives written
loose, surface maps about 12 MB a level.

## Tools root

Every tool (`tools/pipeline`, `tools/qbjs`, `tools/pbr_maps`, `tools/detail_materials`, `tools/game`, `data/lights`) is
found under `--tools-root` (the checkout by default, the installer's bundle later), never by notes or `out` paths. The
engine's own modules (this folder, `tools/game/install_manifest.ts`, `workspace_ini.ts`) run in the engine's Node.

## Tests

`npm test` runs installer.test.ts: stubs stand in for the tools (each records its call and makes the outputs the step looks
for), on temp folders - the planner, resume after a kill in a step and in the copy, a changed choice, disk space, the
source-unchanged check, the network rule, the ini, the command line's choices.
