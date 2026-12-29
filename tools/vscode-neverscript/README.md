# NeverScript (Q) for THUG2 - VS Code colours

Colours Q - NeverScript's text of THUG2's QB scripts (`.ns`, `.q`) - as the THUG2 level editor's Script panel does:
keywords, strings, numbers and checksums, comments, a statement's command (`obj:Command` too), a script's name where
it is defined, `<parameters>`, field names. Brackets and `"` close themselves; `//` comments a line.

Install from this folder (it is not published): copy it into `%USERPROFILE%\.vscode\extensions\thug2-neverscript`
and reload VS Code, or run **Developer: Install Extension from Location...** and pick this folder.

The grammar is `syntaxes/neverscript.tmLanguage.json`; `colours.txt` holds the cases both it and the Script panel
are checked against (tools/neverscript_grammar.test.ts, thug2_editor_check). Editing a level's scripts in Q:
docs/q-editing.md.
