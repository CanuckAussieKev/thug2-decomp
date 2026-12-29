# QB as readable TypeScript

`node node_modules/thug2-level-converter-core/level_port/qbts/emit_ts.ts INPUT.qb OUTPUT.ts` translates a QB module into TypeScript meant to be read and edited
as the scripts' source, and its globals into `OUTPUT.json` beside it ("Data" below; `--inline`: the globals in the
`.ts` too, as `global(...)`). It reads the same IR as the JavaScript emitter ([qb-js-plan.md](qb-js-plan.md)); names come
from the module's own checksum-name records (a spelling is used only when it checksums back to the name, else the
name is written `_0x<checksum>`).

**And back to QB**: `node node_modules/thug2-level-converter-core/level_port/qbts/compile_qb.ts INPUT.ts OUTPUT.qb
[--lang Data/lang/en.json]` compiles the `.ts` and its `.json` into the `.qb` they came from, byte for byte (`qb_to_ts.ts`
there translates with the layout record that makes that so: a `// qb-layout {...}` line above the `// qb-file {...}`
manifest - ts_bridge.cpp reads it as a comment). A hand edit within the generated form - a changed literal, a new
statement, script or global - compiles to the `.qb` it means; anything else is refused with the line. The accepted
form, the layout record and the proof over every game file: thug2-level-converter-core's README "QB and TypeScript".
`tools/qbjs/unpack_game.ts` warns of a file whose `.ts` doesn't compile back.

