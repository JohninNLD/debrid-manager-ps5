// Debrid Manager for PS5 web UI. Talks only to the console; the console talks to TorBox, Real-Debrid and Premiumize.
"use strict";

const $ = (s) => document.querySelector(s);
if (typeof navigator !== "undefined" && /PlayStation 5/.test(navigator.userAgent)) document.documentElement.classList.add("tv");
const PROVIDERS = {
  torbox: {
    title: "TorBox",
    help: "You get a code to enter on torbox.app, or a QR code to scan with your phone. Once you approve it there, TorBox gives this console its own key.",
  },
  realdebrid: {
    title: "Real-Debrid",
    help: "You get a code to enter on real-debrid.com/device, or a QR code to scan with your phone. Once you approve it there, Real-Debrid gives this console its own token.",
  },
  premiumize: {
    title: "Premiumize",
    help: "You get a code to enter on premiumize.me/device, or a QR code to scan with your phone. Once you approve it, Premiumize gives this console its own token.",
  },
};
function loadPref(k, d) { try { return localStorage.getItem(k) || d; } catch (e) { return d; } }
function savePref(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* private mode */ } }

const hashProvider = location.hash.slice(1); // #torbox, #realdebrid or #premiumize picks the service (bookmarks)
const state = {
  provider: PROVIDERS[hashProvider] ? hashProvider : PROVIDERS[loadPref("provider", "")] ? loadPref("provider", "") : "torbox",
  lists: {}, open: new Set(), rdInfo: {}, pmGroups: new Map(), pmEpoch: 0, signin: {}, status: null, jobs: [], installs: [],
  pollTimer: 0, signinTimer: 0,
  view: hashProvider === "downloads" || hashProvider === "settings" ? hashProvider : "provider",
  quick: new Set(), // the quick filters that are on
  settings: null, free: -1, asked: null, // asked: failed jobs the user has been prompted about
  updateChecked: false, all: false, sort: loadPref("sort", "date-desc"), visible: 48, settingsSection: "downloads",
  detailsItem: null, rendering: null, inDetails: false, searchTimer: 0, jobNodes: new Map(), storageAt: 0, queueFilter: "all",
};

function el(tag, props, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props || {})) {
    if (k === "class") e.className = v;
    else if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
    else if (v !== undefined && v !== null && v !== false) e.setAttribute(k, v === true ? "" : v);
  }
  for (const c of children.flat()) if (c !== null && c !== undefined && c !== false) e.append(c.nodeType ? c : String(c));
  return e;
}

async function api(path, form) {
  const opts = form ? { method: "POST", headers: { "X-Debrid-Manager": "1" }, body: new URLSearchParams(form) } : {};
  let res;
  try { res = await fetch("/api/" + path, opts); } catch (e) { setConn(false); throw new Error("console not reachable"); }
  setConn(true);
  let data = null;
  try { data = await res.json(); } catch (e) { /* not JSON */ }
  if (!res.ok || !data || data.ok === false || data.success === false) {
    const msg = (data && (data.error && data.ok === false ? data.error : data.detail || data.error)) || ("HTTP " + res.status);
    const err = new Error(msg); err.status = res.status; err.data = data; throw err;
  }
  return data;
}

function setConn(ok) {
  const c = $("#conn");
  c.textContent = ok ? "Console online" : "Console offline";
  c.className = "pill " + (ok ? "ok" : "bad");
  $("#offline").classList.toggle("hidden", ok);
}

let toastTimer = 0;
function toast(msg) {
  const t = $("#toast");
  t.textContent = msg; t.classList.remove("hidden");
  clearTimeout(toastTimer); toastTimer = setTimeout(() => t.classList.add("hidden"), 3500);
}

function size(n) {
  if (n === undefined || n === null || n < 0) return "?";
  const u = ["B", "KB", "MB", "GB", "TB"]; let i = 0; let v = n;
  while (v >= 1024 && i < u.length - 1) { v /= 1024; i++; }
  return (i ? v.toFixed(v < 10 ? 2 : 1) : v) + " " + u[i];
}
function duration(s) {
  if (!isFinite(s) || s < 0) return "";
  s = Math.round(s);
  if (s < 60) return s + "s";
  if (s < 3600) return Math.floor(s / 60) + "m " + (s % 60) + "s";
  return Math.floor(s / 3600) + "h " + Math.floor((s % 3600) / 60) + "m";
}
const prov = () => state.status && state.status.providers[state.provider];

// ---------- quick filters ----------
// Release names say what a thing is for: the platform, its title ID (CUSA = PS4, PPSA = PS5), FPKG or a .pkg file.
const QUICK = {
  ps4: /(^|[^a-z0-9])(ps4|cusa\d{5})/i,
  ps5: /(^|[^a-z0-9])(ps5|ppsa\d{5})/i,
  fpkg: /fpkg|\.(pkg|ffpkg)([^a-z0-9]|$)/i,
  pkg: /\.pkg([^a-z0-9]|$)/i,
  ppsa: /(^|[^a-z0-9])ppsa\d{5}(?!\d)/i,
};
// text: an item's name and its files' names. PS4 and PS5 together mean either; FPKG narrows what is left.
function matchesQuick(text, on) {
  const platforms = ["ps4", "ps5"].filter((k) => on.has(k));
  return (!platforms.length || platforms.some((k) => QUICK[k].test(text))) && ["fpkg", "pkg", "ppsa"].every(k => !on.has(k) || QUICK[k].test(text));
}
const textOf = (it) => [it.name, it.filename, ...(Array.isArray(it.files) ? it.files.map((f) => f.name || f.path) : [])]
  .filter(Boolean).join("\n");
function wanted(it) { return Library.matches(it._key ? it : Library.normalize(state.provider, "local", [it])[0], $("#filter").value, state.quick); }
document.querySelectorAll("#quick button").forEach((b) => b.addEventListener("click", () => {
  const k = b.dataset.quick;
  if (state.quick.has(k)) state.quick.delete(k); else state.quick.add(k);
  b.classList.toggle("active", state.quick.has(k));
  b.setAttribute("aria-pressed", String(state.quick.has(k)));
  state.visible = 48;
  if (state.view === "downloads") renderJobs(); else renderList();
}));

// ---------- providers, login ----------
function navigate(view, provider) {
  state.view = view;
  if (provider) { state.provider = provider; state.all = false; savePref("provider", provider); }
  state.visible = 48;
  history.replaceState(null, "", "#" + (view === "provider" ? state.provider : view));
  render();
}
document.querySelectorAll(".top [data-provider], .top [data-view]").forEach(b => b.addEventListener("click", () => navigate(b.dataset.provider ? "provider" : b.dataset.view, b.dataset.provider)));
$("#storage-shortcut").addEventListener("click", () => {
  state.settingsSection = "downloads"; navigate("settings"); $("#storage-setting").focus(); loadSettings();
});
$("#brand").addEventListener("click", () => { state.settingsSection = "about"; navigate("settings"); });
document.querySelectorAll("[data-setting]").forEach(b => b.addEventListener("click", () => { state.settingsSection = b.dataset.setting; renderSettings(); }));

// ---------- the download folder and the other settings (saved on the console) ----------
function folder() { return state.status.default_folder; }

async function loadSettings() {
  let s;
  try { s = await api("settings"); } catch (e) { return; }
  const dateChanged = (state.settings && state.settings.date_order === 1) !== (s.date_order === 1);
  state.settings = s;
  state.status.default_folder = s.folder;
  state.free = s.free;
  state.storageAt = Date.now();
  renderSettings();
  if (dateChanged && state.view === "provider") renderList();
}

function driveLabel(path) {
  const m = String(path || "").match(/^\/mnt\/(usb|ext)(\d+)/);
  return m ? (m[1] === "usb" ? "USB " : "Extended drive ") + m[2] : path ? "Internal storage" : "Destination";
}
function renderSettings() {
  const s = state.settings;
  document.querySelectorAll(".save-path").forEach(e => { e.textContent = folder(); });
  document.querySelectorAll(".save-free").forEach(e => { e.textContent = state.free >= 0 ? size(state.free) + " available" : "Space unavailable"; });
  $("#storage-label").textContent = driveLabel(folder());
  $("#settings-drive").textContent = driveLabel(folder());
  document.querySelectorAll("[data-setting]").forEach(b => b.classList.toggle("active", b.dataset.setting === state.settingsSection));
  for (const id of ["downloads", "accounts", "console", "about"]) $("#settings-" + id).classList.toggle("hidden", id !== state.settingsSection);
  if (!s) return;
  $("#unpack").checked = s.unpack;
  $("#delete-archives").checked = s.delete_archives;
  $("#delete-archives").disabled = !s.unpack;
  $("#auto-remove").checked = !!s.auto_remove_completed;
  $("#connections").value = String(s.connections);
  $("#parallel").value = String(s.parallel);
  $("#date-order").value = String(s.date_order === 1 ? 1 : 0);
}

