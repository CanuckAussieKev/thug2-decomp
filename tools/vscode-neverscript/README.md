# NeverScript (Q) for THUG2 - VS Code colours

Colours Q - NeverScript's text of THUG2's QB scripts (`.ns`, `.q`) - as the THUG2 level editor's Script panel does:
keywords, strings, numbers and checksums, comments, a statement's command (`obj:Command` too), a script's name where
it is defined, `<parameters>`, field names. Brackets and `"` close themselves; `//` comments a line.

Hover a command, one of its fields (`name=`) or a flag to see its documentation - what it does, each field's text,
whether it waits, what it returns, where the engine handles it, and "Not fully checked" where part of it wasn't
traced - as the level editor's Script panel shows it. It comes from `types\q-commands.json`, which the level editor
writes beside the level script files (in `thug2-decomp-layouts`) the first time its Script panel opens: open that
folder in VS Code. No language server: `hover.js` reads the file as it is (`extension.js` shows it).

Install from this folder (it is not published): copy it into `%USERPROFILE%\.vscode\extensions\thug2-neverscript`
and reload VS Code, or run **Developer: Install Extension from Location...** and pick this folder.

The grammar is `syntaxes/neverscript.tmLanguage.json`; `colours.txt` holds the cases both it and the Script panel
are checked against (tools/neverscript_grammar.test.ts, thug2_editor_check). Editing a level's scripts in Q:
docs/q-editing.md.
