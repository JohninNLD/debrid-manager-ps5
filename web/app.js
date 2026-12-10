// Debrid Manager for PS5 web UI. Talks only to the console; the console talks to TorBox, Real-Debrid and Premiumize.
"use strict";

const $ = (s) => document.querySelector(s);
if (typeof navigator !== "undefined" && /PlayStation 5/.test(navigator.userAgent)) document.documentElement.classList.add("tv");
const PROVIDERS = {
  torbox: {
    title: "TorBox",
    help: "You get a code to enter on torbox.app, or a QR code to scan with your phone. Once you approve it there, TorBox gives this console its own key.",
    tabs: [["torrents", "Torrents"], ["webdl", "Web"], ["usenet", "Usenet"]],
  },
  realdebrid: {
    title: "Real-Debrid",
    help: "You get a code to enter on real-debrid.com/device, or a QR code to scan with your phone. Once you approve it there, Real-Debrid gives this console its own token.",
    tabs: [["rd-torrents", "Torrents"], ["rd-history", "History"]],
  },
  premiumize: {
    title: "Premiumize",
    help: "You get a code to enter on premiumize.me/device, or a QR code to scan with your phone. Once you approve it, Premiumize gives this console its own token.",
    tabs: [["pm-cloud", "Cloud"], ["pm-transfers", "Transfers"]],
  },
};
function loadPref(k, d) { try { return localStorage.getItem(k) || d; } catch (e) { return d; } }
function savePref(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* private mode */ } }

const hashProvider = location.hash.slice(1); // #torbox, #realdebrid or #premiumize picks the service (bookmarks)
const state = {
  provider: PROVIDERS[hashProvider] ? hashProvider : PROVIDERS[loadPref("provider", "")] ? loadPref("provider", "") : "torbox",
  tab: { torbox: "torrents", realdebrid: "rd-torrents", premiumize: "pm-cloud" },
  lists: {}, open: new Set(), rdInfo: {}, pmFiles: {}, pmPath: [], signin: {}, status: null, jobs: [], installs: [],
  pollTimer: 0, signinTimer: 0,
  view: hashProvider === "downloads" || hashProvider === "settings" ? hashProvider : "provider",
  quick: new Set(), // the quick filters that are on
  settings: null, free: -1, asked: null, // asked: failed jobs the user has been prompted about
  updateChecked: false,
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
  c.textContent = ok ? (state.status ? "console " + state.status.ip : "connected") : "console offline";
  c.className = "pill " + (ok ? "ok" : "bad");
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
const curTab = () => state.tab[state.provider];
const prov = () => state.status && state.status.providers[state.provider];

// ---------- quick filters ----------
// Release names say what a thing is for: the platform, its title ID (CUSA = PS4, PPSA = PS5), FPKG or a .pkg file.
const QUICK = {
  ps4: /(^|[^a-z0-9])(ps4|cusa\d{5})/i,
  ps5: /(^|[^a-z0-9])(ps5|ppsa\d{5})/i,
  fpkg: /fpkg|\.(pkg|ffpkg)([^a-z0-9]|$)/i,
};
// text: an item's name and its files' names. PS4 and PS5 together mean either; FPKG narrows what is left.
function matchesQuick(text, on) {
  const platforms = ["ps4", "ps5"].filter((k) => on.has(k));
  return (!platforms.length || platforms.some((k) => QUICK[k].test(text))) && (!on.has("fpkg") || QUICK.fpkg.test(text));
}
const textOf = (it) => [it.name, it.filename, ...(Array.isArray(it.files) ? it.files.map((f) => f.name || f.path) : [])]
  .filter(Boolean).join("\n");
function wanted(it) {
  const q = $("#filter").value.trim().toLowerCase();
  return (!q || String(it.name || it.filename || "").toLowerCase().includes(q)) && matchesQuick(textOf(it), state.quick);
}
document.querySelectorAll("#quick button").forEach((b) => b.addEventListener("click", () => {
  const k = b.dataset.quick;
  if (state.quick.has(k)) state.quick.delete(k); else state.quick.add(k);
  b.classList.toggle("active", state.quick.has(k));
  b.setAttribute("aria-pressed", String(state.quick.has(k)));
  renderList();
}));

// ---------- providers, login ----------
document.querySelectorAll("#providers button").forEach((b) => b.addEventListener("click", () => {
  if (b.dataset.view) state.view = b.dataset.view;
  else { state.view = "provider"; state.provider = b.dataset.provider; savePref("provider", state.provider); }
  history.replaceState(null, "", "#" + (state.view === "provider" ? state.provider : state.view));
  render();
}));

// ---------- the download folder and the other settings (saved on the console) ----------
function folder() { return state.status.default_folder; }

async function loadSettings() {
  let s;
  try { s = await api("settings"); } catch (e) { return; }
  state.settings = s;
  state.status.default_folder = s.folder;
  state.free = s.free;
  renderSettings();
}

function renderSettings() {
  document.querySelectorAll(".save-path").forEach((e) => { e.textContent = folder(); });
  document.querySelectorAll(".save-free").forEach((e) => { e.textContent = state.free >= 0 ? size(state.free) + " free" : ""; });
  const s = state.settings;
  if (!s) return;
  $("#unpack").checked = s.unpack;
  $("#delete-archives").checked = s.delete_archives;
  $("#delete-archives").disabled = !s.unpack;
  $("#connections").value = String(s.connections);
  $("#parallel").value = String(s.parallel);
}

async function saveSettings(change) {
  try {
    state.settings = await api("settings", change);
  } catch (e) { toast(e.message); return false; }
  state.status.default_folder = state.settings.folder;
  state.free = state.settings.free;
  renderSettings();
  return true;
}

for (const [id, key] of [["#unpack", "unpack"], ["#delete-archives", "delete"]])
  $(id).addEventListener("change", () => saveSettings({ [key]: $(id).checked ? "1" : "0" }));
for (const [id, key] of [["#connections", "connections"], ["#parallel", "parallel"]])
  $(id).addEventListener("change", () => saveSettings({ [key]: $(id).value }));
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
  if (!state.updateChecked) { state.updateChecked = true; checkUpdate(false); }
}

