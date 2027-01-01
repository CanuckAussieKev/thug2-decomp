# tools/release - a round from setup to the main install

`round.ts` runs the three steps of a round of converter / engine work:

```
node tools/release/round.ts setup <round> [core|compat|thps2|thps3|thps4|thug1|thaw|thp8|thpg]
node tools/release/round.ts release <plan.json> [--from repos|root|install|reconvert|kinds|checks] [--min-free <GB>]
node tools/release/round.ts cleanup <round> [--force]
```

## setup
- Makes a worktree `.claude/worktrees/round-<round>` (branch `round-<round>`) off main. It inits the worktree's
  submodules, runs `npm install` there and puts its tools/pipeline on a branch `round-<round>`.
- Clones the named converter repos into `<clonesRoot>/<round>-repos/` at the commits the pipeline pins, each on a
  branch `<round>`, and runs `npm ci` in each.
- Links every copy the worktree or another clone would load to the clone (npm junctions), then runs
  `npm run prepare` in each clone.
- After a change in a clone, run `npm run prepare` there. Never run `npm ci` / `npm install` in a linked folder: it
  follows the links and deletes the clones. The tool refuses such an npm ci itself.

## release
A plan names what the round changed. Example:

```json
{
  "label": "FSPAUSE",
  "summary": "FSPAUSE: core / thps4 / thug1 / pipeline minor, others patch - ...",
  "repos": {
    "core":     { "source": "C:/Dev/fspause-repos/thug2-level-converter-core", "branch": "fspause", "bump": "minor", "message": "..." },
    "pipeline": { "source": "C:/Dev/thug2-decomp/.claude/worktrees/round-fspause/tools/pipeline", "branch": "round-fspause", "bump": "minor", "message": "..." }
  },
  "rootBranch": "round-fspause",
  "reconvert": "all"
}
```

The release runs these phases in order:

1. **repos** - for each repo, bottom-up (core, compat, thps2, thps3, thps4, thug1, thaw, thp8, thpg, pipeline):
   - It clones the repo fresh from GitHub and merges the round's branch, if the plan names one.
   - It moves its pins to the commits released before it.
   - A repo with only moved pins gets a patch version. A repo with nothing to change is left alone.
   - It bumps the version, updates the lockfile and commits.
   - It runs the checks: npm ci, typecheck, lint, test. A failed test named in `ignoreTests` doesn't stop it.
   - Then it tags and pushes.
2. **root** - in the main checkout:
   - It refuses a dirty checkout, then pulls.
   - It merges `rootBranch` (optional) and moves tools/pipeline and the root pins.
   - It commits with `summary`, runs the checks and pushes main.
3. **install** - runs only if the root branch changes anything outside tools/ and docs/ (or `"engine": true`):
   - It builds main in the build worktree.
   - It waits until no game runs from the main install.
   - It installs the build under the game lock (`install_build.ps1`) and checks the exe matches.
4. **reconvert** - under the lock:
   - It runs the converters (`"reconvert"`: all, none, or a list - `[]` rebuilds only the overlay) and make_menu_level on the game as it is, packed or
     unpacked; on an unpacked game it then brings the scripts' .ts into step (`tools/qbjs/sync_scripts.ts`).
5. **kinds** - runs if there was an engine build or a reconvert: under the lock, the textures' material kinds are made
   again (`tools/material_kinds`), as each is matched by its texture's content.
6. **checks** - the release fails if any of these finds a problem:
   - 0 scripts that don't translate;
   - overlay names 0 and endless waits 0;
   - `career_resolution --check`;
   - the reach gates;
   - `light_triangle_audit`: every lamp set by hand on a triangle the level draws.

`--min-free <GB>` makes every heavy step (npm ci, npm test, the build, each convert, make_menu_level, the checks) wait
until that much commit is free - for a machine shared with other sessions' games.

Progress is kept in `out/release/<label>/state.json` and the logs are in the same folder. After a failure, fix the
cause and run the release again. Repos already released are not released again, and `--from <phase>` runs from that phase on (the phases before it count as done - e.g. `--from reconvert` on a plan with no repos reconverts and checks only).

## cleanup
- Unlinks the round's junctions, after checking that each points into the worktree or the clones (anything else is
  refused).
- Then removes the worktree, the clones and the branch. A branch not merged into main is kept unless `--force`.

## local.json
The machine's paths go in a `"release"` block:

| Key | What it is |
|---|---|
| `github` | `https://github.com/<owner>` |
| `mainGame` | the main install |
| `origGame` | an untouched THUG2 game root, for the reach gates |
| `buildWorktree` | a worktree kept for main's builds |
| `buildBranch` | that worktree's branch |
| `buildDir` | its configured build folder |
| `vsDevCmd` | VsDevCmd.bat |
| `clonesRoot` | where clone folders go |
| `ignoreTests` | test names whose failure doesn't stop a release |
| `coauthor` | the commit trailer (optional) |
