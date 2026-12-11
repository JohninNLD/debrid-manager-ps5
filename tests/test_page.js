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
    style: {setProperty() {}}, focus() {this.focusCalls=(this.focusCalls||0)+1;}, contains() {return false;}, handlers: {},
    classList: { values:new Set(), add(...names) {names.forEach(n=>this.values.add(n));}, remove(...names) {names.forEach(n=>this.values.delete(n));}, toggle(n,on) {if(on===undefined? !this.values.has(n):on)this.values.add(n);else this.values.delete(n);}, contains(n) {return this.values.has(n);} },
    addEventListener(name, fn) { this.handlers[name] = fn; }, setAttribute() {}, removeAttribute() {}, append() {}, replaceChildren() {},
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
    window: {scrollY:0,scrollTo() {}}, requestAnimationFrame: (f) => f(),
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
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "library.js"), "utf8"), context);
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
    const once = (asked.status || 0) === 1 && (asked.list || 0) <= 3 && (asked.signin || 0) <= 1;
    console.log((once ? "ok   " : "FAIL ") + "an open page asks once (" + (loggedIn ? "signed in" : "signed out") + "): " +
      JSON.stringify({ ...asked, page: undefined }));
    failed += once ? 0 : 1;
  }
  const asked = await requestsMade(false, true);
  const reloaded = asked.status === 2 && asked.list === 3;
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
  // The actual production model: missing metadata, identity, and source routing across merged feeds.
  const L = require("../web/library.js");
  const assert = require("assert/strict");
  const tb = L.normalize("torbox", "usenet", [{id: 7, name: "Title PS5 FPKG", size: 12, created_at: "2026-12-10T12:00:00Z"}])[0];
  const other = L.normalize("torbox", "torrents", [{id: 7, name: "Other"}])[0];
  assert.notEqual(tb._key, other._key);
  assert.equal(tb._kind, "usenet");
  const pm = L.normalize("premiumize", "pm-cloud", [{id:"f",name:"File",size:0,created_at:1796904000},{id:"d",name:"Directory",_folder:true}]);
  assert.equal(pm[0]._bytes, 0);
  assert.equal(pm[1]._bytes, null);
  assert.equal(pm[1]._added, null);
  const invalidDate=L.normalize("premiumize","pm-transfers",[{id:"invalid-date",name:"Unknown",created_at:"not-a-date"},{id:"overflow-date",name:"Too far",created_at:1e30}]);
  assert.equal(invalidDate[0]._added,null);
  assert.equal(invalidDate[1]._added,null);
  const rows = [tb, pm[1], pm[0]];
  for (const order of ["size-desc", "size-asc", "date-desc", "date-asc"]) {
    assert.equal(rows.slice().sort(L.compare(order)).pop()._key, pm[1]._key);
  }
  assert.equal(tb._added, pm[0]._added);
  const cloud = L.normalize("premiumize", "pm-cloud", [{id:"file-1",name:"Same",size:4},{id:"folder-1",name:"Folder",_folder:true}]);
  const transfers = L.normalize("premiumize", "pm-transfers", [{id:"t1",name:"Same",status:"finished",file_id:"file-1"},{id:"t2",name:"Folder",status:"seeding",folder_id:"folder-1"},{id:"t3",name:"Same",status:"error"}]);
  const merged = L.mergePremiumize(cloud, transfers);
  assert.equal(merged.length, 3);
  assert.equal(merged.filter(x=>x._source==="pm-transfers")[0].id, "t3");
  assert.equal(L.matches(tb, "title", new Set(["ps4","ps5","fpkg"])), true);
  assert.equal(L.matches(tb, "title", new Set(["ps4"])), false);
  console.log("ok   merged library keeps identities/routing, unknown metadata, numeric dates and cloud reconciliation truthful");
  const topDialogs=vm.runInContext('showModal("#details-modal");showModal("#picker");[modalStack[modalStack.length-1],document.querySelector("#details-modal").inert]', asked.page);
  assert.deepEqual(Array.from(topDialogs),["#picker",true]);
  vm.runInContext('hideModal("#picker");hideModal("#details-modal")',asked.page);
  console.log("ok   nested dialogs keep the visible picker on top");
  const doc=asked.page.document;
  doc.querySelector("#url").value="https://files.example/demo.bin";
  doc.querySelector("#url-via").value="url";
  await doc.querySelector("#url-form").handlers.submit({preventDefault() {}});
  assert.equal(doc.querySelector("#url").value, "");
  assert.equal(doc.querySelector("#url-modal").classList.contains("hidden"), true);
  console.log("ok   a queued link closes its dialog and clears the submitted URL");
  const parentClose=element(), parent=doc.querySelector("#details-modal");
  parent.querySelector=()=>parentClose;
  vm.runInContext('showModal("#details-modal")',asked.page);
  const before=parentClose.focusCalls;
  doc.querySelector("#picker").classList.add("hidden");
  vm.runInContext('closePicker(null)',asked.page);
  assert.equal(parentClose.focusCalls,before);
  vm.runInContext('hideModal("#details-modal");showModal("#url-modal")',asked.page);
  const realFetch=asked.page.fetch;
  asked.page.fetch=async (url,opts)=>url==="/api/download"?{ok:false,status:400,json:async()=>({ok:false,error:"unsupported link"})}:realFetch(url,opts);
  doc.querySelector("#url").value="ftp://example.invalid/demo.bin";
  const inputFocus=doc.querySelector("#url").focusCalls||0;
  await doc.querySelector("#url-form").handlers.submit({preventDefault() {}});
  assert.equal(doc.querySelector("#url").value,"ftp://example.invalid/demo.bin");
  assert.equal(doc.querySelector("#url-modal").classList.contains("hidden"),false);
  assert.ok(doc.querySelector("#url-error").textContent.length>0);
  assert.equal(doc.querySelector("#url").focusCalls,inputFocus+1);
  assert.equal(doc.querySelector("#url").disabled,false);
  asked.page.fetch=realFetch;
  console.log("ok   a hidden picker cannot steal its parent trigger and rejected links retain input focus");
  // A short page does not override an authoritative remaining total, including when pages overlap.
  const rdRow=(id)=>({id,filename:"Sparse "+id,bytes:1024,status:"downloaded",links:[]});
  let pageRows=[rdRow("a")], reported=5;
  asked.page.fetch=async (url,opts)=>url.startsWith("/api/rd/torrents")?{ok:true,status:200,json:async()=>({ok:true,data:pageRows,total:reported})}:realFetch(url,opts);
  doc.querySelector("#filter").value="";
  vm.runInContext('state.view="provider";state.provider="realdebrid";state.all=false;state.quick.clear();state.lists={"rd-history":{items:[],complete:true}}',asked.page);
  await vm.runInContext('loadSource("rd-torrents",true,false)',asked.page);
  assert.equal(vm.runInContext('state.lists["rd-torrents"].complete',asked.page),false);
  assert.match(doc.querySelector("#list-status").textContent,/loaded entries/);
  pageRows=[rdRow("a"),rdRow("b"),rdRow("c"),rdRow("d")];
  await vm.runInContext('loadSource("rd-torrents",false,true)',asked.page);
  assert.equal(vm.runInContext('state.lists["rd-torrents"].items.length',asked.page),4);
  assert.equal(vm.runInContext('state.lists["rd-torrents"].complete',asked.page),false);
  pageRows=[];
  await vm.runInContext('loadSource("rd-torrents",false,true)',asked.page);
  assert.match(vm.runInContext('state.lists["rd-torrents"].error',asked.page),/coverage is incomplete/);
  pageRows=[rdRow("a"),rdRow("b"),rdRow("c"),rdRow("d"),rdRow("e")];
  await vm.runInContext('loadSource("rd-torrents",true,false)',asked.page);
  assert.equal(vm.runInContext('state.lists["rd-torrents"].complete',asked.page),true);
  assert.equal(vm.runInContext('state.lists["rd-torrents"].error',asked.page),"");
  asked.page.fetch=realFetch;
  console.log("ok   short/overlapping pages and stale provider totals cannot imply complete search coverage");
  const groupTree={root:{files:[{id:"a",name:"base.pkg",size:3}],folders:[{id:"extras",name:"Extras"}]},extras:{files:[{id:"b",name:"update.pkg",size:5},{id:"c",name:"empty.txt",size:0}],folders:[]}};
  const group=await L.collectGroup("root",async id=>groupTree[id]);
  assert.equal(group.totalSize,8);assert.equal(group.fileCount,3);
  assert.deepEqual(group.files.map(f=>f.relative_path).sort(),["Extras/empty.txt","Extras/update.pkg","base.pkg"]);
  const unknown=await L.collectGroup("root",async()=>({files:[{id:"u",name:"unknown.bin",size:null}]}));
  assert.equal(unknown.totalSize,null);
  const duplicate=await L.collectGroup("root",async()=>({files:[{id:"d",name:"one.bin",size:4},{id:"d",name:"one.bin",size:4}]}));
  assert.equal(duplicate.fileCount,1);assert.equal(duplicate.totalSize,4);
  await assert.rejects(L.collectGroup("root",async()=>({folders:[{id:"root",name:"loop"}]})),/repeated/);
  await assert.rejects(L.collectGroup("root",async id=>groupTree[id],{maxFiles:2}),/too large/);
  const indexed=L.normalize("premiumize","pm-cloud",[{id:"container",name:"Release",_folder:true}]);indexed[0].files=group.files;indexed[0]._containerIds=group.containerIds;
  assert.equal(L.mergePremiumize(indexed,L.normalize("premiumize","pm-transfers",[{id:"done",name:"Update",status:"finished",file_id:"b"}])).length,1);
  assert.equal(L.matches(indexed[0],"extras/update",new Set()),true);
  assert.equal(L.mergePremiumize(indexed,L.normalize("premiumize","pm-transfers",[{id:"sub-transfer",name:"Extra files",status:"finished",folder_id:"extras"}])).length,1);
  assert.equal(typeof asked.page.openPmFolder,"undefined");
  assert.equal(vm.runInContext('JSON.stringify(providerKeys("premiumize"))',asked.page),'["pm-cloud:","pm-transfers"]');
  console.log("ok   Premiumize cloud groups have complete file totals, flat relative paths and no folder-navigation workflow");
  process.exit(failed ? 1 : 0);
})();