// Update check: the console asks GitHub for the newest release (cached there for 6 hours).
async function checkUpdate(manual) {
  let r;
  try { r = await api("update" + (manual ? "?fresh=1" : "")); } catch (e) { if (manual) toast("Update check failed: " + e.message); return; }
  const box = $("#update");
  if (r.newer) {
    box.replaceChildren(el("span", {}, "Update available: " + r.latest + " (you have " + r.current + ")."),
      r.url ? el("a", { href: r.url, target: "_blank", rel: "noopener" }, "Release notes and download") : null,
      el("span", { class: "muted small" }, "Send the new debrid-manager.elf to the console. It replaces the running server and downloads resume."));
    box.classList.remove("hidden");
  } else box.classList.add("hidden");
  if (manual) toast(r.newer ? "Update available: " + r.latest : r.error ? "Update check: " + r.error : "Up to date (" + r.current + ")");
}
$("#update-btn").addEventListener("click", () => checkUpdate(true));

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
  const s = state.status, P = PROVIDERS[state.provider], p = prov();
  document.querySelectorAll("#providers button").forEach((b) => {
    const id = b.dataset.provider;
    b.classList.toggle("active", state.view === "provider" ? id === state.provider : b.dataset.view === state.view);
    if (id) b.replaceChildren(PROVIDERS[id].title, s.providers[id].logged_in ? el("span", { class: "dot", title: "logged in" }) : "");
  });
  const viaRd = s.providers.realdebrid.logged_in, viaPm = s.providers.premiumize.logged_in;
  $("#url-via-wrap").classList.toggle("hidden", !viaRd && !viaPm);
  $("#url-via").querySelector("[value=rd]").hidden = !viaRd;
  $("#url-via").querySelector("[value=pm]").hidden = !viaPm;
  $("#url-via").value = state.provider === "realdebrid" && viaRd ? "rd" : state.provider === "premiumize" && viaPm ? "pm" :
    viaRd ? "rd" : viaPm ? "pm" : "url";
  renderSettings();
  updateBadge();
  const mine = state.view === "provider";
  $("#downloads-view").classList.toggle("hidden", state.view !== "downloads");
  $("#settings-view").classList.toggle("hidden", state.view !== "settings");
  $("#login").classList.toggle("hidden", !mine || p.logged_in);
  $("#app").classList.toggle("hidden", !mine || !p.logged_in);
  if (state.view === "downloads") return renderJobs();
  if (!mine) return;
  if (!p.logged_in) {
    $("#login-title").textContent = "Sign in to " + P.title;
    $("#login-help").textContent = p.sign_in_available === false ?
      P.title + " cannot be signed in to in this build (it needs this app's " + P.title + " client ID)." : P.help;
    $("#key-file").textContent = p.key_file;
    renderSignin(state.signin[state.provider] || { phase: "idle" });
    return;
  }
  $("#account").textContent = P.title + ": " + accountText(state.provider) + " · " + s.mode + " " + s.version;
  $("#logout").textContent = "Log out of " + P.title;
  $("#tabs").replaceChildren(...P.tabs.map(([id, label]) => el("button", { "data-tab": id, onclick: () => showTab(id) }, label)));
  showTab(curTab());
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
    state.lists = {}; state.rdInfo = {}; state.pmFiles = {}; state.pmPath = [];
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
  for (const [tab] of P.tabs) delete state.lists[tab];
  state.rdInfo = {}; state.pmFiles = {}; state.pmPath = [];
  loadStatus();
});

