# Editing a level's scripts in Q

The level editor keeps each edited level's own scripts in two languages at once: TypeScript
(`thug2-decomp-layouts\<copy>.editor.ts`, [qb-ts.md](qb-ts.md) "The level editor's script file") and **Q** -
NeverScript's text of THUG2's QB scripts ([neverscript.md](neverscript.md)), what vanilla THUG2's and THUGPRO's
modders read and write (`thug2-decomp-layouts\<copy>.editor.ns`). Either can be edited; saving one compiles it into the
level's `<copy>.editor.qb` and writes the other again from that `.qb`, so the two always say the same thing.

## Which one the editor edits

The Script panel's toolbar has a **Q / TypeScript** switch (it waits while the panel has unsaved text). The choice is
remembered per level in the ini, `[editor] script_lang_<copy>=q` or `=ts`. With no choice made: Q when the level has a
`.ns` and no `.ts`, or when the game runs QB scripts (`[features] ts_scripts=0`, the default); TypeScript otherwise.
Switching to a language whose file isn't there yet makes it from the other one first ("Writing the script in Q...").

The language edited is the one the editor writes its blocks and script goals into, Open Outside opens, Write Again
rewrites, the Problems window points into and the as-you-type check compiles.

## The round trip

- **Q saved:** NeverScript's compiler (`editor-tools\ns.exe -c`) makes the `.qb`; the TypeScript is made from it
  (core's emitter, level_port/qbts) - tools/qbjs/q_text.ts.
- **TypeScript saved:** core's compiler makes the `.qb`; the Q is made from it with NeverScript's decompiler
  (`ns -d`). The module is given to `ns` laid out as NeverScript and the game's own tools write one - its checksum
  names at the end, one after another - since ns stops at core's own layout's first name record.
- The file made again gets the edited file's regions put back round the scripts each holds (by name), marked as
  written, or as edited by hand when they were (its marker's hash deliberately not its text's), with their label
  line; a TypeScript file gets its header's imports, its own `const { ... } = cmd;` line for what your scripts call and
  the commands region for the rest (src/editor/level_editor_script_rules.h `regenerate`).
- What the `.qb` doesn't hold doesn't cross: **comments, blank lines and the layout of your own code** are kept in the
  file you edit and not in the one made from it. The other file is a translation; edit one language at a time.
- Both changed since the last save (both edited outside): the newer is compiled, the other left as it is, and
  Problems says so. The next save of either writes the other again.
- A `.qb` newer than both files is loaded as it is (no tools needed to play a level made elsewhere).

Proved by tools/editor_q.test.ts: every compiling text the editor's typing corpora type (TypeScript and Q) and both
of the editor's own samples go TypeScript -> Q -> `.qb` and Q -> TypeScript -> `.qb` to the same program (the scripts'
code byte for byte - the two compilers lay the checksum names and line ends out each their own way, and the game reads
neither), and each made again from its own output is the same text. The editor's Q sample
(tools/editor_script_sample_q.ns, written by `thug2_editor_check --sample-q`) compiles to the TypeScript sample's
program byte for byte.

**Not said in Q:** two texts of the TypeScript corpus - an array literal holding mixed kinds of values and arrays
(`[[1, 2], [3, [4, 5]]]`), and a value wrapped in brackets (`[p.a]`) - compile, but core's reader refuses to read them
back from the `.qb` ("unsafe mixed literal-array types", "unsupported literal-array element"), so neither the Q nor a
TypeScript made again can be written. The editor loads the `.qb` and says "the other language not made" in Problems;
the file you edited is untouched.

## Q as the editor writes it

The same regions as TypeScript's, in NeverScript's own form (tools/editor_script_sample_q.ns has every kind):

```
// editor:begin block ed_block01 #bf3cffb3
// Seal01: Skater Comes Near
script ed_block01 {
    Obj_PlayAnim Anim=Seal_Wave
    Fish01:Obj_MoveToRelPos (0.0, 50.0, 0.0) Speed=20.0
    create_panel_message id=ed_say text="Nice one!" time=2500
}
// editor:end block ed_block01
```

Q has no bindings, so there is no commands region. A float keeps its point (`20.0`; `20` would be an integer), a
vector is `(x, y, z)`, a goal's parameters are a structure over lines (`params={ ... }`), `if ! Command` is a test's
not. The region markers are the same `//` lines in both languages, so Write Again and "edited by hand" work alike.

