// Pictures as a GIF that moves. All of them share one palette of 6 x 7 x 6 colours, which needs no search for each picture.

const SHOWN = 90; // hundredths of a second for each picture
const RED = 6, GREEN = 7, BLUE = 6;

class Bytes {
    parts = [];
    add(...bytes) { this.parts.push(Uint8Array.from(bytes)); }
    word(...values) { for (const value of values) this.add(value & 255, value >> 8); }
}

/// The compression of GIF: codes that grow from 9 to 12 bits, in blocks of at most 255 bytes.
function squeezed(pixels) {
    const CLEAR = 256, END = 257, out = [];
    let known = new Map(), next = 258, size = 9, held = 0, bits = 0;
    const put = code => {
        held |= code << bits, bits += size;
        while (bits >= 8) out.push(held & 255), held >>>= 8, bits -= 8;
    };
    put(CLEAR);
    let before = pixels[0];
    for (let i = 1; i < pixels.length; ++i) {
        const pair = before << 8 | pixels[i], code = known.get(pair);
        if (code !== undefined) {
            before = code;
            continue;
        }
        put(before);
        if (next < 4096) {
            if (next === 1 << size) ++size;
            known.set(pair, next++);
        } else {
            put(CLEAR);
            known = new Map(), next = 258, size = 9;
        }
        before = pixels[i];
    }
    put(before), put(END);
    if (bits) out.push(held & 255);
    return out;
}

export function encodeGif(frames, width, height) {
    const file = new Bytes(), palette = new Array(768).fill(0);
    for (let i = 0; i < RED * GREEN * BLUE; ++i) palette[i * 3] = Math.floor(i / (GREEN * BLUE)) * 255 / (RED - 1), palette[i * 3 + 1] = Math.floor(i / BLUE) % GREEN * 255 / (GREEN - 1), palette[i * 3 + 2] = i % BLUE * 255 / (BLUE - 1);
    file.add(...new TextEncoder().encode("GIF89a")), file.word(width, height), file.add(0xF7, 0, 0, ...palette.map(Math.round));
    file.add(0x21, 0xFF, 11, ...new TextEncoder().encode("NETSCAPE2.0"), 3, 1, 0, 0, 0); // again and again
    const near = (value, steps) => Math.round(value * (steps - 1) / 255);
    for (const data of frames) {
        const pixels = new Uint8Array(width * height);
        for (let i = 0, at = 0; i < pixels.length; ++i, at += 4) pixels[i] = near(data[at], RED) * GREEN * BLUE + near(data[at + 1], GREEN) * BLUE + near(data[at + 2], BLUE);
        file.add(0x21, 0xF9, 4, 0), file.word(SHOWN), file.add(0, 0, 0x2C), file.word(0, 0, width, height), file.add(0, 8);
        const packed = squeezed(pixels);
        for (let from = 0; from < packed.length; from += 255) {
            const block = packed.slice(from, from + 255);
            file.add(block.length, ...block);
        }
        file.add(0);
    }
    file.add(0x3B);
    return new Blob(file.parts);
}