// ---------- tabs and lists ----------
function showTab(tab) {
  state.tab[state.provider] = tab;
  document.querySelectorAll("#tabs button").forEach((b) => b.classList.toggle("active", b.dataset.tab === tab));
  if (state.lists[tab]) renderList();
  else loadList(false);
}

// Real-Debrid lists come in pages; a list keeps {items, total, page}. Premiumize's cloud is shown one folder at
// a time (state.pmPath is the way there from the cloud's root) and its transfers are one list.
async function loadList(fresh, more) {
  const tab = curTab();
  const rd = tab.startsWith("rd-");
  const old = state.lists[tab];
  if (!more) { $("#list-status").textContent = "Loading..."; $("#items").replaceChildren(); $("#more").classList.add("hidden"); }
  try {
    if (tab === "pm-cloud") {
      const r = await api("pm/folder?id=" + encodeURIComponent(state.pmPath.length ? state.pmPath[state.pmPath.length - 1].id : ""));
      if (state.pmPath.length) state.pmPath[state.pmPath.length - 1].name = r.name || state.pmPath[state.pmPath.length - 1].name;
      state.lists[tab] = { items: r.files || [], folders: r.folders || [], total: (r.files || []).length, page: 1 };
    } else if (tab === "pm-transfers") {
      const r = await api("pm/transfers");
      state.lists[tab] = { items: r.transfers || [], total: (r.transfers || []).length, page: 1 };
    } else if (rd) {
      const page = more && old ? old.page + 1 : 1;
      const r = await api("rd/" + (tab === "rd-torrents" ? "torrents" : "downloads") + "?limit=100&page=" + page);
      const items = (more && old ? old.items : []).concat(Array.isArray(r.data) ? r.data : []);
      state.lists[tab] = { items, total: r.total >= 0 ? r.total : items.length, page };
    } else {
      const r = await api("list?kind=" + tab + (fresh ? "&fresh=1" : ""));
      let data = r.data || [];
      if (!Array.isArray(data)) data = [data];
      data.sort((a, b) => String(b.created_at || "").localeCompare(String(a.created_at || "")));
      state.lists[tab] = { items: data, total: data.length, page: 1 };
    }
  } catch (e) {
    if (e.status === 401) return loadStatus();
    if (!more) state.lists[tab] = null;
    $("#list-status").textContent = "Could not load the list: " + e.message;
    return;
  }
  if (tab === curTab()) renderList();
}