**Kept in step**: `node tools/qbjs/sync_scripts.ts --game <folder> [--folder <overlay>]... [--dry-run]` (core's
`level_port/qbts/sync.ts` with the game's script patches) - after anything changed a script, a hand edit of a `.ts` or
a `.qb`, `make_menu_level.ts`, a converter: whichever side changed since the `.ts` was made is the one the other is made
from (a `.qb` changed: its `.ts` made again; a `.ts` or `.json` edited: its `.qb` compiled, and the `.ts` made again
from it; both: an error naming the file, nothing written; a `.qb` with no `.ts`: made; a `.ts` with no `.qb`:
compiled; a cutscene's `.ts` edited: compiled back into its `.cut`; a token's text edited by hand in
`Data\lang\<language>.json`: the `.qb` - English - and the language copies using it made again with the new text; a
`.ts` or `.json` using a token the tables have no text for - they were made again without it, e.g. `unpack_game.ts
--refresh` after the overlay was made - made again from its `.qb`, or an error when it was edited too; TypeScript mode
reads such a token as its own name, logged as `ts: ERROR - no text for the token`, and `node
tools/qbjs/untexted_tokens.ts --game <folder>` lists them). The
manifest records what to tell it by - `qb` (the `.qb`'s hash on disk), `made` (a hash of the `.ts` and `.json` as
made), `langs` (each language copy's hash) - and `Data\lang\synced.json` what the last whole sync saw of the tables -
core's README "Keeping a folder's .qb and .ts in step". Every tool that writes scripts into an unpacked game does this
itself for the folder it wrote: a converter when its convert is done (core `staging.ts finish`), `make_menu_level.ts`
for the overlay, the pipeline's other overlay writers, Anteara Mod's install, the retail export and the level editor's
Import Level (the converter, then make_menu_level) - on a packed game nothing changes.

`node tools/qbjs/compile_ts.ts INPUT.ts OUTPUT.js` makes the JavaScript the embedded runtime loads: types stripped,
the `"qb"` import read from `scripting/qb_ts.js` (`globalThis.qbTs`), which maps every form below onto the exact value
helpers (`values.js`) and task runner (`runtime.js`) - so the TypeScript is the same program as the generated
JavaScript, bit for bit, not a lookalike.

**Proof:** `tools/qbjs/differential.ts` runs every script of a module both ways against the same recording host
(answers from each command's checksum and call count, three seeds so branches differ, now and then a one-frame wait)
and compares each command call with its arguments, each ending and the final parameters. `differential.test.ts` runs
it on the synthetic fixture modules; `node tools/qbjs/differential.ts <folder>` on a game's scripts.
2026-11-10: every module translates - THUG2's 222 loose script modules and 154 level script modules, and with the
overlays (the new front end, Anteara Mod, the ported levels) 531 of 531 - and all agree. What the last ones needed:

- **Scripts as values** - the CAS part tables hold `script name ... endscript` in their structures (a part's
  `disqualify_script`, run by the model builder): `name: code(function* (p) { ... })`. In the game such a value is the
  8 bytes `defineScript` gives a script, naming a function kept under a made-up name (`runtime.js` `inline`), so the
  interpreter runs it like any TypeScript script; a QB file's own crosses to TypeScript as its bytes (`{type: 7, bytes}`).
- **A script's tail** - jumps into the closers just before a script's endscript (endifs, endswitches, line ends: the
  statement loop steps over them, so the script just ends there) are a `return`, and closers there close whatever is
  still open. Three scripts were compiled so: an if inside a loop whose false jump leaves for the end (z_el), a switch
  inside two ifs with its endswitch after their endifs (CA_Scripts), a Random's branches jumping past their loop's
  repeat (SK6Ped_UniqueStateLogic). One difference stays: CA_Scripts' last case jumps straight to the endscript, so a
  `group` no case matches holds the original in its switch for ever (run_multi_branch never gets past an endscript);
  the TypeScript ends the script.
- What the game's loader does anyway: bytes after the end-of-file token are ignored, and `<x>` / `<...>` in a global's
  structure add nothing (a global is parsed without parameters). The reader's size limits now fit a ported level's
  node arrays (a module up to 64 MB).

## Conventions

| QB | TypeScript |
| --- | --- |
| `script Foo a = 1 ... endscript` | `script("Foo", { a: 1 }, function* (p) { ... });` - defaults that read parameters or draw a random value are a function, `(p) => ({ ... })`, given empty parameters (defaults are parsed without the caller's) |
| `Name = value` (top level) | `global("Name", value);` - in the game's files the `.json` beside the `.ts` ("Data") |
| `Foo a = 1 Flag` | `yield* Foo({ a: 1 }, N.Flag);` - commands are bound by `const { Foo } = cmd;` |
| a name as a value: `Flag` | `N.Flag` (unknown checksums: `N._0x1234abcd`) |
| a global in an expression | `G.Name` |
| `<foo>`, `<foo> = x` | `p.foo`, `p.foo = x` |
| `<...>` (all parameters) | `all(p)` as an argument (spread) or a value (`params = <...>`: a copy), `params(p)` inside an expression |
| `<script> args`, `<...> args` (a parameter names the command) | `yield* call(p.script, ...)`, `yield* call(all(p), ...)`; a statement naming nothing (it starts with a value) `yield* call(0, ...)` |
| `object:Command`, `<id>:Command`, `object:<cmd>`, `(expression):Command` | `yield* on(N.object).Command(...)`, `on(p.id)...`, `yield* callOn(N.object, p.cmd, ...)`, `on(() => expression)...` - a script run so has that object for its own commands |
| a C function in an expression: `(F)`, `(F arg = 1)` | `G.F` (a global's value, or a C function's result), `fn.F({ arg: 1 })` - its result 0 / 1, its outputs dropped |
| `(expression) args` as a statement or an if's condition | `yield* run(expression, ...)` (a name is called, else its truth); `test(...)` where the expression can't give a name |
| `if Name = 1` | `p.Name = 1;` then `if (true)` - an assignment counts as true |
| integer / float | `5` / `1.25`; a whole-number float `f(2)`; -0, NaN and infinities `f(-0)`, `fbits(0x7fc00000)` |
| string / localised string | `"text"` (bytes outside ASCII as `\xNN`) / `L("text")` |
| pair / vector | `pair(x, y)` / `vec(x, y, z)` |
| structure / array | `{ a: 1 }` (with unnamed or repeated members: `s({ a: 1 }, N.Flag)`) / `[1, 2]` |
| `(<a> + 1)`, `=`, `<`, `>`, `-`, `*`, `/`, `and`, `or` | `add(p.a, 1)`, `eq`, `lt`, `gt`, `sub`, `mul`, `div`, `and`, `or` |
| `a[i]`, `a.b` | `at(a, i)`, `dot(a, N.b)` |
| `(<x>)` (a single value in parentheses) | `val(p.x)` - an expression's result, names resolved |
| `if Foo` / `if (expr)` | `if (yield* Foo())` / `if (test(expr))`; `else if` chains |
| `begin ... repeat 5` | `const loop = repeat(); do { ... } while (loop.again(5));` - a count that isn't a literal is passed as a function (`() => p.n`): it is read once, at the end of the first pass |
| `begin ... repeat` | `while (true) { ... }` |
| `switch <x> case 1 case 2 ... default` | `if (is(p.x, 1)) ... else if (is(p.x, 2) \|\| is(p.x, 3)) ... else ...` (a selector that isn't a plain value is read into `const onN` first) |
| `Random(@a @b)`, `Random2`, `RandomNoRepeat`, `RandomPermute` | `random(k, [a, b])`, ... - `k` numbers the call site in its module (the no-repeat / permute state is kept per site); weights first when not all 1 |
| a Random right after a bare name (`Foo Random(...)`) | `random.twice(k, ...)` - the bare name's look-ahead for `=` draws the Random once and drops it; the statement draws again |
| a Random among statements | `const pickN = random(k, [0, 1, 2]);` then `if (pickN === 0) {...} else if ...` |
| a Random among a call's fields: `Foo Random(@a = 1 @a = 2 Flag)` | `yield* Foo(...random(k, [[{ a: 1 }], [{ a: 2 }, N.Flag]]))` |
| `RandomRange(a, b)` / `RandomRange2` | `randomRange(a, b)` / `randomRange2(a, b)` |
| `script name ... endscript` inside a structure | `name: code(function* (p) { ... })` (defaults first, as `script`'s) |

Commands and objects: the host gets `(name, args, parameters, object, qualified)` - the object the command runs on
(a task's current object; `object:Command` names one, and a script run so keeps it for its own commands) and whether
it was named (only member functions run on a named object). `__qbFindObject(name)` answers whether an object exists
(a missing one is a fault: the original hangs there), `__qbSymbolKind(name)` whether a name is a C function.

Differences from the JavaScript emitter's output: a TypeScript script charges the task's statement budget once per
command call and loop pass, not per statement (QuickJS's interrupt handler is the backstop for a runaway one), and a
fault names the TypeScript line rather than a QB offset. A random choice's no-repeat state is kept per call site as in
the original (the site is the script and the call's number `k` instead of its QB offset).

## In the game

The game runs translated scripts in QuickJS with `[features] ts_scripts=1` (default 0: the `.qb` files; `[debug]
ts_profile=1` logs where the time goes), in the game unpacked: each file the game loads is defined by its `.ts` - its
scripts - and its `.json` - its globals ("Data" below) - beside its `.qb`, which TypeScript mode never runs: a file with
no `.ts`, whose `.ts` fails, or whose globals have no `.json`, is an error in the log (`ts: ERROR - ...`) and isn't
loaded (`unpack_game.ts` fails on a `.qb` that doesn't translate; only the script check's own plan files are read as
`.qb`). The `.qb` beside a `.ts` - the one the game would read, patched as QB mode patches it - is hashed and checked
against the hash the `.ts`'s manifest names: a `.ts` not made from it (an overlay made again by `make_menu_level.ts` or a
converter since the unpack) is `ts: ERROR - ... wasn't made from the ... beside it`, naming `sync_scripts.ts`,
and still loaded. A module is compiled to
QuickJS bytecode the first time it loads and cached in `thug2-decomp-ts\cache` (keyed by the QuickJS version, the word
size and the module's own bytes); later starts read the bytecode. (Until 2026-11-13 there was also a mode with the
modules beside the `.qb` files - `install_ts.ts`, `thug2-decomp-ts\by-hash` - and the unpacked game was
`ts_scripts=2`; any value but 0 now means TypeScript.) An unpacked folder runs either engine - the `.qb` and `.ts`
files live together and `ts_scripts` only picks which one runs. At start-up, before any script loads
(`ts_bridge.cpp check_folder_matches`), the game checks the folder has what the mode needs - by the boot scripts in the
game's own folders, never the backup: TypeScript mode `Data\scripts\game\levels.ts` (an unpacked folder), QB mode
`Data\pre\qb_scripts.prx` or the loose `Data\scripts\game\levels.qb`. Without it (`ts_scripts=1` in a folder never
unpacked; `ts_scripts=0` in one unpacked before 2026-12-22, which took the `.qb` files away) the game stops with what
to do (unpack it / set `ts_scripts`, or `--refresh`) - a log line, a message box (none with `[features] automation=1`)
and exit code 1 - where it would otherwise load no scripts at all and crash.

**What a value costs there.** Outside the game the values layer (`scripting/values.js`) counts its work and checks every
value it is given; in the game (`__qbGame.find` there) it does not: values never change in place, so a number, name or
string is passed on as it is, and only containers are copied. A structure or array the game hands to a script is an
object with `held` set whose members are made when they are first read (`ts_bridge.cpp`, the `QbContainer` class: a
copy of its own, or a global as it is now); a parameter list's `put` and `find` run natively; a command call is a request
yielded to the game, without a generator of its own. An unloaded file's functions are only freed by the garbage
collector, which looks at everything there is: it runs once, as the next frame's scripts begin
(`ts::collect_forgotten`), not once per file. The script check (docs/script-check.md) compares what comes out.

**Unpacked** (`node tools/qbjs/unpack_game.ts --game <folder>`): the game from loose files, every `.qb` with its
TypeScript beside it, for either engine. Every `.qb` (Data's, the data overlay's, the ported levels' overlays) stays
where it is and gets a `.ts` (and its globals as a `.json`) beside it - a cutscene's own script file too, an asset inside
its `.cut` that the game loads from memory as `<checksum of the cutscene's name>.qb`: written as `<that checksum>.ts` at
its folder's root (`Data`, an overlay) - and every file of the archives in `Data\pre` goes loose where its name says in
Data (`Data\levels\bo\BO.scn.xbx`, `Data\levels\bo\BO_scripts.qb` with its `.ts`, `Data\sounds\pcm\...`). The PC
game already ships loose copies of nearly all of them (6,453 of 6,806 names; 351 sounds and two `.bin` files were only
in archives); the archive's copy goes over a loose one that differs - the game read a loaded archive's copy first, and
loads each archive before its files - which is only the scripts (the archives' copies without the loose ones' debug
prints) and two of Training's textures (the loose ones to the backup). The archive's copy is the one the game runs, so it is
the one every tool reads, packed or unpacked - the Anteara Mod's install too. No two archives hold one name
differently.

An archive is then **soft-deleted** when it is wholly redundant: moved to `<game>\thug2-decomp-backup` at the same path
- where nothing loads or reads it; it is there only to put the game back as installed (`--restore`, the installer's
uninstall) - with a list of what it held left in `Data\pre`: `<archive>.files.json` (`qb_scripts.prx.files.json`:
`{"format": "archive-files 2", "archive", "language", "patch", "scripts", "suffix", "files": [{"name", "size"}, ...]}`,
the files in the archive's order, each at `Data\<name>` - a localised archive's at `Data\<name>.<language>` where it
has one - core's `level_port/archive_files.ts`, which reads an archive the same way from its file or its list). An archive is redundant when every file of it is loose as it has it: an English one's (`.prx`) at `Data\<name>`;
a French or German one's (`.prf` / `.prd`, or a patch `.ppf` / `.ppd` for the English archive, applied) there when it is
English's copy, else beside it as its **language copy** `Data\<name>.fr` / `.de` (`Data\levels\bo\bo_scripts.qb.fr`:
the scripts, their text) - and a patch only when the English archive it patches goes too. One that isn't stays in `Data\pre` (logged with why, and in the record's `kept`)
and loads as it always did, its copies first. On THUG2's PC data every archive is redundant (115 English, 38
localised). With no archive file and no folder, both archive loaders load nothing (`archive.cpp`, `packs.cpp`) and the
game reads every file loose - in either mode; the loose-file table holds 4,096 files, not 200 (a resident archive's
files - `unloadableanims`' 1,006 - are held one by one). In French and German QB mode reads a file's language copy in its place, as it read the
localised archive's copy (`src/engine/file/language_copy.h`: a file source after the loaded archives, before the Data
folder; `thug2_language_copy_check`), so each language shows its own text; TypeScript mode reads each language's table
and never a copy. The copies are where a language's text comes from when the `.ts` are made (paired with English's
scripts, Languages below); after that `sync_scripts.ts` makes them from the `.ts` and the language's table whenever a
script changes (a copy edited by hand is an error), so both engines show the same text in every language.

`unpack_game.ts --check` keeps every archive in its folder, `Data\pre\<archive>\` (its `.qb` and their `.ts`; the
script check runs each version of a file). `--restore` puts everything back (its record:
`thug2-decomp-backup\unpacked.json`, the `.ts`, `.json` and lists it made among them; restore -> the folder as it was);
`--refresh` puts back and unpacks again (a new emitter or layout); `make_menu_level.ts` and the converters keep what they
write in step themselves (a hand edit needs `sync_scripts.ts`; until then TypeScript mode logs that file's `.ts` as not
made from its `.qb`).

Every tool reads an unpacked game as it reads a packed one: an archive by its file, or - soft-deleted - by its list
(core `archive_files.ts`; `prx.entries` / `prx.find` and `findArchive` / `archivesIn` / `archiveAt` read either way),
and nothing but `unpack_game.ts --restore` / `--refresh` (and the installer's uninstall, which runs them) ever looks in
the backup. `tools/archive_reads.test.ts` holds every repository the decomp installs and its own tools to that: code
that opens an archive's file itself, finds one by its file alone or reads the backup fails it.

- **Languages** (`thug2-level-converter-core's level_port/qbts/localize.ts`): one set of scripts for every language, its text as tokens -
  `tr("bo_scripts.smash_5_tea_barrels")` - with each language's text in its table, English's too: `Data\lang\en.json`,
  `fr.json`, `de.json`. Every string a player may read is a token, the same in every language today or not ("Boston"):
  each literal with letters in it but file names and paths, names (one word with an underscore: `loadscrn_boston`) and
  the debug commands' arguments (printf, PrintStruct, ScriptAssert) - 11,641 tokens, ours (the front end, the ported
  levels) included but Anteara Mod (English only: its text stays in its scripts) - a file no language has (our
  overlay's copies of the game's menus) takes the translated token of its text; one text and its translations share a token across files. The French and
  German archives differ from the English ones only in their scripts' text (172 and 167 files; every other file the
  same), so a script's versions are the same code with other strings: their literals pair up in order and give
  `fr.json` / `de.json` their text (7,394 tokens each; keyboard.qb, which the game patches, paired through its unpatched
  English). The game reads `Data\lang\<code>.json` and `en.json` before the first module (`ts_bridge.cpp
  load_text_tables`; the code: `[features] language=` - en, fr, de or any other table's -, else the registry's
  language) and `tr` gives the token's text in the language, else English's. The language archives aren't unpacked; a
  new language is a table. `Data\scripts\localtext*.qb` - the translators' tables, English with French, German,
  Spanish and Italian, which no game code reads - are left as they are.
- **Archives as folders** (`src/engine/file/archive_folder.h`; the check's): when an archive file isn't there and its
  folder is, both loaders (the pre manager's, the packs') build the same archive in memory from the folder - every file in it,
  stored unpacked - so an archive is in and out of memory exactly when it was, and everything after reads it as before.
- **A file's TypeScript** (`ts_bridge.cpp load_standalone`, asked first by `load_qb` and `load_qb_data` - a level's
  node array is read as an asset, `NodeTableResource::read_in`, and with no `.qb` - a cutscene's - parsed from nothing): `<name>.ts`
  read the way the game reads any file (`packs::read_in`: the data overlay, then the loaded archives, then Data), so it
  is the version the `.qb` would have been - the boot scripts' copies in `qb_scripts` (without the loose files' debug
  prints), a level's `*_scripts` copy once its archive is in, the loose file before. The `.ts`'s last line,
  `// qb-file {...}`, is its manifest (its source name, the hash of the `.qb` it was made from, how many globals and how
  many scripts' trigger data its `.json` holds - "Data", "Trigger data" below -, the file's checksum names); the game turns the `import ... from "qb"` into a read of the
  runtime, wraps the file as `compile_ts.ts` does - each line where it was - and caches its bytecode
  (`thug2-decomp-ts\cache\ts-<hash>.qbc`). The emitted files have no type syntax; a type annotation added by hand isn't
  stripped in the game yet (a syntax error: the file isn't defined). Its globals: `<name>.json` read the same way, after
  the module has run ("Data").
- A file's globals go to the game's own table only (read back through it as a `.qb` file's): the runtime keeps no
  copy, which would outlive the file. A module runs with the game's interrupt budget, never the script check's lower
  one.
- The script check proves it: `script_check_parallel.ps1` runs its TypeScript pass in the game unpacked
  (`unpack_game.ts --check`), every version of every file (docs/script-check.md), and compares every global each file
  defines as well as the runs.

The C++ interpreter stays the host: the record, its Update, waits, events, spawning, objects and the call stack are all
its own, so the scheduling is the original's by construction. A translated script's symbol has a body of one token
(`kTsBody`, 0x4A + its name); when Update reaches it on a call-stack level, the interpreter resumes that level in
QuickJS (`src/script_qb/cscript_ts.cpp`, `ts_bridge.cpp`):

- each command call comes back as a request `{call, args, on}`, carried out exactly as `execute_command` carries out a
  statement's (`run_command` / `run_command_on`, the arguments as the statement's); a script it calls returns to the
  token, and the level is resumed with the command's result - after the callee's return, or after the wait the command
  set;
- the level's end is a return: its OnExitRun script, then `return_from_script` with its return values;
- the record's parameter list is the level's: sent to it when it changed since the level last saw it (a 64-bit
  fingerprint), and the level's own assignments (or, once, its defaults merged with the arguments) sent back;
- symbols are the game's (`__qbGame.symbol`), C functions in expressions are called natively, random numbers come from
  the game's generator; a module's globals and scripts are defined as the loader defines a file's (tagged with the file,
  set aside for a temporary load).

A JavaScript fault is logged (`ts: <script>: ...`) and ends the level. Where the original hangs - an object-qualified
call on a missing object - a TypeScript level is logged and told false instead.

### The level editor's script file

Each level the editor edits has its own scripts in this form: `thug2-decomp-layouts\<copy>.editor.ts`, beside its
layout (one of the copy's files: Save As, Duplicate and a shared level take it along). The editor writes its blocks
(When ... Then ...) and its script goals into it between `// editor:begin <kind> <key> #<hash>` and
`// editor:end <kind> <key>` lines, and writes them again when they change; a region whose text no longer hashes as
written was edited by hand and is left as it is (Problems lists it, Write Again takes the editor's back), and
everything outside the regions is the modder's own. The editor's tools (`editor-tools\`: Node and core's
`level_port/qbts/compile_qb`) compile it into `<copy>.editor.qb` whenever the file changes - a save in any editor
reloads it in the level, editing or playing, in either script mode - and a compile error goes into Problems with its
line. A `.qb` as new as its `.ts` is loaded as it is (a level made elsewhere plays without the tools). The
`const { ... } = cmd;` region binds every command the editor's regions call (and drops a name once no region calls
it); a hand-written script binds its own on a line of its own. As in TypeScript, the file's imports and bindings are
the module's: a script sees every one, wherever it stands in the file (above or below it, in one line or several); a
name bound twice is accepted, a name both imported from `"qb"` and bound from `cmd` is refused. The editor's region
leaves out what the file's own lines bind (the header's `Wait` among them): TypeScript refuses a name bound twice, so
VS Code would mark it. src/editor/level_editor_script.h has the rest.

The editor's Script panel (Window > Script, Alt+S; the Inspector's Edit Script, Show Code on a block or a script
goal, Go to on a script problem) edits the file inside the editor: TypeScript colours (the commands the file binds,
its script names and `N.` names each their own), the compile error marked on its line, the regions marked in the
gutter (amber: edited by hand, with Write Again), and completion (the game's commands, the file's scripts, the
level's node names after `N.`; a command the file doesn't bind yet is added to its own `const { ... } = cmd;` line,
never inside a region; each entry with its parameters). Saving (Ctrl+S) writes the file; the same watcher compiles it. The file is the
one truth and the panel's unsaved text a draft: a change on disk reloads a panel without a draft (the cursor and the
view kept) and asks a panel with one (Reload / Keep Mine); the editor's own region writes are merged into the draft
as into the file, so they never cost it (src/editor/level_editor_script_text.h `on_disk`). Preferences' Edit Scripts
Outside (`[editor] script_outside=1`) and the panel's Open Outside open it in your own program instead.

Typing in the panel follows VS Code's defaults (src/editor/level_editor_script_editor.h): brackets and quotes close
themselves where VS Code's would (before blanks, the line's end or a closer; a quote not after a word or a backslash,
and not inside a string or a comment), the closer typed over and Backspace in an empty pair taking both; a selection
typed over by a bracket or a quote is wrapped; Enter keeps the line's indentation, indents after an opener and puts a
closer right after the cursor on a line of its own, and a closer typed at the start of a line goes to its opener's
indentation; indentation is four spaces (Tab, Shift+Tab, Ctrl+] / Ctrl+[ on the selected lines; Backspace in the
indentation goes back a tab stop); Home goes to the first non-blank, then to the line's start; Ctrl+/ comments the
selected lines; Ctrl+Enter / Ctrl+Shift+Enter open a line below / above; Ctrl+Backspace / Ctrl+Delete take a word;
a pasted block takes the cursor's indentation; undo goes a word of typing at a time and redo brings the steps back in
order. The completion list takes Enter and Tab (unless the word is already its choice: then they are a new line and a
tab), Escape closes it, Ctrl+Space opens it; a name typed out in full with nothing more to offer shows no list. As in
Dear ImGui's own text boxes and VS Code, nothing is typed while Ctrl is held without Alt (a tool or a remote desktop
that posts Ctrl+S posts its `s` too: it saves and types nothing); Ctrl+Alt is AltGr and types (`@` on a German
keyboard).

The keys a VS Code user reaches for are there too: Ctrl+Left / Right and Ctrl+Backspace / Delete by VS Code's words (a
name with its underscores is one word; so is a double click's); Up / Down keep their column through shorter lines;
Alt+Up / Down move the line or the selected lines, Shift+Alt+Up / Down copy them, Ctrl+Shift+K deletes them, Ctrl+L
selects them; Ctrl+C / Ctrl+X with nothing selected take the whole line and Ctrl+V puts it above the cursor's line;
Ctrl+D selects the word at the cursor, again its next whole-word occurrence with a cursor of its own (Ctrl+Shift+L:
all of them; Ctrl+click adds a cursor anywhere - VS Code's Alt+click), and typing, Enter, Tab, Backspace, Delete and
paste work at every cursor; Escape goes back to one cursor, then drops the selection; Ctrl+F looks for the selection
or the cursor's word, F3 / Shift+F3 go to the next / previous match, Escape closes the box; Ctrl+Up / Down scroll.
Enter indents the continuation of a line that leaves a bracket open and goes back to the statement's indentation after
the line that closes it. A file indented with tabs keeps them. Not there: go to line (Ctrl+G), block comments
(Shift+Alt+A), rename (F2), jump to bracket, column selection, `/**` continuation, commit characters in the list.

**Help as you type** (src/editor/level_editor_script_assist.h - what the game's scripts say of each command, the
help's texts, where in a call the cursor is; level_editor_script_help.h - making the facts, the check of the draft):

- **Signature help:** typing `(` after a command (or `,`, `{` inside its call), or Ctrl+Shift+Space, shows the call's
  parameters above the cursor - the field being typed in blue (in `{ ... }` the key, else the value's place), with its
  types and how often the game's scripts pass it, and a line on the command (C function / member function and its
  components / a script and its file; whether it waits; how often the game calls it). It follows the cursor and closes
  when the cursor leaves the call, or on Escape.
- **Hover:** the mouse resting on a word for 0.4 s, or Ctrl+K Ctrl+I at the cursor, shows what it is: a command (as
  above, its fields), a script of the file (its defaults and the parameters it reads), an `N.` name (a node of the
  level: its class, type and place), a field's key (that field of its command). Escape closes it.
- **Completion:** each command's entry shows its first parameters; inside a call's `{ }` a key completes from the
  call's fields (`F` in the list), with their types. The chosen entry's documentation shows under the list - a
  command's summary, a field's text.
- **The documentation** (round EDOCS): what each command does is in the help too, from
  [data/script_docs/commands.json](../data/script_docs/README.md) - this project's own text, written from the engine's
  source and checked against it. The hover shows a command's summary, each field's text (units, default, "Not read by
  the game." for a field scripts pass that nothing reads), its unnamed values and flags, what it returns, whether it
  waits, notes and where the engine handles it ("Defined in src/..."); signature help shows the text of the field (or,
  in Q, the flag) being typed, else the summary. An entry not fully checked against the engine (medium or low
  confidence) says "Not fully checked - parts of this may be incomplete or wrong." A name the game's data calls but
  nothing defines says it isn't a command of this game (calling it does nothing; a level's own script of that name is
  its own and shows as such). The editor's as-you-type check doesn't warn on such calls (only the compiler's errors are
  marked).
- **Errors as you type:** 0.8 s after typing stops, the draft is compiled by the same compiler as a save (in the
  background, into `thug2-decomp-ts\editor\draft\`; the level's own `.qb` is never touched) and its error marked on
  its line; "No errors" on the status line once it compiles. With no draft the saved file's compile is shown.

The facts come from the game itself: the first time the Script panel opens in a session (or Open Outside), the editor
runs `editor-tools\pipeline\script_facts\script_facts.ts --game <folder>` in the background (tools/qbjs/script_facts.ts):
it reads every `.qb` the game loads - the data overlay, the `.prx` archives, the other overlays, `Data\` (each file
once, the one the game would use; Anteara Mod's copies and a converter's source-game scripts left out) - and
`thug2-decomp-ts\types-recorded.json` when there is one, and writes `thug2-decomp-ts\editor\facts.txt`: every C
function, member function and script the scripts call, its fields (the types each was passed, how often, a script's
defaults, whether it reads them), its unnamed values' types, the flags passed bare, whether it waits (by name for the
engine's, through what a script calls for a script; "may wait" through a call named at run time; seen waiting in the
recording), where a script is defined, a member's components - and the documentation, from `commands.json` beside the
tool (editor-tools ships it; in the repo, data/script_docs/): `doc` / `returns` / `waitsdoc` / `notes` / `valuedoc` /
`flagdoc` lines after a command and a field's text as its line's seventh cell (facts version 2); a documented command
no script calls is added. A name the game's files define as a script keeps its own facts. It is made again only when a
script file or the documentation changes (a key over the files' names and bytes and the documentation). Until it is there the panel works as before; a level's own scripts are only offered
while that level is loaded.

**In VS Code** the same run writes, beside the `.editor.ts` files (`thug2-decomp-layouts\`), `tsconfig.json` and
`types\qb.d.ts` (the `"qb"` module: every helper, `N` / `G`, the value types) and `types\commands.d.ts` (each command
of the game's scripts, levels' own left out, as a member of `cmd` with a doc comment and its fields typed as seen). A
documented command's doc comment is JSDoc: the summary, "Not fully checked" where it applies, what it is and whether it
waits, its values and flags (`N.Flag` - text), notes, `Engine: src/...`, an `@param args.<field>` per documented field
and `@returns`; each field's member carries its text too, so VS Code shows it while completing a field:

```ts
        /**
         * Moves the object in a straight line to a node.
         *
         * Member function. On: motion, skatercorephysics. The game's scripts call it 2378 times.
         * Waits: No - use Obj_WaitMove.
         *
         * Flags:
         * - `N.Orient` - When put there at once (no Speed, no time): take the node's angles.
         * ...
         * Engine: src/engine/objects/motion_component.cpp:192
         *
         * @param args.name The node. Without it nothing happens; a node not in the level is a logged script error.
         * @param args.Speed Speed in mph, or feet per second with fps, inches per second with ips. ...
         */
        Obj_MoveToNode(...args: Arg<{ /** The node. ... - passed 2021 times */ name?: Name; ... }>[]): Command;
```

The same run writes `types\q-commands.json`, the Q hover's text for tools/vscode-neverscript ([q-editing.md](q-editing.md)).
Opening the folder gives completion, hover, signature help and errors on the commands a file binds; `tsc -p
thug2-decomp-layouts` checks every file. tools/editor_hints.test.ts runs tsc over every text of the typing corpora the
compiler accepts and the editor's own header with zero errors. tsc can't say all the compiler does - these it accepts
and the compiler refuses: a field the command doesn't take (fields are open: a command may read any), a field's value
of another type than the scripts gave it (every field also takes any value), statements outside this subset (`let`, a
`yield` without `*`, `while` with another test than `true`, arbitrary expressions such as `1 + 2` where a value goes),
a helper given the wrong shape in some places (`repeat`, `select`'s arms). The other way: a command not in
commands.d.ts (one made later, a level's own) is still bound - `cmd` takes any name.

**Q** (NeverScript's text, what vanilla THUG2's and THUGPRO's modders write) has the same help, from the same facts
(keyed by command, script and field): `script_assist::QSyntax` reads a Q statement as the call, and the draft check
runs NeverScript's compiler. The level's script is kept in both languages at once - `<copy>.editor.ns` beside the
`.ts`, the one saved compiled and the other written again from the `.qb` - with a Q / TypeScript switch in the Script
panel: [q-editing.md](q-editing.md).

thug2_editor_check types src/editor/check/typing_corpus.txt - every form above and the usual edits - and
typing_corpus_vscode.txt (what a VS Code user presses: every key above, the mouse's clicks, several cursors, the
editor's own file edited) through the panel's own code, and tools/editor_typing.test.ts compiles what comes out.

### Trigger data

Some of the engine wants to know what a script does without running it: the gap list (every EndGap a level's nodes'
TriggerScripts reach, its text and score - `game/skate/gap_checklist.cpp`, at the level's load), the level editor's
trigger kinds (kills, teleports, gaps, boosts... - `editor/level_editor_triggers*.cpp`) and the editor camera's keep-out
flag (a trigger whose script kills, teleports or is a boundary - `game/world/editor_camera.cpp`). The original found
these by walking each script's code (`for_each_script_call` 0x0045C950, 0x004E4F50). They read a script's
**declaration** now (`engine/script/declared_calls.h`), never its code:

- a TypeScript script's is **declared data** - its file's `.json`, `"triggers"` ("Data" below), made by `unpack_game.ts`
  from the `.qb` the TypeScript is made from (`thug2-level-converter-core's level_port/qbts/trigger_data.ts`), human-readable and editable:

  ```json
  "triggers": {
      "TRGP_Teleport_LibraryScript": {
          "calls": {"TeleportSkaterToNode": [{"nodename": "TRG_Restart_LibraryInterior01", "orient": true}]},
          "keeps_editor_camera_out": true
      },
      "TRG_Rail_Planter81Script": {
          "calls": {
              "EndGap": [
                  {"end": true, "GapID": "Commons1"},
                  {"text": {"$tr": "sk4_scripts.ledge_hop"}, "score": 25, "end": true, "GapID": "Commons1"},
                  ...
  ```

  For each of the declared functions (EndGap, StartGap, SK3_KillSkater, SK3_KillSkater_Water, SK3_KillSkater_Pungee,
  SK3_Killskater_Finish, KillSkater, TeleportSkaterToNode, trigger_jump_boost, Shatter, ShatterAndDie, RailAccelerate,
  ed_RailSpeed, LevelEditor_PlayCamera) the arguments of every call to it the script makes - directly, or through the
  scripts it calls (their arguments passed on), SetEventHandler's `scr=` handlers and (EndGap's) `gapscript=` - in the
  order reached, as values; and the camera's flag. Shatter's and ShatterAndDie's calls are declared without their
  arguments (the pieces' scatter, often random - no reader wants them). Only the scripts some level's nodes name by
  `TriggerScript=` are declared (what the engine asks about; a script typed into the editor's "Run a script" that no
  node names has none - it shows no kind). A declared string takes the translation token of its text - the file's own,
  else the boot files' (a gap's name is often a helper's literal: `sk4_scripts.ledge_hop`) -, so a gap reads in the
  game's language; the trigger data is added to the `.json` files once every file's text has its tokens;
- a QB script's is read from its code by the original's rules - the same walks - but for one: a name right after a
  `.` is a member's key (`x = ((list[i]).pause)`), never a call. The original took a script's or a function's name there
  for a call, skipped to the statement's end from inside the parentheses and read on past the script's code; THUG2's
  own scripts have six such keys (catmenu, createatrick, pro_anims - none reached from a trigger), the career pause menu
  one that THUG1's New Jersey triggers reach. Every other declaration is the original walk's.

The rules the tool follows are the engine's (the code as the loader prepares it, the walks' token by token reading, the
arguments evaluated with the game's value rules - `scripting/values.js`), against the file's own scripts and the boot
files' (the files outside `levels\`). Reading a call's arguments evaluates them: a Random among them is a choice, and
**no declared value depends on one** (the tool reports one that would; in THUG2's and the ported levels' scripts none
does). In the game a QB script's walk draws such choices from random streams of its own (`maths::OwnStreams`), never the
game's: reading a script's calls is no part of the simulation, so QB and TypeScript scripts leave the game's random
numbers alike (the original's walk drew from the game's at every level load - 58 numbers in Boston's first frame).

**Proof**: the script check compares, for every version of every file, each TriggerScript's declaration read from its QB
code (the QB pass) with the one read from its `.json` (the TypeScript pass) - `declare` lines (docs/script-check.md
"Trigger data"); `trigger_data.test.ts` covers the rules on synthetic scripts.

When the scripts become natural TypeScript, the data stays the source of what a trigger does: a script's TypeScript
and its trigger data are edited together.

In the game the value helpers count no work (QB has no such bound - a level's whole node array may be copied): a
runaway script is stopped by the bridge's interrupt budget.

2026-11-09: with all of THUG2's translatable modules installed (502, overlays and ported levels included) the game boots
to the main menu and loads Boston in free skate with no fault; a release build boots in 10.4 s against 6.7 s with QB
only. 2026-11-10 (x64 release, workspace, 525 modules): 7.3-7.8 s against 6.5-6.7 s - modules load in 48 ms (344 ms
compiling the first time), strings are shared by the copies of a value rather than copied byte by byte (the
texture-list script that concatenates fourteen global arrays: 295 ms -> 58 ms), and the parameter list's fingerprint
hashes a word at a time. What remains (~0.75 s at boot) is QuickJS running the exact value layer, ~0.1 ms a resume -
for the natural-TypeScript steps to shrink.

2026-11-12 (x64 release, workspace, `tools/game/load_time.ps1`: start to free skate in Boston, 3 runs each): QB 4.4 s,
TypeScript beside the `.qb` 6.6 s, standalone 8.6 s (unpacked, the same day: 9.9 s - the archives built from loose
files; 13.4 s the first start, nothing in the disk cache). Standalone's extra 2 s are its 234 modules building the globals
in JavaScript (the CAS tables, animevents, terrain - 189 ms the largest) where the hybrid game reads them from the
binary `.qb`; the runtime copies each global once more before the game converts it (`defineGlobal`), a copy the game
mode no longer needs - the first thing to drop, with the check run again.

2026-11-13 (the same measure, a workspace, warm): the globals moved to `.json`, read by C++ - Boston 11.5 / 12.0 s
before (13.9 s the first start), 8.4 / 8.6 s after (10.8 s the first); the 234 modules' load time 3,549 ms -> 312 ms
(Boston's own file 1,001 ms -> 30, of which its 1 MB of data 3 ms).

## Data

A script file's globals are data, not code: in the game unpacked each `<name>.ts` has its scripts and a `<name>.json`
beside it its globals (`thug2-level-converter-core's level_port/qbts/emit_data.ts` writes it, `unpack_game.ts` and `emit_ts.ts` put it beside the
`.ts`; a file with no globals has none). Tools read a file's data without running anything (the level converters'
z-fighting gates read a level's node array from it), the game reads it straight into its cells, and BO.ts is its
scripts (75 KB; the node array in BO.json).

**The values** are the ones the game builds for each global - what the TypeScript defined before, `qb_ts.js` value()
over `values.js`: a structure's members merged as they're added (a later member of the same name and kind replaces
the earlier and moves to the end), an unnamed structure's members spread in, an `angles` vector of near-zero literal
coordinates left out, integers among floats made floats. So the file holds the values themselves, and reading it is
building nothing. A name defined twice in a file: its last definition (none of the game's files has one).

**The format** (`thug2-level-converter-core's level_port/qb_data.ts`: the reference - its comment is the spec -, with the reader `readQbData` and
the writer; dependency-free, for other repositories to import or copy - thug2-level-converter-core has a copy):

```json
{
    "format": "qb-data 1",
    "source": "Data\\levels\\bo\\bo.qb",
    "from": "d699a832",
    "globals": {
        "BO_NodeArray": [
            {"Pos": {"$vec": [-143.25702, 35.131844, 948.5483]}, "Name": "TRG_Rail02", "ncomp_RailNode_1": true},
            ...
```

| value | JSON |
| --- | --- |
| integer | a number with no fraction or exponent: `5`, `-3` |
| float | a number that isn't whole (`1.25`, `1e-7`: its shortest spelling that reads back to the same 32 bits), else `{"$float": 2}`, `{"$float": -0}`, `{"$float": "0x7fc00000"}` (infinities, NaN: the bits) |
| name | a string: `"Class"` (its text where the file's checksum names spell it), `"_0x1a2b3c4d"` |
| string / localised string | `{"$string": "text"}` / `{"$local": "text"}` - bytes, `\u00XX` past ASCII |
| translated text | `{"$tr": "bo_scripts.boston"}`, `{"$local": {"$tr": ...}}` - the token's text from `Data\lang` (Languages above) |
| pair / vector | `{"$pair": [x, y]}`, `{"$vec": [x, y, z]}` - floats, `"0x..."` bits for infinities and NaN |
| structure | an object, members in order, `"Flag": true` an unnamed name; `{"$struct": [["a", 1], [null, 2]]}` when the members don't fit one (an unnamed member that isn't a name, a key twice - two kinds of one name -, a key that starts with `$` or reads as an index) |
| array | a list (one kind of element) |
| a structure's script | `{"$script": "Masks#1"}` - the code stays in the `.ts`: `scriptValue("Masks#1", code(function* (p) {...}))` (the global's name and its scripts' count) |

Floats are exact: a JSON number is read through a double and rounded to 32 bits (JavaScript's `Math.fround(Number(x))`,
the game's `(float)strtod`), and the writer picks the shortest spelling that comes back to the same bits.

**In the game** (`src/script_qb/ts_data.cpp`): `<name>.json` read as the `.ts` is (the data overlay, the archives,
Data; the script check's chosen version: its `.ts` path with `.json`), after the module has run, parsed straight into
the script heap's cells - the allocations `js_to_cell` makes for a runtime value - and each global defined as the
loader defines a `.qb` file's. A `$tr` string is the token's text in the language (the tables are read before the first
module), a `$script` the code value its `.ts` gave that key (`qb_ts.js` scriptValue / scriptValueOf). Its `from` must be
the `.ts`'s.

**Proof**: `node tools/qbjs/qb_data_check.ts --game <folder>` builds every global of every version of every `.qb` (Data,
the archives, the overlays, the ported levels), writes and reads it back, and runs the module's TypeScript with its
globals in it in the game's mode (`compile_ts.ts`, `qb_ts.js`, `values.js`) - all three the same (2026-11-13, a
workspace: 48,001 globals in 1,119 file versions, 0 different; 148 files' localised text read back through English's
table the same as the file's own); `qb_data.test.ts` covers every kind of value. The script check compares every
global the game defines from the `.json` with the one it defines from the `.qb` (its `global` lines,
docs/script-check.md).

## Types

`[debug] ts_types=1` (with ts_scripts=1) records what each site of the TypeScript sees: each parameter read's type (by
module, script and name), each operator's and switch comparison's operand types (by how the operands are written:
`p.x`, a number, `N.x`, an expression), each global read, each command's argument types (by command and argument) and
whether each call came back in a later frame (it waited). The counts accumulate over sessions in
`thug2-decomp-ts\types-recorded.json` (the level editor's facts read it too: above). `node tools/qbjs/types.ts --game <folder>` adds what the `.qb` files say (every
call's literal arguments, the globals, the scripts' defaults) and writes `thug2-decomp-ts\types\commands.d.ts` - each
command the scripts call, its arguments with every type seen, whether it is a script / C function and whether it was
seen waiting - and `report.md`: per kind of site how many were seen with one type, for operators how many only with
numbers / only integers, and every site seen with more than one type.

These are the facts the natural-TypeScript steps rest on: a parameter only ever an integer can be a plain number, an
operator only ever given numbers can be `+`, a command never seen waiting needs no `yield*`, a name that is only ever a
name can be a string. A first recording (boot, main menu, Boston free skate; 1,055 sites) found 20 sites with more than
one type - e.g. `load_array_of_textures`'s `textures`, a name standing for a global or the array itself, and `Wait`'s
count, an integer or a float - the cases a natural form must keep exact.
