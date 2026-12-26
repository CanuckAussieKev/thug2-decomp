// NOT ORIGINAL - bake a level editor layout into a copy of the level's files (phase 6 of the editor plan).
//
//   node tools/game/apply_layout.ts <layout.txt> [--level <name>] [--game <folder>] [--out <folder>] [--dry-run]
//   node tools/game/apply_layout.ts --level <name> ...            (the layout: <game>\thug2-decomp-layouts\<scene>.txt)
//   [--install]                                                    write into <game>\thug2-decomp-data\levels\<level>
//   node tools/game/apply_layout.ts --uninstall --level <name> [--game <folder>]   the newest install's backup put back
//
// --install first backs up every file it replaces (tools/game/bake_backup.ts: <game>\thug2-decomp-bake-backups); each
// --uninstall puts the newest backup back and removes it, so repeating it undoes the installs one by one.
//
// A layout (src/editor/level_editor_layout.h - tools/game/layout_file.ts reads it) is what the editor changed in a
// level, put in place by the game only when the level's EDITED copy loads. Baked, the changes are in the level's own
// files instead - its scene (.scn.xbx), collision (.col.xbx) and node array (.qb) - written as a new copy:
//   - read from the game folder (--game, default C:\Games\THUG2\Game; a stock install's Game folder is stepped into):
//     the level's loose files, the data overlay's (thug2-decomp-data\levels\<level>) first, else Data\levels\<level>;
//   - written to --out (default out\baked\<level> in the repo): levels\<level>\<level>.scn.xbx / .col.xbx / .qb (and
//     its scripts .qb, <level>_scripts.qb, when triggers went into it), scripts\game\Levels.qb (when a `level`
//     record set something) and bake_report.txt; never into a game folder unless --install is given, which writes
//     into --game's overlay - a workspace (C:\Games\THUG2-n): levels\<level>\..., and the overlay's own
//     scripts\game\Levels.qb (and anteara\scripts\game\Levels.qb, when there is one) changed in place. The main
//     install C:\Games\THUG2 only with --allow-main (the user's own runs: agents never pass it); the backups
//     (the reference build's backup and others) and THUGPRO's folders never. make_menu_level.ts empties the overlay and
//     makes it again: bake again after it.
//   - --dry-run reads and bakes in memory, writes nothing, and prints the report.
//
// What each record becomes (the game's meaning, src/editor/level_editor_*.h):
//   prop (prop packs, src/editor/level_editor_props.h): the pack's files (<game>\thug2-decomp-props\levels\<pack>, else
//     the overlay's) read; the `sector` / `clone` records of its sectors put copies of them into the level's own scene
//     and collision (a pack sector not placed - hidden - leaves nothing), its materials into the scene and its textures
//     into the level's .tex.xbx (written too); its rails are `point` records like any rail the editor added;
//   sector / clone / rail / wall: the sector's render vertices (and normals) and its collision object moved -
//     get_quarter_turn(per_axis(x, scale), quarters) + offset of the place as loaded (scale= one number or x,y,z along the
//     piece's own axes); normals as the editor's reassemble: n / scale made unit length, then turned (unscaled: turned);
//     boxes and spheres made again, the collision's
//     BSP tree and reaches built again (thug2-level-converter-core/level_port/thug2_col.ts); a hidden sector left out of both files; a clone
//     is a new sector and collision object (named ed_clone_<source>_<n>); a wall's `off`: its collision object left
//     out (the render sector stays); a rail point's pos= moved (hidden: its node hidden as below, links to it cut);
//   object / copy: the object's node's pos= and angles= (its heading - the editor only turns objects about up); a copy
//     is a new node, its source's fields with its own name and place; a scale= becomes the node's `scale` (a float, or
//     a vector when stretched), which the model component's set_up_mesh reads - the model drawn scaled; its collision
//     isn't (the collision component reads no scale): warned;
//   set: pos= / angles= and the Inspector's field edits (level_editor_fields.h): the node's own component - over its
//     shared structure's (ncomp_...) as an override at its end, as the game does;
//   node / point / order: the nodes the editor added, appended to the node array (the level's indexes stay) with the
//     fields the game gives them (node_create::get_fields; a point copies its `like` node's), crowns in the layout's order;
//   hide / drop: the node's class and type become the editor's marker ed_hidden (ed_hidden_class / ed_hidden_type keep
//     its own) - exactly what the game does; it isn't removed (indexes stay);
//   links / terrain: links= (names turned back into indexes) / TerrainType=;
//   (phase 4b, level_editor_chains.h) a ladder's points: ClimbingNode, Type Ladder, Angles (0, facing, 0); a drawn rail's
//     cluster=: TrickObject + Cluster=; grindflat / `grindflat` records: the flag ed_grind_flat (only this project's
//     DLL reads it - warned); `facing`: a level ladder point's Angles (0, facing, 0);
//   (level_editor_entities.h) a copy of a particle system, or a particle node's set pos=: its MidPosition / EndPosition
//     moved with it; `speed`: the node field ed_path_speed (mph); `emitter`: the node's Radius (when given) and the
//     fields ed_sound / ed_volume - fields only this project's DLL reads (warned); a team lobby flag (TRG_Flag_<Colour>)
//     gets TRG_Flag_<Colour>Script;
//   lock: ignored (an editor-only aid);
//   (EDSETS, src/editor/level_editor_sets.h) nodeset / setpiece: a set's scenery piece is the copy whose id= is the
//     piece's checksum, baked under that name, and a LevelGeometry node of that name appended; a set that starts off
//     has its members' nodes (pieces, added nodes and points named <set>_...) without CreatedAtStart - the sector parsed
//     inactive, the rail not made - so `create prefix="<set>"` brings them in, as a goal's extra pieces in the game's
//     own levels; the goal scripts that do so are the editor's (its goals are played in the editor only);
//   level (level_editor_level_props.h): the level's structure in Levels.qb (Level_<x>, else the one whose level= is
//     the level's) gets the keys the game writes into it for the edited copy (level_props::structure_values): tod=
//     tod_state, time= tod_manager_active, ambient= ambient_red / _green / _blue, fog= fog_red / _green / _blue /
//     _alpha / _dist; and name= its name= (the level select's sign text is gamemenu_levelselect.qb's - not changed).
//     start= has no key there (the game puts the skater at it with ResetSkaters once the level is up): reported;
//   trigger (phase 5, tools/game/triggers.ts): a node appended to the node array (the game's: GenericNode, type
//     ed_trigger, TriggerScript <name>Script), a trigger box in the collision named after it (12 faces, flags 0x1150
//     as THUG2's own boxes) and its script (the game's bytes) in the level's scripts .qb (<level>_scripts.qb, else the
//     node array's .qb - the ported levels'). The gap list, built as the level's nodes are parsed (every EndGap a
//     node's TriggerScript reaches), takes the gap ends as it takes the level's. A level trigger a trigger `replaces`
//     (and any a `wall` record switches off) is left out of the collision, as the game switches it off. The box fires on
//     the way in only (its faces point out; the static line test is one-sided - triggers.ts), as the game's; an exit
//     trigger (exit=1) gets the faces again facing in, so leaving it runs the node's TriggerScript again, as the game's
//     per-frame leaving test does; (the feature map) a jump boost (boost: trigger_jump_boost speed=) and a breakable
//     (break: Shatter + Kill of its piece, the piece's collision left out - `replaces` - so the skater goes into it as
//     into THUG2's glass) the same way; a gap end on a node (on=<node>: a rail point or a piece - EDSCRIPT2) has no
//     box: its StartGap / EndGap go into that node's editor script below;
//   (the feature map, tools/game/map_features.ts) a ledge point (type=Ledge): ClimbingNode, Type Ledge, HangLeft /
//     HangRight; a speed-up (a point's speed=, a `railspeed` record) and the gap ends on a node: the node's TriggerScript
//     ed_node_<node> - its one editor script (node_scripts): its own script called first, the speed-up, the gap ends - and the editor's ed_RailSpeed / ed_RailSpeedLoop in the scripts; a `proxim` record: the node's
//     TriggerScript ed_proxim_<node> (if Inside {enter} else {exit}) and its sphere's Radius - a box is the game's alone
//     (the game's box shape is a sector's): baked as a sphere around it, warned;
//   (map3) faces (level_editor_faces.h): the collision object's faces' flags (by index - the .col's order is the game's);
//     a face a moved piece's shared collision took along gets them in the companion (the original keeps 0x10 while
//     taken, as the game); cluster (level_editor_clusters.h): the piece's node gets TrickObject + Cluster= (or both
//     taken out - a shared structure's TrickObject can't be: warned, the game unregisters it at run time); camera
//     (level_editor_cameras.h): a node appended (GenericNode, Type ed_camera, Pos, Angles, targetOffset /
//     positionOffset as a virtual_cam takes them); level sky= (level_editor_level_props.h): Levels.qb's sky=;
//   (UX9, tools/game/ground_pieces.ts) ground: a raised / lowered ground piece - a new sector (its material piece's
//     first mesh's format and material, the game's generated vertices, a strip drawing each face both ways) and
//     collision object (its faces, flags and terrain), named after the piece; a pit's floor tiles (hides=) left out;
//   anything else (a later record kind): "unsupported record", listed.
// THUGPRO parity: a level shared with THUGPRO (a ported level in thug2-thugpro-compat/thugpro's register, or THUG2's own -
// THUGPRO players have those as shipped) gets a warning for every edit that changes spawns, crowns (King of the Hill),
// flags / CTF / team nodes, gaps or geometry: "this breaks online parity".

import * as fs from "node:fs";
import * as path from "node:path";
import {
    checksum,
    Local,
    Name,
    QbFile,
    type QbValue,
    Struct,
    Vector,
} from "thug2-level-converter-core/level_port/qb.ts";
import {
    type Element,
    putScripts,
    replaceGlobalArray,
    setStructEntries,
} from "thug2-level-converter-core/level_port/qb_write.ts";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { gameRoot } from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import {
    readTables,
    reportLines as syncReportLines,
    syncWritten,
} from "thug2-level-converter-core/level_port/qbts/sync.ts";
import { readTex, type TexFile, writeTex } from "thug2-level-converter-core/level_port/tex.ts";
import {
    buildTree,
    type ColFile,
    type ColObject,
    readCol,
    setReaches,
    writeCol,
} from "thug2-level-converter-core/level_port/thug2_col.ts";
import {
    type Mesh,
    readScene,
    type Scene,
    type Sector,
    writeScene,
} from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { NEVER_WRITTEN, WORK } from "thug2-level-converter-core/lib/decomp.ts";
import { Float } from "thug2-level-converter-core/lib/numbers.ts";
import { f32 } from "thug2-level-converter-core/lib/struct.ts";
import { hex8 } from "thug2-level-converter-core/lib/text.ts";
import { profileFolder } from "thug2-thugpro-compat/profile.ts";
import { backUp, listBackups, restoreLatest } from "./bake_backup.ts";
import { resolveGameFolder } from "./edit_level.ts";
import { groundSector } from "./ground_pieces.ts";
import {
    CAMERA_DISTANCE,
    type CameraRecord,
    type FieldValue,
    isUniformScale,
    isUnitScale,
    type Layout,
    LayoutError,
    type LevelProps,
    type MadeRecord,
    type Placement,
    readLayout,
    type SurfaceRecord,
    setOfName,
    TOD_STATES,
    type V3,
    validSky,
} from "./layout_file.ts";
import * as MapFeatures from "./map_features.ts";
import * as Triggers from "./triggers.ts";

// (where out\ is: the decomp root - lib/decomp.ts)
const REPO = WORK;
const OVERLAY = "thug2-decomp-data";
const MARKER = "ed_hidden";

// --- geometry -------------------------------------------------------------------------------------------------------

export function quarterTurn(v: V3, quarters: number): V3 {
    switch (quarters & 3) {
        case 1:
            return { x: v.z, y: v.y, z: -v.x };
        case 2:
            return { x: -v.x, y: v.y, z: -v.z };
        case 3:
            return { x: -v.z, y: v.y, z: v.x };
        default:
            return { x: v.x, y: v.y, z: v.z };
    }
}

// A direction turned by `radians` about up (the editor's turn_about_up: positive +z towards +x); 0 leaves it as it is.
export function turnAboutUp(v: V3, radians: number): V3 {
    if (!radians) return { x: v.x, y: v.y, z: v.z };
    const c = Math.cos(radians);
    const s = Math.sin(radians);
    return { x: f32(v.x * c + v.z * s), y: v.y, z: f32(-v.x * s + v.z * c) };
}

// A direction tilted (the editor's turn_placed, a record's tilt=): turned by `tilt.z` about z (x towards y), then by
// `tilt.x` about x (y towards z); none leaves it as it is.
export function tiltTurn(v: V3, tilt: { x: number; z: number } | undefined): V3 {
    if (!tilt || (!tilt.x && !tilt.z)) return { x: v.x, y: v.y, z: v.z };
    const cz = Math.cos(tilt.z);
    const sz = Math.sin(tilt.z);
    const r = { x: f32(v.x * cz - v.y * sz), y: f32(v.x * sz + v.y * cz), z: v.z };
    const cx = Math.cos(tilt.x);
    const sx = Math.sin(tilt.x);
    return { x: r.x, y: f32(r.y * cx - r.z * sx), z: f32(r.y * sx + r.z * cx) };
}

// turn(get_quarter_turn(tilt(per_axis(v, scale)), quarters), twist) + offset: the scale along the piece's own axes as
// loaded, then its tilt (a record's tilt=), its quarter turns and its twist (any angle - a record's turn=).
export function applyPlacement(p: Placement, v: V3): V3 {
    const s = tiltTurn({ x: v.x * p.scale.x, y: v.y * p.scale.y, z: v.z * p.scale.z }, p.tilt);
    const q = quarterTurn(s, p.quarters);
    const t = turnAboutUp(q, p.twist ?? 0);
    return { x: t.x + p.offset.x, y: t.y + p.offset.y, z: t.z + p.offset.z };
}

function isIdentity(p: Placement): boolean {
    return (
        (p.quarters & 3) === 0 &&
        !p.twist &&
        !p.tilt &&
        isUnitScale(p.scale) &&
        p.offset.x === 0 &&
        p.offset.y === 0 &&
        p.offset.z === 0
    );
}

// A normal of a placed piece (level_editor_scale.cpp's scaled_normal, as scale_tool::reassemble writes them): through the inverse
// transpose of the per-axis scale (n / scale), made unit length again, then turned with the piece; unscaled: only
// turned (not normalised again - the file's own numbers kept). A zero normal stays zero.
export function scaledNormal(n: V3, scale: V3, quarters: number, twist = 0, tilt?: { x: number; z: number }): V3 {
    if (!isUnitScale(scale)) {
        const m = { x: f32(n.x / scale.x), y: f32(n.y / scale.y), z: f32(n.z / scale.z) };
        const length = f32(Math.sqrt(f32(f32(f32(m.x * m.x) + f32(m.y * m.y)) + f32(m.z * m.z))));
        const inverse = f32(1 / length);
        n = length > 0 ? { x: f32(m.x * inverse), y: f32(m.y * inverse), z: f32(m.z * inverse) } : m;
    }
    return turnAboutUp(quarterTurn(tiltTurn(n, tilt), quarters), twist);
}

const FVF_XYZ = 0x002;
const FVF_POSITION_MASK = 0x400e;
const FVF_NORMAL = 0x010;

// Where a vertex's normal is (level_editor_scale.cpp's surface_nudge): an FVF (below 0x10000 - a larger value is a shader
// handle) with plain XYZ positions and NORMAL, a stride of 24 or more -> its three floats at +12 (D3D's fixed order);
// -1: no normal there.
export function normalOffset(fvf: number, stride: number): number {
    if (fvf >= 0x10000 || (fvf & FVF_POSITION_MASK) !== FVF_XYZ || !(fvf & FVF_NORMAL) || stride < 24) return -1;
    return 12;
}

function bounds(points: V3[]): { min: V3; max: V3; centre: V3; radius: number } {
    const min = { x: Infinity, y: Infinity, z: Infinity };
    const max = { x: -Infinity, y: -Infinity, z: -Infinity };
    for (const p of points) {
        min.x = Math.min(min.x, p.x);
        min.y = Math.min(min.y, p.y);
        min.z = Math.min(min.z, p.z);
        max.x = Math.max(max.x, p.x);
        max.y = Math.max(max.y, p.y);
        max.z = Math.max(max.z, p.z);
    }
    const centre = { x: (min.x + max.x) / 2, y: (min.y + max.y) / 2, z: (min.z + max.z) / 2 };
    let radius = 0;
    for (const p of points) radius = Math.max(radius, Math.hypot(p.x - centre.x, p.y - centre.y, p.z - centre.z));
    return { min, max, centre, radius };
}