$("#refresh").addEventListener("click", () => {
  if (curTab().startsWith("rd-")) state.rdInfo = {};
  if (curTab().startsWith("pm-")) state.pmFiles = {};
  loadList(true);
});
$("#more").addEventListener("click", () => loadList(false, true));
$("#filter").addEventListener("input", () => renderList());

function renderList() {
  const tab = curTab(), L = state.lists[tab] || { items: [], total: 0 };
  const items = L.items;
  const shown = items.filter(wanted);
  const filtering = $("#filter").value.trim() || state.quick.size;
  const more = L.total > items.length;
  const emptyText = tab.startsWith("rd-") ? "Nothing here yet. Add torrents on real-debrid.com, then press Refresh." :
    tab === "pm-transfers" ? "Nothing here yet. Add downloads on premiumize.me, then press Refresh." :
    tab === "pm-cloud" ? "This folder is empty." :
      "Nothing here yet. Add downloads on torbox.app, then press Refresh.";
  $("#list-status").textContent = !items.length && !(L.folders || []).length ? emptyText :
    filtering ? shown.length + " of " + items.length + " match" : items.length + (more ? " of " + L.total : "") + " item(s)";
  const render = tab === "rd-torrents" ? renderRdTorrent : tab === "rd-history" ? renderRdHistory :
    tab === "pm-cloud" ? renderPmFolder : tab === "pm-transfers" ? renderPmTransfer : renderItem;
  // Premiumize's cloud is one card for the folder shown; every other list has one card per item.
  $("#items").replaceChildren(...(tab === "pm-cloud" ? [render()] : shown.slice(0, 500).map(render)));
  $("#more").classList.toggle("hidden", !more);
  $("#more").textContent = "Load more (" + (L.total - items.length) + " left)";
}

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
    if (path && path !== folder() && await saveSettings({ folder: path })) return queue(jobs.slice(at));
    toast(ok ? "Queued " + ok + "; the rest did not fit" : "Not queued: there is not enough space");
    return;
  }
  toast(ok ? "Queued " + ok + " download(s) to " + folder() + (last ? " (some failed: " + last + ")" : "") : "Not queued: " + last);
  loadSettings();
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

function itemCard(title, metaParts, actions, extra) {
  return el("div", { class: "item" },
    el("div", { class: "item-name" }, title || "(no name)"),
    el("div", { class: "meta" }, metaParts),
    el("div", { class: "actions" }, actions), extra);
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
  const tab = curTab(), st = itemState(it);
  const files = Array.isArray(it.files) ? it.files : [];
  const key = tab + ":" + it.id, open = state.open.has(key);
  const fileJob = (f, withDir) => ({ kind: tab, id: it.id, file_id: f.id, name: f.short_name || baseOf(f.name),
    subdir: withDir ? (dirOf(f.name) || it.name) : "", size: f.size || 0 });
  return itemCard(it.name, [
    el("span", { class: "state " + st.cls }, st.text), el("span", {}, size(it.size)),
    el("span", {}, files.length + " file" + (files.length === 1 ? "" : "s")),
    it.created_at ? el("span", {}, String(it.created_at).slice(0, 10)) : null,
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
    el("span", { class: "state " + (ready ? "ready" : bad ? "bad" : "busy") }, stText), el("span", {}, size(t.bytes)),
    el("span", {}, (t.links || []).length + " link" + ((t.links || []).length === 1 ? "" : "s")),
    t.added ? el("span", {}, String(t.added).slice(0, 10)) : null,
  ], [
    el("button", { class: "small", type: "button", onclick: toggle }, open ? "Hide files" : "Show files"),
    el("button", { class: "small primary", type: "button", disabled: !ready || !(t.links || []).length, onclick: all },
      (t.links || []).length > 1 ? "Download all files" : "Download"),
    isPkg(t.filename) && (t.links || []).length === 1 ? installButton({ kind: "rd", url: t.links[0] }, t.filename, ready) : null,
  ], extra);
}

