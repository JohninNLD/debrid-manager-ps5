// Runs web/app.js against a stand-in page and console, and counts what it asks for. A page that is just open must
// not keep reloading: every status and list request goes on to a debrid service.
//     node tests/test_page.js
"use strict";
const fs = require("fs");
const path = require("path");
const vm = require("vm");

function element() {
  const e = {
    value: "", textContent: "", className: "", disabled: false, hidden: false, dataset: {}, width: 200,
    classList: { add() {}, remove() {}, toggle() {}, contains: () => false },
    addEventListener() {}, setAttribute() {}, removeAttribute() {}, append() {}, replaceChildren() {},
    querySelector: () => element(), getContext: () => ({ fillRect() {} }),
  };
  return e;
}

// justSignedIn: the page loads signed out, then the console reports that the sign-in has been approved.
async function requestsMade(loggedIn, justSignedIn) {
  const asked = {};
  const status = { ok: true, ip: "10.0.0.2", mode: "host", version: "1", default_folder: "/data/x", providers: {} };
  for (const p of ["torbox", "realdebrid", "premiumize"]) {
    status.providers[p] = { title: p, logged_in: loggedIn, sign_in_available: true, key_file: "k", user: null };
  }
  const answers = {
    status, jobs: { ok: true, jobs: [], connections: 0, parallel: 1 }, streams: { ok: true, streams: [] },
    signin: { ok: true, logged_in: loggedIn, phase: "idle" }, update: { ok: true, newer: false }, list: { ok: true, data: [] },
  };
  const elements = {};
  const timers = new Set();
  const context = {
    document: {
      querySelector: (s) => (elements[s] = elements[s] || element()),
      querySelectorAll: () => [],
      createElement: element,
    },
    location: { hash: "" }, history: { replaceState() {} },
    localStorage: { getItem: () => null, setItem() {} },
    URLSearchParams, confirm: () => true, prompt: () => null,
    setTimeout: (f, ms) => { const t = setTimeout(f, ms); timers.add(t); return t; },
    clearTimeout,
    fetch: async (url) => {
      const name = url.replace("/api/", "").split("?")[0];
      asked[name] = (asked[name] || 0) + 1;
      if (asked[name] > 200) throw new Error("runaway: " + name); // stops a loop so the test can report it
      await new Promise((r) => setImmediate(r));
      if (justSignedIn && name === "signin") {
        for (const p of Object.values(status.providers)) p.logged_in = true;
        return { ok: true, status: 200, json: async () => ({ ok: true, logged_in: true, phase: "idle" }) };
      }
      const body = JSON.stringify(answers[name] || { ok: true }); // a fresh copy each time, as from the console
      return { ok: true, status: 200, json: async () => JSON.parse(body) };
    },
  };
  vm.createContext(context);
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "app.js"), "utf8"), context);
  await new Promise((r) => setTimeout(r, 500));
  timers.forEach(clearTimeout);
  asked.page = context; // the script's own functions, to test them
  return asked;
}

(async () => {
  let failed = 0;
  for (const loggedIn of [true, false]) {
    const asked = await requestsMade(loggedIn);
    const once = (asked.status || 0) === 1 && (asked.list || 0) <= 1 && (asked.signin || 0) <= 1;
    console.log((once ? "ok   " : "FAIL ") + "an open page asks once (" + (loggedIn ? "signed in" : "signed out") + "): " +
      JSON.stringify({ ...asked, page: undefined }));
    failed += once ? 0 : 1;
  }
  const asked = await requestsMade(false, true);
  const reloaded = asked.status === 2 && asked.list === 1;
  console.log((reloaded ? "ok   " : "FAIL ") + "a finished sign-in reloads the page once: " + JSON.stringify({ ...asked, page: undefined }));
  failed += reloaded ? 0 : 1;
  const names = [
    "Astro.Bot.PS5-DUPLEX", "Game [PPSA38500] [v01.002].pkg", "Old Game CUSA01234", "Racer PS4 FPKG", "Tool.ps4.pkg",
    "Movie.2024.1080p", "EPS4 episode", "pkgsrc-notes.txt",
  ];
  const pick = (on) => names.filter((n) => asked.page.matchesQuick(n, new Set(on))).join("|");
  const cases = [
    [[], names],
    [["ps5"], [names[0], names[1]]],
    [["ps4"], [names[2], names[3], names[4]]],
    [["ps4", "ps5"], names.slice(0, 5)],
    [["fpkg"], [names[1], names[3], names[4]]],
    [["ps4", "fpkg"], [names[3], names[4]]],
  ];
  for (const [on, want] of cases) {
    const right = pick(on) === want.join("|");
    console.log((right ? "ok   " : "FAIL ") + "quick filters [" + on + "]" + (right ? "" : ": " + pick(on)));
    failed += right ? 0 : 1;
  }
  process.exit(failed ? 1 : 0);
})();