// A sector's render meshes moved: every vertex buffer of the mesh's size (positions; normals as scaledNormal), the
// meshes' and the sector's boxes and spheres made again.
export function placeSector(sector: Sector, p: Placement): void {
    const all: V3[] = [];
    for (const mesh of sector.meshes) {
        const fvf = mesh.vertexShader[0] ?? 0;
        const stride = mesh.stride;
        const normalAt = normalOffset(fvf, stride);
        const points: V3[] = [];
        mesh.buffers = mesh.buffers.map(([flag, data]) => {
            const copy = Buffer.from(data);
            if (!(fvf & FVF_XYZ) || stride < 12 || copy.length < stride * mesh.vertexCount) return [flag, copy];
            for (let v = 0; v < mesh.vertexCount; v++) {
                const at = v * stride;
                const q = applyPlacement(p, {
                    x: copy.readFloatLE(at),
                    y: copy.readFloatLE(at + 4),
                    z: copy.readFloatLE(at + 8),
                });
                copy.writeFloatLE(q.x, at);
                copy.writeFloatLE(q.y, at + 4);
                copy.writeFloatLE(q.z, at + 8);
                points.push(q);
                if (normalAt >= 0) {
                    const n = scaledNormal(
                        {
                            x: copy.readFloatLE(at + normalAt),
                            y: copy.readFloatLE(at + normalAt + 4),
                            z: copy.readFloatLE(at + normalAt + 8),
                        },
                        p.scale,
                        p.quarters,
                        p.twist ?? 0,
                        p.tilt,
                    );
                    copy.writeFloatLE(n.x, at + normalAt);
                    copy.writeFloatLE(n.y, at + normalAt + 4);
                    copy.writeFloatLE(n.z, at + normalAt + 8);
                }
            }
            return [flag, copy];
        });
        if (points.length) {
            const b = bounds(points);
            mesh.bbox = [b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z];
            mesh.sphere = [b.centre.x, b.centre.y, b.centre.z, b.radius];
            all.push(...points);
        }
    }
    if (all.length) {
        const b = bounds(all);
        sector.bbox = [b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z];
        sector.sphere = [b.centre.x, b.centre.y, b.centre.z, b.radius];
    } else {
        // (no vertices: its box moved by its corners)
        const corners = [0, 1, 2, 3, 4, 5, 6, 7].map((i) =>
            applyPlacement(p, {
                x: sector.bbox[i & 1 ? 3 : 0]!,
                y: sector.bbox[i & 2 ? 4 : 1]!,
                z: sector.bbox[i & 4 ? 5 : 2]!,
            }),
        );
        const b = bounds(corners);
        sector.bbox = [b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z];
        const c = applyPlacement(p, { x: sector.sphere[0]!, y: sector.sphere[1]!, z: sector.sphere[2]! });
        // (the radius times the largest axis, as the editor's reassemble)
        sector.sphere = [c.x, c.y, c.z, (sector.sphere[3] ?? 0) * Math.max(p.scale.x, p.scale.y, p.scale.z)];
    }
}

// A collision object moved: its vertices, box, tree and reaches made again (fixed-point vertices kept while the box
// still fits 16-bit sixteenths).
export function placeCollision(o: ColObject, p: Placement): void {
    o.verts = o.verts.map((v) => {
        const q = applyPlacement(p, { x: v[0]!, y: v[1]!, z: v[2]! });
        return [q.x, q.y, q.z];
    });
    if (!o.verts.length) return;
    const b = bounds(o.verts.map((v) => ({ x: v[0]!, y: v[1]!, z: v[2]! })));
    o.bbox = [b.min.x, b.min.y, b.min.z, 1, b.max.x, b.max.y, b.max.z, 1];
    if (o.fixedVerts && Math.max(b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z) * 16 > 65535)
        o.fixedVerts = 0;
    o.bsp = buildTree(o.verts, o.faces);
    setReaches(o);
}

function cloneSector(s: Sector, name: number): Sector {
    return {
        ...s,
        checksum: name,
        bbox: [...s.bbox],
        sphere: [...s.sphere],
        meshes: s.meshes.map((m) => ({
            ...m,
            buffers: m.buffers.map(([f, d]) => [f, Buffer.from(d)] as [number, Buffer]),
        })),
    };
}

function cloneCollision(o: ColObject, name: number): ColObject {
    return {
        ...o,
        checksum: name,
        bbox: [...o.bbox],
        verts: o.verts.map((v) => [...v]),
        faces: o.faces.map((f) => [...f] as typeof f),
        intensities: Buffer.from(o.intensities),
        reach: Buffer.from(o.reach),
    };
}

// --- shared collision (src/editor/level_editor_shared_coll.h, ported) ---------------------------------------------
//
// A piece's collision isn't always its own object: collision-only objects (no render sector of their name) often hold
// the faces of pieces nearby. When the editor moves or hides a piece it takes the faces that belong to it into a
// collision object of its own (a companion) and switches the originals off (face flag 0x10). A face belongs when it
// is collidable and not a trigger (0x50 clear), its object is on (no flag 2 / 4) and all three corners are in the
// piece's box grown by 6 - and either its object is named after the piece (<name>_col / _ic / _col01 / _ic01: then
// within 100 of the box), or every corner is within 6 of the piece's triangles and the piece is strictly the nearest
// of the other solid pieces whose boxes hold it. A companion object holds at most 2048 faces (the game's: its no-tree
// face list): a piece with more gets several, its faces ordered along the axis their middles spread most (chunkOrder,
// as level_editor_content_rules.h's chunk_order) - never cut (round EDCONTENT, B30). See-through pieces (every mesh's
// material's first pass transparent - the engine's material flag 0x40) take nothing and don't compete.

export interface FaceCopy {
    v: V3[];
    flags: number;
    terrain: number;
    bytes: number[];
    origin?: { object: number; face: number }; // (map3: the collision-only object's face it was copied from)
}

const NEAR = 6;
export const PART_FACES = 2048;

// The faces' order for the parts (indices into `centres`): one part as gathered; more, along the axis the middles
// spread most (x, then y, then z on a tie), a stable sort - level_editor_content_rules.cpp's chunk_order.
export function chunkOrder(centres: readonly V3[]): number[] {
    const order = centres.map((_, i) => i);
    if (centres.length <= PART_FACES) return order;
    const lo = { ...centres[0]! };
    const hi = { ...centres[0]! };
    for (const c of centres) {
        lo.x = Math.min(lo.x, c.x);
        lo.y = Math.min(lo.y, c.y);
        lo.z = Math.min(lo.z, c.z);
        hi.x = Math.max(hi.x, c.x);
        hi.y = Math.max(hi.y, c.y);
        hi.z = Math.max(hi.z, c.z);
    }
    const s = { x: hi.x - lo.x, y: hi.y - lo.y, z: hi.z - lo.z };
    const axis: keyof V3 = s.x >= s.y && s.x >= s.z ? "x" : s.y >= s.z ? "y" : "z";
    return order.sort((a, b) => centres[a]![axis] - centres[b]![axis] || a - b);
}

// A companion's faces in parts of PART_FACES.
export function companionParts<T>(faces: readonly T[]): T[][] {
    const parts: T[][] = [];
    for (let at = 0; at < faces.length; at += PART_FACES) parts.push(faces.slice(at, at + PART_FACES));
    return parts;
}
const SUFFIXES = ["_col", "_ic", "_col01", "_ic01"];

function sub(a: V3, b: V3): V3 {
    return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}