function renderRdHistory(d) {
  return itemCard(d.filename, [
    el("span", {}, size(d.filesize)), d.host ? el("span", {}, d.host) : null,
    d.generated ? el("span", {}, String(d.generated).slice(0, 10)) : null,
  ], [
    el("button", { class: "small primary", type: "button", disabled: !d.link,
      onclick: () => queue([{ kind: "rd", url: d.link, name: d.filename || "", size: d.filesize || 0 }]) }, "Download"),
    isPkg(d.filename) && d.link ? installButton({ kind: "rd", url: d.link }, d.filename) : null,
  ]);
}

// ---------- Premiumize ----------
// The cloud is browsed one folder at a time: state.pmPath is the way there from the cloud's root. A file is
// downloaded by its id (the console asks Premiumize for its link when the download starts), so no link is here.
function openPmFolder(id, name) {
  const at = state.pmPath.findIndex((c) => c.id === id);
  state.pmPath = at >= 0 ? state.pmPath.slice(0, at + 1) : id ? state.pmPath.concat([{ id, name: name || id }]) : [];
  delete state.lists["pm-cloud"];
  if (curTab() === "pm-cloud") loadList(false);
}

function pmFileJob(f, subdir) { return { kind: "pmfile", url: f.id, name: f.name, subdir: subdir || "", size: f.size || 0 }; }

function pmFileRow(f, subdir) {
  return el("li", {},
    el("span", { class: "fname" }, f.name), el("span", { class: "fsize" }, size(f.size)),
    isPkg(f.name) ? installButton({ kind: "pmfile", url: f.id }, f.name) : null,
    el("button", { class: "small", type: "button", onclick: () => queue([pmFileJob(f, subdir)]) }, "Download"));
}

function renderPmFolder() {
  const L = state.lists["pm-cloud"] || { items: [], folders: [] };
  const files = L.items.filter(wanted), folders = (L.folders || []).filter(wanted);
  const chain = state.pmPath.map((c) => c.name).filter(Boolean);
  const up = () => openPmFolder(state.pmPath.length > 1 ? state.pmPath[state.pmPath.length - 2].id : "", "");
  return itemCard(chain.length ? chain[chain.length - 1] : "Cloud", [
    el("span", {}, folders.length + " folder" + (folders.length === 1 ? "" : "s")),
    el("span", {}, files.length + " file" + (files.length === 1 ? "" : "s")),
  ], [
    state.pmPath.length ? el("button", { class: "small", type: "button", onclick: up }, "Up") : null,
    el("button", { class: "small primary", type: "button", disabled: !files.length,
      onclick: () => queue(files.map((f) => pmFileJob(f, chain.join("/")))) }, "Download all files"),
  ], el("div", {},
    el("div", { class: "chips" },
      el("button", { type: "button", onclick: () => openPmFolder("", "") }, "Cloud"),
      state.pmPath.map((c) => el("button", { type: "button", onclick: () => openPmFolder(c.id, c.name) }, c.name))),
    el("ul", { class: "files" }, folders.map((d) => el("li", {},
      el("span", { class: "fname" }, "\u{1F4C1} " + d.name),
      el("button", { class: "small", type: "button", onclick: () => openPmFolder(d.id, d.name) }, "Open")))),
    el("ul", { class: "files" }, files.map((f) => pmFileRow(f, "")))));
}

// A transfer that put a folder into the cloud: its files are listed on request.
async function pmTransferFiles(t) {
  if (!state.pmFiles[t.id]) state.pmFiles[t.id] = (await api("pm/folder?id=" + encodeURIComponent(t.folder_id))).files || [];
  return state.pmFiles[t.id];
}

