// NOT ORIGINAL - sources for isolated JS test contexts. The C++ Runtime embeds
// these once; generated production modules contain no compatibility helpers.
import { readFileSync } from "node:fs";
import { runInThisContext } from "node:vm";
export function helperSource(name: "numeric" | "values" | "random"): string {
    const global = name === "numeric" ? "qbNumeric" : name === "values" ? "qbValues" : "qbRandom";
    const dependency = name === "numeric" ? "" : helperSource("numeric");
    return (
        dependency +
        `\nif (globalThis.${global} === undefined) {\n` +
        readFileSync(new URL(`../../scripting/${name}.js`, import.meta.url), "utf8") +
        "\n}\n"
    );
}

// The value helpers (scripting/values.js, with numeric.js) installed in this context once - the game's own value
// rules, as the translated scripts use them (trigger_data.ts, emit_data.ts's expression values).
export function valueHelpers<T>(): T {
    const holder = globalThis as unknown as { qbValues?: T };
    if (!holder.qbValues) runInThisContext(helperSource("values"));
    return holder.qbValues!;
}
