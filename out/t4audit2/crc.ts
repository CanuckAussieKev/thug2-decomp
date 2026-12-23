// crc.ts <name>... - the script checksum of names (CRC-32, lower case, / as \, no final xor)
const t = new Uint32Array(256);
for (let i = 0; i < 256; i++) { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1; t[i] = c >>> 0; }
for (const s of process.argv.slice(2)) {
    let c = 0xffffffff;
    for (const ch of s.toLowerCase().replace(/\//g, "\\")) c = (t[(c ^ ch.charCodeAt(0)) & 0xff] ^ (c >>> 8)) >>> 0;
    console.log(s, c.toString(16).padStart(8, "0"));
}