function renderPmTransfer(t) {
  const ready = t.status === "finished" || t.status === "seeding", bad = t.status === "error";
  const pct = typeof t.progress === "number" && !ready ? " " + Math.floor(t.progress * 100) + "%" : "";
  const stText = ready ? "in the cloud" : (t.status || "queued") + pct;
  const key = "pm:" + t.id, open = state.open.has(key), files = state.pmFiles[t.id];
  const toggle = async () => {
    if (open) { state.open.delete(key); return renderList(); }
    try { await pmTransferFiles(t); state.open.add(key); renderList(); } catch (e) { toast(e.message); }
  };
  const all = async () => {
    try { queue((await pmTransferFiles(t)).map((f) => pmFileJob(f, t.name))); } catch (e) { toast(e.message); }
  };
  const extra = open && files ? el("ul", { class: "files" }, files.map((f) => pmFileRow(f, t.name))) : null;
  return itemCard(t.name, [
    el("span", { class: "state " + (ready ? "ready" : bad ? "bad" : "busy") }, stText),
    t.created_at ? el("span", {}, new Date(t.created_at * 1000).toISOString().slice(0, 10)) : null,
    t.message && !ready ? el("span", {}, t.message) : null,
  ], [
    t.file_id ? el("button", { class: "small primary", type: "button", disabled: !ready,
      onclick: () => queue([{ kind: "pmfile", url: t.file_id, name: t.name, subdir: "" }]) }, "Download") : null,
    t.file_id && isPkg(t.name) ? installButton({ kind: "pmfile", url: t.file_id }, t.name, ready) : null,
    t.folder_id ? el("button", { class: "small", type: "button", disabled: !ready, onclick: toggle }, open ? "Hide files" : "Show files") : null,
    t.folder_id ? el("button", { class: "small primary", type: "button", disabled: !ready, onclick: all }, "Download all files") : null,
  ], extra);
}

// A hoster link through Premiumize: Premiumize says what the link would download, and each file is queued on its
// own (the console asks for its direct link when that download starts).
async function queueViaPremiumize(u) {
  let r;
  try { r = await api("pm/unlock?url=" + encodeURIComponent(u)); } catch (e) { toast("Not queued: " + e.message); return; }
  const content = r.content || [];
  if (!content.length) { toast("Premiumize found nothing to download in this link"); return; }
  await queue(content.map((c, i) => ({ kind: "pm", url: u, file_id: i, name: baseOf(c.path),
    subdir: content.length > 1 ? dirOf(c.path) : "", size: +c.size || 0 })));
  $("#url").value = "";
}

const BUSY = ["queued", "starting", "downloading", "unpacking", "moving"];

function updateBadge() {
  const active = state.jobs.filter((j) => BUSY.includes(j.state)).length +
    state.installs.filter((s) => ["starting", "installing"].includes(s.install)).length;
  const badge = $("#badge");
  if (badge) { badge.textContent = active; badge.classList.toggle("hidden", !active); }
  return active;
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
  $("#password-modal").classList.remove("hidden");
  $("#password").focus();
}
$("#password-close").addEventListener("click", () => $("#password-modal").classList.add("hidden"));
$("#password-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const password = $("#password").value;
  if (!password) return;
  $("#password-modal").classList.add("hidden");
  $("#password").value = "";
  try { await api("jobs/password", { id: passwordFor, password }); } catch (e) { toast(e.message); }
  pollJobs();
});

function jobAction(action, id) {
  return api("jobs/" + action, { id }).then(pollJobs).catch((e) => toast(e.message));
}