function dot(a: V3, b: V3): number {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
function cross(a: V3, b: V3): V3 {
    return { x: a.y * b.z - a.z * b.y, y: a.z * b.x - a.x * b.z, z: a.x * b.y - a.y * b.x };
}
function segmentDistance(p: V3, a: V3, b: V3): number {
    const ab = sub(b, a);
    const len = dot(ab, ab);
    const t = len > 0 ? Math.max(0, Math.min(1, dot(sub(p, a), ab) / len)) : 0;
    const q = { x: a.x + ab.x * t, y: a.y + ab.y * t, z: a.z + ab.z * t };
    return Math.sqrt(dot(sub(p, q), sub(p, q)));
}
export function pointTriangleDistance(p: V3, a: V3, b: V3, c: V3): number {
    const ab = sub(b, a);
    const ac = sub(c, a);
    const n = cross(ab, ac);
    const n2 = dot(n, n);
    const scale = Math.max(dot(ab, ab), dot(ac, ac), dot(sub(c, b), sub(c, b)));
    if (!(n2 > scale * scale * 1e-12))
        return Math.min(segmentDistance(p, a, b), segmentDistance(p, b, c), segmentDistance(p, a, c));
    const inside =
        dot(cross(ab, sub(p, a)), n) >= 0 &&
        dot(cross(sub(c, b), sub(p, b)), n) >= 0 &&
        dot(cross(sub(a, c), sub(p, c)), n) >= 0;
    if (inside) return Math.abs(dot(sub(p, a), n)) / Math.sqrt(n2);
    return Math.min(segmentDistance(p, a, b), segmentDistance(p, b, c), segmentDistance(p, c, a));
}

interface Piece {
    checksum: number;
    min: V3;
    max: V3;
    triangles: [V3, V3, V3][];
    seeThrough: boolean;
}

function inside(p: V3, min: V3, max: V3): boolean {
    return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y && p.z >= min.z && p.z <= max.z;
}

export class SharedCollision {
    readonly pieces = new Map<number, Piece>();
    readonly sources: ColObject[] = [];
    readonly namedObjects = new Map<number, number>(); // collision-only object -> the piece it's named after
    private readonly names: ReadonlyMap<number, string>;

    constructor(scene: Scene, col: ColFile, names: ReadonlyMap<number, string>) {
        this.names = names;
        const render = new Set(scene.sectors.map((s) => s.checksum));
        for (const o of col.objects)
            if (!render.has(o.checksum) && !(o.flags & 6) && o.faces.length) this.sources.push(o);
        const transparent = new Set<number>();
        for (const m of scene.materials) if ((m.passes[0]?.flags ?? 0) & 0x40) transparent.add(m.checksum);
        for (const s of scene.sectors) {
            const triangles: [V3, V3, V3][] = [];
            let seeThrough = s.meshes.length > 0;
            for (const mesh of s.meshes) {
                if (!transparent.has(mesh.material)) seeThrough = false;
                const data = mesh.buffers[0]?.[1];
                const indices = mesh.lods[0] ?? [];
                if (!data || mesh.flags & 0x10 || mesh.stride < 12) continue;
                const at = (i: number): V3 => ({
                    x: data.readFloatLE(i * mesh.stride),
                    y: data.readFloatLE(i * mesh.stride + 4),
                    z: data.readFloatLE(i * mesh.stride + 8),
                });
                for (let i = 2; i < indices.length; i++) {
                    const [a, b, c] = [indices[i - 2]!, indices[i - 1]!, indices[i]!];
                    if (a === b || b === c || a === c || Math.max(a, b, c) >= mesh.vertexCount) continue;
                    triangles.push([at(a), at(b), at(c)]);
                }
            }
            if (!s.meshes.length || s.flags & 0x00800000) continue; // (billboards left out, as picking does)
            this.pieces.set(s.checksum, {
                checksum: s.checksum,
                min: { x: s.bbox[0]! - NEAR, y: s.bbox[1]! - NEAR, z: s.bbox[2]! - NEAR },
                max: { x: s.bbox[3]! + NEAR, y: s.bbox[4]! + NEAR, z: s.bbox[5]! + NEAR },
                triangles,
                seeThrough,
            });
        }
        const sourceNames = new Set(this.sources.map((o) => o.checksum));
        for (const piece of this.pieces.keys())
            for (const n of this.namedFor(piece, sourceNames)) this.namedObjects.set(n, piece);
    }

    private namedFor(piece: number, sourceNames: ReadonlySet<number>): number[] {
        const name = this.names.get(piece);
        if (!name || checksum(name) !== piece) return [];
        return SUFFIXES.map((s) => checksum(name + s)).filter((c) => sourceNames.has(c));
    }

    private distance(piece: Piece, p: V3, best: number): number {
        for (const [a, b, c] of piece.triangles) {
            const dx = Math.max(Math.min(a.x, b.x, c.x) - p.x, p.x - Math.max(a.x, b.x, c.x), 0);
            const dy = Math.max(Math.min(a.y, b.y, c.y) - p.y, p.y - Math.max(a.y, b.y, c.y), 0);
            const dz = Math.max(Math.min(a.z, b.z, c.z) - p.z, p.z - Math.max(a.z, b.z, c.z), 0);
            if (dx * dx + dy * dy + dz * dz >= best * best) continue;
            best = Math.min(best, pointTriangleDistance(p, a, b, c));
        }
        return best;
    }

    private faceDistance(piece: Piece, v: V3[], limit: number): number {
        let worst = 0;
        const over = limit + 1e-3;
        for (const p of v) {
            const d = this.distance(piece, p, over);
            if (d > limit) return over;
            worst = Math.max(worst, d);
        }
        return worst;
    }

    // The faces that belong to `piece` (as copies); `take`: the originals switched off (flag 0x10).
    gather(pieceName: number, take: boolean): FaceCopy[] {
        const piece = this.pieces.get(pieceName);
        const out: FaceCopy[] = [];
        if (!piece || piece.seeThrough) return out;
        const sourceNames = new Set(this.sources.map((o) => o.checksum));
        const mine = new Set(this.namedFor(pieceName, sourceNames));
        const others = [...this.pieces.values()].filter(
            (o) =>
                o.checksum !== pieceName &&
                !o.seeThrough &&
                !(o.min.x > piece.max.x || o.max.x < piece.min.x || o.min.y > piece.max.y || o.max.y < piece.min.y) &&
                !(o.min.z > piece.max.z || o.max.z < piece.min.z),
        );
        const grow = (d: number): [V3, V3] => [
            { x: piece.min.x - d, y: piece.min.y - d, z: piece.min.z - d },
            { x: piece.max.x + d, y: piece.max.y + d, z: piece.max.z + d },
        ];
        const [namedMin, namedMax] = grow(100);
        for (const o of this.sources) {
            const named = mine.has(o.checksum);
            if (!named && this.namedObjects.has(o.checksum)) continue;
            o.faces.forEach((face, f) => {
                if (face[0] & 0x50) return;
                const v = [face[2], face[3], face[4]].map((i) => ({
                    x: o.verts[i]![0]!,
                    y: o.verts[i]![1]!,
                    z: o.verts[i]![2]!,
                }));
                if (named) {
                    if (!v.every((p) => inside(p, namedMin, namedMax))) return;
                } else {
                    if (!v.every((p) => inside(p, piece.min, piece.max))) return;
                    const own = this.faceDistance(piece, v, NEAR);
                    if (!(own <= NEAR)) return;
                    let nearest = Infinity;
                    for (const other of others) {
                        if (!v.every((p) => inside(p, other.min, other.max))) continue;
                        nearest = Math.min(nearest, this.faceDistance(other, v, own));
                        if (!(own < nearest)) return;
                    }
                }
                out.push({
                    v,
                    flags: face[0],
                    terrain: face[1],
                    bytes: [face[2], face[3], face[4]].map((i) => o.intensities[i] ?? 0x80),
                    origin: { object: o.checksum, face: f },
                });
                if (take) o.faces[f] = [face[0] | 0x10, face[1], face[2], face[3], face[4]];
            });
        }
        const centres = out.map((f) => ({
            x: (f.v[0]!.x + f.v[1]!.x + f.v[2]!.x) / 3,
            y: (f.v[0]!.y + f.v[1]!.y + f.v[2]!.y) / 3,
            z: (f.v[0]!.z + f.v[1]!.z + f.v[2]!.z) / 3,
        }));
        return chunkOrder(centres).map((i) => out[i]!);
    }
}

// A companion collision object: the faces (corners shared where equal), placed.
export function companionObject(name: number, faces: readonly FaceCopy[], p: Placement): ColObject {
    const verts: number[][] = [];
    const bytes: number[] = [];
    const out: [number, number, number, number, number][] = [];
    for (const face of faces) {
        const idx = face.v.map((v, k) => {
            const q = applyPlacement(p, v);
            let i = verts.findIndex(
                (w, j) => w[0] === q.x && w[1] === q.y && w[2] === q.z && bytes[j] === face.bytes[k],
            );
            if (i < 0) {
                verts.push([q.x, q.y, q.z]);
                bytes.push(face.bytes[k]!);
                i = verts.length - 1;
            }
            return i;
        });
        out.push([face.flags, face.terrain, idx[0]!, idx[1]!, idx[2]!]);
    }
    const b = bounds(verts.map((v) => ({ x: v[0]!, y: v[1]!, z: v[2]! })));
    const o: ColObject = {
        checksum: name,
        flags: 0,
        smallFaces: verts.length < 256 ? 1 : 0,
        fixedVerts: 0,
        bbox: [b.min.x, b.min.y, b.min.z, 1, b.max.x, b.max.y, b.max.z, 1],
        verts,
        intensities: Buffer.from(bytes),
        faces: out,
        reach: Buffer.alloc(0),
        bsp: { kind: "leaf", faces: [], low: 3 },
    };
    o.bsp = buildTree(o.verts, o.faces);
    setReaches(o);
    return o;
}

// An object's rows (right, up, at) as node angles: its heading about up (the editor turns objects only about up -
// angles (0, a, 0) face (sin a, 0, cos a), level_editor_node_edit.h); false when it's tilted.
export function anglesOfRows(rows: readonly number[]): { angles: V3; tilted: boolean } {
    const up = { x: rows[3] ?? 0, y: rows[4] ?? 1, z: rows[5] ?? 0 };
    const at = { x: rows[6] ?? 0, z: rows[8] ?? 1 };
    const tilted = Math.abs(up.y - 1) > 1e-3 || Math.abs(up.x) > 1e-3 || Math.abs(up.z) > 1e-3;
    return { angles: { x: 0, y: Math.atan2(at.x, at.z), z: 0 }, tilted };
}

// An object's scale (an `object` / `copy` record's scale=) as its node's `scale`: the model component's set_up_mesh
// (0x00420D10, from its configure_from_data 0x004214F0 and the member Obj_InitModel) reads `scale` from the object's
// structure - the node's fields, which gameobj_add_components hands the model component (`<...>`) - through 0x00487B00
// (a float: uniform; a vector: per axis; else x= / y= / z=) and gives it to RenderModel::change_scale (0x00492EE0), the call the
// editor scales the model with. Written as a float when uniform, a vector otherwise; each axis kept within 0.25 .. 4 as
// the editor's Clamp. 1, 1, 1: nothing written (the editor leaves an object it never scaled as loaded). The object's
// collision isn't scaled by it: the collision component (0x0041C7B0 / 0x0041C890) reads no scale - its triangles are
// the model's asset collision shared by every object of that model (or a LevelObject's sector) - warned. True: written.
export const OBJECT_SCALE_MIN = 0.25;
export const OBJECT_SCALE_MAX = 4;
export function objectScaleValue(scale: V3): QbValue | null {
    if (isUnitScale(scale)) return null;
    const clamp = (v: number): number =>
        Number.isNaN(v) ? 1 : f32(Math.max(OBJECT_SCALE_MIN, Math.min(OBJECT_SCALE_MAX, v)));
    const s = { x: clamp(scale.x), y: clamp(scale.y), z: clamp(scale.z) };
    if (isUnitScale(s)) return null;
    return isUniformScale(s) ? new Float(s.x) : new Vector("vector", [s.x, s.y, s.z]);
}
function bakeObjectScale(node: Struct, scale: V3, what: string, warnings: string[], report: string[]): boolean {
    const value = objectScaleValue(scale);
    if (!value) return false;
    node.entries = node.entries.filter(([k]) => k?.value !== K.scale);
    node.entries.push([new Name(K.scale), value]);
    report.push(`${what}: scale=${describeValue(value)} (the model drawn scaled)`);
    warnings.push(
        `${what} scaled: its collision isn't - the game's collision component reads no scale (the editor scales the ` +
            "object's collision itself); it collides at its loaded size in the baked level",
    );
    return true;
}

// --- nodes ----------------------------------------------------------------------------------------------------------

const K = {
    name: checksum("Name"),
    cls: checksum("Class"),
    type: checksum("Type"),
    pos: checksum("Pos"),
    angles: checksum("Angles"),
    links: checksum("Links"),
    terrain: checksum("TerrainType"),
    cluster: checksum("Cluster"),
    trickObject: checksum("TrickObject"),
    createdAtStart: checksum("CreatedAtStart"),
    hiddenClass: checksum("ed_hidden_class"),
    hiddenType: checksum("ed_hidden_type"),
    marker: checksum(MARKER),
    grindFlat: checksum("ed_grind_flat"),
    scale: checksum("scale"),
    triggerScript: checksum("TriggerScript"),
    shape: checksum("Shape"),
    particleObject: checksum("ParticleObject"),
    midPosition: checksum("MidPosition"),
    endPosition: checksum("EndPosition"),
    boxDimsStart: checksum("BoxDimsStart"),
    boxDimsMid: checksum("BoxDimsMid"),
    boxDimsEnd: checksum("BoxDimsEnd"),
    radius: checksum("Radius"),
    edPathSpeed: checksum("ed_path_speed"),
    edSound: checksum("ed_sound"),
    edVolume: checksum("ed_volume"),
};

// A node's field as the game's Search finds it: the last of its own and its included structures' (ncomp_...) - a name.
function lookUpName(array: NodeArray, node: Struct, key: number): number | null {
    let found: number | null = null;
    for (const [k, v] of node.entries) {
        if (k?.value === key && v instanceof Name) found = v.value;
        else if (k === null && v instanceof Name) {
            const included = array.includes.get(v.value);
            const value = included ? getName(included, key) : null;
            if (value !== null) found = value;
        }
    }
    return found;
}
// A rail point's flag: grindable on flat ground - only this project's DLL reads it (level_editor_chains.h: RailClear's
// override); the game itself has no such field.
const GRIND_FLAT = "ed_grind_flat";

function getName(s: Struct, key: number): number | null {
    const v = s.get(key);
    return v instanceof Name ? v.value : null;
}

function v3(v: V3): Vector {
    return new Vector("vector", [v.x, v.y, v.z]);
}

export function qbValueOf(v: FieldValue): QbValue {
    switch (v.kind) {
        case "integer":
            return v.integer ?? 0;
        case "float":
            return new Float(v.numbers?.[0] ?? 0);
        case "name":
            return new Name(v.checksum ?? 0);
        case "string":
            return v.text ?? "";
        case "local":
            return new Local(v.text ?? "");
        case "vector":
            return new Vector("vector", v.numbers ?? [0, 0, 0]);
        case "pair":
            return new Vector("pair", v.numbers ?? [0, 0]);
        case "names":
            return (v.names ?? []).map((n) => new Name(n));
        case "integers":
            return [...(v.names ?? [])];
        case "floats":
            return (v.numbers ?? []).map((f) => new Float(f));
        case "flag":
            return new Name(0); // (flags aren't values: setField handles them)
    }
}

// The level's node array and the file's other globals (the shared structures the nodes include).
export class NodeArray {
    readonly nodes: Struct[];
    readonly level: readonly Struct[]; // (the nodes as the level has them: a point copies its `like` node from these)
    readonly original: number; // (how many the level had)
    readonly changed = new Set<number>();
    readonly byName = new Map<number, number>();
    readonly includes: Map<number, Struct>;
    // links= set by name (index -> names): turned back into indexes at the end (appended nodes have indexes then).
    readonly linkNames = new Map<number, number[]>();
    readonly names = new Map<number, string>(); // (new names for the file's name table)

    constructor(nodes: QbValue[], globals: readonly [Name, QbValue][]) {
        this.nodes = nodes.map((n) => (n instanceof Struct ? n : new Struct()));
        this.level = [...this.nodes];
        this.original = this.nodes.length;
        this.includes = new Map();
        for (const [key, value] of globals) if (value instanceof Struct) this.includes.set(key.value, value);
        this.nodes.forEach((n, i) => {
            const name = getName(n, K.name);
            if (name !== null && !this.byName.has(name)) this.byName.set(name, i);
        });
    }

    index(name: number): number {
        return this.byName.get(name) ?? -1;
    }

    // Node `i`, copied the first time it changes (the file's other nodes keep their bytes).
    edit(i: number): Struct {
        if (!this.changed.has(i) && i < this.original) {
            this.nodes[i] = new Struct(this.nodes[i]!.entries.map(([k, v]) => [k, v] as [Name | null, QbValue]));
            this.changed.add(i);
        }
        return this.nodes[i]!;
    }

    append(node: Struct): number {
        this.nodes.push(node);
        const name = getName(node, K.name);
        if (name !== null && !this.byName.has(name)) this.byName.set(name, this.nodes.length - 1);
        return this.nodes.length - 1;
    }

    isInclude(entry: [Name | null, QbValue]): Struct | null {
        if (entry[0] !== null || !(entry[1] instanceof Name)) return null;
        return this.includes.get(entry[1].value) ?? null;
    }

    remember(text: string | null | undefined): void {
        if (text && /^[A-Za-z_][A-Za-z0-9_]*$/.test(text)) this.names.set(checksum(text), text);
    }
}

function matches(array: NodeArray, entry: [Name | null, QbValue], key: number, flag: boolean): boolean {
    if (flag) return entry[0] === null && entry[1] instanceof Name && entry[1].value === key && !array.isInclude(entry);
    return entry[0] !== null && entry[0].value === key;
}

function includeHas(s: Struct, key: number, flag: boolean): boolean {
    return s.entries.some(([k, v]) => (flag ? k === null && v instanceof Name && v.value === key : k?.value === key));
}

// The node's own field `key` set (or removed), as the game's fields::assign_value does: in its place, unless a shared structure
// after it has the key (then at the end, where it counts); a flag added / taken out. A shared structure's flag can't
// be switched off for one node: false.
export function setField(array: NodeArray, node: Struct, key: number, value: FieldValue | null): boolean {
    const flag =
        value?.kind === "flag" ||
        (value === null && node.entries.some((e) => matches(array, e, key, true))) ||
        (value === null &&
            !node.entries.some((e) => matches(array, e, key, false)) &&
            node.entries.some((e) => {
                const inc = array.isInclude(e);
                return inc !== null && includeHas(inc, key, true);
            }));
    let own = -1;
    node.entries.forEach((e, i) => {
        if (matches(array, e, key, flag)) own = i;
    });
    const includedAfter = (from: number): boolean =>
        node.entries.some((e, i) => {
            const inc = i > from ? array.isInclude(e) : null;
            return inc !== null && includeHas(inc, key, flag);
        });
    if (flag) {
        const on = value?.kind === "flag" ? value.on === true : false;
        if (!on && own < 0 && includedAfter(-1)) return false;
        if (on && own >= 0) return true;
        node.entries = node.entries.filter((e) => !matches(array, e, key, true));
        if (on) node.entries.push([null, new Name(key)]);
        return true;
    }
    const keepPlace = own >= 0 && !includedAfter(own);
    const others = node.entries.slice(0, Math.max(own, 0)).filter((e) => !matches(array, e, key, false)).length;
    node.entries = node.entries.filter((e) => !matches(array, e, key, false));
    if (value === null) return true;
    const entry: [Name, QbValue] = [new Name(key), qbValueOf(value)];
    if (keepPlace) node.entries.splice(others, 0, entry);
    else node.entries.push(entry);
    return true;
}

// A field as the game reads it: the node's own last one, else its shared structures' (the last include that has it).
function fieldOf(array: NodeArray, node: Struct, key: number): QbValue | undefined {
    let found: QbValue | undefined;
    for (const entry of node.entries) {
        if (entry[0]?.value === key) found = entry[1];
        const inc = array.isInclude(entry);
        if (inc) for (const [k, v] of inc.entries) if (k?.value === key) found = v;
    }
    return found;
}

// A particle system's emitter places (MidPosition, EndPosition: world places in its node) moved by `delta` with its
// pos= - as the game does (level_editor_entities.h; its copies: level_editor_objects.h make_copy).
export function shiftParticle(array: NodeArray, node: Struct, delta: V3): boolean {
    const cls = fieldOf(array, node, K.cls);
    if (!(cls instanceof Name) || cls.value !== K.particleObject) return false;
    if (delta.x === 0 && delta.y === 0 && delta.z === 0) return true;
    for (const key of [K.midPosition, K.endPosition]) {
        const v = fieldOf(array, node, key);
        if (v instanceof Vector && v.kind === "vector") {
            const [x, y, z] = v.values as [number, number, number];
            node.entries = node.entries.filter(([k]) => k?.value !== key);
            node.entries.push([new Name(key), v3({ x: x + delta.x, y: y + delta.y, z: z + delta.z })]);
        }
    }
    return true;
}

// (map4) A particle node moved and turned: its emitter as the node has it (at `from`, heading `fromYaw`) placed for `pos`
// and heading `yaw` - MidPosition / EndPosition turned about the node's place and moved with it, each BoxDims* box
// the box along the world's axes that holds the turned box - as the game's entities::turn_particle
// (level_editor_entities.h).
export function turnBoxExtents(v: V3, turn: number): V3 {
    let c = Math.abs(Math.cos(turn));
    let s = Math.abs(Math.sin(turn));
    if (c < 1e-6) c = 0;
    if (s < 1e-6) s = 0;
    return { x: c * v.x + s * v.z, y: v.y, z: s * v.x + c * v.z };
}
export function placeParticle(
    array: NodeArray,
    node: Struct,
    from: V3,
    fromYaw: number,
    pos: V3,
    yaw: number,
): boolean {
    const cls = fieldOf(array, node, K.cls);
    if (!(cls instanceof Name) || cls.value !== K.particleObject) return false;
    const turn = yaw - fromYaw;
    if (turn === 0) return shiftParticle(array, node, { x: pos.x - from.x, y: pos.y - from.y, z: pos.z - from.z });
    const replace = (key: number, v: V3): void => {
        node.entries = node.entries.filter(([k]) => k?.value !== key);
        node.entries.push([new Name(key), v3(v)]);
    };
    for (const key of [K.midPosition, K.endPosition]) {
        const v = fieldOf(array, node, key);
        if (v instanceof Vector && v.kind === "vector") {
            const [x, y, z] = v.values as [number, number, number];
            const t = Triggers.turnAboutUp({ x: x - from.x, y: y - from.y, z: z - from.z }, turn);
            replace(key, { x: pos.x + t.x, y: pos.y + t.y, z: pos.z + t.z });
        }
    }
    for (const key of [K.boxDimsStart, K.boxDimsMid, K.boxDimsEnd]) {
        const v = fieldOf(array, node, key);
        if (v instanceof Vector && v.kind === "vector") {
            const [x, y, z] = v.values as [number, number, number];
            replace(key, turnBoxExtents({ x, y, z }, turn));
        }
    }
    return true;
}

// (EDCONTENT) Texture co-ordinates edited as level_editor_content_rules.cpp's apply_uv (scaled, turned
// counter-clockwise, then moved - in 32-bit floats as the game's), and a stored vertex colour (0xAARRGGBB) as its
// apply_colour (tint: each channel * colour / 0x80, rounded, at most 0xFF, alpha too; paint: red, green, blue the
// colour's, alpha kept).
export function applyUv(
    uv: { du: number; dv: number; su: number; sv: number; degrees: number },
    u: number,
    v: number,
): [number, number] {
    const f = Math.fround;
    const a = f((f(uv.degrees) * f(Math.PI)) / 180);
    const x = f(f(u) * f(uv.su));
    const y = f(f(v) * f(uv.sv));
    const c = f(Math.cos(a));
    const s = f(Math.sin(a));
    return [f(f(f(x * c) - f(y * s)) + f(uv.du)), f(f(f(x * s) + f(y * c)) + f(uv.dv))];
}
export function applyColour(paint: boolean, rgba: number, stored: number): number {
    const edit = [(rgba >>> 24) & 0xff, (rgba >>> 16) & 0xff, (rgba >>> 8) & 0xff, rgba & 0xff];
    const now = [(stored >>> 16) & 0xff, (stored >>> 8) & 0xff, stored & 0xff, (stored >>> 24) & 0xff];
    const out = now.map((n, i) =>
        paint ? (i === 3 ? n : edit[i]!) : Math.min(0xff, Math.floor((n * edit[i]! + 0x40) / 0x80)),
    );
    return ((out[3]! << 24) | (out[0]! << 16) | (out[1]! << 8) | out[2]!) >>> 0;
}
// A mesh's surface record put into it: its material checksum, and its vertex buffers' first texture co-ordinates
// (offsets[2]) and colours (offsets[1]) as the editor changes them in the game (level_editor_surfaces.cpp put).
export function bakeSurface(mesh: Mesh, r: SurfaceRecord): void {
    if (r.material !== 0) mesh.material = r.material;
    const uvAt = mesh.offsets[2] ?? 0;
    const colourAt = mesh.offsets[1] ?? 0;
    for (const [, buffer] of mesh.buffers) {
        for (let v = 0; v < mesh.vertexCount; v++) {
            const o = v * mesh.stride;
            if (o + mesh.stride > buffer.length) break;
            if (r.uv && uvAt > 0 && uvAt + 8 <= mesh.stride) {
                const [u2, v2] = applyUv(r.uv, buffer.readFloatLE(o + uvAt), buffer.readFloatLE(o + uvAt + 4));
                buffer.writeFloatLE(u2, o + uvAt);
                buffer.writeFloatLE(v2, o + uvAt + 4);
            }
            if (r.colour !== null && colourAt > 0 && colourAt + 4 <= mesh.stride) {
                buffer.writeUInt32LE(applyColour(r.paint, r.colour, buffer.readUInt32LE(o + colourAt)), o + colourAt);
            }
        }
    }
}
// (EDCONTENT) A new thing's node: its fields, then its name, place, heading (angles (0, yaw, 0) face
// (sin yaw, 0, cos yaw) - the editor's heading), CreatedAtStart and ed_made.
export function madeNode(array: NodeArray, m: MadeRecord): Struct {
    const node = new Struct([]);
    for (const f of m.fields) {
        array.remember(f.keyText);
        for (const t of f.value?.nameTexts ?? []) array.remember(t);
        setField(array, node, f.key, f.value ?? null);
    }
    node.entries = node.entries.filter(([k]) => ![K.name, K.pos, K.angles].includes(k?.value ?? -1));
    node.entries.unshift(
        [new Name(K.pos), v3(m.pos)],
        [new Name(K.angles), v3({ x: 0, y: m.yaw, z: 0 })],
        [new Name(K.name), new Name(m.name)],
    );
    node.entries.push([null, new Name(K.createdAtStart)], [null, new Name(checksum("ed_made"))]);
    array.remember("CreatedAtStart");
    array.remember("ed_made");
    return node;
}

function setVector(node: Struct, key: number, v: V3): void {
    const at = node.entries.findIndex(([k]) => k?.value === key);
    if (at >= 0) node.entries[at] = [node.entries[at]![0], v3(v)];
    else node.entries.push([new Name(key), v3(v)]);
}

function readVector(node: Struct, key: number): V3 | null {
    const v = node.get(key);
    return v instanceof Vector && v.kind === "vector" ? { x: v.values[0]!, y: v.values[1]!, z: v.values[2]! } : null;
}

// The editor's marker (node_create::conceal): class and type ed_hidden, its own kept beside.
function hideNode(array: NodeArray, i: number): void {
    const node = array.edit(i);
    const cls = getName(node, K.cls);
    if (cls === K.marker) return;
    const type = getName(node, K.type) ?? 0;
    const set = (key: number, value: number): void => {
        node.entries = node.entries.filter(([k]) => k?.value !== key);
        node.entries.push([new Name(key), new Name(value)]);
    };
    set(K.hiddenClass, cls ?? 0);
    set(K.hiddenType, type);
    set(K.cls, K.marker);
    set(K.type, K.marker);
    array.names.set(K.marker, MARKER);
    array.names.set(K.hiddenClass, "ed_hidden_class");
    array.names.set(K.hiddenType, "ed_hidden_type");
}

function linksOf(array: NodeArray, i: number): number[] {
    const set = array.linkNames.get(i);
    if (set) return set;
    const v = array.nodes[i]!.get(K.links);
    if (!Array.isArray(v)) return [];
    return v.map((x) => {
        const index = typeof x === "number" ? x : -1;
        return getName(array.nodes[index] ?? new Struct(), K.name) ?? 0;
    });
}

// --- (map3) camera nodes (level_editor_cameras.cpp) --------------------------------------------------------------------

// Where a node of these angles looks - the game's angles-to-matrix (0x0041A730: RotationX, Y, Z) at row (cameras::get_forward).
export function cameraForward(a: V3): V3 {
    const cx = Math.cos(a.x);
    const v = { x: f32(Math.sin(a.y) * cx), y: f32(-Math.sin(a.x)), z: f32(Math.cos(a.y) * cx) };
    const cz = Math.cos(a.z);
    const sz = Math.sin(a.z);
    return { x: f32(v.x * cz - v.y * sz), y: f32(v.x * sz + v.y * cz), z: v.z };
}
// The point looked at (virtual_cam's targetOffset) and the camera's place relative to it (positionOffset).
export function cameraOffsets(c: CameraRecord): { target: V3; offset: V3 } {
    const d = Math.min(CAMERA_DISTANCE.max, Math.max(CAMERA_DISTANCE.min, c.distance));
    const f = cameraForward(c.angles);
    const target = { x: f32(c.pos.x + f.x * d), y: f32(c.pos.y + f.y * d), z: f32(c.pos.z + f.z * d) };
    return { target, offset: { x: f32(c.pos.x - target.x), y: f32(c.pos.y - target.y), z: f32(c.pos.z - target.z) } };
}
export const CAMERA_NODE_NAMES = [
    "Pos",
    "Angles",
    "Name",
    "Class",
    "GenericNode",
    "Type",
    "ed_camera",
    "targetOffset",
    "positionOffset",
];
export function cameraNode(c: CameraRecord): Struct {
    const n = (text: string): Name => new Name(checksum(text));
    const { target, offset } = cameraOffsets(c);
    return new Struct([
        [n("Pos"), v3(c.pos)],
        [n("Angles"), v3(c.angles)],
        [n("Name"), n(c.name)],
        [n("Class"), n("GenericNode")],
        [n("Type"), n("ed_camera")],
        [n("targetOffset"), v3(target)],
        [n("positionOffset"), v3(offset)],
    ]);
}

// --- the added nodes (level_editor_node_create.cpp's Fields / Build) ------------------------------------------------

const TEAMS = ["Red", "Blue", "Green", "Yellow"];
function teamOf(text: string): string | null {
    const t = text.endsWith("_Base") ? text.slice(0, -5) : text;
    return TEAMS.find((c) => t.endsWith(`_${c}`)) ?? null;
}
function same(a: string, b: string): boolean {
    return a.toLowerCase() === b.toLowerCase();
}

export function addedNode(array: NodeArray, r: Layout["nodes"][number]): Struct {
    const s = new Struct();
    const name = (key: string, text: string): void => {
        s.entries.push([new Name(checksum(key)), new Name(checksum(text))]);
        array.remember(key);
        array.remember(text);
    };
    const flag = (text: string): void => {
        s.entries.push([null, new Name(checksum(text))]);
        array.remember(text);
    };
    s.entries.push([new Name(K.pos), v3(r.pos)], [new Name(K.angles), v3(r.angles)]);
    name("Name", r.name);
    name("Class", r.cls);
    if (r.type) name("Type", r.type);
    const team = teamOf(same(r.cls, "GameObject") ? r.type : r.name);
    if (same(r.cls, "Restart")) {
        flag("CreatedAtStart");
        s.entries.push([
            new Name(checksum("RestartName")),
            r.name.startsWith("TRG_CTF_Restart_") ? `Team: CTF ${team ?? ""}` : "Multi: Restart",
        ]);
        s.entries.push([new Name(checksum("restart_types")), r.types.map((t) => new Name(checksum(t)))]);
        for (const t of r.types) array.remember(t);
        array.remember("RestartName");
        array.remember("restart_types");
    } else if (same(r.cls, "GenericNode") && same(r.type, "Crown")) {
        flag("CreatedAtStart");
    } else if (same(r.cls, "GameObject") && r.type.startsWith("Flag_") && team) {
        const base = r.type.endsWith("_Base");
        const model = `flag_${team.toLowerCase()}${base ? "_base" : ""}`;
        flag("NeverSuspend");
        s.entries.push([new Name(checksum("Model")), `gameobjects\\flags\\${model}\\${model}.mdl`]);
        s.entries.push([new Name(checksum("lod_dist1")), 800], [new Name(checksum("lod_dist2")), 801]);
        // (a team lobby flag TRG_Flag_<Colour>: its level's TRG_Flag_<Colour>Script - node_create's is_lobby_flag)
        if (!base) name("TriggerScript", `${/^TRG_Flag_/i.test(r.name) ? "TRG_Flag_" : "TRG_CTF_"}${team}Script`);
    } else if (same(r.cls, "LevelLight")) {
        flag("CreatedAtStart");
        s.entries.push(
            [new Name(checksum("Brightness")), new Float(r.brightness)],
            [new Name(checksum("InnerRadius")), new Float(r.inner)],
            [new Name(checksum("OuterRadius")), new Float(r.outer)],
            [new Name(checksum("Color")), [...r.colour]],
        );
    } else if (same(r.cls, "EmitterObject") || same(r.cls, "ProximNode")) {
        flag("CreatedAtStart");
        name("Shape", "Sphere");
        s.entries.push([new Name(checksum("Radius")), new Float(r.radius)]);
    }
    return s;
}

export function addedPoint(array: NodeArray, p: Layout["points"][number]): Struct {
    const s = new Struct();
    const likeIndex = p.like ? array.index(p.like) : -1;
    if (likeIndex >= 0) {
        const drop = new Set([K.name, K.pos, K.angles, K.links, K.cluster, K.hiddenClass, K.hiddenType]);
        for (const [k, v] of (array.level[likeIndex] ?? array.nodes[likeIndex]!).entries) {
            if (k && drop.has(k.value)) continue;
            if (!k && v instanceof Name && (v.value === K.trickObject || v.value === K.grindFlat)) continue;
            s.entries.push([k, v]);
        }
    }
    const put = (key: number, value: QbValue): void => {
        s.entries = s.entries.filter(([k]) => k?.value !== key);
        s.entries.push([new Name(key), value]);
    };
    put(K.pos, v3(p.pos));
    put(K.angles, v3({ x: 0, y: p.cls === "ClimbingNode" ? p.facing : 0, z: 0 }));
    put(K.name, new Name(checksum(p.name)));
    put(K.cls, new Name(checksum(p.cls)));
    array.remember(p.name);
    array.remember(p.cls);
    if (p.cls === "ClimbingNode") {
        // (a ladder's point, as THUG2's own - level_editor_chains.h; a ledge's: Type Ledge and its side's flag, as ST's)
        const type = p.type === "Ledge" ? "Ledge" : "Ladder";
        put(K.type, new Name(checksum(type)));
        array.remember(type);
        if (p.type === "Ledge") {
            for (const side of ["HangLeft", "HangRight"])
                s.entries = s.entries.filter(
                    ([k, v]) => !(k === null && v instanceof Name && v.value === checksum(side)),
                );
            if (p.hang === 1 || p.hang === 2) {
                const side = p.hang === 1 ? "HangLeft" : "HangRight";
                s.entries.push([null, new Name(checksum(side))]);
                array.remember(side);
            }
        }
    }
    if (!s.entries.some(([k, v]) => k === null && v instanceof Name && v.value === K.createdAtStart))
        s.entries.push([null, new Name(K.createdAtStart)]);
    if (p.cls === "RailNode" && !(likeIndex >= 0 && !p.terrain)) {
        const terrain = p.terrain || "TERRAIN_GRINDMETAL";
        put(K.terrain, new Name(checksum(terrain)));
        array.remember(terrain);
    }
    if (p.cls === "RailNode" && p.cluster) {
        // (a drawn rail's trick object: as the levels' TrickObject rails - add_from_node_array registers it at load)
        s.entries.push([null, new Name(K.trickObject)]);
        put(K.cluster, new Name(p.cluster));
        array.remember("TrickObject");
        array.remember("Cluster");
    }
    if (p.cls === "RailNode" && p.grindFlat) {
        s.entries.push([null, new Name(K.grindFlat)]);
        array.remember(GRIND_FLAT);
    }
    return s;
}

// The crowns among the added nodes put in `order` in the slots crowns hold (node_create::apply_crown_order).
export function applyCrownOrder<T extends { name: string; cls: string; type: string }>(
    list: T[],
    order: readonly string[],
): T[] {
    const isCrown = (n: T): boolean => same(n.cls, "GenericNode") && same(n.type, "Crown");
    const slots = list.map((n, i) => (isCrown(n) ? i : -1)).filter((i) => i >= 0);
    const crowns = slots.map((i) => list[i]!);
    const ordered: T[] = [];
    for (const name of order) {
        const c = crowns.find((n) => same(n.name, name) && !ordered.includes(n));
        if (c) ordered.push(c);
    }
    for (const c of crowns) if (!ordered.includes(c)) ordered.push(c);
    const out = [...list];
    slots.forEach((slot, k) => {
        out[slot] = ordered[k]!;
    });
    return out;
}

// --- THUGPRO parity ---------------------------------------------------------------------------------------------------

export interface Shared {
    level: string;
    why: string; // "a ported THPS3 level in THUGPRO's register" / "THUG2's own level"
}

// The ported levels the THUGPRO register names (thug2-thugpro-compat/thugpro/<game>_levels.json: every section's level keys).
export function registerLevels(folder: string = profileFolder()): Map<string, string> {
    const out = new Map<string, string>();
    if (!fs.existsSync(folder)) return out;
    for (const file of fs.readdirSync(folder)) {
        const m = /^(\w+)_levels\.json$/.exec(file);
        if (!m) continue;
        const data = JSON.parse(fs.readFileSync(path.join(folder, file), "utf8")) as Record<string, unknown>;
        for (const [section, value] of Object.entries(data)) {
            if (section.startsWith("_") || section === "thugpro_new" || section === "port_changes") continue;
            if (!value || typeof value !== "object" || Array.isArray(value)) continue;
            for (const level of Object.keys(value)) {
                if (!level.startsWith("_")) out.set(level.toLowerCase(), m[1]!.toUpperCase());
            }
        }
    }
    return out;
}

function nodeKind(node: Struct | undefined): string | null {
    if (!node) return null;
    const cls = getName(node, K.cls) === K.marker ? getName(node, K.hiddenClass) : getName(node, K.cls);
    const type = getName(node, K.cls) === K.marker ? getName(node, K.hiddenType) : getName(node, K.type);
    const name = getName(node, K.name);
    if (cls === checksum("Restart")) return "a spawn (restart)";
    if (cls === checksum("GenericNode") && type === checksum("Crown")) return "a crown (King of the Hill)";
    if (cls === checksum("GameObject") && type !== null) {
        for (const t of TEAMS) {
            if (type === checksum(`Flag_${t}`) || type === checksum(`Flag_${t}_Base`)) return "a CTF / team flag";
        }
    }
    for (const t of TEAMS)
        if (name === checksum(`TRG_CTF_${t}`) || name === checksum(`TRG_CTF_Restart_${t}`)) return "a CTF node";
    if (cls === checksum("RailNode") || cls === checksum("ClimbingNode")) return "a rail (geometry)";
    return null;
}

// --- the bake ---------------------------------------------------------------------------------------------------------

export interface LevelFiles {
    level: string;
    scene: Scene;
    col: ColFile | null;
    qb: Buffer;
    // the level's scripts .qb (<level>_scripts.qb - THUG2's own levels; null / absent: the triggers' scripts go into
    // `qb`, as the ported levels keep their scripts with their nodes)
    scripts?: Buffer | null;
    // Levels.qb (the overlay's copy) - the `level` record's structure (null / absent: not baked, reported)
    levels?: Buffer | null;
    // (prop packs) the level's textures and the packs its layout names (`prop` records), by name
    tex?: TexFile | null;
    packs?: ReadonlyMap<string, PackFiles>;
}
export interface PackFiles {
    scene: Scene;
    col: ColFile | null;
    tex: TexFile;
    // (EDCONTENT3) an object pack's sectors by the source level's sector each was cut from (its manifest's `sector
    // <hex> <name> <source>` lines: the source a name, or 0x<hex>)
    sources?: Map<number, number>;
}

// (EDCONTENT3) A pack manifest's sectors by their sources (prop_packs pack.ts makeObjectPack).
export function manifestSources(text: string): Map<number, number> {
    const out = new Map<number, number>();
    for (const line of text.split(/\r?\n/)) {
        const w = line.trim().split(/\s+/);
        if (w[0] !== "sector" || w.length < 4) continue;
        const source = /^0x[0-9a-f]{1,8}$/i.test(w[3]!) ? Number.parseInt(w[3]!.slice(2), 16) >>> 0 : checksum(w[3]!);
        out.set(source, Number.parseInt(w[1]!, 16) >>> 0);
    }
    return out;
}
export interface Baked {
    scene: Scene;
    col: ColFile | null;
    qb: Buffer;
    scripts: Buffer | null; // (the scripts .qb, when the triggers' scripts went into it)
    levels: Buffer | null; // (Levels.qb, when a `level` record set something in it)
    tex: TexFile | null; // (the level's textures, when prop packs' pieces added some)
    report: string[];
    warnings: string[];
    parity: string[];
    unsupported: string[];
}

export function nodeArrayName(file: QbFile, level: string): number {
    const wanted = checksum(`${level}_NodeArray`);
    if (file.globals.some(([k, v]) => k.value === wanted && Array.isArray(v))) return wanted;
    // (else the biggest top-level array of structures)
    let best: [number, number] = [0, -1];
    for (const [k, v] of file.globals) {
        if (Array.isArray(v) && v.length > best[1] && v.every((x) => x instanceof Struct)) best = [k.value, v.length];
    }
    return best[0];
}

export function bake(layout: Layout, files: LevelFiles, shared: Shared | null): Baked {
    const report: string[] = [];
    const warnings: string[] = [];
    const parity: string[] = [];
    const unsupported: string[] = [];
    const scene = files.scene;
    const col = files.col;
    const qbFile = new QbFile(files.qb, `${files.level}.qb`, true);
    const arrayName = nodeArrayName(qbFile, files.level);
    const nodesValue = qbFile.globals.find(([k]) => k.value === arrayName)?.[1];
    if (!Array.isArray(nodesValue)) throw new Error(`${files.level}.qb: no node array`);
    const array = new NodeArray(nodesValue, qbFile.globals);
    const label = (c: number): string => qbFile.names.get(c) ?? hex8(c);
    const breaks = (what: string): void => {
        if (shared) parity.push(`${what} - this breaks online parity`);
    };
    const nodeAt = (name: number, what: string): number => {
        const i = array.index(name);
        if (i < 0) warnings.push(`${what}: no node ${label(name)} in ${files.level}.qb - skipped`);
        return i;
    };

    // Scenery: sectors, clones, collision.
    const sectorAt = new Map(scene.sectors.map((s, i) => [s.checksum, i]));
    const colAt = new Map((col?.objects ?? []).map((o, i) => [o.checksum, i]));
    const dropSectors = new Set<number>();
    const dropCollision = new Set<number>();
    const loaded = new Map<number, Sector>(); // (the sources of clones as loaded)
    const loadedCol = new Map<number, ColObject>();
    // (prop packs - level_editor_props.h: the packs' sectors, as loaded at the origin; baked into the level's own scene
    // and collision where their `sector` / `clone` records put them, their materials and textures added)
    const packSectors = new Map<number, { pack: string; sector: Sector; col: ColObject | null }>();
    for (const id of layout.props) {
        const pack = files.packs?.get(id);
        if (!pack) {
            warnings.push(
                `prop pack ${id}: not found (thug2-decomp-props / the overlay's levels\\${id}) - its pieces skipped`,
            );
            continue;
        }
        for (const s of pack.scene.sectors) {
            packSectors.set(s.checksum, {
                pack: id,
                sector: s,
                col: pack.col?.objects.find((o) => o.checksum === s.checksum) ?? null,
            });
        }
    }
    const packsUsed = new Set<string>();
    for (const c of layout.clones) {
        const s = sectorAt.get(c.source);
        if (s !== undefined && !loaded.has(c.source)) loaded.set(c.source, cloneSector(scene.sectors[s]!, c.source));
        const o = colAt.get(c.source);
        if (o !== undefined && col && !loadedCol.has(c.source))
            loadedCol.set(c.source, cloneCollision(col.objects[o]!, c.source));
        const fromPack = s === undefined && o === undefined ? packSectors.get(c.source) : undefined;
        if (fromPack && !loaded.has(c.source)) {
            loaded.set(c.source, cloneSector(fromPack.sector, c.source));
            if (fromPack.col) loadedCol.set(c.source, cloneCollision(fromPack.col, c.source));
            packsUsed.add(fromPack.pack);
        }
    }
    // Shared collision (level_editor_shared_coll.h): a moved / hidden piece takes the faces of collision-only objects
    // that belong to it - gathered on the level as loaded, in the records' order (a face taken is off for the next).
    const sharedColl = col ? new SharedCollision(scene, col, qbFile.names) : null;
    const companions: { piece: number; faces: FaceCopy[]; placement: Placement | null; taken: boolean }[] = [];
    if (sharedColl) {
        for (const r of layout.sectors) {
            if (!r.hidden && isIdentity(r.placement)) continue;
            const taken = sharedColl.gather(r.checksum, true);
            if (taken.length)
                companions.push({
                    piece: r.checksum,
                    faces: taken,
                    placement: r.hidden ? null : r.placement,
                    taken: true,
                });
        }
        for (const c of layout.clones) {
            const mine = companions.find((x) => x.piece === c.source);
            // (copies of the faces: a copy's companion keeps the flags it was made with - map3's face edits go to the
            // pieces' own, as the game's set_taken_flags)
            const faces = mine ? mine.faces.map((f) => ({ ...f })) : sharedColl.gather(c.source, false);
            if (faces.length)
                companions.push({
                    piece: c.source,
                    faces,
                    placement: { ...c.placement, offset: { ...c.placement.offset }, scale: { ...c.placement.scale } },
                    taken: false,
                });
        }
    }
    // (map3) Collision faces' flags (level_editor_faces.h): by index in the collision object as loaded; a face a moved
    // piece's companion took along gets them there and keeps 0x10 itself (faces::emit_out -> set_taken_flags).
    let faceEdits = 0;
    for (const r of layout.faces) {
        const o = colAt.get(r.checksum);
        if (o === undefined || !col) {
            warnings.push(`faces of ${label(r.checksum)}: no collision object of that name - skipped`);
            continue;
        }
        const object = col.objects[o]!;
        for (const [face, flags] of r.faces) {
            const f = object.faces[face];
            if (!f) {
                warnings.push(`face ${face} of ${label(r.checksum)}: it has ${object.faces.length} faces - skipped`);
                continue;
            }
            let taken = false;
            for (const c of companions) {
                if (!c.taken) continue;
                for (const copy of c.faces) {
                    if (copy.origin?.object === r.checksum && copy.origin.face === face) {
                        copy.flags = flags;
                        taken = true;
                    }
                }
            }
            object.faces[face] = [taken ? flags | 0x10 : flags, f[1], f[2], f[3], f[4]];
            faceEdits++;
        }
        breaks(`collision faces of ${label(r.checksum)} changed (face flags)`);
    }
    if (faceEdits) report.push(`collision faces: ${faceEdits} faces' flags set (as the editor's Faces mode left them)`);
    let moved = 0;
    for (const r of layout.sectors) {
        const s = sectorAt.get(r.checksum);
        const o = colAt.get(r.checksum);
        if (s === undefined && o === undefined) {
            const fromPack = packSectors.get(r.checksum);
            if (fromPack) {
                // (a pack's own sector: hidden - not placed - leaves nothing; placed, it joins the level's scene)
                if (r.hidden) continue;
                const copy = cloneSector(fromPack.sector, r.checksum);
                placeSector(copy, r.placement);
                scene.sectors.push(copy);
                sectorAt.set(r.checksum, scene.sectors.length - 1);
                if (fromPack.col && col) {
                    const c = cloneCollision(fromPack.col, r.checksum);
                    placeCollision(c, r.placement);
                    col.objects.push(c);
                    colAt.set(r.checksum, col.objects.length - 1);
                }
                packsUsed.add(fromPack.pack);
                moved++;
                breaks(`a prop pack's piece ${label(r.checksum)} added`);
                continue;
            }
            warnings.push(`sector ${label(r.checksum)}: not in the level's scene or collision - skipped`);
            continue;
        }
        if (r.hidden) {
            dropSectors.add(r.checksum);
            if (array.index(r.checksum) >= 0) {
                warnings.push(
                    `scenery ${label(r.checksum)} hidden: left out of the files - its node stays (a script that ` +
                        "creates / kills it finds no sector)",
                );
            }
            dropCollision.add(r.checksum);
            breaks(`scenery ${label(r.checksum)} hidden (left out of the scene and collision)`);
            continue;
        }
        if (isIdentity(r.placement)) continue;
        if (s !== undefined) placeSector(scene.sectors[s]!, r.placement);
        if (o !== undefined && col) placeCollision(col.objects[o]!, r.placement);
        moved++;
        breaks(`scenery ${label(r.checksum)} moved / turned / scaled`);
    }
    let cloneCount = 0;
    const piecesBaked = new Set<string>(); // (EDSETS: the set pieces whose copies were made)
    const cloneNames = new Map<number, number>(); // (EDCONTENT: a copy's id in the game -> its baked sector's name)
    for (const c of layout.clones) {
        const source = loaded.get(c.source);
        const sourceCol = loadedCol.get(c.source);
        if (!source && !sourceCol) {
            warnings.push(`clone of ${label(c.source)}: no such sector - skipped`);
            continue;
        }
        // (EDSETS) a set's piece: named as the set names it (its node finds the sector by that name)
        const piece = layout.setPieces.find((x) => c.id !== 0 && checksum(x) === c.id);
        let n = cloneCount + 1;
        let name = piece !== undefined ? c.id : checksum(`ed_clone_${hex8(c.source)}_${n}`);
        if (piece !== undefined && (sectorAt.has(name) || colAt.has(name))) {
            warnings.push(`set piece ${piece}: the level has a sector of that name - baked as a plain copy`);
            name = checksum(`ed_clone_${hex8(c.source)}_${n}`);
        }
        const plain = name !== c.id || piece === undefined;
        while (plain && (sectorAt.has(name) || colAt.has(name))) name = checksum(`ed_clone_${hex8(c.source)}_${++n}`);
        if (plain) cloneCount = n;
        if (!plain) piecesBaked.add(piece!);
        if (c.id !== 0) cloneNames.set(c.id, name);
        if (source) {
            const copy = cloneSector(source, name);
            placeSector(copy, c.placement);
            scene.sectors.push(copy);
            sectorAt.set(name, scene.sectors.length - 1);
        }
        if (sourceCol && col) {
            const copy = cloneCollision(sourceCol, name);
            placeCollision(copy, c.placement);
            col.objects.push(copy);
            colAt.set(name, col.objects.length - 1);
        }
        array.names.set(name, plain ? `ed_clone_${hex8(c.source)}_${n}` : piece!);
        breaks(`a copy of scenery ${label(c.source)} added${plain ? "" : ` (set piece ${piece!})`}`);
    }
    // (EDCONTENT3) Things the game draws with the sector of their name (LevelObjects - src/editor/level_editor_scenery.h
    // sector_for_object): each new thing and each copy of one gets a copy of its source's sector and collision named as
    // it - the level's own of the source's name, or for another level's thing its object pack's - left where the source
    // has it (the object's own frame: the object's Pos and Angles place it).
    const objectSector = (name: number, source: number, pack: string | null, what: string): void => {
        if (sectorAt.has(name) || colAt.has(name)) {
            warnings.push(`${what}: the level has a sector of that name already - kept`);
            return;
        }
        let sector: Sector | undefined;
        let collision: ColObject | undefined;
        if (pack) {
            const files = packFiles.get(pack);
            const from = files?.sources?.get(source);
            sector = from === undefined ? undefined : files!.scene.sectors.find((x) => x.checksum === from);
            collision = from === undefined ? undefined : files!.col?.objects.find((o) => o.checksum === from);
            if (sector) packsUsed.add(pack);
        } else {
            const s = sectorAt.get(source);
            const o = colAt.get(source);
            sector = s === undefined ? undefined : scene.sectors[s];
            collision = o === undefined || !col ? undefined : col.objects[o];
        }
        if (!sector) {
            warnings.push(
                `${what}: no sector ${label(source)}${pack ? ` in ${pack}` : ""} to draw it with - not drawn`,
            );
            return;
        }
        scene.sectors.push(cloneSector(sector, name));
        sectorAt.set(name, scene.sectors.length - 1);
        if (collision && col) {
            col.objects.push(cloneCollision(collision, name));
            colAt.set(name, col.objects.length - 1);
        }
        objectSectors++;
    };
    let objectSectors = 0;
    const packFiles = files.packs ?? new Map<string, PackFiles>();
    const kLevelObject = checksum("LevelObject");
    const madeLevelObject = (m: MadeRecord): boolean =>
        m.fields.some((f) => f.key === K.cls && f.value?.checksum === kLevelObject);
    for (const m of layout.made)
        if (madeLevelObject(m)) objectSector(m.name, m.source, m.pack, `new thing ${label(m.name)}`);
    // (a copy's source: a level object of the level, a new thing - its sector made just above - or a copy made before
    // it, of either)
    for (const c of layout.copies) {
        let root = c.source;
        for (let n = 0; n < layout.copies.length; n++) {
            const up = layout.copies.find((x) => x.name === root);
            if (!up) break;
            root = up.source;
        }
        const i = array.index(root);
        const made = layout.made.find((m) => m.name === root);
        if ((i >= 0 && getName(array.nodes[i]!, K.cls) === kLevelObject) || (made && madeLevelObject(made)))
            objectSector(c.name, c.source, null, `copy ${label(c.name)} of ${label(c.source)}`);
    }
    if (objectSectors) report.push(`things drawn by their sectors: ${objectSectors} sectors added for them`);
    // (UX9) Raised / lowered ground pieces (tools/game/ground_pieces.ts): a new sector and collision object each, in
    // their material's piece's format; a pit's floor tiles left out.
    for (const g of layout.grounds) {
        const at = sectorAt.get(g.material);
        const made = at === undefined ? "its material's piece isn't in the scene" : groundSector(g, scene.sectors[at]!);
        const name = checksum(g.name);
        if (typeof made === "string" || sectorAt.has(name) || colAt.has(name)) {
            warnings.push(
                `ground ${g.name}: not baked - ${typeof made === "string" ? made : "a sector of that name is there already"}`,
            );
            continue;
        }
        scene.sectors.push(made.sector);
        sectorAt.set(name, scene.sectors.length - 1);
        if (col) {
            col.objects.push(made.collision);
            colAt.set(name, col.objects.length - 1);
        } else {
            warnings.push(`ground ${g.name}: the level has no collision file - drawn only`);
        }
        array.names.set(name, g.name);
        for (const tile of g.hides) {
            dropSectors.add(tile);
            dropCollision.add(tile);
        }
        report.push(
            `ground ${g.name}: ${g.lower ? "a pit" : "a platform"} ${Math.round(g.x1 - g.x0)} x ${Math.round(g.z1 - g.z0)}, ` +
                `${Math.round(g.height)} ${g.lower ? "deep" : "high"}, ramps ${g.ramps.join(",")}, ` +
                `${made.collision.faces.length} faces, material ${label(g.material)}` +
                (g.hides.length ? `, floor tiles left out: ${g.hides.map(label).join(", ")}` : ""),
        );
        breaks(`a ground piece ${g.name} added`);
    }
    // (EDCONTENT) Collision faces' terrain (level_editor_surfaces.h): as the face flags - by index in the collision
    // object as loaded; a face a moved piece's companion took along gets it there (set_taken_terrain), the original
    // keeps its own. A copy's faces: the copy's own collision object (its id in the game -> its baked name).
    let terrainFaces = 0;
    for (const r of layout.faceTerrains) {
        const o = colAt.get(cloneNames.get(r.checksum) ?? r.checksum);
        if (o === undefined || !col) {
            warnings.push(`face terrain of ${label(r.checksum)}: no collision object of that name - skipped`);
            continue;
        }
        const object = col.objects[o]!;
        for (const [face, terrain] of r.faces) {
            const f = object.faces[face];
            if (!f) {
                warnings.push(`face ${face} of ${label(r.checksum)}: it has ${object.faces.length} faces - skipped`);
                continue;
            }
            let taken = false;
            for (const c of companions) {
                if (!c.taken) continue;
                for (const copy of c.faces) {
                    if (copy.origin?.object === r.checksum && copy.origin.face === face) {
                        copy.terrain = terrain;
                        taken = true;
                    }
                }
            }
            if (!taken) object.faces[face] = [f[0], terrain, f[2], f[3], f[4]];
            terrainFaces++;
        }
        breaks(`collision faces of ${label(r.checksum)} changed (terrain)`);
    }
    if (terrainFaces) report.push(`collision faces: ${terrainFaces} faces' terrain set`);
    // (EDCONTENT) Meshes' surfaces: material, texture co-ordinates and vertex colours (bakeSurface).
    let surfaces = 0;
    const materials = new Set(scene.materials.map((m) => m.checksum));
    for (const r of layout.surfaces) {
        const at = sectorAt.get(cloneNames.get(r.sector) ?? r.sector);
        const mesh = at === undefined ? undefined : scene.sectors[at]!.meshes[r.mesh];
        if (!mesh) {
            warnings.push(`surface of ${label(r.sector)} mesh ${r.mesh}: no such mesh - skipped`);
            continue;
        }
        if (r.material !== 0 && !materials.has(r.material)) {
            warnings.push(
                `surface of ${label(r.sector)} mesh ${r.mesh}: material ${hex8(r.material)} isn't the level's - kept its own`,
            );
        }
        bakeSurface(mesh, { ...r, material: materials.has(r.material) ? r.material : 0 });
        surfaces++;
    }
    if (surfaces) report.push(`surfaces: ${surfaces} meshes' material / texture / colours changed`);
    if (col) {
        let faces = 0;
        companions.forEach((c, k) => {
            if (!c.placement) return;
            // (B30: more faces than a part holds - more parts, the first named as one part always was)
            companionParts(c.faces).forEach((part, p) => {
                const name = `ed_coll_${hex8(c.piece)}_${k + 1}${p ? `_${p + 1}` : ""}`;
                col.objects.push(companionObject(checksum(name), part, c.placement!));
                array.names.set(checksum(name), name);
            });
            faces += c.faces.length;
        });
        if (companions.length) {
            report.push(
                `shared collision: ${companions.length} pieces took ${faces} faces of collision-only objects along ` +
                    "(the originals switched off with face flag 0x10, as the editor does)",
            );
        }
    }
    // The editor's triggers (baked below): one whose name a level node or collision object has already isn't made (the
    // DLL skips "there already" too - a layout baked twice); a level trigger one stands in for (`replaces`) is off
    // while it's there (triggers::get_sync: through the walls module) - left out of the collision.
    const triggers = layout.triggers.filter((t) => {
        const c = checksum(t.spec.name);
        if (array.index(c) < 0 && !colAt.has(c)) return true;
        warnings.push(`trigger ${t.spec.name}: the level has a node / collision of that name already - not added`);
        return false;
    });
    const replaced = new Set(triggers.map((t) => t.spec.replaces).filter((c) => c !== 0));
    for (const c of replaced) {
        if (!colAt.has(c)) warnings.push(`a trigger replaces ${label(c)}: no collision object of that name`);
        else if (!layout.walls.some((w) => w.checksum === c && w.off)) {
            dropCollision.add(c);
            breaks(`level trigger ${label(c)} switched off (replaced by an editor trigger)`);
        }
    }
    for (const w of layout.walls) {
        const o = colAt.get(w.checksum);
        if (o === undefined || !col) {
            warnings.push(`wall ${label(w.checksum)}: no collision object of that name - skipped`);
            continue;
        }
        if (!isIdentity(w.placement)) {
            placeCollision(col.objects[o]!, w.placement);
            breaks(`collision ${label(w.checksum)} moved`);
        }
        if (w.off) {
            dropCollision.add(w.checksum);
            breaks(`collision ${label(w.checksum)} switched off (left out of the collision file)`);
        }
    }
    scene.sectors = scene.sectors.filter((s) => !dropSectors.has(s.checksum));
    if (col) col.objects = col.objects.filter((o) => !dropCollision.has(o.checksum));

    // Nodes: rails, objects, sets, links, terrains, hidden, dropped.
    for (const r of layout.rails) {
        const i = nodeAt(r.name, "rail");
        if (i < 0) continue;
        breaks(`rail point ${label(r.name)} ${r.hidden ? "hidden" : "moved"}`);
        if (r.hidden) {
            hideNode(array, i);
            array.linkNames.set(i, []);
            array.nodes.forEach((_, j) => {
                const links = linksOf(array, j);
                if (links.includes(r.name))
                    array.linkNames.set(
                        j,
                        links.filter((l) => l !== r.name),
                    );
            });
            warnings.push(
                `rail point ${label(r.name)} hidden: baked as the editor's hidden marker, the links to it cut`,
            );
            continue;
        }
        const node = array.edit(i);
        const pos = readVector(node, K.pos);
        if (!pos) {
            warnings.push(`rail point ${label(r.name)}: no pos= - skipped`);
            continue;
        }
        setVector(node, K.pos, applyPlacement(r.placement, pos));
    }
    // (an object's scale as loaded: a copy is made from its source's fields as loaded - the game's copy node - so a scale
    // baked into the source isn't the copy's)
    const scaleAsLoaded = new Map<number, QbValue | undefined>();
    for (const o of layout.objects) {
        const i = nodeAt(o.id, "object");
        if (i < 0) continue;
        const node = array.edit(i);
        if (!scaleAsLoaded.has(i)) scaleAsLoaded.set(i, node.get(K.scale));
        setVector(node, K.pos, o.pos);
        const { angles, tilted } = anglesOfRows(o.rows);
        if (tilted) warnings.push(`object ${label(o.id)} is tilted: only its heading is baked`);
        setVector(node, K.angles, angles);
        const kind = nodeKind(node);
        if (kind) breaks(`${kind} ${label(o.id)} moved`);
        if (bakeObjectScale(node, o.scale, `object ${label(o.id)}`, warnings, report)) {
            array.remember("scale");
            if (kind) breaks(`${kind} ${label(o.id)} scaled`);
        }
    }
    // (EDCONTENT) New things from the game's definitions (level_editor_library.h): a node each of the fields the record
    // carries, its name, place and heading, CreatedAtStart, and ed_made - the edited copy's load loads their animations
    // and textures before its node array's objects are made (library::load_assets_of_array). Before the copies (round
    // EDPROOF5): a copy may name a new thing as its source (make_rules::object_records_order, as the editor's load).
    for (const m of layout.made) {
        if (array.index(m.name) >= 0) {
            warnings.push(`new thing ${label(m.name)}: the level has a node of that name already - not added`);
            continue;
        }
        array.append(madeNode(array, m));
        const kind = nodeKind(array.nodes[array.nodes.length - 1]!);
        breaks(`new ${kind ?? "thing"} ${label(m.name)} (from ${m.level}) added`);
    }
    if (layout.made.length) report.push(`new things: ${layout.made.length} from the game's definitions`);
    for (const c of layout.copies) {
        const i = nodeAt(c.source, "copy");
        if (i < 0) continue;
        const copy = new Struct(array.nodes[i]!.entries.filter(([k]) => k?.value !== K.name).map(([k, v]) => [k, v]));
        copy.entries.unshift([new Name(K.name), new Name(c.name)]);
        // (where the source was as the level has it - a new thing, appended above, where its record puts it)
        const from = readVector(array.level[i] ?? array.nodes[i]!, K.pos) ?? { x: 0, y: 0, z: 0 };
        shiftParticle(array, copy, { x: c.pos.x - from.x, y: c.pos.y - from.y, z: c.pos.z - from.z });
        setVector(copy, K.pos, c.pos);
        setVector(copy, K.angles, anglesOfRows(c.rows).angles);
        if (scaleAsLoaded.has(i)) {
            const loaded = scaleAsLoaded.get(i);
            copy.entries = copy.entries.filter(([k]) => k?.value !== K.scale);
            if (loaded !== undefined) copy.entries.push([new Name(K.scale), loaded]);
        }
        if (bakeObjectScale(copy, c.scale, `copy ${label(c.name)} of ${label(c.source)}`, warnings, report))
            array.remember("scale");
        array.append(copy);
        const kind = nodeKind(copy);
        breaks(`a copy of ${kind ?? "object"} ${label(c.source)} added`);
    }
    let fields = 0;
    // (EDSETS, F5) an added node's field edits: after the added nodes are appended (below)
    const addedNames = new Set([
        ...layout.nodes.map((r) => checksum(r.name)),
        ...layout.points.map((p) => checksum(p.name)),
    ]);
    const applySet = (s: Layout["sets"][number]): void => {
        const i = nodeAt(s.name, "set");
        if (i < 0) return;
        const node = array.edit(i);
        const kind = nodeKind(node);
        if (s.pos || s.angles) {
            // (a particle system's emitter places move and turn with it, its boxes turn - level_editor_entities.h)
            const was = readVector(node, K.pos);
            const wasAngles = readVector(node, K.angles) ?? { x: 0, y: 0, z: 0 };
            const pos = s.pos ?? was;
            if (was && pos) placeParticle(array, node, was, wasAngles.y, pos, (s.angles ?? wasAngles).y);
        }
        if (s.pos) setVector(node, K.pos, s.pos);
        if (s.angles) setVector(node, K.angles, s.angles);
        if ((s.pos || s.angles) && kind) breaks(`${kind} ${label(s.name)} moved / turned`);
        for (const f of s.fields) {
            array.remember(f.keyText);
            for (const t of f.value?.nameTexts ?? []) array.remember(t);
            if (f.key === K.links) {
                array.linkNames.set(i, f.value?.names ?? []);
                continue;
            }
            if (setField(array, node, f.key, f.removed ? null : (f.value ?? null))) fields++;
            else
                warnings.push(
                    `${label(s.name)}.${f.keyText ?? hex8(f.key)}: a shared structure's flag - not switched off`,
                );
            if (kind) breaks(`${kind} ${label(s.name)}: field ${f.keyText ?? hex8(f.key)} changed`);
        }
    };
    for (const s of layout.sets) if (!addedNames.has(s.name)) applySet(s);
    for (const t of layout.terrains) {
        const i = nodeAt(t.name, "terrain");
        if (i < 0) continue;
        const node = array.edit(i);
        node.entries = node.entries.filter(([k]) => k?.value !== K.terrain);
        node.entries.push([new Name(K.terrain), new Name(checksum(t.terrain))]);
        array.remember(t.terrain);
        breaks(`rail ${label(t.name)}'s terrain changed`);
    }
    for (const f of layout.facings) {
        const i = nodeAt(f.name, "facing");
        if (i < 0) continue;
        setVector(array.edit(i), K.angles, { x: 0, y: f.facing, z: 0 });
        breaks(`ladder ${label(f.name)} turned`);
    }
    let flat = 0;
    for (const name of layout.grindFlat) {
        const i = nodeAt(name, "grindflat");
        if (i < 0) continue;
        const node = array.edit(i);
        if (!node.entries.some(([k, v]) => k === null && v instanceof Name && v.value === K.grindFlat))
            node.entries.push([null, new Name(K.grindFlat)]);
        array.remember(GRIND_FLAT);
        flat++;
        breaks(`rail ${label(name)} grindable on flat ground`);
    }
    // (map3) Scenery trick-object clusters (level_editor_clusters.h): the piece's node's own TrickObject + Cluster=, or
    // taken out (a shared structure's TrickObject stays: warned - the game takes it out of the manager at run time).
    for (const m of layout.clusters) {
        const i = nodeAt(m.sector, "cluster");
        if (i < 0) continue;
        const node = array.edit(i);
        if (m.trick) {
            setField(array, node, K.trickObject, { kind: "flag", on: true });
            setField(array, node, K.cluster, { kind: "name", checksum: m.cluster });
            array.remember("TrickObject");
            array.remember("Cluster");
            report.push(`scenery ${label(m.sector)}: a trick object of cluster ${label(m.cluster)}`);
        } else {
            setField(array, node, K.cluster, null);
            if (!setField(array, node, K.trickObject, { kind: "flag", on: false }))
                warnings.push(
                    `scenery ${label(m.sector)}: its TrickObject is a shared structure's - not taken out (the game ` +
                        "takes it out of the trick object manager when the edited copy loads)",
                );
            else report.push(`scenery ${label(m.sector)}: not a trick object`);
        }
        breaks(`scenery ${label(m.sector)}'s trick-object cluster changed (graffiti / trick-object goals)`);
    }
    for (const h of layout.hidden) {
        const i = nodeAt(h, "hide");
        if (i < 0) continue;
        const kind = nodeKind(array.nodes[i]);
        hideNode(array, i);
        if (kind) breaks(`${kind} ${label(h)} hidden (the crowns after a hidden crown each move up a number)`);
    }
    for (const d of layout.dropped) {
        const i = nodeAt(d, "drop");
        if (i < 0) continue;
        hideNode(array, i);
        breaks(`chain point ${label(d)} deleted`);
    }

    // Added nodes and points (after the level's: its indexes stay), crowns in the layout's order.
    const added = applyCrownOrder(layout.nodes, layout.crownOrder);
    for (const r of added) {
        if (array.index(checksum(r.name)) >= 0) {
            warnings.push(`node ${r.name}: the level has a node of that name already - not added`);
            continue;
        }
        const node = addedNode(array, r);
        array.append(node);
        const kind = nodeKind(node);
        if (kind) breaks(`${kind} ${r.name} added`);
        const sound = layout.emitters.find((e) => e.name === checksum(r.name) && e.sound !== 0);
        if (same(r.cls, "EmitterObject") && !sound)
            warnings.push(`sound emitter ${r.name}: silent until a script plays on it`);
    }
    for (const p of layout.points) {
        if (array.index(checksum(p.name)) >= 0) {
            warnings.push(`point ${p.name}: the level has a node of that name already - not added`);
            continue;
        }
        const i = array.append(addedPoint(array, p));
        array.linkNames.set(i, p.links);
        if (p.cls === "RailNode") breaks(`rail point ${p.name} added`);
        if (p.cls === "ClimbingNode") breaks(`${p.type === "Ledge" ? "ledge" : "ladder"} point ${p.name} added`);
        if (p.cls === "RailNode" && p.grindFlat) flat++;
    }
    for (const s of layout.sets) if (addedNames.has(s.name)) applySet(s);
    // (EDSETS) The sets: each piece's LevelGeometry node; the members of a set that starts off without CreatedAtStart.
    for (const piece of layout.setPieces) {
        if (!piecesBaked.has(piece)) {
            warnings.push(`set piece ${piece}: no copy of that name in the layout - skipped`);
            continue;
        }
        if (array.index(checksum(piece)) >= 0) {
            warnings.push(`set piece ${piece}: the level has a node of that name already - not added`);
            continue;
        }
        const node = new Struct([
            [new Name(K.pos), v3({ x: 0, y: 0, z: 0 })],
            [new Name(K.angles), v3({ x: 0, y: 0, z: 0 })],
            [new Name(K.name), new Name(checksum(piece))],
            [new Name(K.cls), new Name(checksum("LevelGeometry"))],
            [null, new Name(K.createdAtStart)],
        ]);
        array.remember(piece);
        array.remember("LevelGeometry");
        array.append(node);
    }
    for (const set of layout.nodeSets) {
        const members = [
            ...layout.setPieces.filter((x) => piecesBaked.has(x)),
            ...layout.nodes.map((r) => r.name),
            ...layout.points.map((p) => p.name),
        ].filter((x) => setOfName(x, layout.nodeSets) === set.name);
        if (!set.startsOn) {
            for (const member of members) {
                const i = array.index(checksum(member));
                if (i < array.original) continue; // (only the layout's own nodes)
                const node = array.edit(i);
                node.entries = node.entries.filter(
                    ([k, v]) => !(k === null && v instanceof Name && v.value === K.createdAtStart),
                );
            }
        }
        breaks(
            `set ${set.name} (${members.length} members) ${set.startsOn ? "there at the start" : "made by its goal's create"}`,
        );
    }
    // (the feature map) Rail speed-ups and gap ends on a node: each node's TriggerScript the node's one editor script
    // (node_scripts: its own script called first, then the speed-up, then the gap ends - made after the triggers).
    const mapScripts: [number, Buffer][] = [];
    const mapNames = new Map<number, string>();
    const nodeParts = new Map<number, { speed: Buffer[]; gaps: Buffer[] }>();
    const partsOf = (node: number) => {
        const known = nodeParts.get(node);
        if (known) return known;
        const parts = { speed: [] as Buffer[], gaps: [] as Buffer[] };
        nodeParts.set(node, parts);
        return parts;
    };
    const speedUps = [
        ...layout.points.filter((p) => p.speed > 0).map((p) => ({ name: checksum(p.name), rate: p.speed })),
        ...layout.railSpeeds,
    ];
    for (const s of speedUps) {
        if (nodeAt(s.name, "speed") < 0) continue;
        partsOf(s.name).speed = [MapFeatures.speedPart(Math.fround(s.rate))];
        report.push(`rail point ${label(s.name)}: a speed-up, +${(s.rate * 100).toFixed(1)}% a frame climbing it`);
    }
    if (speedUps.length) {
        mapScripts.push([checksum(MapFeatures.RAIL_SPEED), MapFeatures.RAIL_SPEED_BODY]);
        mapScripts.push([checksum(MapFeatures.RAIL_SPEED_LOOP), MapFeatures.RAIL_SPEED_LOOP_BODY]);
        for (const n of MapFeatures.RAIL_SPEED_NAMES) mapNames.set(checksum(n), n);
    }
    // (the feature map) Proximity nodes: their scripts (TriggerScript - nearby_zone_add_node reads it at the load) and spheres.
    for (const e of layout.proxims) {
        const i = nodeAt(e.node, "proxim");
        if (i < 0) continue;
        const node = i < array.original ? array.edit(i) : array.nodes[i]!;
        const own = lookUpName(array, node, K.triggerScript) ?? 0;
        if (e.enter || e.exit) {
            const script = MapFeatures.proximScriptName(e.node);
            node.entries = node.entries.filter(([k]) => k?.value !== K.triggerScript);
            node.entries.push([new Name(K.triggerScript), new Name(checksum(script))]);
            array.remember("TriggerScript");
            array.remember(script);
            mapScripts.push([
                checksum(script),
                MapFeatures.proximBody(Triggers.checksumOf(e.enter), Triggers.checksumOf(e.exit), own),
            ]);
            mapNames.set(checksum(script), script);
            for (const n of [e.enter, e.exit, "Inside"]) if (n && Triggers.validName(n)) mapNames.set(checksum(n), n);
        }
        let radius = e.radius;
        if (e.shape === "box") {
            // (the game's box shape is the box of a sector named like the node: a sphere around the game's box instead)
            const half = Math.hypot(e.size.x, e.size.y, e.size.z) / 2;
            radius = Math.hypot(e.offset.x, e.offset.y, e.offset.z) + half;
            warnings.push(
                `proximity node ${label(e.node)}: its box (${e.size.x},${e.size.y},${e.size.z}) is the game's alone - baked ` +
                    `as a sphere of radius ${radius.toFixed(0)} around it (the game takes a box shape from a sector)`,
            );
        }
        if (e.shape) {
            node.entries = node.entries.filter(([k]) => k?.value !== K.shape && k?.value !== K.radius);
            node.entries.push([new Name(K.shape), new Name(checksum("Sphere"))]);
            node.entries.push([new Name(K.radius), new Float(radius)]);
            array.remember("Shape");
            array.remember("Sphere");
            array.remember("Radius");
        }
        report.push(
            `proximity node ${label(e.node)}:${e.enter ? ` in ${e.enter}` : ""}${e.exit ? ` out ${e.exit}` : ""}` +
                `${e.shape ? ` sphere ${radius.toFixed(0)}` : ""}`,
        );
    }
    // (map3) Camera nodes (level_editor_cameras.h): appended as the game's overlay has them.
    for (const c of layout.cameras) {
        if (array.index(checksum(c.name)) >= 0) {
            warnings.push(`camera ${c.name}: the level has a node of that name already - not added`);
            continue;
        }
        array.append(cameraNode(c));
        for (const n of [c.name, ...CAMERA_NODE_NAMES]) array.remember(n);
        report.push(`camera ${c.name}: a GenericNode (Type ed_camera) at ${c.pos.x},${c.pos.y},${c.pos.z}`);
    }
    // (level_editor_entities.h) path speeds and emitters' sounds: node fields only this project's DLL reads (it reads them
    // when the level loads, as it plays the layout's records); an emitter's radius: its Radius.
    const own = (node: Struct, key: number, value: QbValue): void => {
        node.entries = node.entries.filter(([k]) => k?.value !== key);
        node.entries.push([new Name(key), value]);
    };
    for (const s of layout.speeds) {
        const i = nodeAt(s.name, "speed");
        if (i < 0) continue;
        own(array.edit(i), K.edPathSpeed, new Float(s.mph));
        array.remember("ed_path_speed");
        warnings.push(
            `${label(s.name)}: path speed ${s.mph} mph as the field ed_path_speed - only this project's DLL reads it ` +
                "(Obj_SetPathVelocity when the object is made); a level script setting its own speed later wins",
        );
    }
    for (const e of layout.emitters) {
        const i = nodeAt(e.name, "emitter");
        if (i < 0) continue;
        const node = array.edit(i);
        if (e.radius > 0) {
            own(node, K.radius, new Float(e.radius));
            array.remember("Radius");
        }
        if (e.sound !== 0) {
            own(node, K.edSound, new Name(e.sound));
            own(node, K.edVolume, new Float(e.volume));
            array.remember("ed_sound");
            array.remember("ed_volume");
            warnings.push(
                `sound emitter ${label(e.name)}: its sound ${label(e.sound)} as the fields ed_sound / ed_volume - only ` +
                    "this project's DLL plays it",
            );
        }
    }
    if (flat)
        warnings.push(
            `${flat} rail point(s) grindable on flat ground: the node flag ${GRIND_FLAT} - only this project's DLL ` +
                "reads it (the game itself grinds them only where its RailClear allows)",
        );
    for (const l of layout.links) {
        const i = nodeAt(l.name, "links");
        if (i < 0) continue;
        array.linkNames.set(i, l.links);
        const kind = nodeKind(array.nodes[i]);
        if (kind) breaks(`${kind} ${label(l.name)} relinked`);
    }
    // links= by name -> indexes.
    for (const [i, names] of array.linkNames) {
        const node = i < array.original ? array.edit(i) : array.nodes[i]!;
        const indexes: number[] = [];
        for (const n of names) {
            const at = array.index(n);
            if (at < 0)
                warnings.push(
                    `${label(getName(node, K.name) ?? 0)}: links to ${label(n)}, which isn't a node - dropped`,
                );
            else indexes.push(at);
        }
        node.entries = node.entries.filter(([k]) => k?.value !== K.links);
        if (indexes.length) node.entries.push([new Name(K.links), indexes]);
    }

    if (layout.crownOrder.length) breaks("the added crowns reordered");
    for (const lock of layout.locks) report.push(`lock ${lock.kind} ${label(lock.id)}: ignored (an editor-only aid)`);
    // Level properties: the level's structure in Levels.qb.
    let levels: Buffer | null = null;
    const level = layout.level;
    if (Object.keys(level).length) {
        if (level.start) {
            warnings.push(
                `level start ${label(level.start)}: not baked - Levels.qb has no key for it (the game puts the skater ` +
                    "there with ResetSkaters once the edited copy is up); the level starts where it always did",
            );
        }
        const values = levelStructureValues(level);
        if (values.length && !files.levels) {
            warnings.push(
                `level properties not baked (no Levels.qb read - the overlay's scripts\\game\\Levels.qb): ${values
                    .map(([k, v]) => `${k}=${describeValue(v)}`)
                    .join(", ")}`,
            );
        } else if (values.length) {
            const done = bakeLevelProps(files.levels!, files.level, values);
            levels = done.levels;
            report.push(...done.report);
            warnings.push(...done.warnings);
        }
    }

    // The editor's triggers: a node, a trigger box in the collision, a script in the level's scripts .qb each.
    const scripts: [number, Buffer][] = [];
    const scriptNames = new Map<number, string>();
    const specs = triggers.map((t) => t.spec);
    let triggerCount = 0;
    triggers.forEach((t, k) => {
        const spec = t.spec;
        if (array.index(checksum(spec.name)) >= 0) {
            warnings.push(`trigger ${spec.name}: a node the layout added has that name - not added`);
            return;
        }
        array.append(Triggers.triggerNode(spec));
        array.remember(spec.name);
        for (const n of Triggers.NODE_NAMES) array.remember(n);
        array.remember(Triggers.scriptName(spec));
        // (a teleport's exit: a node only - no box)
        if (Triggers.hasCollision(spec)) {
            if (col) col.objects.push(Triggers.triggerCollision(spec));
            else warnings.push(`trigger ${spec.name}: the level has no collision file - its box isn't made`);
        }
        scripts.push([checksum(Triggers.scriptName(spec)), Triggers.body(spec)]);
        for (const [c, n] of Triggers.scriptNames(spec, true)) scriptNames.set(c, n);
        if (spec.on) {
            const on = Triggers.checksumOf(spec.on);
            if (nodeAt(on, `trigger ${spec.name} on`) >= 0) {
                partsOf(on).gaps.push(Triggers.body(spec));
                report.push(`trigger ${spec.name}: on ${label(on)}'s TriggerScript (its own script called first)`);
            }
        }
        triggerCount++;
        const why = Triggers.problem(spec);
        if (why) warnings.push(`trigger ${spec.name} (${Triggers.KIND_NAMES[spec.kind]}): does nothing - ${why}`);
        if ((spec.kind === "gapstart" || spec.kind === "gapend") && Triggers.partner(specs, k) < 0) {
            warnings.push(`trigger ${spec.name}: gap ${spec.gap} has no ${spec.kind === "gapstart" ? "end" : "start"}`);
        }
        report.push(
            `trigger ${spec.name}: ${describeTrigger(spec)}` +
                (spec.exit ? " - also on leaving it (exit=1: its box's faces doubled, the copies facing in)" : ""),
        );
        breaks(`trigger ${spec.name} (${spec.kind}${spec.gap ? `, gap ${spec.gap}` : ""}) added`);
    });
    // The nodes' editor scripts (speed-ups, gap ends on a node): one per node, its own script called first.
    for (const [name, parts] of nodeParts) {
        const i = array.index(name);
        if (i < 0) continue;
        const node = i < array.original ? array.edit(i) : array.nodes[i]!;
        const own = lookUpName(array, node, K.triggerScript) ?? 0;
        const script = MapFeatures.nodeScriptName(name);
        if (own === checksum(script)) continue; // (baked again over its own output: there already)
        node.entries = node.entries.filter(([k]) => k?.value !== K.triggerScript);
        node.entries.push([new Name(K.triggerScript), new Name(checksum(script))]);
        array.remember("TriggerScript");
        array.remember(script);
        mapScripts.push([checksum(script), MapFeatures.nodeScriptBody(own, [...parts.speed, ...parts.gaps])]);
        mapNames.set(checksum(script), script);
    }
    scripts.push(...mapScripts); // (the feature map's: speed-ups, proximity nodes, the nodes' editor scripts)
    for (const [c, n] of mapNames) scriptNames.set(c, n);
    // (UX5: note pins - layout.notes - are editor only: nothing is baked of them and nothing is said)
    // (UX7: linked copies - layout.linkGroups - are baked as the plain copies their clone / copy records already are)
    for (const u of layout.unknown) {
        unsupported.push(`unsupported record "${u.kind}" (line ${u.line}): not baked - ${u.text}`);
        if (shared)
            parity.push(
                `unsupported record "${u.kind}" (line ${u.line}) may change triggers / gaps - check online parity by hand`,
            );
    }

    // The node array written back: unchanged nodes keep their bytes.
    const elements: Element[] = array.nodes.map((n, i) =>
        i < array.original && !array.changed.has(i) ? { keep: i } : { value: n },
    );
    let qb = replaceGlobalArray(files.qb, arrayName, elements, array.names, true);
    // The triggers' scripts: into the level's scripts .qb, else (the ported levels) the node array's.
    let scriptsQb: Buffer | null = null;
    if (scripts.length && files.scripts) scriptsQb = putScripts(files.scripts, scripts, scriptNames);
    else if (scripts.length) qb = putScripts(qb, scripts, scriptNames);
    report.push(
        `${files.level}: ${moved} sectors moved, ${dropSectors.size} hidden, ${cloneCount} copies, ${layout.walls.length} walls, ` +
            `${array.changed.size} level nodes changed (${fields} fields), ${array.nodes.length - array.original} nodes added ` +
            `(${triggerCount} triggers: node, box, script${scripts.length ? ` in ${files.scripts ? "the level's scripts .qb" : `${files.level}.qb`}` : ""})`,
    );
    // The prop packs' materials and textures the placed pieces need (those the level hasn't of the same checksum).
    let tex: TexFile | null = null;
    if (packsUsed.size) {
        const haveMaterials = new Set(scene.materials.map((m) => m.checksum));
        tex = files.tex ? { ...files.tex, textures: [...files.tex.textures] } : null;
        const haveTextures = new Set((tex?.textures ?? []).map((t) => t.checksum));
        for (const id of packsUsed) {
            const pack = files.packs!.get(id)!;
            for (const m of pack.scene.materials) {
                if (!haveMaterials.has(m.checksum)) {
                    scene.materials.push(m);
                    haveMaterials.add(m.checksum);
                }
            }
            for (const t of pack.tex.textures) {
                if (tex && !haveTextures.has(t.checksum)) {
                    tex.textures.push(t);
                    haveTextures.add(t.checksum);
                }
            }
        }
        if (!tex) warnings.push("prop packs: the level has no .tex.xbx read - the pieces' textures not added");
        report.push(`prop packs: ${[...packsUsed].join(", ")} - their placed pieces baked into the level's scene`);
    }
    return { scene, col, qb, scripts: scriptsQb, levels, tex, report, warnings, parity, unsupported };
}

function describeTrigger(s: Triggers.TriggerSpec): string {
    const at = `at ${s.pos.x},${s.pos.y},${s.pos.z} size ${s.size.x},${s.size.y},${s.size.z}`;
    switch (s.kind) {
        case "kill":
            return `kill zone${s.water ? " (water)" : ""} -> ${s.target || "?"} ${at}`;
        case "teleport":
            return `teleport -> ${s.target || "?"}${s.keep ? " (heading kept)" : ""} ${at}`;
        case "booster":
            return `booster speed ${s.strength}${s.along ? " (its direction kept)" : ` along yaw ${s.yaw}`} ${at}`;
        case "exit":
            return `teleport exit (a node, no box) ${at}`;
        case "script":
            return `runs ${s.script || "?"} ${at}`;
        case "gapstart":
            return `gap start ${s.gap} [${s.flags.join(", ")}] ${at}`;
        case "gapend":
            return `gap end ${s.gap} "${Triggers.cleanText(s.text)}" (${s.score}) ${at}`;
        case "boost":
            return `jump boost (trigger_jump_boost speed=${s.strength}) ${at}`;
        case "break":
            return `breakable ${s.target || "?"} (shatters when hit${s.sound ? `, ${s.sound}` : ""}; its collision left out) ${at}`;
        case "camera":
            return `camera ${s.target || "?"} for ${Triggers.clampSeconds(s.seconds)} s (LevelEditor_PlayCamera - needs this project's DLL) ${at}`;
    }
}

// --- level properties (level_editor_level_props.h) ----------------------------------------------------------------------

// level_props::structure_values (the game's order and ranges: Channel 0..255, Distance 0..100000) and name=.
export function levelStructureValues(level: LevelProps): [string, QbValue][] {
    const channel = (v: number): number => Math.max(0, Math.min(255, v));
    const distance = (v: number): number => Math.max(0, Math.min(100000, v));
    const out: [string, QbValue][] = [];
    if (level.name) out.push(["name", level.name]);
    if (level.tod && (TOD_STATES as readonly string[]).includes(level.tod))
        out.push(["tod_state", new Name(checksum(level.tod))]);
    if (level.time === 0 || level.time === 1) out.push(["tod_manager_active", level.time]);
    // (map4) The ambient light and fog as our own keys, ed_ambient=[r g b] / ed_fog=[r g b alpha distance]: THUG2 reads no
    // level structure's ambient_* / fog_* (only the time-of-day manager's states have them); the game reads these once the
    // level is up and puts them over the manager's (level_editor_level_props.h) - as level_props::structure_values.
    if (level.ambient) out.push(["ed_ambient", level.ambient.map(channel)]);
    if (level.fog) out.push(["ed_fog", [...level.fog.slice(0, 4).map(channel), distance(level.fog[4])]]);
    if (level.sky && validSky(level.sky)) out.push(["sky", level.sky]); // (map3: the sky scene load_level loads)
    // (presets: level flags - load_level's own keys, floats as the stock levels write them)
    if (level.fall !== undefined) out.push(["uber_frig_height", new Float(Math.max(50, Math.min(10000, level.fall)))]);
    if (level.sun) out.push(["sun_theta", level.sun.map((a) => new Float(Math.max(0, Math.min(360, a))))]);
    return out;
}

function describeValue(v: QbValue): string {
    if (v instanceof Name) return TOD_STATES.find((t) => checksum(t) === v.value) ?? hex8(v.value);
    if (v instanceof Vector) return `(${v.values.join(", ")})`;
    if (v instanceof Float) return String(v.value);
    if (Array.isArray(v)) return `[${v.map(describeValue).join(" ")}]`;
    return typeof v === "string" ? `"${v}"` : String(v);
}

// The level's structures in Levels.qb: Level_<level>, else those whose level= is the level's name.
export function levelStructures(levels: Buffer, level: string): { name: number; text: string }[] {
    const file = new QbFile(levels, "Levels.qb", true);
    const own = checksum(`Level_${level}`);
    const structs = file.globals.filter(([, v]) => v instanceof Struct) as [Name, Struct][];
    const named = structs.find(([k]) => k.value === own);
    if (named) return [{ name: own, text: `Level_${level}` }];
    return structs
        .filter(([, v]) => {
            const text = v.get(checksum("level"));
            return typeof text === "string" && same(text, level);
        })
        .map(([k]) => ({ name: k.value, text: file.names.get(k.value) ?? hex8(k.value) }));
}

// The values set in the level's structure(s), every other byte of Levels.qb kept.
export function bakeLevelProps(
    levels: Buffer,
    level: string,
    values: readonly [string, QbValue][],
): { levels: Buffer | null; report: string[]; warnings: string[] } {
    const targets = levelStructures(levels, level);
    if (!targets.length)
        return { levels: null, report: [], warnings: [`level properties: no structure for ${level} in Levels.qb`] };
    const names = new Map<number, string>();
    for (const [k, v] of values) {
        names.set(checksum(k), k);
        if (v instanceof Name) names.set(v.value, describeValue(v));
    }
    let out = levels;
    for (const t of targets)
        out = setStructEntries(
            out,
            t.name,
            values.map(([k, v]) => [checksum(k), v]),
            names,
        );
    const what = values.map(([k, v]) => `${k}=${describeValue(v)}`).join(" ");
    const warnings =
        targets.length > 1
            ? [`level properties: ${targets.length} structures have level="${level}" - set in each`]
            : [];
    return { levels: out, report: [`Levels.qb: ${targets.map((t) => t.text).join(", ")} ${what}`], warnings };
}

// --- files and the command line ---------------------------------------------------------------------------------------

// A script file of the game as the .qb bytes the game runs, whichever way it is there: `<stem>.qb` (any case), else -
// on a game unpacked to TypeScript (tools/qbjs/unpack_game.ts) - its `<stem>.ts` and `.json` compiled back (core
// qbts/compile_qb.ts; translation tokens from the game's Data\lang tables). Null when neither is in `folder`.
export type ScriptFile = { path: string; bytes: Buffer };
export function readScriptFile(
    folder: string,
    stem: string,
    text: ((token: string) => string | undefined) | null,
): ScriptFile | null {
    if (!fs.existsSync(folder)) return null;
    const names = fs.readdirSync(folder);
    const named = (ext: string): string | undefined => names.find((f) => same(f, `${stem}${ext}`));
    const qb = named(".qb");
    if (qb) return { path: path.join(folder, qb), bytes: fs.readFileSync(path.join(folder, qb)) };
    const ts = named(".ts");
    if (!ts) return null;
    const json = named(".json");
    const file = path.join(folder, ts);
    const bytes = compileQb(
        fs.readFileSync(file, "utf8"),
        json ? fs.readFileSync(path.join(folder, json), "utf8") : null,
        { file, ...(text ? { text } : {}) },
    );
    return { path: path.join(folder, `${ts.slice(0, -".ts".length)}.qb`), bytes };
}

// The game's English text for a translation token (Data\lang\en.json - an unpacked game's), null when it has none.
export function gameText(game: string): ((token: string) => string | undefined) | null {
    let root: string;
    try {
        root = gameRoot(game);
    } catch {
        return null;
    }
    const en = readTables(root).en;
    return en ? (token: string): string | undefined => en[token] : null;
}

// A file of a level where the game reads it from: the data overlay's levels\<level>, else Data\levels\<level> (a
// level whose scripts the overlay changes has its scene, collision and textures in Data still). Null: in neither.
export function levelFile(game: string, level: string, file: string): string | null {
    for (const root of [path.join(game, OVERLAY, "levels"), path.join(game, "Data", "levels")]) {
        const folder = path.join(root, level);
        if (!fs.existsSync(folder)) continue;
        const found = fs.readdirSync(folder).find((f) => same(f, file));
        if (found) return path.join(folder, found);
    }
    return null;
}

// Whether a folder holds a script file `<stem>` either way (readScriptFile).
const hasScript = (folder: string, stem: string): boolean =>
    fs.existsSync(folder) && fs.readdirSync(folder).some((f) => same(f, `${stem}.qb`) || same(f, `${stem}.ts`));

export function findLevelDir(game: string, level: string | null, scene: number): { dir: string; level: string } | null {
    for (const root of [path.join(game, OVERLAY, "levels"), path.join(game, "Data", "levels")]) {
        if (!fs.existsSync(root)) continue;
        for (const name of fs.readdirSync(root)) {
            const match = level ? same(name, level) : checksum(name) === scene;
            if (match && hasScript(path.join(root, name), name)) return { dir: path.join(root, name), level: name };
        }
    }
    return null;
}

// The level's scripts file (<level>_scripts - Levels.qb's level_qb for THUG2's own levels): in the folder the level
// is read from, else its Data\levels folder; null when it has none (the ported levels' scripts are in <level>.qb).
export function findScriptsQb(
    game: string,
    dir: string,
    level: string,
    text: ((token: string) => string | undefined) | null = null,
): ScriptFile | null {
    for (const folder of [dir, path.join(game, "Data", "levels", level)]) {
        const file = readScriptFile(folder, `${level}_scripts`, text);
        if (file) return file;
    }
    return null;
}

// Levels.qb: the data overlay's (scripts\game\Levels.qb - what the game reads while the overlay is there), else the
// game's loose Data\scripts\game\Levels.qb; null when neither is there.
// (EDCONTENT3) The packs a layout needs: its `prop` records' and its new things' object packs (`make ... pack=`).
export function layoutPacks(layout: Layout): string[] {
    return [...new Set([...layout.props, ...layout.made.flatMap((m) => (m.pack ? [m.pack] : []))])];
}

// (prop packs) The packs a layout names: <game>\thug2-decomp-props\levels\<pack>, else the overlay's levels\<pack>.
export function readPacks(game: string, ids: readonly string[]): Map<string, PackFiles> {
    const out = new Map<string, PackFiles>();
    for (const id of ids) {
        for (const root of [path.join(game, "thug2-decomp-props"), path.join(game, OVERLAY)]) {
            const file = (suffix: string): string => path.join(root, "levels", id, `${id}${suffix}`);
            if (!fs.existsSync(file(".scn.xbx")) || !fs.existsSync(file(".tex.xbx"))) continue;
            out.set(id, {
                scene: readScene(fs.readFileSync(file(".scn.xbx")), file(".scn.xbx")),
                col: fs.existsSync(file(".col.xbx"))
                    ? readCol(fs.readFileSync(file(".col.xbx")), file(".col.xbx"))
                    : null,
                tex: readTex(fs.readFileSync(file(".tex.xbx")), file(".tex.xbx")),
                sources: fs.existsSync(file(".txt"))
                    ? manifestSources(fs.readFileSync(file(".txt"), "utf8"))
                    : new Map(),
            });
            break;
        }
    }
    return out;
}

export function findLevelsQb(
    game: string,
    text: ((token: string) => string | undefined) | null = null,
): ScriptFile | null {
    for (const folder of [path.join(game, OVERLAY, "scripts", "game"), path.join(game, "Data", "scripts", "game")]) {
        const file = readScriptFile(folder, "Levels", text);
        if (file) return file;
    }
    return null;
}

// Folders nothing is ever written into, and the main install (only with --allow-main).
export function installRefusal(game: string, allowMain: boolean): string | null {
    const norm = path
        .resolve(game)
        .toLowerCase()
        .replace(/[\\/]+$/, "");
    for (const never of NEVER_WRITTEN) {
        if (norm === never || norm.startsWith(`${never}\\`)) return `never written: ${game}`;
    }
    if (norm.includes("\\thug pro")) return `never written: ${game} (THUGPRO's)`;
    if ((norm === "c:\\games\\thug2" || norm === "c:\\games\\thug2\\game") && !allowMain) {
        return "C:\\Games\\THUG2 is the main install: --install there needs --allow-main (the user's own runs only)";
    }
    return null;
}

const USAGE = `usage: apply_layout.ts [-h] [--level LEVEL] [--game GAME] [--out OUT] [--dry-run] [--install] [--uninstall] [--allow-main] [layout]

Bake a level editor layout (thug2-decomp-layouts\\<scene>.txt) into a copy of the level's .scn.xbx / .col.xbx / .qb
(its triggers' scripts into <level>_scripts.qb, its level properties into Levels.qb).

positional arguments:
  layout        the layout file (default: <game>\\thug2-decomp-layouts\\<the level's scene>.txt)

options:
  -h, --help    show this help message and exit
  --level LEVEL the level's folder name (TR, z_ma, foun...; default: the one whose name's checksum is the layout's scene)
  --game GAME   the game folder read from (default C:\\Games\\THUG2; a stock install's Game folder is stepped into)
  --out OUT     the output folder (default out\\baked\\<level> in the repo)
  --dry-run     bake in memory and print the report; write nothing
  --install     write into <game>\\thug2-decomp-data\\levels\\<level> (a workspace) instead of --out, backing up
                what it replaces (<game>\\thug2-decomp-bake-backups)
  --uninstall   put the level's newest install backup back (with --level; again: the one before)
  --allow-main  let --install write into the main install C:\\Games\\THUG2 (the user only)`;

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values, positionals } = parseCli(USAGE, {
        args: argv,
        options: {
            level: { type: "string" },
            game: { type: "string" },
            out: { type: "string" },
            "dry-run": { type: "boolean" },
            install: { type: "boolean" },
            uninstall: { type: "boolean" },
            "allow-main": { type: "boolean" },
        },
        allowPositionals: true,
    });
    const game = resolveGameFolder(values.game ?? "C:\\Games\\THUG2");
    if (values.uninstall) {
        if (!values.level) exitWith("--uninstall needs --level");
        const refusal = installRefusal(game, values["allow-main"] === true);
        if (refusal) exitWith(refusal);
        const done = restoreLatest(game, values.level!);
        if (!done) {
            print(`no install backups of ${values.level} in ${game}`);
            return 1;
        }
        print(`restored the install backup ${done.backup} (made ${done.made})`);
        for (const file of done.restored) print(`  put back: ${file}`);
        for (const file of done.deleted) print(`  deleted (made by that install): ${file}`);
        print(`${done.left} older backup${done.left === 1 ? "" : "s"} of ${values.level} left`);
        return 0;
    }
    let layoutPath = positionals[0] ?? null;
    let level = values.level ?? null;
    if (!layoutPath && !level) exitWith("give a layout file or --level");
    let scene = 0;
    if (!layoutPath) {
        const found = findLevelDir(game, level, 0);
        if (!found) exitWith(`no level ${level} in ${game}`);
        level = found!.level;
        scene = checksum(level);
        layoutPath = path.join(game, "thug2-decomp-layouts", `${hex8(scene)}.txt`);
    }
    if (!fs.existsSync(layoutPath)) exitWith(`no layout file ${layoutPath}`);
    let layout: Layout;
    try {
        layout = readLayout(fs.readFileSync(layoutPath!, "latin1"));
    } catch (e) {
        if (!(e instanceof LayoutError)) throw e;
        return exitWith(`${layoutPath}: ${e.message} - not a layout this reads (the game would refuse it too)`);
    }
    const found = findLevelDir(game, level, layout.scene);
    if (!found) exitWith(`no level for scene ${hex8(layout.scene)} in ${game} (give --level)`);
    const { dir, level: name } = found!;
    if (checksum(name) !== layout.scene) {
        print(`warning: the layout is for scene ${hex8(layout.scene)}, not ${name}'s ${hex8(checksum(name))}`);
    }
    const scnPath = levelFile(game, name, `${name}.scn.xbx`) ?? path.join(dir, `${name}.scn.xbx`);
    const colPath = levelFile(game, name, `${name}.col.xbx`) ?? path.join(dir, `${name}.col.xbx`);
    // (the script files either way they are there: .qb, or an unpacked game's .ts / .json - readScriptFile)
    const text = gameText(game);
    const nodeFile = readScriptFile(dir, name, text)!;
    const scriptsFile = findScriptsQb(game, dir, name, text);
    const scriptsPath = scriptsFile?.path ?? null;
    // (--install changes the overlay's own Levels.qb in place - only when make_menu_level.ts has made one)
    const levelsFile = values.install
        ? readScriptFile(path.join(game, OVERLAY, "scripts", "game"), "Levels", text)
        : findLevelsQb(game, text);
    const levelsPath = levelsFile?.path ?? null;
    const texPath = levelFile(game, name, `${name}.tex.xbx`) ?? path.join(dir, `${name}.tex.xbx`);
    const files: LevelFiles = {
        level: name,
        scene: readScene(fs.readFileSync(scnPath), scnPath),
        col: fs.existsSync(colPath) ? readCol(fs.readFileSync(colPath), colPath) : null,
        qb: nodeFile.bytes,
        scripts: scriptsFile?.bytes ?? null,
        levels: levelsFile?.bytes ?? null,
        tex: layoutPacks(layout).length && fs.existsSync(texPath) ? readTex(fs.readFileSync(texPath), texPath) : null,
        packs: readPacks(game, layoutPacks(layout)),
    };
    const ported = registerLevels();
    const portedGame = ported.get(name.toLowerCase());
    // (THUG2's own: the game's Data has the level - the overlay may have its scripts too, make_menu_level's)
    const own = fs.existsSync(path.join(game, "Data", "levels", name));
    const shared: Shared | null = portedGame
        ? {
              level: name,
              why: `a ported ${portedGame} level in THUGPRO's register (thug2-thugpro-compat/thugpro)`,
          }
        : own
          ? { level: name, why: "THUG2's own level - THUGPRO players have it as shipped" }
          : null;
    const baked = bake(layout, files, shared);
    const lines = [
        `apply_layout: ${layoutPath} -> ${name} (read from ${dir})`,
        ...(scriptsPath ? [`scripts: ${scriptsPath}`] : []),
        ...(levelsPath ? [`Levels.qb: ${levelsPath}`] : []),
        ...baked.report,
        ...baked.warnings.map((w) => `warning: ${w}`),
        ...baked.unsupported.map((u) => `warning: ${u}`),
        ...(baked.parity.length
            ? [`THUGPRO parity (${shared!.why}): ${baked.parity.length} edits`, ...baked.parity.map((p) => `  ${p}`)]
            : []),
    ];
    for (const line of lines) print(line);
    if (values["dry-run"]) {
        print("dry run: nothing written");
        return 0;
    }
    let outDir: string;
    if (values.install) {
        const refusal = installRefusal(game, values["allow-main"] === true);
        if (refusal) exitWith(refusal);
        outDir = path.join(game, OVERLAY, "levels", name);
        if (own) {
            print(
                "warning: THUG2's own level - whether the game reads the overlay's loose files over its pre archives " +
                    `(${name}scn.pre / ${name}col.pre) isn't checked`,
            );
        }
    } else {
        outDir = path.join(values.out ?? path.join(REPO, "out", "baked", name), "levels", name);
    }
    // The files written below - backed up first when installing (bake_backup.ts).
    const levelsRoot = values.install ? path.join(game, OVERLAY) : path.dirname(path.dirname(outDir));
    const antearaFile = values.install
        ? readScriptFile(path.join(game, OVERLAY, "anteara", "scripts", "game"), "Levels", text)
        : null;
    const antearaLevels = antearaFile?.path ?? "";
    const levelsTargets = baked.levels
        ? [path.join(levelsRoot, "scripts", "game", "Levels.qb"), ...(antearaFile ? [antearaLevels] : [])]
        : [];
    const reportPath = path.join(values.install ? outDir : path.dirname(path.dirname(outDir)), "bake_report.txt");
    if (values.install) {
        const written = [
            path.join(outDir, `${name}.scn.xbx`),
            ...(baked.col ? [path.join(outDir, `${name}.col.xbx`)] : []),
            path.join(outDir, `${name}.qb`),
            ...(baked.tex ? [path.join(outDir, `${name}.tex.xbx`)] : []),
            ...(baked.scripts && scriptsPath ? [path.join(outDir, path.basename(scriptsPath))] : []),
            ...levelsTargets,
            reportPath,
        ];
        // (an unpacked game: a .qb written has its .ts / .json beside it, which the sync below writes over - backed up
        // with it, so --uninstall puts them back and deletes the .qb the install made)
        const companions = written
            .filter((file) => /\.qb$/i.test(file))
            .flatMap((file) => [".ts", ".json"].map((ext) => file.replace(/\.qb$/i, ext)))
            .filter((file) => fs.existsSync(file));
        const backup = backUp(game, name, [...written, ...companions]);
        print(
            `backed up what this replaces: ${backup} (${listBackups(game, name).length} backups of ${name}; ` +
                `--uninstall --level ${name} puts the newest back)`,
        );
    }
    fs.mkdirSync(outDir, { recursive: true });
    const scn = writeScene(baked.scene);
    readScene(scn, name); // (read back first, as the converters do)
    fs.writeFileSync(path.join(outDir, `${name}.scn.xbx`), scn);
    if (baked.col) {
        const colData = writeCol(baked.col);
        readCol(colData, name);
        fs.writeFileSync(path.join(outDir, `${name}.col.xbx`), colData);
    }
    new QbFile(baked.qb, name, true);
    fs.writeFileSync(path.join(outDir, `${name}.qb`), baked.qb);
    if (baked.tex) {
        const texData = writeTex(baked.tex);
        readTex(texData, name);
        fs.writeFileSync(path.join(outDir, `${name}.tex.xbx`), texData);
    }
    if (baked.scripts && scriptsPath) {
        new QbFile(baked.scripts, path.basename(scriptsPath), true);
        fs.writeFileSync(path.join(outDir, path.basename(scriptsPath)), baked.scripts);
    }
    if (baked.levels) {
        new QbFile(baked.levels, "Levels.qb", true);
        // (Anteara Mod's script set has its own copy, used while anteara_mod=1: the same values set there)
        const anteara = antearaLevels;
        for (const target of levelsTargets) {
            const source = target === anteara && antearaFile ? antearaFile.bytes : baked.levels;
            const data =
                target === anteara
                    ? (bakeLevelProps(source, name, levelStructureValues(layout.level)).levels ?? source)
                    : source;
            fs.mkdirSync(path.dirname(target), { recursive: true });
            fs.writeFileSync(target, data);
            print(`written: ${target}`);
        }
    }
    fs.writeFileSync(reportPath, `${lines.join("\n")}\n`);
    print(`written: ${outDir}`);
    if (!values.install) return 0;
    // (an unpacked game: the .qb / .ts pairs written brought into step - core qbts/sync.ts syncWritten; nothing on a
    // packed game or outside one)
    const synced = syncWritten(path.join(game, OVERLAY));
    for (const line of synced ? syncReportLines(synced) : []) print(`scripts (unpacked game): ${line}`);
    return synced?.errors.length || synced?.failed.length ? 1 : 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
