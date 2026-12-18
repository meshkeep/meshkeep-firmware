// The depot page (meshkeep-spec docs/web-interface.md, depot page). Served
// as /mk.js after the meshkeep-wasm glue and qr.js, in one module: the glue's
// exports (Client, Invite, parse*, statusName, replyTimeoutMs, __wbg_init)
// are in scope here. Kept in a block so its names never meet the glue's.
{
  const F = 173; // frame budget over the WebSocket
  const EVENT_VERSION = 1;
  const OK = 0, LOCKED = 7, DENIED = 8, BAD_FRAME = 4;
  const ERR_INPUT = 0x85, ERR_FULL = 0x88;
  const MAX_PINNED = 8;
  const REFRESH_MS = 10000;

  const $ = (id) => document.getElementById(id);
  const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
  const sameBytes = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
  const randomByte = () => crypto.getRandomValues(new Uint8Array(1))[0];

  let ws = null;
  let client = null;
  let onFrame = null; // the exchange in progress
  let onDrop = null;
  let queue = Promise.resolve();
  let hello = null;
  let info = null;
  let channels = [];
  let view = "depot";
  let timer = null;

  function say(el, text, kind) {
    const e = $(el);
    e.textContent = text || "";
    e.className = "msg" + (kind ? " " + kind : "");
  }

  function duration(s) {
    if (s < 60) return s + " s";
    const m = Math.floor(s / 60);
    if (m < 60) return m + " min";
    const h = Math.floor(m / 60);
    if (h < 48) return h + " h " + String(m % 60).padStart(2, "0") + " min";
    return Math.floor(h / 24) + " d " + (h % 24) + " h";
  }

  function kb(n) {
    return n < 10240 ? (n / 1024).toFixed(1) + " KB" : Math.round(n / 1024) + " KB";
  }

  class Refused extends Error {
    constructor(r) {
      super(r.statusName);
      this.status = r.status;
    }
  }

  // ---- Link ----

  function connect() {
    return new Promise((resolve, reject) => {
      const s = new WebSocket("ws://" + location.host + "/mk");
      s.binaryType = "arraybuffer";
      s.onopen = () => { ws = s; setConn("Connected", false); resolve(); };
      s.onmessage = (e) => {
        if (typeof e.data !== "string" && onFrame) onFrame(new Uint8Array(e.data));
      };
      s.onclose = () => {
        if (ws === s) ws = null;
        if (onDrop) onDrop();
        setConn("Disconnected. Reload the page to reconnect.", true);
        reject(new Error("closed"));
      };
    });
  }

  function setConn(text, off) {
    const c = $("conn");
    c.textContent = text;
    c.className = off ? "off" : "";
  }

  // One exchange at a time, in order.
  function run(make) {
    const p = queue.then(() => exchange(make()));
    queue = p.catch(() => {});
    return p;
  }

  function exchange(ex) {
    return new Promise((resolve, reject) => {
      let t = null;
      const finish = (fn, v) => {
        clearTimeout(t);
        onFrame = onDrop = null;
        ex.free();
        fn(v);
      };
      const step = (s) => {
        const kind = s.kind;
        if (kind === "send") {
          const frame = s.frame;
          s.free();
          if (!ws) return finish(reject, new Error("offline"));
          ws.send(frame); // send copies it
          frame.fill(0); // it may hold a password or keys
          clearTimeout(t);
          t = setTimeout(() => step(ex.onTimeout()), replyTimeoutMs());
        } else if (kind === "wait") {
          s.free();
        } else if (kind === "done") {
          const r = s.response;
          s.free();
          const out = { op: r.op, status: r.status, statusName: r.statusName, body: r.body };
          r.free();
          finish(resolve, out);
        } else {
          const why = s.failure;
          s.free();
          finish(reject, new Error(why));
        }
      };
      onFrame = (f) => step(ex.onFrame(f));
      onDrop = () => finish(reject, new Error("offline"));
      step(ex.start());
    });
  }

  // The reply, or throws Refused for any status but OK. LOCKED sends the
  // user to the password.
  async function ok(make) {
    const r = await run(make);
    if (r.status === LOCKED) {
      if (info) info.unlocked = false;
      showLock();
    }
    if (r.status !== OK) throw new Refused(r);
    return r;
  }

  function failText(e) {
    if (e instanceof Refused) {
      if (e.status === LOCKED) return "Locked. Enter the password.";
      return "Depot answered " + e.message + ".";
    }
    if (e.message === "offline") return "Not connected. Reload the page.";
    if (e.message === "no-reply") return "No reply from the depot. Try again.";
    return e.message;
  }

  // ---- Reads ----

  async function readInfo() {
    const r = await ok(() => client.depotInfo());
    const d = parseDepotInfo(r.body);
    if (!d) throw new Error("Bad DEPOT_INFO reply.");
    info = {
      passwordSet: d.passwordSet, unlocked: d.unlocked, channels: d.channels, maxChannels: d.maxChannels,
      storeState: d.storeState, storeBytes: d.storeBytes, storeUsed: d.storeUsed, runningS: d.runningS,
      faults: d.faults, espnow: d.espnow, espnowChannel: d.espnowChannel,
    };
    d.free();
    return info;
  }

  async function readChannels() {
    const list = [];
    for (let i = 0; ; i++) {
      const r = await ok(() => client.depotChannel(i));
      const c = parseDepotChannel(r.body);
      if (!c) throw new Error("Bad DEPOT_CHANNEL reply.");
      const e = c.entry;
      const count = c.channels;
      c.free();
      if (!e) break;
      list.push({ hash: e.hash, id: e.depotId, epoch: e.epoch, held: e.held, oldestS: e.oldestS, paths: e.pathCount });
      e.free();
      if (i + 1 >= count) break;
    }
    channels = list;
    return list;
  }

  // DEPOT_ANNOUNCEMENTS body: channels (1), then count k (1) and k entries of
  // depot time (4, LE), kind (1), where (1), prefixes (1).
  function parseAnnouncements(b) {
    if (b.length < 2) return [];
    const k = b[1];
    const out = [];
    for (let i = 0; i < k && 2 + 7 * (i + 1) <= b.length; i++) {
      const o = 2 + 7 * i;
      out.push({ time: (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0, kind: b[o + 4], where: b[o + 5], prefixes: b[o + 6] });
    }
    return out;
  }

  // ---- Lock ----

  function locked() {
    return !info || !info.unlocked;
  }

  function showLock() {
    const claim = info && !info.passwordSet;
    $("lock-title").textContent = claim ? "Claim this depot" : "Unlock";
    $("lock-text").textContent = claim
      ? "No password is set. Choose a provisioning password: it guards every channel on this depot."
      : "Enter the depot's provisioning password.";
    $("pw2-row").hidden = !claim;
    $("lock-go").textContent = claim ? "Claim" : "Unlock";
    $("lock").hidden = false;
    for (const v of document.querySelectorAll(".view")) v.hidden = true;
    $("pw").focus();
  }

  function passwordError(pw, pw2) {
    const n = new TextEncoder().encode(pw).length;
    if (n < 8 || n > 63) return "Password must be 8 to 63 bytes.";
    if (pw2 !== null && pw !== pw2) return "Passwords differ.";
    return null;
  }

  async function submitLock(ev) {
    ev.preventDefault();
    const claim = info && !info.passwordSet;
    const pw = $("pw").value;
    const bad = claim ? passwordError(pw, $("pw2").value) : null;
    if (bad) return say("lock-msg", bad, "bad");
    $("lock-go").disabled = true;
    say("lock-msg", claim ? "Claiming" : "Checking");
    const bytes = new TextEncoder().encode(pw);
    try {
      const r = await run(() => (claim ? client.setPassword(bytes) : client.unlock(bytes)));
      if (r.status === OK) {
        $("pw").value = $("pw2").value = "";
        say("lock-msg", "");
        await readInfo();
        $("lock").hidden = true;
        await show(view);
      } else if (r.status === DENIED) {
        say("lock-msg", "Password refused. After 5 failures the depot takes one try a minute.", "bad");
      } else if (r.status === BAD_FRAME) {
        say("lock-msg", "Password must be 8 to 63 bytes.", "bad");
      } else if (r.status === LOCKED) {
        // Claimed by someone else meanwhile.
        await readInfo();
        showLock();
        say("lock-msg", "Depot is already claimed. Enter its password.", "bad");
      } else {
        say("lock-msg", "Depot answered " + r.statusName + ".", "bad");
      }
    } catch (e) {
      say("lock-msg", failText(e), "bad");
    } finally {
      bytes.fill(0);
      $("lock-go").disabled = false;
    }
  }

  // ---- Views ----

  const STORE = ["running", "full", "stuck"];

  function renderDepot() {
    const v = hello.coreVersion;
    $("d-version").textContent = v.join(".");
    $("d-running").textContent = duration(info.runningS);
    $("d-store").textContent = STORE[info.storeState] || "state " + info.storeState;
    const pct = info.storeBytes ? Math.round((100 * info.storeUsed) / info.storeBytes) : 0;
    $("d-used").textContent = kb(info.storeUsed) + " of " + kb(info.storeBytes) + " (" + pct + "%)";
    const f = [];
    if ((info.faults | hello.faults) & 1) f.push("storage");
    if ((info.faults | hello.faults) & 2) f.push("journal");
    $("d-faults").textContent = f.length ? f.join(", ") : "none";
    $("d-channels").textContent = info.channels + " of " + info.maxChannels;
    $("d-espnow").textContent = info.espnowChannel === 0 ? "not fitted"
      : (info.espnow ? "on" : "off") + ", channel " + info.espnowChannel;
    $("d-password").textContent = !info.passwordSet ? "not set: depot is unclaimed"
      : info.unlocked ? "set, unlocked" : "set, locked";
  }

  async function refreshDepot() {
    try {
      await readInfo();
      if (view === "depot") renderDepot();
    } catch (e) {
      /* the connection line says why */
    }
  }

  function renderChannels() {
    const body = $("ch-rows");
    body.textContent = "";
    if (!channels.length) {
      const tr = body.insertRow();
      const td = tr.insertCell();
      td.colSpan = 7;
      td.className = "empty";
      td.textContent = "No channels. Add one under Provisioning.";
      return;
    }
    for (const c of channels) {
      const tr = body.insertRow();
      tr.dataset.depot = hex(c.id);
      for (const t of [hex([c.hash]), hex(c.id), String(c.epoch), String(c.held), c.held ? duration(c.oldestS) : "", String(c.paths)]) {
        const td = tr.insertCell();
        td.textContent = t;
        td.className = "mono";
      }
      const b = document.createElement("button");
      b.className = "danger";
      b.type = "button";
      b.textContent = "Remove";
      b.onclick = () => removeChannel(c, b);
      tr.insertCell().append(b);
    }
  }

  async function removeChannel(c, b) {
    if (!b.classList.contains("armed")) {
      b.classList.add("armed");
      b.textContent = "Confirm remove";
      say("ch-msg", "Removing drops its keys and every packet it holds.");
      return;
    }
    b.disabled = true;
    try {
      await ok(() => client.configureDepotRemove(c.id));
      await readChannels();
      await readInfo();
      renderChannels();
      say("ch-msg", "Removed " + hex(c.id) + ".", "good");
    } catch (e) {
      b.disabled = false;
      say("ch-msg", failText(e), "bad");
    }
  }

  const WHERE = (w) => (w === 0 ? "zero-hop" : w === 0xff ? "reply path" : "area path " + w);

  async function renderAnnouncements() {
    const box = $("ann");
    box.textContent = "";
    await readInfo();
    await readChannels();
    if (!channels.length) {
      box.innerHTML = '<p class="empty">No channels.</p>';
      return;
    }
    for (let i = 0; i < channels.length; i++) {
      const c = channels[i];
      const r = await ok(() => client.depotAnnouncements(i));
      const list = parseAnnouncements(r.body);
      const h = document.createElement("h3");
      h.textContent = "Channel " + hex([c.hash]) + ", depot " + hex(c.id);
      box.append(h);
      if (!list.length) {
        const p = document.createElement("p");
        p.className = "empty";
        p.textContent = "None since boot.";
        box.append(p);
        continue;
      }
      const t = document.createElement("table");
      t.innerHTML = "<thead><tr><th>Sent</th><th>Kind</th><th>Where</th><th>Prefixes</th></tr></thead>";
      const tb = t.createTBody();
      for (const a of list) {
        const tr = tb.insertRow();
        const ago = info.runningS >= a.time ? duration(info.runningS - a.time) + " ago" : "just now";
        for (const s of [ago, a.kind === 1 ? "new prefixes" : "idle", WHERE(a.where), String(a.prefixes)]) tr.insertCell().textContent = s;
      }
      box.append(t);
    }
  }

  function renderSettings() {
    const none = info.espnowChannel === 0;
    $("set-none").hidden = !none;
    $("set-fields").hidden = none;
    if (none) return;
    $("espnow").checked = info.espnow === 1;
    $("espnow-ch").value = String(info.espnowChannel);
  }

  async function saveSettings(ev) {
    ev.preventDefault();
    $("set-go").disabled = true;
    try {
      const on = $("espnow").checked ? 1 : 0;
      const ch = Number($("espnow-ch").value);
      await ok(() => client.depotSettings(on, ch));
      await readInfo();
      renderSettings();
      say("set-msg", "Saved.", "good");
    } catch (e) {
      say("set-msg", failText(e), "bad");
    } finally {
      $("set-go").disabled = false;
    }
  }

  // ---- Provisioning ----

  // Each line: repeater prefixes in hex, all of one size (1 to 3 bytes),
  // as path_len || path.
  function parsePaths(text) {
    const lines = text.split("\n").map((l) => l.trim()).filter((l) => l);
    if (lines.length > 8) throw new Error("At most 8 area paths.");
    return lines.map((l, n) => {
      const hops = l.split(/[\s,]+/);
      const size = hops[0].length / 2;
      const bad = "Area path " + (n + 1) + ": hex prefixes of 1 to 3 bytes, all one size.";
      if (![1, 2, 3].includes(size) || !hops.every((h) => h.length === size * 2 && /^[0-9a-f]+$/i.test(h))) throw new Error(bad);
      if (hops.length * size > 32 || hops.length > 63) throw new Error("Area path " + (n + 1) + ": at most 32 bytes.");
      const out = new Uint8Array(1 + hops.length * size);
      out[0] = ((size - 1) << 6) | hops.length;
      hops.forEach((h, i) => { for (let k = 0; k < size; k++) out[1 + i * size + k] = parseInt(h.substr(k * 2, 2), 16); });
      return out;
    });
  }

  function isPinned(invite, id) {
    return invite.depotIds.some((d) => sameBytes(d, id));
  }

  // CONFIGURE kind 1. The record holds keys: wiped once sent.
  async function configure(record) {
    try {
      const r = await run(() => client.configureDepotChannel(record));
      if (r.status === LOCKED) {
        info.unlocked = false;
        showLock();
        throw new Refused(r);
      }
      return r;
    } finally {
      record.fill(0);
    }
  }

  // Wire format, depot ID, from the depot web page.
  async function addChannel(ev) {
    ev.preventDefault();
    $("reissue").hidden = true;
    let invite = null;
    let paths;
    try {
      invite = Invite.parse($("invite").value);
    } catch (e) {
      return say("add-msg", "Not a Meshkeep invite. Paste the whole MESHKEEP: text.", "bad");
    }
    try {
      paths = parsePaths($("paths").value);
    } catch (e) {
      invite.free();
      return say("add-msg", e.message, "bad");
    }
    const clear = $("clear-paths").checked;
    if (clear && paths.length) {
      invite.free();
      return say("add-msg", "Clear area paths, or enter them: not both.", "bad");
    }
    $("add-go").disabled = true;
    say("add-msg", "Working");
    try {
      const hash = invite.channelHash;
      const held = await readChannels();
      const guard = (c) => {
        if (c.paths > 0 && !paths.length && !clear) {
          throw new Error("Depot holds " + c.paths + " area paths for this channel. Enter them, or tick Clear area paths.");
        }
      };
      let d = null;
      let sent = false;
      // This channel again, under a depot ID the invite pins.
      const again = held.find((c) => c.hash === hash && isPinned(invite, c.id));
      if (again) {
        guard(again);
        d = again.id;
      }
      // Anything else pins a new depot ID: refused before any write.
      if (!d && invite.depotIds.length >= MAX_PINNED) throw new Error("Invite already pins 8 depots.");
      // Left by an attempt that never reached the invite, or another channel
      // with the same hash: only this channel's record is accepted.
      if (!d) {
        for (const c of held.filter((c) => c.hash === hash && !isPinned(invite, c.id))) {
          guard(c);
          const r = await configure(invite.depotRecord(c.id, paths));
          if (r.status === OK) {
            d = c.id;
            sent = true;
            break;
          }
          if (r.status !== ERR_INPUT) throw new Refused(r);
        }
      }
      if (!d) {
        for (let i = 0; i < 16 && !d; i++) {
          const x = Uint8Array.from(invite.drawDepotId());
          if (!held.some((c) => sameBytes(c.id, x))) d = x;
        }
        if (!d) throw new Error("Could not draw a free depot ID. Try again.");
      }
      if (!sent) {
        const r = await configure(invite.depotRecord(d, paths));
        if (r.status === ERR_FULL) throw new Error("Depot holds " + info.maxChannels + " channels. Remove one first.");
        if (r.status === ERR_INPUT) throw new Error("Depot refused the channel.");
        if (r.status !== OK) throw new Refused(r);
      }
      const after = await readChannels();
      await readInfo();
      const c = after.find((x) => sameBytes(x.id, d));
      if (!c) throw new Error("Depot does not list the channel. Try again.");
      if (c.paths !== paths.length) throw new Error("Depot reports " + c.paths + " area paths, not " + paths.length + ". Try again.");
      const updated = held.some((x) => sameBytes(x.id, d));
      if (isPinned(invite, d)) {
        say("add-msg", "Area paths set on depot " + hex(d) + ".", "good");
      } else {
        const next = invite.withDepot(d);
        showInvite(next);
        next.free();
        say("add-msg", (updated ? "Channel kept as depot " : "Channel added as depot ") + hex(d) + ".", "good");
      }
      // The invite holds the channel secret: not left in the page.
      $("invite").value = "";
      $("paths").value = "";
      $("clear-paths").checked = false;
    } catch (e) {
      say("add-msg", failText(e), "bad");
    } finally {
      invite.free();
      $("add-go").disabled = false;
    }
  }

  function showInvite(inv) {
    const text = String(inv.toText());
    $("reissue-text").textContent = "Version " + inv.version + ", with this depot pinned. Import it into the app and share it with members.";
    $("reissue-invite").value = text;
    const qr = MkQr.encode(text);
    MkQr.draw($("qr"), qr, 4);
    $("reissue").hidden = false;
  }

  function copyInvite() {
    const t = $("reissue-invite");
    t.select();
    document.execCommand("copy");
  }

  async function changePassword(ev) {
    ev.preventDefault();
    const pw = $("new-pw").value;
    const bad = passwordError(pw, $("new-pw2").value);
    if (bad) return say("pw-msg", bad, "bad");
    $("pw-go").disabled = true;
    const bytes = new TextEncoder().encode(pw);
    try {
      await ok(() => client.setPassword(bytes));
      $("new-pw").value = $("new-pw2").value = "";
      say("pw-msg", "Password changed.", "good");
    } catch (e) {
      say("pw-msg", failText(e), "bad");
    } finally {
      bytes.fill(0);
      $("pw-go").disabled = false;
    }
  }

  // ---- Navigation ----

  const NEEDS_UNLOCK = { channels: true, announcements: true, provisioning: true, settings: true };

  async function show(name) {
    view = name;
    for (const b of $("tabs").children) b.setAttribute("aria-selected", String(b.dataset.view === name));
    clearInterval(timer);
    timer = null;
    $("lock").hidden = true;
    for (const v of document.querySelectorAll(".view")) v.hidden = v.id !== "v-" + name;
    try {
      await readInfo();
      if (NEEDS_UNLOCK[name] && locked()) return showLock();
      if (name === "depot") {
        renderDepot();
        timer = setInterval(refreshDepot, REFRESH_MS);
      } else if (name === "channels") {
        say("ch-msg", "");
        await readChannels();
        renderChannels();
      } else if (name === "announcements") {
        say("ann-msg", "");
        await renderAnnouncements();
      } else if (name === "settings") {
        say("set-msg", "");
        renderSettings();
      }
    } catch (e) {
      const where = { channels: "ch-msg", announcements: "ann-msg", settings: "set-msg", provisioning: "add-msg" }[name];
      if (where) say(where, failText(e), "bad");
    }
  }

  async function start() {
    for (let c = 1; c <= 13; c++) $("espnow-ch").add(new Option(String(c), String(c)));
    for (const b of $("tabs").children) b.onclick = () => show(b.dataset.view);
    $("lock-form").onsubmit = submitLock;
    $("add-form").onsubmit = addChannel;
    $("pw-form").onsubmit = changePassword;
    $("set-form").onsubmit = saveSettings;
    $("copy").onclick = copyInvite;
    try {
      await __wbg_init();
      client = new Client(F, randomByte());
      await connect();
      const r = await run(() => client.hello(EVENT_VERSION));
      const h = r.status === OK ? parseHello(r.body) : null;
      if (!h) throw new Error("Radio did not answer HELLO.");
      hello = { coreVersion: Array.from(h.coreVersion), faults: h.faults, depot: h.depot };
      h.free();
      if (!hello.depot) throw new Error("This radio is not a depot.");
      await show("depot");
    } catch (e) {
      const f = $("fatal");
      f.textContent = e.message === "closed" ? "Cannot reach the radio. Reload the page." : failText(e);
      f.hidden = false;
    }
  }

  start();
}