function renderInstall(s) {
  const running = s.install === "starting" || s.install === "installing";
  const pct = s.size > 0 ? Math.min(100, (s.served / s.size) * 100) : 0;
  const parts = [];
  if (s.size > 0) parts.push(size(s.served) + " of " + size(s.size) + " (" + pct.toFixed(1) + "%)");
  // The installer pulls in bursts: speeds are 20-second averages (measured on the console), and so is time left.
  if (running && s.install === "installing" && !s.speed_ok) parts.push("measuring speed...");
  if (running && s.speed_ok && s.speed > 0) parts.push(size(s.speed) + "/s");
  if (running && s.speed_ok && s.net_speed > 0 && Math.abs(s.net_speed - s.speed) > s.speed * 0.25) parts.push("network " + size(s.net_speed) + "/s");
  if (running && s.speed_ok && s.speed > 0 && s.size > s.served) parts.push(duration((s.size - s.served) / s.speed) + " left");
  const installerPace = running && s.speed_ok && s.ahead > 256 * 1048576 && s.net_speed > s.speed * 1.25;
  if (s.install === "installed" && s.ins_time_s > 0) parts.push("in " + duration(s.ins_time_s));
  const label = { starting: "starting the installer", installing: "installing", installed: "installed", failed: "failed",
    stopped: "stopped" }[s.install];
  const quiet = running && s.report_age_s > 60;
  return el("div", { class: "item job install " + s.install },
    el("div", { class: "item-name" }, s.name),
    el("div", { class: "meta" },
      el("span", { class: "state " + (s.install === "installed" ? "ready" : ["failed", "stopped"].includes(s.install) ? "bad" : "busy") }, label),
      el("span", {}, "Stream Install"), parts.length ? el("span", {}, parts.join(" · ")) : null),
    el("div", { class: "bar" }, el("div", { style: "width:" + (s.install === "installed" ? 100 : pct) + "%" })),
    s.content_id ? el("div", { class: "meta" }, el("code", {}, s.content_id)) : null,
    s.error ? el("div", { class: "error small" }, s.error) : null,
    installerPace ? el("div", { class: "muted small" }, size(s.ahead) + " is already downloaded and waiting: the PS5's " +
      "installer sets the pace right now (it unpacks and writes in bursts).") : null,
    quiet ? el("div", { class: "muted small" }, "The PS5 has not pulled any data for " + duration(s.report_age_s) +
      ": check Downloads on the PS5.") : null,
    el("div", { class: "actions" },
      running ? el("button", { class: "small danger", type: "button", onclick: () => {
        if (confirm("Stop installing " + s.name + "?\n\nThe PS5 gets no more data, so its install stops; delete the " +
            "unfinished game on the PS5 afterwards.")) api("stream/remove", { id: s.id, force: 1 }).then(pollJobs).catch((e) => toast(e.message));
      } }, "Stop") : el("button", { class: "small", type: "button",
        onclick: () => api("stream/remove", { id: s.id }).then(pollJobs).catch((e) => toast(e.message)) }, "Remove from list")));
}

