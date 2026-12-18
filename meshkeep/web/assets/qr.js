// Copyright (c) Meshkeep contributors
// SPDX-License-Identifier: MIT
//
// QR code encoder for the depot page, written for Meshkeep from the
// structure set out in ISO/IEC 18004 (QR Code), with the error correction
// block table and alignment pattern positions checked against Thonky's QR
// code tutorial (thonky.com/qr-code-tutorial) and the Wikipedia article
// "QR code". Alphanumeric mode when every character allows it, otherwise
// byte mode (UTF-8); versions 1 to 40, levels L, M, Q and H.
//
//   MkQr.encode(text, level = "M") -> { version, size, level, mask, dark(x, y) }
//   MkQr.draw(canvas, qr, scale)   draws it with a 4-module quiet zone
const MkQr = (() => {
  // Per version, per level L M Q H: EC codewords per block, blocks in group 1,
  // data codewords per group 1 block, blocks in group 2 (one more data
  // codeword each).
  const BLOCKS = [
    "7,1,19,0 10,1,16,0 13,1,13,0 17,1,9,0",
    "10,1,34,0 16,1,28,0 22,1,22,0 28,1,16,0",
    "15,1,55,0 26,1,44,0 18,2,17,0 22,2,13,0",
    "20,1,80,0 18,2,32,0 26,2,24,0 16,4,9,0",
    "26,1,108,0 24,2,43,0 18,2,15,2 22,2,11,2",
    "18,2,68,0 16,4,27,0 24,4,19,0 28,4,15,0",
    "20,2,78,0 18,4,31,0 18,2,14,4 26,4,13,1",
    "24,2,97,0 22,2,38,2 22,4,18,2 26,4,14,2",
    "30,2,116,0 22,3,36,2 20,4,16,4 24,4,12,4",
    "18,2,68,2 26,4,43,1 24,6,19,2 28,6,15,2",
    "20,4,81,0 30,1,50,4 28,4,22,4 24,3,12,8",
    "24,2,92,2 22,6,36,2 26,4,20,6 28,7,14,4",
    "26,4,107,0 22,8,37,1 24,8,20,4 22,12,11,4",
    "30,3,115,1 24,4,40,5 20,11,16,5 24,11,12,5",
    "22,5,87,1 24,5,41,5 30,5,24,7 24,11,12,7",
    "24,5,98,1 28,7,45,3 24,15,19,2 30,3,15,13",
    "28,1,107,5 28,10,46,1 28,1,22,15 28,2,14,17",
    "30,5,120,1 26,9,43,4 28,17,22,1 28,2,14,19",
    "28,3,113,4 26,3,44,11 26,17,21,4 26,9,13,16",
    "28,3,107,5 26,3,41,13 30,15,24,5 28,15,15,10",
    "28,4,116,4 26,17,42,0 28,17,22,6 30,19,16,6",
    "28,2,111,7 28,17,46,0 30,7,24,16 24,34,13,0",
    "30,4,121,5 28,4,47,14 30,11,24,14 30,16,15,14",
    "30,6,117,4 28,6,45,14 30,11,24,16 30,30,16,2",
    "26,8,106,4 28,8,47,13 30,7,24,22 30,22,15,13",
    "28,10,114,2 28,19,46,4 28,28,22,6 30,33,16,4",
    "30,8,122,4 28,22,45,3 30,8,23,26 30,12,15,28",
    "30,3,117,10 28,3,45,23 30,4,24,31 30,11,15,31",
    "30,7,116,7 28,21,45,7 30,1,23,37 30,19,15,26",
    "30,5,115,10 28,19,47,10 30,15,24,25 30,23,15,25",
    "30,13,115,3 28,2,46,29 30,42,24,1 30,23,15,28",
    "30,17,115,0 28,10,46,23 30,10,24,35 30,19,15,35",
    "30,17,115,1 28,14,46,21 30,29,24,19 30,11,15,46",
    "30,13,115,6 28,14,46,23 30,44,24,7 30,59,16,1",
    "30,12,121,7 28,12,47,26 30,39,24,14 30,22,15,41",
    "30,6,121,14 28,6,47,34 30,46,24,10 30,2,15,64",
    "30,17,122,4 28,29,46,14 30,49,24,10 30,24,15,46",
    "30,4,122,18 28,13,46,32 30,48,24,14 30,42,15,32",
    "30,20,117,4 28,40,47,7 30,43,24,22 30,10,15,67",
    "30,19,118,6 28,18,47,31 30,34,24,34 30,20,15,61",
  ].map((v) => v.split(" ").map((l) => l.split(",").map(Number)));
  // Spacing of the alignment pattern centres after the first (row/column 6),
  // counted back from size - 7; versions 2 to 6 have just the two ends.
  const ALIGN_STEP = [0, 0, 0, 0, 0, 0, 16, 18, 20, 22, 24, 26, 28, 20, 22, 24, 24, 26, 28, 28,
    22, 24, 24, 26, 26, 28, 28, 24, 24, 26, 26, 26, 28, 28, 24, 26, 26, 26, 28, 28];
  const LEVELS = { L: [0, 1], M: [1, 0], Q: [2, 3], H: [3, 2] }; // table index, format bits
  const ALNUM = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

  // GF(256) with the field polynomial x^8 + x^4 + x^3 + x^2 + 1.
  const EXP = new Uint8Array(512), LOG = new Uint8Array(256);
  for (let i = 0, x = 1; i < 255; i++) {
    EXP[i] = EXP[i + 255] = x;
    LOG[x] = i;
    x <<= 1;
    if (x & 0x100) x ^= 0x11d;
  }
  const mul = (a, b) => (a && b ? EXP[LOG[a] + LOG[b]] : 0);

  // Generator (x - a^0)(x - a^1)...(x - a^(n-1)), highest power first.
  const generators = {};
  function generator(n) {
    if (generators[n]) return generators[n];
    let g = [1];
    for (let i = 0; i < n; i++) {
      const next = new Array(g.length + 1).fill(0);
      for (let j = 0; j < g.length; j++) {
        next[j] ^= g[j];
        next[j + 1] ^= mul(g[j], EXP[i]);
      }
      g = next;
    }
    return (generators[n] = g);
  }

  // Remainder of data(x) * x^n divided by the generator: the EC codewords.
  function ecCodewords(data, n) {
    const g = generator(n);
    const r = new Array(n).fill(0);
    for (const d of data) {
      const f = d ^ r.shift();
      r.push(0);
      if (f) for (let i = 0; i < n; i++) r[i] ^= mul(g[i + 1], f);
    }
    return r;
  }

  // BCH remainder of value * 2^(bits of poly - 1) modulo poly.
  function bch(value, poly) {
    const deg = 31 - Math.clz32(poly);
    let r = value << deg;
    for (let b = 31 - Math.clz32(r); b >= deg; b--) if ((r >> b) & 1) r ^= poly << (b - deg);
    return (value << deg) | r;
  }

  function blockShape(version, level) {
    const [ec, b1, d1, b2] = BLOCKS[version - 1][LEVELS[level][0]];
    return { ec, b1, d1, b2, total: b1 * d1 + b2 * (d1 + 1) };
  }

  function segment(text) {
    const alnum = [...text].every((c) => ALNUM.includes(c));
    if (alnum) {
      const v = [...text].map((c) => ALNUM.indexOf(c));
      const bits = [];
      for (let i = 0; i < v.length; i += 2) {
        if (i + 1 < v.length) bits.push([v[i] * 45 + v[i + 1], 11]);
        else bits.push([v[i], 6]);
      }
      return { mode: 2, count: v.length, bits, countBits: (ver) => (ver < 10 ? 9 : ver < 27 ? 11 : 13) };
    }
    const bytes = new TextEncoder().encode(text);
    return { mode: 4, count: bytes.length, bits: [...bytes].map((b) => [b, 8]), countBits: (ver) => (ver < 10 ? 8 : 16) };
  }

  function codewords(seg, version, level) {
    const blk = blockShape(version, level);
    const capacity = blk.total * 8;
    const out = [];
    const put = (val, n) => {
      for (let i = n - 1; i >= 0; i--) out.push((val >> i) & 1);
    };
    put(seg.mode, 4);
    put(seg.count, seg.countBits(version));
    for (const [val, n] of seg.bits) put(val, n);
    if (out.length > capacity) return null;
    put(0, Math.min(4, capacity - out.length));
    while (out.length % 8) out.push(0);
    const data = [];
    for (let i = 0; i < out.length; i += 8) data.push(out.slice(i, i + 8).reduce((a, b) => (a << 1) | b, 0));
    for (let p = 0xec; data.length < blk.total; p ^= 0xec ^ 0x11) data.push(p);

    const blocks = [];
    let at = 0;
    for (let i = 0; i < blk.b1 + blk.b2; i++) {
      const len = blk.d1 + (i < blk.b1 ? 0 : 1);
      const d = data.slice(at, at + len);
      at += len;
      blocks.push({ d, e: ecCodewords(d, blk.ec) });
    }
    const result = [];
    for (let i = 0; i <= blk.d1; i++) for (const b of blocks) if (i < b.d.length) result.push(b.d[i]);
    for (let i = 0; i < blk.ec; i++) for (const b of blocks) result.push(b.e[i]);
    return result;
  }

  function alignmentCentres(version) {
    if (version === 1) return [];
    const last = 4 * version + 10;
    const n = Math.floor(version / 7) + 2;
    const out = [6];
    for (let k = n - 2; k >= 0; k--) out.push(last - k * ALIGN_STEP[version - 1]);
    return out;
  }

  const MASKS = [
    (r, c) => (r + c) % 2 === 0,
    (r) => r % 2 === 0,
    (r, c) => c % 3 === 0,
    (r, c) => (r + c) % 3 === 0,
    (r, c) => (Math.floor(r / 2) + Math.floor(c / 3)) % 2 === 0,
    (r, c) => ((r * c) % 2) + ((r * c) % 3) === 0,
    (r, c) => (((r * c) % 2) + ((r * c) % 3)) % 2 === 0,
    (r, c) => (((r + c) % 2) + ((r * c) % 3)) % 2 === 0,
  ];

  // The matrix with every function pattern drawn and the format and version
  // areas reserved; fn marks the modules data must skip.
  function skeleton(version) {
    const size = 17 + 4 * version;
    const dark = Array.from({ length: size }, () => new Array(size).fill(false));
    const fn = Array.from({ length: size }, () => new Array(size).fill(false));
    const set = (r, c, v) => {
      if (r < 0 || c < 0 || r >= size || c >= size) return;
      dark[r][c] = v;
      fn[r][c] = true;
    };
    for (const [r0, c0] of [[0, 0], [0, size - 7], [size - 7, 0]]) {
      for (let r = -1; r <= 7; r++) {
        for (let c = -1; c <= 7; c++) {
          const ring = Math.max(Math.abs(r - 3), Math.abs(c - 3));
          set(r0 + r, c0 + c, ring !== 2 && ring !== 4);
        }
      }
    }
    for (let i = 8; i < size - 8; i++) {
      set(6, i, i % 2 === 0);
      set(i, 6, i % 2 === 0);
    }
    const centres = alignmentCentres(version);
    const ends = [6, size - 7];
    for (const r of centres) {
      for (const c of centres) {
        if (r === 6 ? ends.includes(c) : c === 6 && r === size - 7) continue; // a finder's corner
        for (let dr = -2; dr <= 2; dr++) {
          for (let dc = -2; dc <= 2; dc++) set(r + dr, c + dc, Math.max(Math.abs(dr), Math.abs(dc)) !== 1);
        }
      }
    }
    for (let i = 0; i < 9; i++) {
      if (i !== 6) {
        set(8, i, false);
        set(i, 8, false);
      }
    }
    for (let i = 0; i < 8; i++) {
      set(8, size - 1 - i, false);
      set(size - 1 - i, 8, false);
    }
    set(size - 8, 8, true); // the dark module
    if (version >= 7) {
      const info = bch(version, 0x1f25);
      for (let i = 0; i < 18; i++) {
        const bit = ((info >> i) & 1) === 1;
        set(size - 11 + (i % 3), Math.floor(i / 3), bit);
        set(Math.floor(i / 3), size - 11 + (i % 3), bit);
      }
    }
    return { size, dark, fn };
  }

  // Codeword bits, most significant first, up and down two-column strips from
  // the bottom right, skipping column 6 and every function module.
  function place(m, words) {
    const { size, dark, fn } = m;
    let bit = 0;
    const total = words.length * 8;
    let up = true;
    for (let right = size - 1; right > 0; right -= 2) {
      if (right === 6) right = 5;
      for (let k = 0; k < size; k++) {
        const r = up ? size - 1 - k : k;
        for (const c of [right, right - 1]) {
          if (fn[r][c]) continue;
          dark[r][c] = bit < total && ((words[bit >> 3] >> (7 - (bit & 7))) & 1) === 1;
          bit++;
        }
      }
      up = !up;
    }
  }

  function writeFormat(m, level, mask) {
    const { size, dark } = m;
    const f = bch((LEVELS[level][1] << 3) | mask, 0x537) ^ 0x5412;
    const bit = (i) => ((f >> (14 - i)) & 1) === 1; // i = 0 is the most significant
    const topLeft = [[8, 0], [8, 1], [8, 2], [8, 3], [8, 4], [8, 5], [8, 7], [8, 8],
      [7, 8], [5, 8], [4, 8], [3, 8], [2, 8], [1, 8], [0, 8]];
    topLeft.forEach(([r, c], i) => (dark[r][c] = bit(i)));
    for (let i = 0; i < 7; i++) dark[size - 1 - i][8] = bit(i);
    for (let i = 7; i < 15; i++) dark[8][size - 15 + i] = bit(i);
  }

  function penalty(dark) {
    const size = dark.length;
    let score = 0;
    const at = (r, c, rows) => (rows ? dark[r][c] : dark[c][r]);
    const finderLike = [true, false, true, true, true, false, true];
    for (const rows of [true, false]) {
      for (let r = 0; r < size; r++) {
        let run = 1;
        for (let c = 1; c <= size; c++) {
          if (c < size && at(r, c, rows) === at(r, c - 1, rows)) run++;
          else {
            if (run >= 5) score += run - 2;
            run = 1;
          }
        }
        // 1:1:3:1:1 with four light modules on either side; outside the
        // symbol counts as light.
        for (let c = 0; c + 7 <= size; c++) {
          let match = true;
          for (let k = 0; k < 7 && match; k++) match = at(r, c + k, rows) === finderLike[k];
          if (!match) continue;
          const light = (from) => {
            for (let k = from; k < from + 4; k++) if (k >= 0 && k < size && at(r, k, rows)) return false;
            return true;
          };
          if (light(c - 4)) score += 40;
          if (light(c + 7)) score += 40;
        }
      }
    }
    let darkCount = 0;
    for (let r = 0; r < size; r++) {
      for (let c = 0; c < size; c++) {
        if (dark[r][c]) darkCount++;
        if (r + 1 < size && c + 1 < size) {
          const v = dark[r][c];
          if (dark[r][c + 1] === v && dark[r + 1][c] === v && dark[r + 1][c + 1] === v) score += 3;
        }
      }
    }
    score += 10 * Math.floor(Math.abs((darkCount * 100) / (size * size) - 50) / 5);
    return score;
  }

  function encode(text, level = "M") {
    if (!LEVELS[level]) throw new Error("QR level must be L, M, Q or H");
    const seg = segment(String(text));
    let version = 1, words = null;
    for (; version <= 40; version++) if ((words = codewords(seg, version, level))) break;
    if (!words) throw new Error("Text too long for a QR code");
    const base = skeleton(version);
    place(base, words);
    let best = null;
    for (let mask = 0; mask < 8; mask++) {
      const dark = base.dark.map((row, r) => row.map((v, c) => (base.fn[r][c] ? v : v !== MASKS[mask](r, c))));
      const m = { size: base.size, dark };
      writeFormat(m, level, mask);
      const score = penalty(dark);
      if (!best || score < best.score) best = { score, mask, dark };
    }
    const { dark, mask } = best;
    return { version, size: base.size, level, mask, modules: dark, dark: (x, y) => dark[y][x] };
  }

  function draw(canvas, qr, scale) {
    const quiet = 4;
    const n = (qr.size + 2 * quiet) * scale;
    canvas.width = canvas.height = n;
    const g = canvas.getContext("2d");
    g.fillStyle = "#fff";
    g.fillRect(0, 0, n, n);
    g.fillStyle = "#000";
    for (let y = 0; y < qr.size; y++) {
      for (let x = 0; x < qr.size; x++) if (qr.dark(x, y)) g.fillRect((x + quiet) * scale, (y + quiet) * scale, scale, scale);
    }
  }

  return { encode, draw };
})();