async function saveSettings(change) {
  try {
    state.settings = await api("settings", change);
  } catch (e) { toast(e.message); return false; }
  state.status.default_folder = state.settings.folder;
  state.free = state.settings.free;
  renderSettings();
  $("#settings-message").textContent = "Saved on your console.";
  return true;
}

for (const [id, key] of [["#unpack", "unpack"], ["#delete-archives", "delete"], ["#auto-remove", "auto_remove_completed"]])
  $(id).addEventListener("change", () => saveSettings({ [key]: $(id).checked ? "1" : "0" }));
for (const [id, key] of [["#connections", "connections"], ["#parallel", "parallel"]])
  $(id).addEventListener("change", () => saveSettings({ [key]: $(id).value }));
$("#date-order").addEventListener("change", () => saveSettings({ date_order: $("#date-order").value }));
document.querySelectorAll(".change-folder").forEach((b) => b.addEventListener("click", async () => {
  const path = await pickFolder(folder());
  if (path && await saveSettings({ folder: path })) toast("Downloads now go to " + path);
}));

async function loadStatus() {
  try {
    state.status = await api("status");
  } catch (e) {
    $("#conn").textContent = "console offline";
    setTimeout(loadStatus, 3000);
    return;
  }
  setConn(true);
  render();
  loadSettings();
  pollSignin(state.provider);
  pollJobs();
  showWhatsNew(state.status.version);
  if (!state.updateChecked) { state.updateChecked = true; checkUpdate(false); }
}

// Update check: the console asks GitHub for the newest release (cached there for 6 hours).
async function checkUpdate(manual) {
  let r;
  try { r = await api("update" + (manual ? "?fresh=1" : "")); } catch (e) { if (manual) toast("Update check failed: " + e.message); return; }
  const box = $("#update");
  if (r.newer) {
    box.replaceChildren(el("button", { class: "primary", onclick: installUpdate }, "Update available: " + r.latest));
    box.classList.remove("hidden");
  } else box.classList.add("hidden");
  if (manual) toast(r.newer ? "Update available: " + r.latest : r.error ? "Update check: " + r.error : "Up to date (" + r.current + ")");
}
$("#update-btn").addEventListener("click", () => checkUpdate(true));

async function installUpdate(ev) {
  const button = ev.currentTarget; button.disabled = true;
  try {
    const result = await api("update", {});
    button.textContent = "Starting " + result.version + "…";
    for (let i = 0; i < 30; i++) {
      await new Promise(resolve => setTimeout(resolve, 2000));
      try {
        const status = await api("status");
        if (status.version.replace(/^v/i, "") === result.version.replace(/^v/i, "")) { location.reload(); return; }
      } catch (e) { /* the server is restarting */ }
    }
    toast("Start the updated version from the payload manager.");
  } catch (e) { toast("Update failed: " + e.message); }
  button.disabled = false;
}

let whatsNewChecked = false;
async function showWhatsNew(version, manual = false) {
  if (!version || (!manual && (whatsNewChecked || version.includes("-")))) return;
  whatsNewChecked = true;
  if (!manual && loadPref("debrid.seen", "") === version) return;
  try {
    const response = await fetch("/release-notes.txt");
    if (!response.ok) return;
    const notes = await response.text();
    const body = notes.slice(notes.indexOf("\n") + 1).trim();
    if (!body) return;
    $("#whats-new-title").textContent = "What's new in Debrid Manager " + version;
    $("#whats-new-body").textContent = body;
    showModal("#whats-new");
    $("#whats-new-close").focus();
  } catch (e) { /* notes are optional on older builds */ }
}
$("#whats-new-close").addEventListener("click", () => {
  hideModal("#whats-new");
});
$("#whats-new-btn").addEventListener("click", () => { if (state.status) showWhatsNew(state.status.version, true); });

function accountText(id) {
  const p = state.status.providers[id], u = p.user;
  if (!u) return "Logged in" + (p.user_error ? " (" + p.user_error + ")" : "");
  if (id === "realdebrid") {
    const prem = u.type === "premium";
    return "Logged in as " + u.name + " · " + (prem ? "premium" + (u.expires ? " until " + u.expires.slice(0, 10) : "") : u.type + " account (downloads need premium)");
  }
  if (id === "premiumize") {
    const until = u.premium_until > 0 ? " until " + new Date(u.premium_until * 1000).toISOString().slice(0, 10) : "";
    return "Logged in as " + u.name + " · " + (u.premium ? "premium" + until : "free account (downloads need premium)");
  }
  return "Logged in as " + u.name + (u.expires ? " · plan until " + u.expires.slice(0, 10) : "");
}

function render() {
  const s = state.status, P = PROVIDERS[state.provider], p = prov(), mine = state.view === "provider";
  document.querySelectorAll(".top [data-provider], .top [data-view]").forEach(b => {
    const id = b.dataset.provider, active = mine ? !state.all && id === state.provider : b.dataset.view === state.view;
    b.classList.toggle("active", active);
    b.setAttribute("aria-current", active ? "page" : "false");
    if (id) b.replaceChildren(PROVIDERS[id].title, s.providers[id].logged_in ? el("span", { class:"dot", title:"Connected" }) : "");
  });
  const viaRd = s.providers.realdebrid.logged_in, viaPm = s.providers.premiumize.logged_in;
  $("#url-via-wrap").classList.toggle("hidden", !viaRd && !viaPm);
  $("#url-via").querySelector("[value=rd]").hidden = !viaRd;
  $("#url-via").querySelector("[value=pm]").hidden = !viaPm;
  if (!$("#url").value) $("#url-via").value = state.provider === "premiumize" && viaPm ? "pm" : viaRd ? "rd" : "url";
  $("#downloads-view").classList.toggle("hidden", state.view !== "downloads");
  $("#settings-view").classList.toggle("hidden", state.view !== "settings");
  $("#login").classList.toggle("hidden", !mine || state.all || p.logged_in);
  $("#app").classList.toggle("hidden", !mine || (!p.logged_in && !state.all));
  $("#quick").classList.toggle("hidden", state.view === "settings");
  $("#library-tools").classList.toggle("hidden", !mine || (!p.logged_in && !state.all));
  $("#eyebrow").textContent = mine ? "YOUR LIBRARY" : state.view === "downloads" ? "ON YOUR CONSOLE" : "MAKE IT YOURS";
  $("#page-title").classList.toggle("hidden", mine);
  $("#page-subtitle").classList.toggle("hidden", mine);
  $("#list-status").classList.toggle("hidden", !mine || (!p.logged_in && !state.all));
  $("#page-title").textContent = mine ? (state.all ? "All providers" : P.title) : state.view === "downloads" ? "Downloads" : "Settings";
  $("#page-subtitle").textContent = mine ? state.all ? "Search your connected libraries." : state.provider === "torbox" ? "Torrents, web downloads and usenet. Together." : state.provider === "realdebrid" ? "Torrents and download history. One library." : "Cloud downloads and transfers. One library." : state.view === "downloads" ? "Downloads, installs and unpacking in one place." : "Your destination, preferences and connected accounts.";
  $("#filter").placeholder = state.view === "downloads" ? "Search downloads" : state.all ? "Search all providers" : "Search " + P.title;
  $("#search-scope").textContent = state.view === "downloads" ? "Downloads" : state.all ? "All providers" : "This provider";
  $("#search-scope").disabled = state.view === "downloads";
  $("#search-scope").setAttribute("aria-pressed", String(state.all));
  const address = s.ip + ":" + s.port;
  $("#console-address").textContent = address;
  $("#share-address").textContent = "http://" + address;
  $("#version").textContent = "v" + s.version;
  $("#app-version").textContent = "Version " + s.version + " · " + s.mode;
  $("#accounts-list").replaceChildren(...Object.keys(PROVIDERS).map(id => el("div", {class:"setting"},
    el("div", {}, el("h3", {}, PROVIDERS[id].title), el("p", {class:"muted small"}, s.providers[id].logged_in ? accountText(id) : "Not connected")),
    el("button", {type:"button", onclick:()=>navigate("provider",id)}, s.providers[id].logged_in ? "Open provider" : "Connect"))));
  renderSettings(); updateBadge();
  if (state.view === "downloads") return renderJobs();
  if (!mine) return;
  if (!p.logged_in && !state.all) {
    $("#login-title").textContent = "Sign in to " + P.title;
    $("#login-help").textContent = p.sign_in_available === false ? P.title + " is unavailable in this build (a client ID is required)." : P.help;
    $("#key-file").textContent = p.key_file;
    renderSignin(state.signin[state.provider] || {phase:"idle"});
    return;
  }
  $("#account").textContent = state.all ? "Connected provider results · Unread pages are not searched yet." : accountText(state.provider);
  $("#logout").classList.toggle("hidden", state.all);
  $("#logout").textContent = "Log out of " + P.title;
  $("#sort").value = state.sort;
  loadList(false);
}

