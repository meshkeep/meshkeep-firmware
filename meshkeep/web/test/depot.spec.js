// The depot page against mkpage-test (meshkeep-core crates/meshkeep-pagetest):
// the page's files and a /mk WebSocket backed by the core's proto::Server.
// Each test gets its own server, so its own depot. Time is fake on both
// sides: page.clock in the browser, POST /test/advance on the server.
// Randomness is seeded on both sides; the seeds were fixed before the tests.
const { test: base, expect } = require("@playwright/test");
const { spawn } = require("node:child_process");
const { createHash } = require("node:crypto");
const jsQR = require("jsqr");

const SERVER_SEED = "6510";
const BROWSER_SEED = 0x82a1c3e5;
const PW = "correct horse";

const test = base.extend({
  depot: async ({}, use) => {
    const bin = process.env.MKPAGE_SERVER;
    const dir = process.env.MKPAGE_ASSETS;
    if (!bin || !dir) throw new Error("set MKPAGE_SERVER and MKPAGE_ASSETS, or use run.sh");
    const child = spawn(bin, [dir, "--seed", SERVER_SEED], { stdio: ["ignore", "pipe", "inherit"] });
    const url = await new Promise((resolve, reject) => {
      let buf = "";
      child.stdout.on("data", (d) => {
        buf += d;
        const m = buf.match(/listening (http:\/\/\S+)/);
        if (m) resolve(m[1]);
      });
      child.on("exit", (c) => reject(new Error("mkpage-test exited " + c)));
    });
    await use({
      url,
      advance: async (ms) => {
        const r = await fetch(url + "/test/advance?ms=" + ms, { method: "POST" });
        if (!r.ok) throw new Error("advance failed");
      },
    });
    child.kill();
  },
  page: async ({ page }, use) => {
    await page.addInitScript((seed) => {
      let s = seed >>> 0;
      const next = () => {
        s ^= s << 13; s >>>= 0;
        s ^= s >>> 17;
        s ^= s << 5; s >>>= 0;
        return s;
      };
      Object.defineProperty(Crypto.prototype, "getRandomValues", {
        configurable: true,
        value(a) {
          const b = new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
          for (let i = 0; i < b.length; i++) b[i] = next() & 0xff;
          return a;
        },
      });
    }, BROWSER_SEED);
    // Fixed start, and no timer fires unless a test moves the clock.
    await page.clock.install({ time: new Date("2026-12-18T09:00:00Z") });
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    await use(page);
    expect(errors).toEqual([]);
  },
});

// ---- Invites, built here from wire format section 9 ----

const B32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

function base32(bytes) {
  let out = "", bits = 0, val = 0;
  for (const b of bytes) {
    val = (val << 8) | b;
    bits += 8;
    while (bits >= 5) { out += B32[(val >>> (bits - 5)) & 31]; bits -= 5; }
  }
  if (bits > 0) out += B32[(val << (5 - bits)) & 31];
  return out;
}

function unbase32(s) {
  const out = [];
  let bits = 0, val = 0;
  for (const c of s) {
    val = (val << 5) | B32.indexOf(c);
    bits += 5;
    if (bits >= 8) { out.push((val >>> (bits - 8)) & 0xff); bits -= 8; }
  }
  return out;
}

function invite({ version, secret, depots = [], name = "Reading Half" }) {
  const b = [1, version & 0xff, version >> 8, ...secret];
  const le32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, v >>> 24];
  b.push(...le32(1797000000), ...le32(1797200000));
  b.push(depots.length);
  for (const d of depots) b.push(...d);
  b.push(0);
  const n = Buffer.from(name);
  b.push(n.length, ...n);
  return "MESHKEEP:" + base32(b);
}

function readInvite(text) {
  const b = unbase32(text.replace(/^MESHKEEP:/, ""));
  const version = b[1] | (b[2] << 8);
  const d = b[27];
  const depots = [];
  for (let i = 0; i < d; i++) depots.push(Buffer.from(b.slice(28 + 4 * i, 32 + 4 * i)).toString("hex"));
  return { version, depots };
}

const SECRET = Array.from({ length: 16 }, (_, i) => 0x10 + i);
const OTHER_DEPOT = [0xde, 0xad, 0xbe, 0xef];

// ---- Steps ----

async function open(page, depot) {
  await page.goto(depot.url + "/");
  await expect(page.locator("#conn")).toHaveText("Connected");
  await expect(page.locator("#d-channels")).toHaveText(/of 9/);
}

