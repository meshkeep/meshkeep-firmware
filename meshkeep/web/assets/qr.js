// QR code encoder for the depot page (ISO/IEC 18004), written for Meshkeep.
// Licence: MIT, as the rest of meshkeep/web. Error correction level M;
// alphanumeric mode when every character allows it (a MESHKEEP: invite
// does), byte mode otherwise; versions 1 to 40; the mask with the lowest
// penalty. MkQr.encode(text) returns {size, get(x, y)}; MkQr.draw(canvas,
// qr, scale) paints it with a 4-module quiet zone.
const MkQr = (() => {
  // Level M, index by version.
  const ECC_PER_BLOCK = [0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
    26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28];
  const BLOCKS = [0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
    17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49];
  const FORMAT_M = 0; // level M's two format bits
  const ALNUM = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

  function rawModules(v) {
    let n = (16 * v + 128) * v + 64;
    if (v >= 2) {
      const a = Math.floor(v / 7) + 2;
      n -= (25 * a - 10) * a - 55;
      if (v >= 7) n -= 36;
    }
    return n;
  }
  const dataCodewords = (v) => Math.floor(rawModules(v) / 8) - ECC_PER_BLOCK[v] * BLOCKS[v];

  function gfMul(a, b) {
    let r = 0;
    for (let i = 7; i >= 0; i--) {
      r = (r << 1) ^ ((r >>> 7) * 0x11d);
      r ^= ((b >>> i) & 1) * a;
    }
    return r & 0xff;
  }

  // Generator polynomial of degree n, roots 2^0 .. 2^(n-1), leading 1 left out.
  function divisor(n) {
    const d = new Array(n).fill(0);
    d[n - 1] = 1;
    let root = 1;
    for (let i = 0; i < n; i++) {
      for (let j = 0; j < n; j++) {
        d[j] = gfMul(d[j], root);
        if (j + 1 < n) d[j] ^= d[j + 1];
      }
      root = gfMul(root, 2);
    }
    return d;
  }

  function remainder(data, div) {
    const r = new Array(div.length).fill(0);
    for (const b of data) {
      const f = b ^ r.shift();
      r.push(0);
      for (let i = 0; i < div.length; i++) r[i] ^= gfMul(div[i], f);
    }
    return r;
  }

  // Mode bits, character count bits by version range, data bits.
  function segment(text) {
    const bits = [];
    const put = (val, len) => { for (let i = len - 1; i >= 0; i--) bits.push((val >>> i) & 1); };
    if ([...text].every((c) => ALNUM.includes(c))) {
      for (let i = 0; i + 1 < text.length; i += 2) put(ALNUM.indexOf(text[i]) * 45 + ALNUM.indexOf(text[i + 1]), 11);
      if (text.length % 2) put(ALNUM.indexOf(text[text.length - 1]), 6);
      return { mode: 2, count: text.length, bits, countBits: [9, 11, 13] };
    }
    const bytes = new TextEncoder().encode(text);
    for (const b of bytes) put(b, 8);
    return { mode: 4, count: bytes.length, bits, countBits: [8, 16, 16] };
  }

  function codewords(text) {
    const seg = segment(text);
    for (let v = 1; v <= 40; v++) {
      const cb = seg.countBits[v <= 9 ? 0 : v <= 26 ? 1 : 2];
      const cap = dataCodewords(v) * 8;
      const used = 4 + cb + seg.bits.length;
      if (seg.count >= 1 << cb || used > cap) continue;
      const bits = [];
      const put = (val, len) => { for (let i = len - 1; i >= 0; i--) bits.push((val >>> i) & 1); };
      put(seg.mode, 4);
      put(seg.count, cb);
      bits.push(...seg.bits);
      put(0, Math.min(4, cap - bits.length));
      put(0, (8 - (bits.length % 8)) % 8);
      const data = [];
      for (let i = 0; i < bits.length; i += 8) {
        let b = 0;
        for (let j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
        data.push(b);
      }
      for (let pad = 0xec; data.length < cap / 8; pad ^= 0xec ^ 0x11) data.push(pad);
      return { version: v, data: interleave(v, data) };
    }
    throw new Error("too long for a QR code");
  }

  function interleave(v, data) {
    const n = BLOCKS[v];
    const ecc = ECC_PER_BLOCK[v];
    const raw = Math.floor(rawModules(v) / 8);
    const short = n - (raw % n);
    const shortLen = Math.floor(raw / n);
    const div = divisor(ecc);
    const blocks = [];
    for (let i = 0, k = 0; i < n; i++) {
      const len = shortLen - ecc + (i < short ? 0 : 1);
      const d = data.slice(k, k + len);
      k += len;
      blocks.push({ d, e: remainder(d, div) });
    }
    const out = [];
    const longData = shortLen - ecc + 1;
    for (let i = 0; i < longData; i++) for (const b of blocks) if (i < b.d.length) out.push(b.d[i]);
    for (let i = 0; i < ecc; i++) for (const b of blocks) out.push(b.e[i]);
    return out;
  }

  function alignment(v) {
    if (v === 1) return [];
    const a = Math.floor(v / 7) + 2;
    const size = v * 4 + 17;
    const step = v === 32 ? 26 : Math.ceil((v * 4 + 4) / (a * 2 - 2)) * 2;
    const pos = [6];
    for (let p = size - 7; pos.length < a; p -= step) pos.splice(1, 0, p);
    return pos;
  }

  const MASKS = [
    (x, y) => (x + y) % 2 === 0,
    (x, y) => y % 2 === 0,
    (x) => x % 3 === 0,
    (x, y) => (x + y) % 3 === 0,
    (x, y) => (Math.floor(x / 3) + Math.floor(y / 2)) % 2 === 0,
    (x, y) => ((x * y) % 2) + ((x * y) % 3) === 0,
    (x, y) => (((x * y) % 2) + ((x * y) % 3)) % 2 === 0,
    (x, y) => (((x + y) % 2) + ((x * y) % 3)) % 2 === 0,
  ];

  function build(v, data) {
    const size = v * 4 + 17;
    const m = Array.from({ length: size }, () => new Array(size).fill(false));
    const fn = Array.from({ length: size }, () => new Array(size).fill(false));
    const set = (x, y, dark) => { m[y][x] = dark; fn[y][x] = true; };

    for (let i = 0; i < size; i++) { set(6, i, i % 2 === 0); set(i, 6, i % 2 === 0); }
    for (const [cx, cy] of [[3, 3], [size - 4, 3], [3, size - 4]]) {
      for (let dy = -4; dy <= 4; dy++) {
        for (let dx = -4; dx <= 4; dx++) {
          const x = cx + dx, y = cy + dy;
          if (x < 0 || y < 0 || x >= size || y >= size) continue;
          const d = Math.max(Math.abs(dx), Math.abs(dy));
          set(x, y, d !== 2 && d !== 4);
        }
      }
    }
    const al = alignment(v);
    for (let i = 0; i < al.length; i++) {
      for (let j = 0; j < al.length; j++) {
        if ((i === 0 && j === 0) || (i === 0 && j === al.length - 1) || (i === al.length - 1 && j === 0)) continue;
        for (let dy = -2; dy <= 2; dy++) {
          for (let dx = -2; dx <= 2; dx++) set(al[i] + dx, al[j] + dy, Math.max(Math.abs(dx), Math.abs(dy)) !== 1);
        }
      }
    }
    format(m, fn, size, 0); // reserves the format areas
    if (v >= 7) {
      let r = v;
      for (let i = 0; i < 12; i++) r = (r << 1) ^ ((r >>> 11) * 0x1f25);
      const bits = (v << 12) | r;
      for (let i = 0; i < 18; i++) {
        const dark = ((bits >>> i) & 1) === 1;
        const a = size - 11 + (i % 3), b = Math.floor(i / 3);
        set(a, b, dark);
        set(b, a, dark);
      }
    }

    let i = 0;
    for (let right = size - 1; right >= 1; right -= 2) {
      if (right === 6) right = 5;
      for (let k = 0; k < size; k++) {
        for (let j = 0; j < 2; j++) {
          const x = right - j;
          const y = ((right + 1) & 2) === 0 ? size - 1 - k : k;
          if (!fn[y][x] && i < data.length * 8) {
            m[y][x] = ((data[i >>> 3] >>> (7 - (i & 7))) & 1) === 1;
            i++;
          }
        }
      }
    }

    let best = null;
    for (let mask = 0; mask < 8; mask++) {
      const t = m.map((row) => row.slice());
      for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) if (!fn[y][x] && MASKS[mask](x, y)) t[y][x] = !t[y][x];
      format(t, null, size, mask);
      const p = penalty(t, size);
      if (best === null || p < best.p) best = { p, t };
    }
    return best.t;
  }

  function format(m, fn, size, mask) {
    const data = (FORMAT_M << 3) | mask;
    let r = data;
    for (let i = 0; i < 10; i++) r = (r << 1) ^ ((r >>> 9) * 0x537);
    const bits = ((data << 10) | r) ^ 0x5412;
    const set = (x, y, dark) => { m[y][x] = dark; if (fn) fn[y][x] = true; };
    const bit = (i) => ((bits >>> i) & 1) === 1;
    for (let i = 0; i <= 5; i++) set(8, i, bit(i));
    set(8, 7, bit(6));
    set(8, 8, bit(7));
    set(7, 8, bit(8));
    for (let i = 9; i < 15; i++) set(14 - i, 8, bit(i));
    for (let i = 0; i < 8; i++) set(size - 1 - i, 8, bit(i));
    for (let i = 8; i < 15; i++) set(8, size - 15 + i, bit(i));
    set(8, size - 8, true);
  }

  function penalty(m, size) {
    let p = 0;
    const line = (get) => {
      let run = 1;
      for (let i = 1; i <= size; i++) {
        if (i < size && get(i) === get(i - 1)) { run++; continue; }
        if (run >= 5) p += 3 + run - 5;
        run = 1;
      }
      for (let i = 0; i + 11 <= size; i++) {
        const s = [];
        for (let k = 0; k < 11; k++) s.push(get(i + k) ? 1 : 0);
        const w = s.join("");
        if (w === "10111010000" || w === "00001011101") p += 40;
      }
    };
    for (let y = 0; y < size; y++) line((x) => m[y][x]);
    for (let x = 0; x < size; x++) line((y) => m[y][x]);
    let dark = 0;
    for (let y = 0; y < size; y++) {
      for (let x = 0; x < size; x++) {
        if (m[y][x]) dark++;
        if (x + 1 < size && y + 1 < size && m[y][x] === m[y][x + 1] && m[y][x] === m[y + 1][x] && m[y][x] === m[y + 1][x + 1]) p += 3;
      }
    }
    const total = size * size;
    p += (Math.ceil(Math.abs(dark * 20 - total * 10) / total) - 1) * 10;
    return p;
  }

  function encode(text) {
    const { version, data } = codewords(text);
    const t = build(version, data);
    return { version, size: t.length, get: (x, y) => t[y][x] };
  }

  function draw(canvas, qr, scale) {
    const n = qr.size + 8;
    canvas.width = canvas.height = n * scale;
    const g = canvas.getContext("2d");
    g.fillStyle = "#fff";
    g.fillRect(0, 0, n * scale, n * scale);
    g.fillStyle = "#000";
    for (let y = 0; y < qr.size; y++) {
      for (let x = 0; x < qr.size; x++) if (qr.get(x, y)) g.fillRect((x + 4) * scale, (y + 4) * scale, scale, scale);
    }
  }

  return { encode, draw };
})();
