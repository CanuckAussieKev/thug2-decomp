// NOT ORIGINAL - the install engine's types: what the player chose, what a step is, the progress events.

export type PortGame = "thps2" | "thps3" | "thps4" | "thug1" | "thaw" | "thp8" | "thpg";

export interface PortChoice {
    game: PortGame;
    folder: string; // the folder holding the game's files (resolved)
    levels: string[]; // converter ids; empty: the converter's defaults
}

export type TextureModel = "none" | "pbrify" | "seedvr2" | "realesrgan";

// The choices. Everything a step does follows from these; a changed choice re-runs only the steps that read it.
export interface Choices {
    source: string; // the vanilla THUG2 install (only read)
    dest: string; // the new folder
    payload: string | null; // the build's files (null: no deploy step)
    toolsRoot: string; // the checkout now, a bundle later: tools/, data/lights under it
    manifest: string | null; // the vanilla install's manifest (install_manifest.ts make)
    strictSource: boolean; // a changed game file is an error, not a warning (a missing one the game needs always is)
    ns: string | null; // NeverScript's ns (else NEVERSCRIPT / what the tools find)
    ports: PortChoice[];
    compat: "thugpro" | "none";
    uiUpscale: boolean; // the menus' art upscaled (4x) by Real-ESRGAN, fetched once into the tools root: needs the network
    thawBmx: boolean;
    surfaceMaps: boolean;
    buildingRelief: boolean;
    detailMaterials: boolean;
    detailCache: string | null;
    mapLevels: string[]; // the surface steps' levels (empty: all)
    lights: boolean;
    lightsFrom: string | null;
    unpack: boolean;
    withPdb: boolean;
    settings: Record<string, Record<string, string>>; // ini: section -> key -> value
    textures: TextureModel;
    offline: boolean; // steps that need the network don't run
}

export type Status =
    | "plan"
    | "start"
    | "progress"
    | "log"
    | "warn"
    | "done"
    | "skipped"
    | "blocked"
    | "not-yet"
    | "failed"
    | "finished";

// One line of the JSON progress stream.
export interface ProgressEvent {
    step: string;
    status: Status;
    done: number | null;
    total: number | null;
    message: string;
}

export type Emit = (event: ProgressEvent) => void;

export interface Ctx {
    choices: Choices;
    sourceRoot: string; // the game's files in the source
    root: string; // the game's files in the destination (the destination, or its Game folder)
    stateDir: string; // <dest>\thug2-decomp-install
    emit: Emit;
    // Runs a tool with this Node; its output lines are progress messages. Throws on a non-zero exit.
    node(step: string, script: string, args: string[], env?: Record<string, string>): Promise<string>;
    tool(...parts: string[]): string; // a file under the tools root
}

export interface Step {
    id: string;
    title: string;
    network: boolean;
    deps: string[];
    inputs: unknown; // JSON: what this step reads from the choices
    estimate: number; // bytes it writes (disk accounting)
    always?: boolean; // runs every time (no state): the source check at the end
    notYet?: boolean; // planned, not built yet
    done(ctx: Ctx): boolean; // its outputs are there
    run(ctx: Ctx): Promise<void>;
}

export interface PlannedStep extends Step {
    key: string; // hash of the step's inputs and its dependencies' keys
}