async function claim(page) {
  await page.getByRole("tab", { name: "Channels" }).click();
  await expect(page.locator("#lock-title")).toHaveText("Claim this depot");
  await page.locator("#pw").fill(PW);
  await page.locator("#pw2").fill(PW);
  await page.locator("#lock-go").click();
  await expect(page.locator("#v-channels")).toBeVisible();
}

async function add(page, text, paths) {
  await page.getByRole("tab", { name: "Provisioning" }).click();
  await page.locator("#invite").fill(text);
  await page.locator("#paths").fill(paths);
  await page.locator("#add-go").click();
}

async function qrText(page) {
  const img = await page.evaluate(() => {
    const c = document.getElementById("qr");
    const d = c.getContext("2d").getImageData(0, 0, c.width, c.height);
    return { w: c.width, h: c.height, data: Array.from(d.data) };
  });
  const r = jsQR(Uint8ClampedArray.from(img.data), img.w, img.h);
  return r && r.data;
}

// ---- Tests ----

test("an unclaimed depot is claimed with a new password", async ({ page, depot }) => {
  await open(page, depot);
  await expect(page.locator("#d-password")).toHaveText("not set: depot is unclaimed");
  await page.getByRole("tab", { name: "Channels" }).click();
  await page.locator("#pw").fill("short");
  await page.locator("#pw2").fill("short");
  await page.locator("#lock-go").click();
  await expect(page.locator("#lock-msg")).toHaveText("Password must be 8 to 63 bytes.");
  await page.locator("#pw").fill(PW);
  await page.locator("#pw2").fill(PW + "x");
  await page.locator("#lock-go").click();
  await expect(page.locator("#lock-msg")).toHaveText("Passwords differ.");
  await page.locator("#pw2").fill(PW);
  await page.locator("#lock-go").click();
  await expect(page.locator("#ch-rows")).toHaveText("No channels. Add one under Provisioning.");
  await page.getByRole("tab", { name: "Depot" }).click();
  await expect(page.locator("#d-password")).toHaveText("set, unlocked");
});

test("a claimed depot unlocks with its password and refuses a wrong one", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await page.reload(); // a new WebSocket: a new session, locked
  await expect(page.locator("#d-password")).toHaveText("set, locked");
  await page.getByRole("tab", { name: "Channels" }).click();
  await expect(page.locator("#lock-title")).toHaveText("Unlock");
  await expect(page.locator("#pw2-row")).toBeHidden();
  await page.locator("#pw").fill("wrong horse");
  await page.locator("#lock-go").click();
  await expect(page.locator("#lock-msg")).toHaveText("Password refused. After 5 failures the depot takes one try a minute.");
  await page.locator("#pw").fill(PW);
  await page.locator("#lock-go").click();
  await expect(page.locator("#v-channels")).toBeVisible();
  await expect(page.locator("#lock")).toBeHidden();
});

test("after 5 wrong passwords the depot takes the right one only after a minute", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await page.reload();
  await page.getByRole("tab", { name: "Channels" }).click();
  for (let i = 0; i < 5; i++) {
    await page.locator("#pw").fill("wrong horse " + i);
    await page.locator("#lock-go").click();
    await expect(page.locator("#lock-msg")).toHaveText(/^Password refused/);
    await page.locator("#lock-msg").evaluate((e) => { e.textContent = ""; });
  }
  await page.locator("#pw").fill(PW);
  await page.locator("#lock-go").click();
  await expect(page.locator("#lock-msg")).toHaveText(/^Password refused/);
  await depot.advance(60000);
  await page.locator("#pw").fill(PW);
  await page.locator("#lock-go").click();
  await expect(page.locator("#v-channels")).toBeVisible();
});

test("adding a channel pins a new depot ID in a reissued invite and its QR code", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  const text = invite({ version: 3, secret: SECRET, depots: [OTHER_DEPOT] });
  await add(page, text, "a1 b2");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added as depot [0-9a-f]{8}\.$/);
  const d = (await page.locator("#add-msg").textContent()).match(/[0-9a-f]{8}/)[0];

  const reissued = await page.locator("#reissue-invite").inputValue();
  expect(reissued).toMatch(/^MESHKEEP:[A-Z2-7]+$/);
  expect(readInvite(reissued)).toEqual({ version: 4, depots: ["deadbeef", d] });
  await expect(page.locator("#reissue-text")).toHaveText(/^Version 4, with this depot pinned\./);
  expect(await qrText(page)).toBe(reissued);

  await page.getByRole("tab", { name: "Channels" }).click();
  const row = page.locator(`#ch-rows tr[data-depot="${d}"]`);
  await expect(row.locator("td").nth(1)).toHaveText(d);
  await expect(row.locator("td").nth(5)).toHaveText("1");
  await page.getByRole("tab", { name: "Depot" }).click();
  await expect(page.locator("#d-channels")).toHaveText("1 of 9");
});

