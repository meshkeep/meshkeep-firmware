// The page's QR encoder (meshkeep/web/assets/qr.js), decoded by jsQR, at
// every length from version 1 to past the longest invite (209 characters,
// version 8 at level M), in alphanumeric and byte mode.
const { test, expect } = require("@playwright/test");
const fs = require("node:fs");
const path = require("node:path");
const jsQR = require("jsqr");

const QR_JS = fs.readFileSync(path.join(__dirname, "..", "assets", "qr.js"), "utf8");
const B32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

test("codes decode to their text", async ({ page }) => {
  await page.setContent("<canvas id=c></canvas>");
  await page.addScriptTag({ content: QR_JS + "\nwindow.MkQr = MkQr;" });
  const texts = [];
  for (let n = 1; n <= 300; n += 7) {
    let s = "MESHKEEP:";
    for (let i = 0; s.length < n + 9; i++) s += B32[(i * 7 + n) % 32];
    texts.push(s);
  }
  texts.push("meshkeep:lower case is byte mode", "x");
  for (const text of texts) {
    const img = await page.evaluate((t) => {
      const c = document.getElementById("c");
      const qr = window.MkQr.encode(t);
      window.MkQr.draw(c, qr, 3);
      const d = c.getContext("2d").getImageData(0, 0, c.width, c.height);
      return { w: c.width, h: c.height, data: Array.from(d.data), version: qr.version };
    }, text);
    const r = jsQR(Uint8ClampedArray.from(img.data), img.w, img.h);
    expect(r && r.data, text + " (version " + img.version + ")").toBe(text);
  }
});