// ---------- signing in with a device code ----------
// The console asks the service for a code and waits for it to be approved; the page only shows how that goes.
function drawQr(canvas, text) {
  const qr = qrcodegen.QrCode.encodeText(text, qrcodegen.QrCode.Ecc.MEDIUM);
  const n = qr.size, px = canvas.width, scale = Math.max(1, Math.floor(px / (n + 8))), off = Math.floor((px - scale * n) / 2);
  const ctx = canvas.getContext("2d");
  ctx.fillStyle = "#ffffff";
  ctx.fillRect(0, 0, px, px);
  ctx.fillStyle = "#000000";
  for (let y = 0; y < n; y++)
    for (let x = 0; x < n; x++)
      if (qr.getModule(x, y)) ctx.fillRect(off + x * scale, off + y * scale, scale, scale);
}

const DEVICE_SITES = { torbox: "torbox.app", realdebrid: "real-debrid.com/device", premiumize: "premiumize.me/device" };

function renderSignin(s) {
  const waiting = s.phase === "starting" || s.phase === "waiting";
  $("#signin-idle").classList.toggle("hidden", waiting);
  $("#signin-wait").classList.toggle("hidden", !waiting);
  clearTimeout(state.signinTimer); state.signinTimer = 0;
  if (waiting) {
    const P = PROVIDERS[state.provider];
    $("#signin-code").textContent = s.phase === "waiting" ? s.user_code : "…";
    const link = $("#signin-link"), url = s.verification_url;
    if (url) {
      link.href = url;
      link.textContent = url.replace(/^https?:\/\/(www\.)?/, "");
    } else {
      link.removeAttribute("href");
      link.textContent = DEVICE_SITES[state.provider];
    }
    $("#signin-status").textContent = s.phase === "waiting" ? "Waiting for you to approve it on " + P.title + "…" : "Asking " + P.title + " for a code…";
    if (s.phase === "waiting" && url) {
      try { drawQr($("#signin-qr"), url); } catch (e) {
        $("#signin-status").textContent = "The QR code could not be drawn: open the address above and enter the code.";
      }
    }
    state.signinTimer = setTimeout(() => pollSignin(state.provider), 2000);
    return;
  }
  $("#signin-start").textContent = "Sign in with " + PROVIDERS[state.provider].title;
  $("#signin-start").disabled = state.provider === "premiumize" && !(state.status && state.status.providers.premiumize.sign_in_available);
  $("#signin-message").textContent = s.phase === "failed" && s.message ? s.message : "";
}

async function pollSignin(provider) {
  clearTimeout(state.signinTimer); state.signinTimer = 0;
  let s;
  try { s = await api("signin?provider=" + provider); } catch (e) { return; } // console offline: loadStatus() tries again
  state.signin[provider] = s;
  if (s.logged_in) {
    // Reload only when this sign-in has just finished. loadStatus() asks here again each time, so reloading for a
    // service the page already shows as signed in would loop without end.
    if (state.status && state.status.providers[provider].logged_in) return;
    state.lists = {}; state.rdInfo = {}; resetPmGroups();
    return loadStatus();
  }
  if (state.provider === provider) renderSignin(s);
  else if (s.phase === "starting" || s.phase === "waiting")
    state.signinTimer = setTimeout(() => pollSignin(provider), 2000);
}

$("#signin-start").addEventListener("click", async () => {
  const provider = state.provider;
  try {
    state.signin[provider] = await api("signin", { provider });
  } catch (e) {
    state.signin[provider] = { phase: "idle" };
    $("#signin-message").textContent = e.message;
    return;
  }
  render();
});

$("#signin-cancel").addEventListener("click", async () => {
  clearTimeout(state.signinTimer); state.signinTimer = 0;
  state.signin[state.provider] = { phase: "idle" };
  await api("signin/cancel", { provider: state.provider }).catch((e) => toast(e.message));
  render();
});

$("#logout").addEventListener("click", async () => {
  const P = PROVIDERS[state.provider];
  if (!confirm("Log out of " + P.title + " and delete its stored key from the console?")) return;
  clearTimeout(state.signinTimer); state.signinTimer = 0;
  state.signin[state.provider] = { phase: "idle" };
  await api("logout", { provider: state.provider }).catch((e) => toast(e.message));
  for (const key of Object.keys(state.lists)) if(keyProvider(key)===state.provider)delete state.lists[key];
  state.rdInfo = {}; resetPmGroups();
  loadStatus();
});

// ---------- one library per provider ----------
const PAGE_SIZE = 100;
function providerKeys(provider) {
  if (provider === "torbox") return ["torrents", "webdl", "usenet"];
  if (provider === "realdebrid") return ["rd-torrents", "rd-history"];
  return ["pm-cloud:", "pm-transfers"];
}
function keyProvider(key) { return key.startsWith("pm-") ? "premiumize" : key.startsWith("rd-") ? "realdebrid" : "torbox"; }
function selectedProviders() { return state.all ? Object.keys(PROVIDERS).filter(id => state.status.providers[id].logged_in) : [state.provider]; }
async function loadSource(key, fresh, more) {
  const old = state.lists[key];
  if (old && old.loading) return old.promise;
  if (old && !fresh && !more) return;
  if (more && old && old.complete) return;
  const source = key.split(":")[0], provider = keyProvider(key), previous = more && old ? old.items : [];
  const version = (old ? old.version : 0) + 1;
  const L = state.lists[key] = {...old, items:old ? old.items : [], loading:true, error:"", version};
  L.promise = (async () => {
    try {
      let r, raw, page = more && old ? old.page + 1 : 1, total = null, complete;
      if (source === "pm-cloud") {
        r = await api("pm/folder");
        raw = (r.folders || []).map(x => ({...x,_folder:true})).concat(r.files || []);
        complete = true;
      } else if (source === "pm-transfers") { r = await api("pm/transfers"); raw = r.transfers || []; complete = true;
      } else if (source.startsWith("rd-")) {
        r = await api("rd/" + (source === "rd-torrents" ? "torrents" : "downloads") + "?limit=" + PAGE_SIZE + "&page=" + page);
        raw = Array.isArray(r.data) ? r.data : []; total = r.total >= 0 ? r.total : null;
        complete = total === null && raw.length < PAGE_SIZE;
      } else {
        r = await api("list?kind=" + source + "&limit=" + PAGE_SIZE + "&offset=" + previous.length + (fresh ? "&fresh=1" : ""));
        raw = Array.isArray(r.data) ? r.data : r.data ? [r.data] : [];
        complete = raw.length < PAGE_SIZE;
      }
      if (state.lists[key] !== L) return;
      const combined = previous.concat(Library.normalize(provider,source,raw));
      L.items = [...new Map(combined.map(x=>[x._key,x])).values()];
      L.page = page; L.total = total; L.complete = complete;
      if(source.startsWith("rd-") && total !== null){
        L.complete = L.items.length >= total;
        if(!raw.length && !L.complete){L.complete=true;L.error="The service ended before its reported total; coverage is incomplete. Refresh to retry.";}
      }
      if (more && raw.length && L.items.length === previous.length) { L.complete = true; L.error = "The service repeated a page; coverage is incomplete. Refresh to retry."; }
    } catch (e) { L.error = e.message; L.complete = false; }
    finally { L.loading = false; if (state.view === "provider") renderList(); }
  })();
  return L.promise;
}
async function loadList(fresh, more) {
  const keys = selectedProviders().flatMap(providerKeys);
  const loads = keys.map(key => loadSource(key, fresh, more && state.lists[key] && !state.lists[key].complete));
  renderList();
  await Promise.all(loads);
}
function currentLibrary() {
  let items = [];
  for (const provider of selectedProviders()) {
    const keys = providerKeys(provider), rows = keys.map(k => state.lists[k]?.items || []);
    if(provider==="premiumize"){
      const cloud=rows[0].map(pmSummary), transfers=rows[1].map(it=>["finished","seeding"].includes(it.status)?pmSummary(it):it);
      items.push(...Library.mergePremiumize(cloud,transfers));
    }else items.push(...rows.flat());
  }
  return items.filter(libraryReady).filter(wanted).sort(Library.compare(state.sort));
}

function libraryReady(it) {
  if (it._provider === "torbox") return !!(it.download_present || it.download_finished) && Array.isArray(it.files) && it.files.length > 0;
  if (it._source === "rd-torrents") return it.status === "downloaded" && Array.isArray(it.links) && it.links.length > 0;
  if (it._source === "rd-history") return !!it.link;
  if (it._source === "pm-transfers") return ["finished", "seeding"].includes(it.status) && !!(it.file_id || it.folder_id);
  return true;
}

function formatLibraryDate(value) {
  if (!value) return "";
  const date = new Date(value);
  if (!Number.isFinite(date.getTime())) return "";
  const day = String(date.getDate()).padStart(2, "0"), month = String(date.getMonth() + 1).padStart(2, "0");
  return (state.settings && state.settings.date_order === 1 ? month + "/" + day : day + "/" + month) + "/" + String(date.getFullYear()).slice(-2);
}