test("after adding a channel the QR and Copy are offered with the sharing line", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await add(page, invite({ version: 3, secret: SECRET }), "");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added as depot/);
  await expect(page.locator("#reissue")).toBeVisible();
  await expect(page.locator("#reissue-next")).toHaveText("Give this invite to everyone, including your own app.");
  await expect(page.locator("#reissue-next")).toBeVisible();
  const qr = page.locator("#qr");
  await expect(qr).toBeVisible();
  const reissued = await page.locator("#reissue-invite").inputValue();
  expect(readInvite(reissued).version).toBe(4);
  expect(await qrText(page)).toBe(reissued);
  const copy = page.locator("#copy");
  await expect(copy).toBeVisible();
  await expect(copy).toHaveText("Copy");
  await expect(copy).not.toHaveClass(/quiet/);
  await expect(copy).toHaveCSS("font-weight", "600");
});

test("area paths are set by pasting the invite that pins the depot", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await add(page, invite({ version: 1, secret: SECRET }), "a1 b2");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added/);
  const reissued = await page.locator("#reissue-invite").inputValue();
  const d = readInvite(reissued).depots[0];

  await add(page, reissued, "a1 b2\nc3d4 e5f6");
  await expect(page.locator("#add-msg")).toHaveText(`Area paths set on depot ${d}.`);
  await expect(page.locator("#reissue")).toBeHidden();
  await page.getByRole("tab", { name: "Channels" }).click();
  await expect(page.locator(`#ch-rows tr[data-depot="${d}"] td`).nth(5)).toHaveText("2");

  // An empty field would drop them: asked to say so.
  await add(page, reissued, "");
  await expect(page.locator("#add-msg")).toHaveText("Depot holds 2 area paths for this channel. Enter them, or tick Clear area paths.");
  await page.locator("#clear-paths").check();
  await page.locator("#add-go").click();
  await expect(page.locator("#add-msg")).toHaveText(`Area paths set on depot ${d}.`);

  // A success clears the form: the invite holds the channel secret.
  await expect(page.locator("#invite")).toHaveValue("");
  await expect(page.locator("#clear-paths")).not.toBeChecked();
  await page.locator("#clear-paths").check();
  await add(page, reissued, "a1");
  await expect(page.locator("#add-msg")).toHaveText("Clear area paths, or enter them: not both.");
  await page.locator("#clear-paths").uncheck();
  await page.locator("#paths").fill("a1 zz");
  await page.locator("#add-go").click();
  await expect(page.locator("#add-msg")).toHaveText("Area path 1: hex prefixes of 1 to 3 bytes, all one size.");
});

test("a channel left by an attempt that never reached the invite is kept", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  const first = invite({ version: 5, secret: SECRET });
  await add(page, first, "");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added/);
  const d = readInvite(await page.locator("#reissue-invite").inputValue()).depots[0];
  // The organiser lost the reissue and pastes the old invite again.
  await add(page, first, "");
  await expect(page.locator("#add-msg")).toHaveText(`Channel kept as depot ${d}.`);
  expect(readInvite(await page.locator("#reissue-invite").inputValue())).toEqual({ version: 6, depots: [d] });
  await page.getByRole("tab", { name: "Depot" }).click();
  await expect(page.locator("#d-channels")).toHaveText("1 of 9");
});

test("a held channel of another channel with the same hash is left alone", async ({ page, depot }) => {
  // A second secret whose channel hash (SHA-256 byte 0) equals SECRET's,
  // found by counting up from a fixed start.
  const h = (s) => createHash("sha256").update(Buffer.from(s)).digest()[0];
  let other = null;
  for (let n = 0; !other; n++) {
    const s = Array.from({ length: 16 }, (_, i) => (i < 12 ? 0x40 + i : (n >>> (8 * (i - 12))) & 0xff));
    if (h(s) === h(SECRET)) other = s;
  }
  await open(page, depot);
  await claim(page);
  await add(page, invite({ version: 1, secret: other, name: "Other" }), "");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added/);
  const theirs = readInvite(await page.locator("#reissue-invite").inputValue()).depots[0];

  await add(page, invite({ version: 1, secret: SECRET }), "");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added as depot [0-9a-f]{8}\.$/);
  const ours = readInvite(await page.locator("#reissue-invite").inputValue()).depots;
  expect(ours.length).toBe(1);
  expect(ours[0]).not.toBe(theirs);
  await page.getByRole("tab", { name: "Channels" }).click();
  await expect(page.locator("#ch-rows tr")).toHaveCount(2);
  await expect(page.locator(`#ch-rows tr[data-depot="${theirs}"]`)).toHaveCount(1);
  await expect(page.locator(`#ch-rows tr[data-depot="${ours[0]}"]`)).toHaveCount(1);
});

