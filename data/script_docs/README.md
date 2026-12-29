# Script command documentation

`commands.json` documents the commands THUG2's scripts call: the engine's C functions and member functions, the
commands this project's engine adds, a few game scripts, and the names the game's data calls that nothing defines.
It is this project's own text, written from reading the engine's source (src/) - no game data is in it.

One entry per command, keyed by its name (QB names have no case):

| field | |
|---|---|
| `summary` | what it does, one sentence |
| `kind` | absent: an engine command; `"missing"`: nothing defines it (calling it does nothing - a warning is logged, false in an if); `"script"`: a game script |
| `params` | `{ field: text }` - the named fields it reads (units, default, "required"); "Not read by the game." for a field scripts pass that the code ignores |
| `values` | `[text]` - the unnamed values it reads, in order |
| `flags` | `{ flag: text }` - names passed bare |
| `returns` | what an `if` on it tests, or what it writes back into the script's parameters |
| `waits` | whether the calling script waits in it |
| `notes` | anything else (what was not traced on a medium entry) |
| `source` | where the engine handles it (file:line) |
| `confidence` | `high` - the handler and the helpers its claims rest on were read; `medium` - something under the handler was not followed (notes say what); `low` - part of the meaning is not known |

The level editor's facts tool (tools/qbjs/script_facts.ts) merges it into what the Script panel shows (hover,
signature help, completion) and into the VS Code typings it writes (commands.d.ts's JSDoc, the Q hover's
q-commands.json); tools/editor_tools.ts ships it beside the tool. Checked by tools/script_docs.test.ts.