function renderRecord(it) {
  state.rendering = it;
  const node = it._source === "rd-torrents" ? renderRdTorrent(it) : it._source === "rd-history" ? renderRdHistory(it) :
    it._source === "pm-cloud" ? renderPmCloud(it) : it._source === "pm-transfers" ? renderPmTransfer(it) : renderItem(it);
  state.rendering = null;
  return node;
}
function renderList() {
  if (!state.status || state.view !== "provider") return;
  const keys = selectedProviders().flatMap(providerKeys), lists = keys.map(k=>state.lists[k]).filter(Boolean);
  const items = currentLibrary(), loading = lists.some(x=>x.loading), partial = keys.some(k=>!state.lists[k] || !state.lists[k].complete || state.lists[k].error);
  $("#list-status").textContent = loading ? "Loading library…" : items.length ? items.length + (partial ? " matching loaded entries · More pages or sources remain" : " entries") : partial ? "No matches in loaded entries. More pages or sources remain." : "No matching entries.";
  $("#list-errors").replaceChildren(...keys.filter(k=>state.lists[k]?.error).map(k=>el("div",{class:"source-error"},
    el("span",{}, PROVIDERS[keyProvider(k)].title+" · "+(k.startsWith("pm-") ? k.split(":")[0].slice(3) : k)+": "+state.lists[k].error),
    el("button",{type:"button",onclick:()=>loadSource(k,true,false)},"Retry"))));
  const shown = items.slice(0,state.visible);
  const focusKey = document.activeElement?.dataset?.focusKey;
  $("#items").replaceChildren(...shown.map(renderRecord));
  if (focusKey) document.querySelector('[data-focus-key="'+focusKey+'"]')?.focus();
  const unread = keys.some(k=>state.lists[k] && !state.lists[k].loading && !state.lists[k].complete && !state.lists[k].error);
  $("#more").classList.toggle("hidden", items.length <= state.visible && !unread);
  $("#more").disabled = loading;
  $("#more").textContent = items.length > state.visible ? "Show more entries ("+(items.length-state.visible)+" loaded)" : "Load more from providers";
  if(selectedProviders().includes("premiumize")){
    const groups=[...state.pmGroups.values()], pending=groups.filter(g=>g.loading).length, failed=groups.filter(g=>g.error);
    if(pending){
      if(!items.length&&($("#filter").value.trim()||state.quick.size))$("#list-status").textContent="Searching item files…";
      $("#list-status").textContent+=" · Loading files and sizes for "+pending+" item"+(pending===1?"":"s")+"…";
    }
    if(failed.length)$("#list-errors").append(el("div",{class:"source-error"},el("span",{},"Premiumize: some item files could not be loaded. Search and size totals may be incomplete."),el("button",{type:"button",onclick:()=>{resetPmGroups();renderList();}},"Retry files")));
  }

}
$("#refresh").addEventListener("click",()=>{state.rdInfo={};resetPmGroups();loadList(true);loadSettings();});
$("#more").addEventListener("click",()=>{if(currentLibrary().length>state.visible){state.visible+=48;renderList();}else loadList(false,true);});
$("#sort").addEventListener("change",()=>{state.sort=$("#sort").value;savePref("sort",state.sort);state.visible=48;renderList();});
$("#filter").addEventListener("input",()=>{
  state.visible=48;clearTimeout(state.searchTimer);
  if(state.view==="downloads")return renderJobs();
  if(state.view!=="provider")return;
  renderList();state.searchTimer=setTimeout(()=>loadList(false),250);
});
$("#search-form").addEventListener("submit",ev=>{ev.preventDefault();if(state.view!=="provider"&&state.view!=="downloads")navigate("provider");else if(state.view==="provider")loadList(false);});
$("#search-scope").addEventListener("click",()=>{state.all=!state.all;if(state.view!=="provider")state.view="provider";state.visible=48;render();});

function dirOf(path) {
  const n = String(path || "").replace(/^\/+/, "");
  const i = n.lastIndexOf("/");
  return i > 0 ? n.slice(0, i) : "";
}
function baseOf(path) { return String(path || "").split("/").pop(); }

const isArchive = (name) => /\.(zip|rar|r\d\d|s\d\d)$/i.test(String(name || ""));

// Queues downloads. If they will not fit on the drive, the user picks another folder first (it is remembered).
async function queue(jobs, extra) {
  const need = extra || jobs.reduce((sum, j) => sum + (j.size || 0), 0);
  const archive = jobs.reduce((sum, j) => sum + (isArchive(j.name || j.url) ? j.size || 0 : 0), 0);
  let why = "";
  if (need > 0) {
    try {
      const r = await api("space?folder=" + encodeURIComponent(folder()) + "&need=" + need + "&archive=" + archive);
      if (!r.fits) why = "Not enough space in " + folder() + ": needs " + size(r.need) + ", " + size(r.free) + " free.";
    } catch (e) { /* the console checks again for each download */ }
  }
  let ok = 0, last = "", at = 0;
  for (; !why && at < jobs.length; at++) {
    try { await api("download", { folder: folder(), ...jobs[at] }); ok++; } catch (e) {
      if (e.data && e.data.nospace) { why = "In " + folder() + ": " + e.message + "."; break; }
      last = e.message;
    }
  }
  pollJobs();
  if (why) {
    const path = await pickFolder(folder(), why + " Choose another folder.");
    if (path && path !== folder() && await saveSettings({ folder: path })) return (await queue(jobs.slice(at))) || ok > 0;
    toast(ok ? "Queued " + ok + "; the rest did not fit" : "Not queued: there is not enough space");
    return ok > 0;
  }
  toast(ok ? "Queued " + ok + " download(s) to " + folder() + (last ? " (some failed: " + last + ")" : "") : "Not queued: " + last);
  loadSettings();
  return ok > 0;
}

// ---------- installing packages while they download ----------
const isPkg = (name) => /\.pkg$/i.test(String(name || ""));
async function installPkg(spec, name) {
  if (!confirm("Install " + name + " on the PS5?\n\nThe PS5 installs it while it downloads: no .pkg file is saved, " +
      "only the installed game takes space. Progress shows in Downloads and on the PS5.")) return;
  try {
    await api("install", { ...spec, name });
    toast("Installing " + name + " on the PS5");
  } catch (e) { toast("Not started: " + e.message); }
  pollJobs();
}
const installButton = (spec, name, enabled = true) => el("button", { class: "small", type: "button", disabled: !enabled,
  title: "Install on the PS5 while it downloads (no .pkg file kept)", onclick: () => installPkg(spec, name) }, "Stream Install");

function glyph(folder, archive) {
  const node=el("span",{class:"item-glyph"+(folder?" folder":""),"aria-hidden":"true"});
  node.innerHTML='<svg viewBox="0 0 24 24">'+(folder?'<path d="M3 6h7l2 3h9v11H3Z"/>':archive?'<rect x="5" y="3" width="14" height="18" rx="2"/><path d="M12 3v10m-2 3h4v3h-4z"/>':'<path d="M7 3h7l5 5v13H5V3h2m7 0v6h5M9 14h6m-6 4h6"/>')+'</svg>';
  return node;
}
function itemCard(title, metaParts, actions, extra) {
  const it=state.rendering, inDetails=state.inDetails;
  actions=actions.filter(Boolean);
  if(inDetails) return el("div",{class:"item"},el("div",{class:"item-name"},title||"(no name)"),el("div",{class:"meta"},metaParts),
    el("div",{class:"actions"},actions.filter(a=>!/^(show|hide) files$/i.test(a.textContent))),extra);
  const meta=[];
  if(state.all&&it)meta.push(el("span",{},PROVIDERS[it._provider].title));
  meta.push(el("span",{},it&&it._bytes!=null?size(it._bytes):it&&it._filesLoading?"Calculating size…":"Size unavailable"));
  if(it&&Array.isArray(it.files))meta.push(el("span",{},it.files.length+" file"+(it.files.length===1?"":"s")));
  if(it&&it._added)meta.push(el("span",{},formatLibraryDate(it._added)));
  const multiple=it&&(it._folder||Array.isArray(it.files)&&it.files.length>1||(it._source==="rd-torrents"&&(it.links||[]).length!==1)||it._source==="pm-transfers"&&it.folder_id);
  const allAction=actions.find(a=>/^Download all files$/i.test(a.textContent));
  const visibleActions=multiple?[el("button",{type:"button",class:"small",onclick:()=>openItemDetails(it),"data-focus-key":encodeURIComponent(it._key)+":files"},"View files"),...(allAction?[allAction]:[])]:actions.filter(a=>!/^(show|hide) files$|^As one ZIP$/i.test(a.textContent));
  const name=el("button",{type:"button",class:"title-button item-name",title:title,"data-focus-key":it?encodeURIComponent(it._key)+":title":"",onclick:()=>it&&openItemDetails(it)},el("span",{class:"title-viewport"},el("span",{},title||"(no name)")));
  for(const a of visibleActions)if(it&&!a.dataset.focusKey)a.dataset.focusKey=encodeURIComponent(it._key)+":"+encodeURIComponent(a.textContent);
  return el("article",{class:"item library-card"},el("div",{class:"item-head"},glyph(false,!!multiple||isArchive(title)),el("div",{class:"item-main"},name,
    el("div",{class:"library-card-details"},el("div",{class:"actions"},visibleActions),el("div",{class:"meta"},meta)))));
}
function detailKey(it){return it._source==="rd-torrents"?"rd:"+it.id:it._source==="pm-transfers"?"pm:"+it.id:it._kind+":"+it.id;}
async function openItemDetails(it, retry=false) {
  state.detailsItem=it;
  $("#details-title").textContent="Files and details";
  $("#details-body").replaceChildren(el("p",{class:"muted"},"Loading…"));
  showModal("#details-modal");
  try {
    if(it._source==="rd-torrents")await rdInfo(it.id);
    if(it._provider==="premiumize"&&(it._source==="pm-cloud"||["finished","seeding"].includes(it.status)))await getPmGroup(pmObject(it),retry);
    if(state.detailsItem!==it)return;
    state.open.add(detailKey(it));state.inDetails=true;
    const node=renderRecord(it);state.inDetails=false;
    $("#details-body").replaceChildren(node);
  }catch(e){state.inDetails=false;if(state.detailsItem!==it)return;$("#details-body").replaceChildren(el("p",{class:"error"},e.message),el("button",{type:"button",onclick:()=>openItemDetails(it,true)},"Retry"));}
}