test("an invite that pins 8 depots is refused", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  const depots = Array.from({ length: 8 }, (_, i) => [1, 2, 3, i]);
  await add(page, invite({ version: 2, secret: SECRET, depots }), "");
  await expect(page.locator("#add-msg")).toHaveText("Invite already pins 8 depots.");
  await page.getByRole("tab", { name: "Depot" }).click();
  await expect(page.locator("#d-channels")).toHaveText("0 of 9");
  await add(page, "MESHKEEP:NOTANINVITE", "");
  await expect(page.locator("#add-msg")).toHaveText("Not a Meshkeep invite. Paste the whole MESHKEEP: text.");
});

test("a channel is removed after a second click", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await add(page, invite({ version: 1, secret: SECRET }), "");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added/);
  const d = readInvite(await page.locator("#reissue-invite").inputValue()).depots[0];
  await page.getByRole("tab", { name: "Channels" }).click();
  const button = page.locator(`#ch-rows tr[data-depot="${d}"] button`);
  await button.click();
  await expect(button).toHaveText("Confirm remove");
  await button.click();
  await expect(page.locator("#ch-msg")).toHaveText(`Removed ${d}.`);
  await expect(page.locator("#ch-rows")).toHaveText("No channels. Add one under Provisioning.");
});

test("announcements are listed per channel", async ({ page, depot }) => {
  await open(page, depot);
  await claim(page);
  await add(page, invite({ version: 1, secret: SECRET }), "a1");
  await expect(page.locator("#add-msg")).toHaveText(/^Channel added/);
  await depot.advance(90000);
  await page.getByRole("tab", { name: "Announcements" }).click();
  const rows = page.locator("#ann tbody tr");
  await expect(rows).toHaveCount(3);
  await expect(rows.nth(0)).toHaveText(["1 min ago", "new prefixes", "zero-hop", "2"].join(""));
  await expect(rows.nth(1)).toHaveText(["6 min ago", "idle", "area path 1", "0"].join(""));
  await expect(rows.nth(2)).toHaveText(["16 min ago", "idle", "reply path", "0"].join(""));
});

test("settings change ESP-NOW and its channel", async ({ page, depot }) => {
  await open(page, depot);
  await expect(page.locator("#d-espnow")).toHaveText("on, channel 1");
  await claim(page);
  await page.getByRole("tab", { name: "Settings" }).click();
  await expect(page.locator("#espnow")).toBeChecked();
  await page.locator("#espnow").uncheck();
  await page.locator("#espnow-ch").selectOption("6");
  await page.locator("#set-go").click();
  await expect(page.locator("#set-msg")).toHaveText("Saved.");
  await page.getByRole("tab", { name: "Depot" }).click();
  await expect(page.locator("#d-espnow")).toHaveText("off, channel 6");
});

test("the depot view refreshes every 10 s", async ({ page, depot }) => {
  await open(page, depot);
  await expect(page.locator("#d-running")).toHaveText("1 h 00 min");
  await depot.advance(5 * 60000);
  await page.clock.runFor(9000);
  await expect(page.locator("#d-running")).toHaveText("1 h 00 min");
  await page.clock.runFor(1000);
  await expect(page.locator("#d-running")).toHaveText("1 h 05 min");
});

test("the server serves only the page's paths, gzipped", async ({ depot }) => {
  for (const [path, type] of [["/", "text/html; charset=utf-8"], ["/mk.js", "text/javascript"], ["/mk.wasm", "application/wasm"]]) {
    const r = await fetch(depot.url + path);
    expect(r.status).toBe(200);
    expect(r.headers.get("content-type")).toBe(type);
    expect(r.headers.get("content-encoding")).toBe("gzip");
  }
  expect((await fetch(depot.url + "/other")).status).toBe(404);
});