## The Script panel in Q

- **Colours:** keywords, strings (`"..."`, `%"..."`), numbers (and `#0x...` checksums), comments (`//`, `/* */`), a
  statement's command (its first word; after `if`, `else`, `!`; `obj:Command`), a script's name where it is defined,
  the level's nodes and the file's scripts where a value names them, `<parameters>`.
- **Typing:** VS Code's rules as for TypeScript, with Q's pairs - `( [ {` and `"` close themselves; `'` and `` ` `` are
  typed as they are. Nothing is ever bound: a command completed is just its name.
- **Help:** a space or `=` after a command opens its signature (`Obj_MoveToNode name=name Speed=int | float Orient`),
  the field being typed marked; Ctrl+Shift+Space opens it anywhere in the statement. Completion: a statement's first
  word from the game's commands and the file's scripts, after `obj:` a member function, after `=` the level's nodes and
  the file's scripts, a field's name as `Name=` (the `=` left out when one follows). Hover (the mouse, Ctrl+K Ctrl+I):
  a command, a script, a field, a node, a value naming a script. The draft is checked by NeverScript's compiler 0.8 s
  after typing stops, its fault marked on its line ("ERROR file(line N) - message" read as such).
- **Documentation** (round EDOCS): the commands' documentation shows as in TypeScript ([qb-ts.md](qb-ts.md) "The
  documentation") - in Q's own form: flags and fields without `N.`, and a flag typed where a field goes (`Orient`)
  shows its text in the signature instead of being called an unknown field. A hover:

  ```
  Obj_MoveToNode(name, Speed, ...)
  Moves the object in a straight line to a node.
  Member function (motion, skatercorephysics) - Waits: No - use Obj_WaitMove. - the game calls it 2378 times
    name: name - passed 2021 times
        The node. Without it nothing happens; a node not in the level is a logged script error.
    ...
  Flags:
    Orient - When put there at once (no Speed, no time): take the node's angles.
  ...
  Defined in src/engine/objects/motion_component.cpp:192
  ```
- The statement is the call: it ends with its line (a `\` at a line's end carries it on); `{` at a line's end after
  `script`, `if`, `while`, `case`... opens a block, any other `{` a structure value (inside it the help names the
  field it is the value of).

## Delete

The toolbar's **Delete** (asked first) removes the level's `.ts`, `.ns` and `.qb` - your own code with them - and takes
its script goals out of play (nothing of it runs again until a new file is compiled). The editor's blocks and script goals stay in the layout, and a level that has any gets a new file with
just them straight away (one with none gets its file when the Script panel next opens).

## In VS Code

`tools/vscode-neverscript/` is a VS Code extension with a TextMate grammar for Q (`.ns`, `.q`): copy the folder into
`%USERPROFILE%\.vscode\extensions\` (or run "Developer: Install Extension from Location..." on it) and reload. It
colours Q by the same rules as the Script panel: tools/vscode-neverscript/colours.txt holds the cases, read both by
tools/neverscript_grammar.test.ts (the grammar, through a small TextMate engine) and by thug2_editor_check (the panel's
colours). No Q grammar existed in the community to reuse.

Hover (round EDOCS): the extension shows the documentation of a command, one of its fields (`name=`) or a flag - the
Script panel's text, as Markdown - from `types\q-commands.json`, which the level editor's facts tool writes beside the
level script files (`thug2-decomp-layouts\`; open that folder). It needs no language server: `hover.js` reads the word
at the mouse and the statement's command from the line itself (a statement carried over lines with `\` is read by its
own line only), `extension.js` registers it for Q. tools/vscode_neverscript_hover.test.ts checks it.

## Checks

- thug2_editor_check: q_checks.cpp (the Q regions, script names, endless loops, NeverScript's fault line,
  `regenerate`, colours and typing places, the shared colour cases) and typing_corpus_q.txt (what a modder types in
  Q, through the panel's own widget, plus the help's statement reading and signature in Q).
- tools/editor_q.test.ts: the round trip above, the samples, every Q corpus case compiled by NeverScript, a fault's
  file and line.
- tools/neverscript_grammar.test.ts: the grammar's colours, the editor's Q sample, the extension's manifest.
