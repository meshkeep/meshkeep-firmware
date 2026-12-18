// Browser tests of the depot page. meshkeep/web/test/run.sh builds the page
// and the test server and sets MKPAGE_ASSETS and MKPAGE_SERVER.
const { defineConfig } = require("@playwright/test");

module.exports = defineConfig({
  testDir: ".",
  testMatch: "*.spec.js",
  fullyParallel: false,
  workers: 2,
  retries: 0,
  reporter: [["list"]],
  use: { browserName: "chromium", headless: true },
});
