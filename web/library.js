/* Pure provider record model. Raw fields stay intact for the existing queue/link contracts. */
"use strict";
const Library = (() => {
  const kinds = { torrents: "Torrent", webdl: "Web", usenet: "Usenet", "rd-torrents": "Torrent", "rd-history": "History", "pm-transfers": "Transfer" };
  function number(value) {
    return value !== null && value !== undefined && value !== "" && Number.isFinite(Number(value)) && Number(value) >= 0 ? Number(value) : null;
  }
  function instant(value) {
    if (!value) return null;
    const n = typeof value === "number" || /^\d+(\.\d+)?$/.test(String(value)) ? Number(value) * 1000 : Date.parse(value);
    return Number.isFinite(n) && n > 0 && n <= 8640000000000000 ? n : null;
  }
  function normalize(provider, source, rows) {
    return (Array.isArray(rows) ? rows : []).map(raw => {
      const folder = !!raw._folder;
      const bytes = folder || source === "pm-transfers" ? null : number(source === "rd-torrents" ? raw.bytes : source === "rd-history" ? raw.filesize : raw.size);
      return { ...raw, _provider: provider, _source: source, _kind: source,
        _key: provider + ":" + source + ":" + raw.id,
        _title: String(raw.name || raw.filename || "(no name)"), _bytes: bytes,
        _added: instant(source === "rd-torrents" ? raw.added : source === "rd-history" ? raw.generated : raw.created_at),
        _folder: folder, _label: source === "pm-cloud" || source === "pm-search" ? "Cloud item" : kinds[source] || "File" };
    });
  }
  function mergePremiumize(cloud, transfers) {
    const ids = new Set(cloud.map(x => String(x.id)));
    cloud.forEach(item => {
      (item.files || []).forEach(file => ids.add(String(file.id)));
      (item._containerIds || []).forEach(id => ids.add(String(id)));
    });
    return cloud.concat(transfers.filter(t => {
      const linked = t.file_id || t.folder_id;
      return !linked || !ids.has(String(linked)) || !["finished", "seeding"].includes(t.status);
    }));
  }
  // Provider-side directories package a download's files. They never become UI navigation locations.
  async function collectGroup(id, loadFolder, limits = {}) {
    const maxFolders = limits.maxFolders || 2048, maxFiles = limits.maxFiles || 50000;
    const pending = [{ id, prefix: "" }], seen = new Set(), files = new Map();
    while (pending.length) {
      const current = pending.pop();
      if (seen.has(String(current.id))) throw new Error("The service repeated a file group; its full contents could not be loaded.");
      if (seen.size >= maxFolders) throw new Error("This item's file list is too large to load completely.");
      seen.add(String(current.id));
      const result = await loadFolder(current.id);
      for (const file of result.files || []) {
        if (!files.has(String(file.id)) && files.size >= maxFiles) throw new Error("This item's file list is too large to load completely.");
        if (!files.has(String(file.id))) files.set(String(file.id), { ...file, relative_path: current.prefix + file.name });
      }
      for (const child of (result.folders || []).slice().reverse()) pending.push({ id: child.id, prefix: current.prefix + child.name + "/" });
    }
    const list = [...files.values()].sort((a,b) => a.relative_path.localeCompare(b.relative_path, undefined, { numeric: true }));
    const sizes = list.map(file => number(file.size));
    return { files: list, fileCount: list.length, containerIds: [...seen], totalSize: sizes.some(value => value === null) ? null : sizes.reduce((sum,value) => sum + value, 0) };
  }
  function compare(order) {
    const [field, direction] = String(order).split("-");
    return (a, b) => {
      let n;
      if (field === "title") n = a._title.localeCompare(b._title, undefined, { numeric: true, sensitivity: "base" });
      else {
        const key = field === "size" ? "_bytes" : "_added", x = a[key], y = b[key];
        if (x == null || y == null) {
          if (x == null && y != null) return 1;
          if (y == null && x != null) return -1;
          n = 0;
        } else n = x - y;
      }
      return (direction === "desc" ? -n : n) || a._key.localeCompare(b._key);
    };
  }
  const quick = {
    ps4: /(^|[^a-z0-9])(ps4|cusa\d{5})/i,
    ps5: /(^|[^a-z0-9])(ps5|ppsa\d{5})/i,
    fpkg: /fpkg|\.(pkg|ffpkg)([^a-z0-9]|$)/i,
    pkg: /\.pkg([^a-z0-9]|$)/i,
    ppsa: /(^|[^a-z0-9])ppsa\d{5}(?!\d)/i,
  };
  function matches(item, query, on) {
    const text = [item._title, item.name, item.filename, item.path, ...(item.files || []).map(f => f.relative_path || f.name || f.path)].filter(Boolean).join("\n");
    const platforms = ["ps4", "ps5"].filter(k => on.has(k));
    return (!query || text.toLowerCase().includes(query.trim().toLowerCase())) &&
      (!platforms.length || platforms.some(k => quick[k].test(text))) &&
      ["fpkg", "pkg", "ppsa"].every(k => !on.has(k) || quick[k].test(text));
  }
  function orderDownloads(jobs, installs) {
    const active = [], remaining = [], paused = [];
    for (const j of installs) {
      const item = { j, install: true };
      (["starting", "installing"].includes(j.install) ? active : remaining).push(item);
    }
    const otherInstalls = remaining.splice(0);
    for (const j of jobs) {
      const item = { j, install: false };
      if (["starting", "downloading", "unpacking", "moving"].includes(j.state)) active.push(item);
      else if (j.state === "paused") paused.push(item);
      else remaining.push(item);
    }
    return active.concat(remaining, otherInstalls, paused);
  }
  return { normalize, mergePremiumize, compare, matches, collectGroup, orderDownloads };
})();
if (typeof module !== "undefined") module.exports = Library;
