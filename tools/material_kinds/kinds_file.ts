// NOT ORIGINAL - material-kinds files (".kinds" beside a texture dictionary): the layout is
// src/formats/material_kind_format.h's (the game reads them; thug2_format_check checks the same sample as
// kinds_file.test.ts).
//   header: u32 "T2MK", u32 version 1, u32 count, u32 0
//   entries (16 bytes): u32 checksum, u64 content hash (FNV-1a 64 of the texture's first level as stored), u8 kind
//     (kinds.ts KINDS' place), u8 flags (FLAG_*), u8 mean albedo (round MATALB: the texels' mean linear albedo
//     sRGB-encoded - meanAlbedoByte; 0 not measured), u8 0
import { KINDS, type KindName } from "./kinds.ts";

export const MAGIC = 0x4b4d3254; // "T2MK"
export const VERSION = 1;
export const HEADER_SIZE = 16;
export const ENTRY_SIZE = 16;
export const SUFFIX = ".kinds";

// An entry's flags: a character model's texture; - hair - its strands run along u (else along v).
export const FLAG_MODEL = 1;
export const FLAG_STRANDS_U = 2;

export interface KindEntry {
    checksum: number;
    contentHash: bigint;
    kind: KindName;
    flags: number; // FLAG_*
    meanAlbedo: number; // (round MATALB) the texels' mean albedo, linear 0 - 1 (0: not measured)
}

const FNV_BASIS = 0xcbf29ce484222325n;
const FNV_PRIME = 0x100000001b3n;
const MASK64 = 0xffffffffffffffffn;

// 64-bit FNV-1a (the game's content hash: material_kind_format::content_hash).
export function contentHash(bytes: Uint8Array): bigint {
    // (two 32-bit halves: BigInt per byte is slow on whole levels)
    let hi = Number(FNV_BASIS >> 32n);
    let lo = Number(FNV_BASIS & 0xffffffffn);
    for (const byte of bytes) {
        lo = (lo ^ byte) >>> 0;
        // (hi:lo) * 0x100000001b3 = (hi:lo) * 0x1b3 + (lo << 40)
        const loTimes = lo * 0x1b3;
        const carry = Math.floor(loTimes / 0x100000000);
        const newLo = loTimes >>> 0;
        const newHi = (Math.imul(hi, 0x1b3) + carry + ((lo << 8) >>> 0)) >>> 0;
        hi = newHi;
        lo = newLo;
    }
    return ((BigInt(hi) << 32n) | BigInt(lo)) & MASK64;
}

// (the reference: BigInt, for the tests)
export function contentHashReference(bytes: Uint8Array): bigint {
    let hash = FNV_BASIS;
    for (const byte of bytes) hash = ((hash ^ BigInt(byte)) * FNV_PRIME) & MASK64;
    return hash;
}

// (round MATALB) A linear mean albedo as the entry's byte - sRGB-encoded (the precision where albedos are low), at least
// 1 when measured (0: not measured); and back (material_kind_format.h mean_albedo_byte / mean_albedo_of).
export function meanAlbedoByte(linear: number): number {
    if (!(linear > 0)) return 0;
    const l = Math.min(1, linear);
    const c = l <= 0.0031308 ? l * 12.92 : 1.055 * l ** (1 / 2.4) - 0.055;
    return Math.min(255, Math.max(1, Math.round(c * 255)));
}
export function meanAlbedoOf(byte: number): number {
    if (byte === 0) return 0;
    const c = byte / 255;
    return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

export function writeKinds(entries: readonly KindEntry[]): Buffer {
    const out = Buffer.alloc(HEADER_SIZE + entries.length * ENTRY_SIZE);
    out.writeUInt32LE(MAGIC, 0);
    out.writeUInt32LE(VERSION, 4);
    out.writeUInt32LE(entries.length, 8);
    entries.forEach((e, index) => {
        const at = HEADER_SIZE + index * ENTRY_SIZE;
        out.writeUInt32LE(e.checksum >>> 0, at);
        out.writeBigUInt64LE(e.contentHash, at + 4);
        out.writeUInt8(KINDS.indexOf(e.kind), at + 12);
        out.writeUInt8(e.flags, at + 13);
        out.writeUInt8(meanAlbedoByte(e.meanAlbedo), at + 14);
    });
    return out;
}

export function readKinds(data: Uint8Array): KindEntry[] {
    const view = Buffer.from(data.buffer, data.byteOffset, data.byteLength);
    if (view.length < HEADER_SIZE || view.readUInt32LE(0) !== MAGIC || view.readUInt32LE(4) !== VERSION) {
        throw new Error("not a material-kinds file");
    }
    const count = view.readUInt32LE(8);
    if (count > (view.length - HEADER_SIZE) / ENTRY_SIZE) throw new Error("more entries than the file holds");
    return Array.from({ length: count }, (_, index) => {
        const at = HEADER_SIZE + index * ENTRY_SIZE;
        return {
            checksum: view.readUInt32LE(at),
            contentHash: view.readBigUInt64LE(at + 4),
            kind: KINDS[view.readUInt8(at + 12)] ?? "painted",
            flags: view.readUInt8(at + 13),
            meanAlbedo: meanAlbedoOf(view.readUInt8(at + 14)),
        };
    });
}