function renderJobs() {
  const jobs = state.jobs.slice().reverse();
  const installs = state.installs.slice().sort((a, b) => a.ins_age_s - b.ins_age_s);
  $("#jobs-empty").classList.toggle("hidden", jobs.length + installs.length > 0);
  $("#jobs").replaceChildren(...installs.map(renderInstall), ...jobs.map((j) => {
    const pct = j.total > 0 ? Math.min(100, (j.done / j.total) * 100) : 0;
    const running = j.state === "downloading";
    const post = j.state === "unpacking" || j.state === "moving";
    const postPct = j.x_total > 0 ? Math.min(100, (j.x_done / j.x_total) * 100) : 0;
    const parts = [];
    if (post) parts.push(j.x_total > 0 ? postPct.toFixed(0) + "%" : "starting");
    else if (j.total > 0) parts.push(size(j.done) + " of " + size(j.total) + " (" + pct.toFixed(1) + "%)");
    else if (j.done > 0) parts.push(size(j.done));
    if (running && j.speed > 0) parts.push(size(j.speed) + "/s");
    if (running && j.speed > 0 && j.total > 0) parts.push(duration((j.total - j.done) / j.speed) + " left");
    if (running && (j.conns || j.win)) {
      const target = j.win || j.conns;
      parts.push((target > 1 ? j.active + " of " + target + " connections active" : "1 connection") +
        (j.waiting ? " (" + j.waiting + " waiting)" : "") +
        (j.paused_conns ? " (disk backpressure)" : ""));
    }
    if (running && j.disk_speed > 0 && j.paused_conns) parts.push("disk " + size(j.disk_speed) + "/s");
    if (running && j.cdn) parts.push(j.cdn + (j.http_ver ? " HTTP/" + j.http_ver : ""));
    if (running && j.rcvbuf > 0) parts.push("rcvbuf " + Math.round(j.rcvbuf / 1024) + " KiB");
    if (running && j.usb_mode) parts.push("USB sequential");
    const canPause = BUSY.includes(j.state);
    const canResume = ["paused", "failed", "cancelled"].includes(j.state) && !j.needpass; // that one asks for the password
    const canCancel = canPause || j.state === "paused" || j.state === "failed";
    return el("div", { class: "item job " + j.state },
      el("div", { class: "item-name" }, j.name),
      el("div", { class: "meta" },
        el("span", { class: "state " + (j.state === "done" ? "ready" : j.state === "failed" ? "bad" : "busy") }, j.state),
        parts.length ? el("span", {}, parts.join(" · ")) : null),
      el("div", { class: "bar" + (running && j.total <= 0 ? " indet" : "") },
        el("div", { style: "width:" + (j.state === "done" ? 100 : post ? postPct : pct) + "%" })),
      el("div", { class: "meta" }, el("code", {}, j.path)),
      j.err ? el("div", { class: "error small" }, j.err) : null,
      j.note ? el("div", { class: "muted small" }, j.note) : null,
      el("div", { class: "actions" },
        j.state === "failed" && j.needpass ? el("button", { class: "small primary", type: "button", onclick: () => askPassword(j) }, "Enter password") : null,
        (j.state === "failed" && j.nospace) || j.state === "paused" ? el("button", { class: "small" + (j.nospace ? " primary" : ""), type: "button",
          onclick: () => moveJob(j) }, "Choose another folder") : null,
        canPause && !post ? el("button", { class: "small", type: "button", onclick: () => jobAction("pause", j.id) }, "Pause") : null,
        canResume ? el("button", { class: "small primary", type: "button", onclick: () => jobAction("resume", j.id) }, j.state === "failed" ? "Retry (resume)" : "Resume") : null,
        canCancel ? el("button", { class: "small danger", type: "button", onclick: () => {
          if (confirm("Cancel and delete the partial file?")) jobAction("cancel", j.id);
        } }, "Cancel") : null,
        !canPause ? el("button", {
          class: "small", type: "button",
          title: (j.state === "failed" || j.state === "paused") ?
            "Remove from list (keeps any partial file on disk so re-downloading resumes)" : "Remove from list",
          onclick: () => jobAction("remove", j.id),
        }, "Remove from list") : null));
  }));
}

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
$("#logs-btn").addEventListener("click", () => { $("#logs-modal").classList.remove("hidden"); loadLogs(); });
$("#logs-refresh").addEventListener("click", loadLogs);
$("#logs-close").addEventListener("click", () => $("#logs-modal").classList.add("hidden"));
$("#logs-modal").addEventListener("click", (ev) => { if (ev.target.id === "logs-modal") $("#logs-modal").classList.add("hidden"); });
$("#url-form").addEventListener("submit", (ev) => {
  ev.preventDefault();
  const u = $("#url").value.trim();
  if (!u) return;
  const via = $("#url-via-wrap").classList.contains("hidden") ? "url" : $("#url-via").value;
  if (via === "pm") return queueViaPremiumize(u);
  queue([via === "url" ? { kind: "url", url: u } : { kind: via, url: u, name: "" }]).then(() => { $("#url").value = ""; });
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
  $("#picker").classList.add("hidden");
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
  $("#picker").classList.remove("hidden");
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
  const items = r.dirs.map((d) => el("li", { onclick: () => browse(r.path.replace(/\/$/, "") + "/" + d) }, "\u{1F4C1} " + d));
  const files = (r.files || []).map((f) => el("li", { class: "file" }, el("span", { class: "fname" }, f.name), el("span", { class: "fsize" }, size(f.size))));
  $("#picker-dirs").replaceChildren(...(items.length || files.length ? items.concat(files) : [el("li", { class: "empty" }, "Empty folder")]));
  return true;
}

loadStatus();
