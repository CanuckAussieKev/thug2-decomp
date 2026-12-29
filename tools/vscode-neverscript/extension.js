// NOT ORIGINAL - (round EDOCS) the Q hover in VS Code: the documentation of a .ns file's commands, their fields and
// flags, as the level editor's Script panel shows it (hover.js - from types\q-commands.json, which the editor writes
// beside the level script files). No language server.
"use strict";

const vscode = require("vscode");
const { findCommands, hoverLines } = require("./hover.js");

function activate(context) {
    context.subscriptions.push(
        vscode.languages.registerHoverProvider("neverscript", {
            provideHover(document, position) {
                if (document.uri.scheme !== "file") return undefined;
                const lines = hoverLines(
                    findCommands(document.uri.fsPath),
                    document.lineAt(position.line).text,
                    position.character,
                );
                return lines ? new vscode.Hover(new vscode.MarkdownString(lines.join("\n\n"))) : undefined;
            },
        }),
    );
}

function deactivate() {}

module.exports = { activate, deactivate };