function itemState(it) {
  const s = String(it.download_state || "");
  if (it.download_present || it.download_finished) return { text: s && !/^(completed|cached|uploading|seeding)/i.test(s) ? s : "ready", cls: "ready", ready: true };
  if (/error|fail|stalled|dead/i.test(s)) return { text: s, cls: "bad", ready: false };
  const p = typeof it.progress === "number" ? " " + Math.round(it.progress * 100) + "%" : "";
  return { text: (s || "processing") + p, cls: "busy", ready: false };
}

// TorBox item (torrent, web download, usenet).
function renderItem(it) {
  const tab = it._kind, st = itemState(it);
  const files = Array.isArray(it.files) ? it.files : [];
  const key = tab + ":" + it.id, open = state.open.has(key);
  const fileJob = (f, withDir) => ({ kind: tab, id: it.id, file_id: f.id, name: f.short_name || baseOf(f.name),
    subdir: withDir ? (dirOf(f.name) || it.name) : "", size: f.size || 0 });
  return itemCard(it.name, [
    el("span", { class: "state " + st.cls }, st.text), el("span", {}, it._bytes==null?"Size unavailable":size(it._bytes)),
    el("span", {}, files.length + " file" + (files.length === 1 ? "" : "s")),
    it._added ? el("span", {}, formatLibraryDate(it._added)) : null,
  ], [
    files.length ? el("button", { class: "small", type: "button", onclick: () => { open ? state.open.delete(key) : state.open.add(key); renderList(); } },
      open ? "Hide files" : "Show files") : null,
    el("button", { class: "small primary", type: "button", disabled: !st.ready || !files.length,
      onclick: () => queue(files.map((f) => fileJob(f, true))) }, files.length > 1 ? "Download all files" : "Download"),
    files.length > 1 ? el("button", { class: "small", type: "button", disabled: !st.ready,
      onclick: () => queue([{ kind: tab, id: it.id, file_id: "", name: (it.name || "download") + ".zip", size: it.size || 0 }]) }, "As one ZIP") : null,
    files.length === 1 && isPkg(files[0].name) ? installButton({ kind: tab, id: it.id, file_id: files[0].id },
      files[0].short_name || baseOf(files[0].name), st.ready) : null,
  ], open ? el("ul", { class: "files" }, files.map((f) => el("li", {},
    el("span", { class: "fname" }, f.short_name || f.name), el("span", { class: "fsize" }, size(f.size)),
    isPkg(f.name) ? installButton({ kind: tab, id: it.id, file_id: f.id }, f.short_name || baseOf(f.name), st.ready) : null,
    el("button", { class: "small", type: "button", disabled: !st.ready, onclick: () => queue([fileJob(f, false)]) }, "Download")))) : null);
}

// ---------- Real-Debrid ----------
async function rdInfo(id) {
  if (!state.rdInfo[id]) state.rdInfo[id] = await api("rd/info?id=" + encodeURIComponent(id));
  return state.rdInfo[id];
}

// Jobs for a torrent: each selected file with its link (folder structure from the file paths), or, when
// Real-Debrid packed the files, its links (named by Real-Debrid when they start).
function rdJobs(info, files, withDir) {
  const top = info.filename || "download";
  if (!info.paired) return info.links.map((link) => ({ kind: "rd", url: link, name: "", subdir: withDir ? top : "" }));
  // (unknown sizes: the console checks those when each download starts)
  // Paths may or may not start with the torrent's own folder: add it only when it is missing.
  const inTop = info.files.every((f) => String(f.path).replace(/^\/+/, "").startsWith(top + "/"));
  const dirFor = (f) => {
    const d = dirOf(f.path);
    if (inTop || info.files.length === 1) return d;
    return top + (d ? "/" + d : "");
  };
  return files.filter((f) => f.link).map((f) => ({ kind: "rd", url: f.link, name: baseOf(f.path),
    subdir: withDir ? dirFor(f) : "", size: f.bytes || 0 }));
}

