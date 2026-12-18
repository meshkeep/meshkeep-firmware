// Node tests of the page's QR encoder (meshkeep/web/assets/qr.js): codes at
// every version and level decode to their text with jsQR, a decoder used
// only here, and the capacities match the standard's tables.
//   node --test meshkeep/web/test/qr.test.js
const test = require("node:test");
const assert = require("node:assert");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const jsQR = require("jsqr");

const ctx = { TextEncoder };
vm.runInNewContext(fs.readFileSync(path.join(__dirname, "..", "assets", "qr.js"), "utf8") + "\nthis.MkQr = MkQr;", ctx);
const { MkQr } = ctx;
const B32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

function decode(qr) {
  const scale = 2, quiet = 4;
  const n = (qr.size + 2 * quiet) * scale;
  const px = new Uint8ClampedArray(n * n * 4).fill(255);
  for (let y = 0; y < qr.size; y++) {
    for (let x = 0; x < qr.size; x++) {
      if (!qr.dark(x, y)) continue;
      for (let dy = 0; dy < scale; dy++) {
        for (let dx = 0; dx < scale; dx++) {
          const i = (((y + quiet) * scale + dy) * n + (x + quiet) * scale + dx) * 4;
          px[i] = px[i + 1] = px[i + 2] = 0;
        }
      }
    }
  }
  const r = jsQR(px, n, n, { inversionAttempts: "dontInvert" });
  return r && r.data;
}

function invite(n) {
  let s = "MESHKEEP:";
  for (let i = 0; s.length < n; i++) s += B32[(i * 11 + n) % 32];
  return s.slice(0, n);
}
const bytes = (n) => Array.from({ length: n }, (_, i) => "meshkeep~"[i % 9]).join("");

// Longest text from lo that still fits the version.
function longest(make, version, level, lo) {
  let hi = lo * 2 + 64;
  while (lo < hi) {
    const mid = Math.ceil((lo + hi) / 2);
    let fits;
    try {
      fits = MkQr.encode(make(mid), level).version <= version;
    } catch {
      fits = false; // past version 40
    }
    if (fits) lo = mid;
    else hi = mid - 1;
  }
  return lo;
}

// From the standard's capacity tables.
test("capacities", () => {
  const cases = [
    [invite, 1, "M", 20], [bytes, 1, "M", 14], [invite, 1, "L", 25], [bytes, 1, "H", 7],
    [invite, 10, "M", 311], [bytes, 10, "M", 213], [invite, 13, "M", 483], [bytes, 13, "M", 331],
    [bytes, 40, "L", 2953], [invite, 40, "H", 1852],
  ];
  for (const [make, version, level, n] of cases) {
    assert.strictEqual(MkQr.encode(make(n), level).version, version, make.name + " " + n + " " + level);
    if (version < 40) assert.strictEqual(MkQr.encode(make(n + 1), level).version, version + 1, make.name + " " + (n + 1) + " " + level);
    else assert.throws(() => MkQr.encode(make(n + 1), level));
  }
});

for (const level of ["L", "M", "Q", "H"]) {
  test("versions 1 to 40 decode, level " + level, () => {
    let n = { invite: 1, bytes: 1 };
    for (let version = 1; version <= 40; version++) {
      for (const make of [invite, bytes]) {
        // Shortest and longest text at this version.
        const lo = n[make.name];
        const hi = version === 40 ? lo : longest(make, version, level, lo);
        for (const len of new Set([lo, hi])) {
          const text = make(len);
          const qr = MkQr.encode(text, level);
          assert.strictEqual(qr.version, version, make.name + " " + len);
          // jsQR 1.4.0 has the version 23 alignment centres wrong (74 for
          // 78), so it cannot read any version 23 code.
          if (version === 23) continue;
          assert.strictEqual(decode(qr), text, level + " version " + version + " " + make.name + " " + len);
        }
        n[make.name] = hi + 1;
      }
    }
  });
}

test("every mask decodes", () => {
  const seen = new Set();
  for (let len = 10; seen.size < 8 && len < 400; len++) {
    const text = invite(len);
    const qr = MkQr.encode(text);
    seen.add(qr.mask);
    assert.strictEqual(decode(qr), text);
  }
  assert.strictEqual(seen.size, 8);
});

test("UTF-8 text decodes", () => {
  const text = "Depot caf\u00e9 \u00b0 \u4e2d";
  assert.strictEqual(decode(MkQr.encode(text)), text);
});