function renderRdTorrent(t) {
  const key = "rd:" + t.id, open = state.open.has(key), info = state.rdInfo[t.id];
  const ready = t.status === "downloaded";
  const bad = /error|virus|dead/.test(t.status);
  const stText = ready ? "ready" : t.status + (t.status === "downloading" ? " " + t.progress + "%" : "");
  const toggle = async () => {
    if (open) { state.open.delete(key); return renderList(); }
    try { await rdInfo(t.id); state.open.add(key); renderList(); } catch (e) { toast(e.message); }
  };
  const all = async () => {
    try { const i = await rdInfo(t.id); queue(rdJobs(i, i.files, true)); } catch (e) { toast(e.message); }
  };
  let extra = null;
  if (open && info) {
    const rows = info.files.map((f) => el("li", {},
      el("span", { class: "fname" }, String(f.path).replace(/^\//, "")), el("span", { class: "fsize" }, size(f.bytes)),
      info.paired && isPkg(f.path) ? installButton({ kind: "rd", url: f.link }, baseOf(f.path), ready && !!f.link) : null,
      info.paired ? el("button", { class: "small", type: "button", disabled: !ready || !f.link,
        onclick: () => queue(rdJobs(info, [f], false)) }, "Download") : null));
    extra = el("div", {}, el("ul", { class: "files" }, rows),
      !info.paired && info.links.length ? el("div", {}, el("p", { class: "links-note" },
        "Real-Debrid packed these files into " + info.links.length + " link(s); each is named by Real-Debrid when it starts:"),
      el("ul", { class: "files" }, info.links.map((link, i) => el("li", {}, el("span", { class: "fname" }, "Link " + (i + 1)),
        el("button", { class: "small", type: "button", disabled: !ready, onclick: () => queue([{ kind: "rd", url: link, name: "", subdir: "" }]) }, "Download"))))) : null);
  }
  return itemCard(t.filename, [
    el("span", { class: "state " + (ready ? "ready" : bad ? "bad" : "busy") }, stText), el("span", {}, t._bytes==null?"Size unavailable":size(t._bytes)),
    el("span", {}, (t.links || []).length + " link" + ((t.links || []).length === 1 ? "" : "s")),
    t._added ? el("span", {}, formatLibraryDate(t._added)) : null,
  ], [
    el("button", { class: "small", type: "button", onclick: toggle }, open ? "Hide files" : "Show files"),
    el("button", { class: "small primary", type: "button", disabled: !ready || !(t.links || []).length, onclick: all },
      (t.links || []).length > 1 ? "Download all files" : "Download"),
    isPkg(t.filename) && (t.links || []).length === 1 ? installButton({ kind: "rd", url: t.links[0] }, t.filename, ready) : null,
  ], extra);
}

function renderRdHistory(d) {
  return itemCard(d.filename, [
    el("span", {}, d._bytes==null?"Size unavailable":size(d._bytes)), d.host ? el("span", {}, d.host) : null,
    d._added ? el("span", {}, formatLibraryDate(d._added)) : null,
  ], [
    el("button", { class: "small primary", type: "button", disabled: !d.link,
      onclick: () => queue([{ kind: "rd", url: d.link, name: d.filename || "", size: d.filesize || 0 }]) }, "Download"),
    isPkg(d.filename) && d.link ? installButton({ kind: "rd", url: d.link }, d.filename) : null,
  ]);
}

// ---------- Premiumize download groups (the same summary/details model as TorBox) ----------
const pmReads=[];
let pmReadActive=0, pmRenderTimer=0;
function resetPmGroups(){state.pmEpoch++;state.pmGroups.clear();}
function readPmFiles(id,epoch){
  return new Promise((resolve,reject)=>{pmReads.push({id,epoch,resolve,reject});drainPmReads();});
}
function drainPmReads(){
  while(pmReadActive<2&&pmReads.length){
    const task=pmReads.shift();
    if(task.epoch!==state.pmEpoch){task.reject(new Error("File loading was cancelled."));continue;}
    pmReadActive++;
    api("pm/folder?id="+encodeURIComponent(task.id)).then(task.resolve,task.reject).finally(()=>{pmReadActive--;drainPmReads();});
  }
}
function schedulePmRender(){
  if(pmRenderTimer)return;
  pmRenderTimer=setTimeout(()=>{pmRenderTimer=0;if(state.view==="provider")renderList();},60);
}
function pmObject(it){
  if(it._source!=="pm-transfers")return it;
  return {...it,id:it.file_id||it.folder_id,_folder:!it.file_id,size:it._bytes};
}
function pmGroupInfo(it){
  if(!it._folder)return {files:[{id:it.id,name:it.name,size:it.size,relative_path:it.name}],fileCount:1,totalSize:it._bytes};
  return state.pmGroups.get(String(it.id))?.info||null;
}
function getPmGroup(it,retry=false){
  if(!it._folder)return Promise.resolve(pmGroupInfo(it));
  const key=String(it.id), cached=state.pmGroups.get(key);
  if(cached&&!retry)return cached.promise;
  const epoch=state.pmEpoch, entry={loading:true,error:"",info:null,promise:null};
  state.pmGroups.set(key,entry);
  entry.promise=Library.collectGroup(it.id,id=>readPmFiles(id,epoch)).then(info=>{
    if(epoch!==state.pmEpoch||state.pmGroups.get(key)!==entry)throw new Error("File loading was cancelled.");
    entry.info=info;return info;
  }).catch(error=>{entry.error=error.message;throw error;}).finally(()=>{
    entry.loading=false;if(epoch===state.pmEpoch&&state.pmGroups.get(key)===entry)schedulePmRender();
  });
  return entry.promise;
}
function pmSummary(it){
  const object=pmObject(it);
  if(!object.id)return it;
  if(object._folder&&!state.pmGroups.has(String(object.id)))getPmGroup(object).catch(()=>{});
  const info=pmGroupInfo(object), cached=object._folder?state.pmGroups.get(String(object.id)):null;
  return {...it,_folder:object._folder,_bytes:info?info.totalSize:null,files:info?info.files:undefined,_containerIds:info?.containerIds||[],_filesLoading:!!cached?.loading,_filesError:cached?.error||""};
}
function pmFileJob(f,subdir){return {kind:"pmfile",url:f.id,name:baseOf(f.name),subdir:subdir||"",size:f.size||0};}
function pmGroupJob(f,name){return pmFileJob(f,[name,dirOf(f.relative_path||f.name)].filter(Boolean).join("/"));}
function pmFileRow(f){
  return el("li",{},el("span",{class:"fname"},f.relative_path||f.name),el("span",{class:"fsize"},f.size==null?"Size unavailable":size(f.size)),
    isPkg(f.name)?installButton({kind:"pmfile",url:f.id},baseOf(f.name)):null,
    el("button",{class:"small",type:"button",onclick:()=>queue([pmFileJob(f,"")])},"Download"));
}
function renderPmCloud(it){
  const object=pmObject(it), info=pmGroupInfo(object), files=info?.files||[], cached=object._folder?state.pmGroups.get(String(object.id)):null;
  if(info){it._bytes=info.totalSize;it.files=files;}
  it._filesLoading=!!cached?.loading;
  const all=async()=>{try{const group=await getPmGroup(object);await queue(group.files.map(f=>pmGroupJob(f,it.name)));}catch(e){toast("Could not load files: "+e.message);}};
  const actions=[
    object._folder?el("button",{type:"button",class:"small primary",disabled:!!cached?.error||!!info&&!files.length,onclick:all},"Download all files"):
      el("button",{type:"button",class:"small primary",onclick:()=>queue([pmFileJob(object,"")])},"Download"),
    !object._folder&&isPkg(it.name)?installButton({kind:"pmfile",url:object.id},it.name):null
  ];
  return itemCard(it.name,[el("span",{class:"state "+(cached?.error?"bad":"ready")},cached?.error?"Could not load files":"Ready"),
    el("span",{},info&&info.totalSize!=null?size(info.totalSize):it._filesLoading?"Calculating size…":"Size unavailable"),
    info?el("span",{},files.length+" file"+(files.length===1?"":"s")):null,
    it._added?el("span",{},formatLibraryDate(it._added)):null],actions,
    state.inDetails?files.length?el("ul",{class:"files"},files.map(pmFileRow)):el("p",{class:"muted"},"This item has no files."):null);
}

function renderPmTransfer(t){
  const ready=["finished","seeding"].includes(t.status),bad=t.status==="error";
  if(ready&&(t.file_id||t.folder_id))return renderPmCloud(t);
  const pct=typeof t.progress==="number"&&!bad?" "+Math.floor(t.progress*100)+"%":"";
  return itemCard(t.name,[el("span",{class:"state "+(bad?"bad":"busy")},(bad?"Failed":t.status==="running"?"Processing":t.status||"Queued")+pct),
    t.message?el("span",{},t.message):null],[],null);
}

// A hoster link through Premiumize: Premiumize says what the link would download, and each file is queued on its
// own (the console asks for its direct link when that download starts).
async function queueViaPremiumize(u) {
  let r;
  try { r = await api("pm/unlock?url=" + encodeURIComponent(u)); } catch (e) { toast("Not queued: " + e.message); return; }
  const content = r.content || [];
  if (!content.length) { toast("Premiumize found nothing to download in this link"); return; }
  const queued = await queue(content.map((c, i) => ({ kind: "pm", url: u, file_id: i, name: baseOf(c.path),
    subdir: content.length > 1 ? dirOf(c.path) : "", size: +c.size || 0 })));
  return queued;
}

const BUSY = ["queued", "starting", "downloading", "unpacking", "moving"];

function updateBadge() {
  const active = state.jobs.filter((j) => ["starting", "downloading", "unpacking", "moving"].includes(j.state)).length +
    state.installs.filter((s) => ["starting", "installing"].includes(s.install)).length;
  const badge = $("#badge");
  if (badge) { badge.textContent = active; badge.classList.toggle("hidden", !active); }
  $("#downloads-button").setAttribute("aria-label", "Downloads, " + active + " active");
  return active + state.jobs.filter((j) => j.state === "queued").length;
}

// ---------- downloads ----------
async function pollJobs() {
  clearTimeout(state.pollTimer);
  try {
    const [r, st] = await Promise.all([api("jobs"), api("streams").catch(() => ({ streams: [] }))]);
    state.jobs = r.jobs;
    state.installs = (st.streams || []).filter((s) => s.install); // speed: measured on the console
    promptFor(r.jobs);
  } catch (e) { /* offline: retry below */ }
  const active = updateBadge();
  if (state.view === "downloads") renderJobs();
  if(Date.now()-state.storageAt>15000)loadSettings();
  state.pollTimer = setTimeout(pollJobs, state.view === "downloads" || active ? 1000 : 5000);
}

// A download that has just failed for want of room or of a password asks for it by itself, once. Ones that were
// already waiting when the page opened only show their button.
function promptFor(jobs) {
  const stuck = jobs.filter((j) => j.state === "failed" && (j.nospace || j.needpass));
  const key = (j) => j.id + (j.nospace ? ":space" : ":password:" + j.err);
  if (!state.asked) { state.asked = new Set(stuck.map(key)); return; }
  for (const j of stuck) {
    if (state.asked.has(key(j)) || !$("#picker").classList.contains("hidden") || !$("#password-modal").classList.contains("hidden")) continue;
    state.asked.add(key(j));
    if (j.nospace) moveJob(j); else askPassword(j);
  }
}

async function moveJob(j) {
  const path = await pickFolder(folder(), j.name + ": " + (j.err || "not enough space") + ". Choose another folder.");
  if (!path) return;
  try {
    await api("jobs/move", { id: j.id, folder: path });
  } catch (e) { toast(e.message); return; }
  await saveSettings({ folder: path });
  toast("Moving to " + path);
  pollJobs();
}

let passwordFor = 0;
function askPassword(j) {
  passwordFor = j.id;
  $("#password-why").textContent = j.name + ": " + (j.err || "the archive needs a password");
  $("#password").value = "";
  showModal("#password-modal");
  $("#password").focus();
}
$("#password-close").addEventListener("click", () => hideModal("#password-modal"));
$("#password-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const password = $("#password").value;
  if (!password) return;
  hideModal("#password-modal");
  $("#password").value = "";
  try { await api("jobs/password", { id: passwordFor, password }); } catch (e) { toast(e.message); }
  pollJobs();
});

function jobAction(action, id) {
  return api("jobs/" + action, { id }).then(pollJobs).catch((e) => toast(e.message));
}

function jobModel(j, install) {
  const post=!install&&(j.state==="unpacking"||j.state==="moving");
  const total=install?j.size:post?j.x_total:j.total, done=install?j.served:post?j.x_done:j.done;
  const raw=install?j.install:j.state, speed=install?(j.speed_ok?j.speed:0):j.speed;
  const label=install?({starting:"Starting installer",installing:"Installing",installed:"Package delivered",failed:"Install failed",stopped:"Stopped"}[raw]||raw):j.waiting_parts?"Waiting for archive parts":j.needpass?"Needs password":j.nospace?"Needs storage":({done:j.complete?"Complete":"Waiting",downloading:"Downloading",unpacking:"Unpacking",moving:"Moving",queued:"Queued",paused:"Paused",failed:"Failed",cancelled:"Cancelled",starting:"Starting"}[raw]||raw);
  const pct=total>0?Math.min(100,done/total*100):0;
  const running=install?raw==="installing":raw==="downloading";
  const left=running&&speed>0&&total>done?duration((total-done)/speed)+" left":"";
  return {key:(install?"install:":"job:")+j.id, raw, install, label, name:j.name, pct,
    metrics:(total>0?size(done)+" / "+size(total):done>0?size(done):post?"Starting…":"Size unavailable")+(post&&total>0?" · "+Math.floor(pct)+"%":""),
    pace:install?"Stream Install"+(left?" · "+left:""):running&&speed>0?size(speed)+"/s"+(left?" · "+left:""):"",
    note:install?(j.error|| (raw==="installed"?"Package sent. Check the PS5 download list to confirm installation.":"The PS5 installer sets the pace.")):(j.err||j.note||""),
    color:(!install&&j.complete)?"ready":/failed|stopped/.test(raw)||j.needpass||j.nospace?"bad":"busy"};
}
function showJobDetails(j,install) {
  j=(install?state.installs:state.jobs).find(x=>x.id===j.id)||j;
  const m=jobModel(j,install);
  state.detailsItem=null;
  $("#details-title").textContent=m.label;
  const rows=[el("h3",{class:"item-name"},j.name),el("p",{class:"muted"},m.metrics+(m.pace?" · "+m.pace:""))];
  if(j.path)rows.push(el("code",{},j.path));
  if(m.note)rows.push(el("p",{class:m.color==="bad"?"error":"muted"},m.note));
  if(install){
    if(j.content_id)rows.push(el("code",{},j.content_id));
    rows.push(el("p",{class:"muted small"},"Served bytes and delivery detection are not proof that installation succeeded. The PS5 download list has the final status."));
    if(j.report_age_s>60)rows.push(el("p",{class:"muted small"},"Last installer request "+duration(j.report_age_s)+" ago."));
  }else rows.push(el("p",{class:"muted small"},(j.active||0)+" / "+(j.win||j.conns||1)+" connections active"+(j.cdn?" · "+j.cdn:"")+(j.http_ver?" · HTTP/"+j.http_ver:"")+(j.rcvbuf?" · receive buffer "+Math.round(j.rcvbuf/1024)+" KiB":"")+(j.usb_mode?" · USB sequential writes":"")));
  $("#details-body").replaceChildren(...rows);showModal("#details-modal");
}
function jobButtons(j,install) {
  const buttons=[el("button",{class:"small",type:"button","data-job-action":"details",onclick:()=>showJobDetails(j,install)},"Details")];
  const add=(name,action,primary)=>buttons.push(el("button",{class:"small"+(primary?" primary":""),type:"button","data-job-action":action,onclick:()=>jobAction(action,j.id)},name));
  if(install){
    const running=["starting","installing"].includes(j.install);
    buttons.push(el("button",{type:"button",class:"small"+(running?" danger":""),"data-job-action":"remove",onclick:async()=>{
      if(running&&!confirm("Stop sending this package to the PS5? Its unfinished installation must be removed on the console."))return;
      try{await api("stream/remove",{id:j.id,...(running?{force:1}:{})});pollJobs();}catch(e){toast(e.message);}
    }},running?"Stop":"Remove from list"));
  }else{
    const post=["unpacking","moving"].includes(j.state), busy=BUSY.includes(j.state);
    if(j.needpass)buttons.push(el("button",{type:"button",class:"small primary","data-job-action":"password",onclick:()=>askPassword(j)},"Enter password"));
    if(j.nospace||j.state==="paused")buttons.push(el("button",{type:"button",class:"small"+(j.nospace?" primary":""),"data-job-action":"move",onclick:()=>moveJob(j)},"Choose another folder"));
    if(busy&&!post)add("Pause","pause");
    if(["paused","failed","cancelled"].includes(j.state)&&!j.needpass)add(j.state==="failed"?"Retry (resume)":"Resume","resume",true);
    if(busy||["paused","failed"].includes(j.state))buttons.push(el("button",{type:"button",class:"small danger","data-job-action":"cancel",onclick:()=>{if(confirm(post?"Stop this operation? Already extracted or moved files are kept; the current partial download is removed.":"Cancel and delete the partial file?"))jobAction("cancel",j.id);}},"Cancel"));
    if(!busy)buttons.push(el("button",{type:"button",class:"small","data-job-action":"remove",title:"Remove this entry; saved files stay on disk",onclick:()=>jobAction("remove",j.id)},"Remove from list"));
  }
  return buttons;
}
function matchesQueueFilter(j, install, filter) {
  if (filter === "active") return install ? ["starting", "installing"].includes(j.install) : BUSY.includes(j.state);
  if (filter === "attention") return install ? j.install === "failed" : j.state === "failed";
  return true;
}
function renderJobs() {
  const list=Library.orderDownloads(state.jobs,state.installs).filter(({j,install})=>matchesQueueFilter(j,install,state.queueFilter)&&wanted(Library.normalize("local","local",[{...j,size:j.total}])[0]));
  const host=$("#jobs"), keep=new Set();
  list.forEach(({j,install},index)=>{
    const m=jobModel(j,install), signature=JSON.stringify([m.raw,j.needpass,j.nospace,j.waiting_parts,j.complete,j.name]);
    let cached=state.jobNodes.get(m.key), node=cached&&cached.node;
    if(!node||cached.signature!==signature){
      const active=node&&node.contains(document.activeElement)?document.activeElement.dataset.jobAction:null;
      const title=el("button",{type:"button",class:"title-button item-name",title:m.name,onclick:()=>showJobDetails(j,install)},el("span",{class:"title-viewport"},el("span",{},m.name)));
      const next=el("article",{class:"item job "+m.raw},el("div",{class:"item-head"},glyph(false,isArchive(j.name)),el("div",{class:"item-main"},title,el("span",{class:"state job-state "+m.color}))),
        el("div",{class:"bar"},el("div",{class:"job-progress"})),el("div",{class:"job-metrics"},el("span",{class:"job-amount"}),el("span",{class:"job-pace"})),el("p",{class:"job-note"}),
        el("div",{class:"item-bottom"},el("span",{class:"muted small"},install?"Stream Install":j.kind==="rd"?"Real-Debrid":j.kind.startsWith("pm")?"Premiumize":j.kind==="url"?"Direct link":"TorBox"),el("div",{class:"actions"},jobButtons(j,install))));
      if(node&&node.parentNode)node.replaceWith(next);node=next;
      if(active){const target=node.querySelector('[data-job-action="'+active+'"]')||title;target.focus();}
      cached={node,signature};state.jobNodes.set(m.key,cached);
    }
    node.querySelector(".job-state").textContent=m.label;
    node.querySelector(".bar").classList.toggle("indet",!install&&["unpacking","moving"].includes(j.state)&&!(j.x_total>0));
    node.querySelector(".job-progress").style.width=m.pct+"%";
    node.querySelector(".job-amount").textContent=m.metrics;
    node.querySelector(".job-pace").textContent=m.pace;
    node.querySelector(".job-note").textContent=m.note;
    keep.add(m.key);
    if(host.children[index]!==node){
      const focused=node.contains(document.activeElement)?document.activeElement:null;
      host.insertBefore(node,host.children[index]||null);
      if(focused&&document.activeElement!==focused)focused.focus();
    }
  });
  for(const [key,cached] of state.jobNodes)if(!keep.has(key)){cached.node.remove();state.jobNodes.delete(key);}
  $("#jobs-empty").classList.toggle("hidden",list.length>0);
  $("#jobs-empty").textContent=state.jobs.length+state.installs.length?"No downloads match the current filters or search.":"No downloads yet. Pick a file in a service, or add a link.";
  const speed=state.jobs.filter(j=>j.state==="downloading").reduce((n,j)=>n+(j.speed||0),0);
  const attention=state.jobs.filter(j=>j.state==="failed").length+state.installs.filter(s=>s.install==="failed").length;
  const running=state.jobs.filter(j=>["starting","downloading","unpacking","moving"].includes(j.state)).length+state.installs.filter(s=>["starting","installing"].includes(s.install)).length;
  const queued=state.jobs.filter(j=>j.state==="queued").length;
  $("#queue-speed").textContent=speed?size(speed)+"/s":"";
  $("#queue-active").textContent=running+" active · "+queued+" queued";
  $("#queue-attention").textContent=attention+" need attention";
  for(const filter of ["active","attention"]){
    const button=$("#queue-"+filter),selected=state.queueFilter===filter;
    button.classList.toggle("active",selected);button.setAttribute("aria-pressed",String(selected));
  }
}

for(const filter of ["active","attention"])$("#queue-"+filter).addEventListener("click",()=>{
  state.queueFilter=state.queueFilter===filter?"all":filter;
  renderJobs();
});

$("#clear").addEventListener("click", () => jobAction("clear", 0));
async function loadLogs() {
  $("#logs-body").textContent = "Loading...";
  try {
    const r = await fetch("/api/log");
    $("#logs-body").textContent = r.ok ? await r.text() : "HTTP " + r.status;
    $("#logs-body").scrollTop = $("#logs-body").scrollHeight;
  } catch (e) {
    $("#logs-body").textContent = "Could not load log";
  }
}
$("#logs-btn").addEventListener("click", () => { showModal("#logs-modal"); loadLogs(); });
$("#logs-refresh").addEventListener("click", loadLogs);
$("#logs-close").addEventListener("click", () => hideModal("#logs-modal"));
$("#logs-modal").addEventListener("click", (ev) => { if (ev.target.id === "logs-modal") hideModal("#logs-modal"); });
$("#url-form").addEventListener("submit", async ev => {
  ev.preventDefault();
  const u=$("#url").value.trim();if(!u||state.urlBusy)return;
  const via=$("#url-via-wrap").classList.contains("hidden")?"url":$("#url-via").value;
  const submit=$("#url-form").querySelector('[type="submit"]');
  state.urlBusy=true;submit.disabled=true;$("#url").disabled=true;$("#url-error").textContent="";
  try {
    const queued=via==="pm"?await queueViaPremiumize(u):await queue([via==="url"?{kind:"url",url:u}:{kind:via,url:u,name:""}]);
    if(queued){$("#url").value="";hideModal("#url-modal");}
    else $("#url-error").textContent="The link could not be queued. Check the link or the available space.";
  }finally{state.urlBusy=false;submit.disabled=false;$("#url").disabled=false;if(!$("#url-modal").classList.contains("hidden"))$("#url").focus();}
});

// ---------- folder picker ----------
const picker = { path: "", done: null };
// Resolves with the chosen folder, or null when closed. why: what made the page ask.
function pickFolder(start, why) {
  closePicker(null);
  $("#picker-why").textContent = why || "";
  openPicker(start || folder());
  return new Promise((resolve) => { picker.done = resolve; });
}
function closePicker(path) {
  hideModal("#picker");
  const done = picker.done;
  picker.done = null;
  if (done) done(path);
}
$("#picker-close").addEventListener("click", () => closePicker(null));
$("#picker").addEventListener("click", (ev) => { if (ev.target.id === "picker") closePicker(null); });
$("#picker-up").addEventListener("click", () => picker.parent && browse(picker.parent));
$("#picker-use").addEventListener("click", () => picker.path && closePicker(picker.path));
$("#picker-new").addEventListener("click", async () => {
  if (!picker.path) return;
  const name = prompt("New folder name in " + picker.path);
  if (!name) return;
  const path = picker.path.replace(/\/$/, "") + "/" + name.replace(/[\/\\]/g, "_");
  try { await api("mkdir", { path }); browse(path); } catch (e) { $("#picker-error").textContent = e.message; }
});

async function openPicker(start) {
  showModal("#picker");
  // Walk up from the typed folder to the first one that exists.
  let p = start.replace(/\/+$/, "") || "/data";
  for (let i = 0; i < 12 && p; i++) {
    if (await browse(p, true)) return;
    p = p.slice(0, p.lastIndexOf("/"));
  }
  browse("/data");
}

async function browse(path, quiet) {
  $("#picker-error").textContent = "";
  let r;
  try { r = await api("dirs?path=" + encodeURIComponent(path)); } catch (e) {
    if (!quiet) $("#picker-error").textContent = e.message;
    if (e.data && e.data.ok === false && !quiet) return false;
    return false;
  }
  picker.path = r.path; picker.parent = r.parent;
  $("#picker-path").textContent = r.path;
  $("#picker-up").disabled = !r.parent;
  $("#picker-free").textContent = r.free !== undefined ? size(r.free) + " free" : "";
  $("#picker-roots").replaceChildren(...r.roots.map((root) => el("button", { type: "button", onclick: () => browse(root) },
    root.startsWith("/mnt/usb") ? "USB " + root.slice(8) : root.startsWith("/mnt/ext") ? "Ext " + root.slice(8) : root)));
  const items = r.dirs.map((d) => el("li", {}, el("button", { type:"button", onclick: () => browse(r.path.replace(/\/$/, "") + "/" + d) }, d)));
  const files = (r.files || []).map((f) => el("li", { class: "file" }, el("span", { class: "fname" }, f.name), el("span", { class: "fsize" }, size(f.size))));
  $("#picker-dirs").replaceChildren(...(items.length || files.length ? items.concat(files) : [el("li", { class: "empty" }, "Empty folder")]));
  return true;
}

// Shared dialogs restore their trigger and keep keyboard focus within the active dialog.
const modalTriggers = new Map();
const modalStack = [];
function modalLayers(){
  modalStack.forEach((selector,i)=>{const box=$(selector),top=i===modalStack.length-1;box.style.zIndex=String(10+i);box.setAttribute("aria-hidden",String(!top));box.inert=!top;});
}
function showModal(selector) {
  const box=$(selector);
  if(box.classList.contains("hidden"))modalTriggers.set(selector,document.activeElement);
  box.classList.remove("hidden");
  const at=modalStack.indexOf(selector);if(at>=0)modalStack.splice(at,1);modalStack.push(selector);modalLayers();
  const first=box.querySelector("button, input, select, a[href]");if(first&&first.focus)first.focus();
}
function hideModal(selector) {
  const box=$(selector);if(box.classList.contains("hidden")&&modalStack.indexOf(selector)<0)return;
  if(selector==="#whats-new"&&state.status)savePref("debrid.seen",state.status.version);
  box.classList.add("hidden");box.inert=false;box.removeAttribute("aria-hidden");
  const at=modalStack.indexOf(selector);if(at>=0)modalStack.splice(at,1);modalLayers();
  if(selector==="#details-modal"&&state.detailsItem){state.open.delete(detailKey(state.detailsItem));state.detailsItem=null;}
  if(selector==="#password-modal")$("#password").value="";
  const trigger=modalTriggers.get(selector);modalTriggers.delete(selector);
  const top=modalStack.length?$(modalStack[modalStack.length-1]):null;
  if(trigger&&trigger.isConnected&&(!top||top.contains(trigger)))trigger.focus();
  else if(top)top.querySelector("button, input, select, a[href]")?.focus();
}
$("#details-close").addEventListener("click",()=>hideModal("#details-modal"));
$("#add-link").addEventListener("click",()=>{$("#url-error").textContent="";showModal("#url-modal");$("#url").focus();});
$("#url-close").addEventListener("click",()=>hideModal("#url-modal"));
for(const selector of ["#details-modal","#url-modal","#password-modal"]){$(selector).addEventListener("click",ev=>{if(ev.target===$(selector))hideModal(selector);});}
$("body").addEventListener("keydown",ev=>{
  const modal=modalStack.length?$(modalStack[modalStack.length-1]):null;if(!modal)return;
  const selector="#"+modal.id;
  if(ev.key==="Escape"){ev.preventDefault();if(selector==="#picker")closePicker(null);else hideModal(selector);return;}
  if(ev.key!=="Tab")return;
  const nodes=[...modal.querySelectorAll('button:not(:disabled), input:not(:disabled), select:not(:disabled), a[href], [tabindex="0"]')].filter(n=>n.getClientRects().length);
  const first=nodes[0],last=nodes[nodes.length-1];if(!first)return;
  if(ev.shiftKey&&document.activeElement===first){ev.preventDefault();last.focus();}else if(!ev.shiftKey&&document.activeElement===last){ev.preventDefault();first.focus();}
});
function rollTitle(ev) {
  const button=ev.target.closest(".title-button");if(!button)return;
  const viewport=button.querySelector(".title-viewport"),text=viewport&&viewport.querySelector("span");if(!text)return;
  const distance=text.scrollWidth-viewport.clientWidth;if(distance<=0)return;
  button.style.setProperty("--roll-end",-distance+"px");button.style.setProperty("--roll-duration",Math.max(3,distance/35)+"s");button.classList.add("rolling");
}
function stopTitle(ev){const button=ev.target.closest(".title-button");if(button&&!button.contains(ev.relatedTarget))button.classList.remove("rolling");}
$("body").addEventListener("focusin",rollTitle);$("body").addEventListener("mouseover",rollTitle);
$("body").addEventListener("focusout",stopTitle);$("body").addEventListener("mouseout",stopTitle);
loadStatus();
