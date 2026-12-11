# Debrid Manager for PS5

**Download from TorBox, Real-Debrid and Premiumize straight to a jailbroken PS5, and keep playing while it
downloads.**

Open one page on your phone, your PC or the PS5's own browser: `http://<console-ip>:8089`. Sign in by scanning a
QR code, pick a file, and go play something else: a 200 GB download carries on in the background.

![Signing in from the TV with a QR code](docs/tv-sign-in.png)

## Highlights

- **Downloads continue while you play.** The downloader is a payload that runs on its own, outside any app.
  Starting a game does not close it. Close the page, start a game, come back later.
- **Sign in from the TV with a QR code.** No API key is ever typed on the console. Press *Sign in with …*, scan
  the code on the TV with your phone (or enter the short code on the service's site), approve, done. The service
  hands the console its own key. It works the same from a phone or PC.
- **Survives rest mode.** Put the console in rest mode during a download. On waking up the page comes back by
  itself, and the download asks its service for a new link and continues where it stopped. Nothing that was
  downloaded is lost.
- **Three services, one app**: [TorBox](https://torbox.app), [Real-Debrid](https://real-debrid.com) and
  [Premiumize](https://premiumize.me), each signed in to on its own. Logging out of one keeps the others.
- **Fast**: up to 32 HTTP Range connections per file, 50 to 100 MB/s on the console. *Auto* picks the count and
  backs off when the server pushes back.
- **Resumable**: after a pause, an error, a dropped connection, a server restart or a console reboot, a download
  continues from its partial file. Nothing finished is fetched again.
- **Stream Install**: install a `.pkg` on the PS5 while it downloads, without saving the package.
- More: a download queue with pause, resume, cancel and retry; a folder browser for `/data` and USB drives;
  one file, a whole torrent or a ZIP; a link box; an event log; an update check.

## Screenshots

| | |
|---|---|
| ![Downloads](docs/ui/downloads.png) | ![Premiumize cloud](docs/ui/premiumize.png) |
| The download queue on the TV | The Premiumize cloud on the TV |
| ![Library](docs/ui/library.png) | ![Settings](docs/ui/settings.png) |
| Unified TorBox library | Downloads and storage settings |

The redesign screenshots use the host build and synthetic local provider data. They do not establish physical PS5 acceptance. The console serves the page at
`http://<console-ip>:8089`.

## How it runs

One file does everything. Send `debrid-manager.elf` to your ELF loader (elfldr, port 9021, or Payload Manager) and
it:

- runs the web server and downloader in the background, and
- puts a **Debrid Manager** app on the home screen. Opening it on the TV shows the interface (its deeplink is this
  server's own page). Nothing else to copy.

The server is deliberately **not** inside an app. The PS5 closes an app when a game starts, so a downloader living in
one would be cut off as soon as you started a game. A payload is not closed, which is what lets a download continue
while you play.

The app only opens the page: after a reboot, send the payload again (or let your payload autoloader do it) before
opening it.

**The port:** the page is on port 8089. If another program holds it, the server takes the next free one (8090,
8091, up to 8098). The notification at start-up shows the address to open.

### Playing, rest mode and stopping

- **Starting a game** does not affect the server or its downloads.
- **Rest mode**: the server keeps running, but the console closes its network socket for the page and takes the
  network away until it wakes. On waking up the server notices (the console's address comes back, or the process
  is resumed), opens its socket again, and the page answers a few seconds later at `http://<console-ip>:8089`.
  A download that was running had its connections ended by rest mode, so it asks its service for a **new**
  download link with a fresh signed-in request (the old link died with the old session) and continues the partial
  file. While the console has no network, the download waits.
- **Stopping**: press **Stop server** on the page, or reboot the console. Unfinished downloads are kept in the
  queue and continue the next time the server starts.
- **One copy at a time**: sending the payload again while the server runs replaces it. The running copy saves the
  state of its downloads and stops, and the new one continues them. In a process list such as Payload Manager's,
  the server shows as `DebridManager.elf`.

## Downloads, unpacking and disk space

- **Downloads** and **Settings** are round buttons at the right of the navigation rail. Choose the download folder in **Settings → Downloads**; the compact destination/available-space shortcut opens that setting.
- **Quick filters**: the **PS4**, **PS5**, **FPKG**, **PKG** and **PPSA** buttons narrow any list by release name, title ID
  (`CUSA…` / `PPSA…`) and file names.
- **Unpacking** (on by default): a downloaded zip or rar is unpacked, along with archives inside it (up to three
  levels further down), and the archives are removed once everything came out. Split RAR sets are unpacked when all
  their parts have arrived. Files inside nested archives end up beside the download. Nothing is overwritten.
- **Passwords**: a locked archive stays as it is and the page asks for the password. It is kept in memory only.
  RAR passwords of every kind work, as do both kinds of zip encryption (classic and AES).
- **Disk space**: a download that will not fit is refused when you queue it, or when it starts if its size was not
  known, and the page asks for another folder. A download that is half done moves there with what it has. An archive
  needs about twice its size free while it is unpacked.

## Install

### Install with Payload Manager (recommended for updates)

1. Open Payload Manager on the PS5 or visit `http://<console-ip>:8084` on the same network.
2. Open **Settings → Manage Sources → Add Source** and paste:

   `https://github.com/JohninNLD/debrid-manager-ps5/releases/latest/download/payloads.json`

3. Press **Add**, open **Get Payloads**, and install **Debrid Manager** from the Debrid Manager source.
4. Start the installed payload in Payload Manager. To start it automatically, add this catalog-installed copy to Payload Manager's autoload list.
5. Open **Debrid Manager** under **Media** on the PS5, or visit the address in the startup notification on a phone or PC.

The console needs internet access to download the source and payload. Enable the Payload Manager API in its settings for the in-app updater. The API requires Payload Manager 0.6.5 or later. Keep the source configured for future updates.

### Install with a payload sender

Alternatively, send `debrid-manager.elf` to the console with your payload sender, or:

```sh
cat debrid-manager.elf > /dev/tcp/<console-ip>/9021   # Linux or macOS with bash
```

A notification shows the address, and **Debrid Manager** appears on the home screen, under **Media** (the first time
takes a few seconds). Phones and PCs on the same
network can open the same address.

**Updating:** send the new `debrid-manager.elf`. It replaces the running server and the downloads continue. The page
tells you when a newer release is out (*Check for updates* at the bottom; the console asks GitHub for the latest
release of this repository at most every 6 hours, and nothing about you or your accounts is sent).

When a newer release is available, the update button asks the local payload manager to refresh the Debrid Manager source, install the new payload and start it. The payload manager API must be enabled and this copy must have been installed from that source. Active downloads and installs must finish first. After updating, the application shows the bundled release notes once per browser.

To make a locally uploaded or USB-imported copy updatable, follow the Payload Manager installation steps above and start the catalog-installed copy. The home-screen tile only opens the web interface; having the tile or a local payload does not associate it with a catalog. If you use autoload, select the catalog-installed copy there as well. Existing Debrid Manager settings and downloads are kept.

For a release, update `release-notes.txt` following `AGENTS.md`, build the payload, and regenerate the repository catalog with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`. Commit the updated catalog and publish that same `payloads.json` and `debrid-manager.elf` as release assets, using the notes file for the annotated tag. Verify the catalog checksum against the published ELF. Add `https://github.com/JohninNLD/debrid-manager-ps5/releases/latest/download/payloads.json` as a source in the payload manager.

**Coming from "TorBox for PS5" (versions up to 1.2.0):** the app is called Debrid Manager from 1.3.0. Stop the old
server first (*Stop server* on its page) and delete its home-screen tile if you installed one. On its first start the
new version moves `/data/torbox-ps5` to `/data/debrid-manager`, so the queue and settings carry over. New downloads
are saved to `/data/debrid-downloads` by default; files already in `/data/torbox-downloads` stay where they are.
Signing in with a device code replaces the old "paste your API key" login; AllDebrid was replaced by Premiumize.

## Use

### Sign in from the TV

1. Pick the service at the top of the page: *TorBox*, *Real-Debrid* or *Premiumize*. A dot marks the ones you are
   signed in to. `http://<console-ip>:8089/#realdebrid` or `#premiumize` opens one directly.
2. Press **Sign in with …**. The page shows a QR code and a short code.
3. Scan the QR code with your phone, or open the address shown (torbox.app, real-debrid.com/device,
   premiumize.me/device) on any device where you are logged in to that service, and enter the code.
4. Approve the request on the service's site. The page notices within a few seconds: you are signed in.

No keyboard is needed on the console. A code is good for 10 to 15 minutes. *Cancel* stops waiting; if a code
expires or is declined, the page says so and you can start again.

The key the service hands out is stored **unencrypted** on the console, in
`/data/debrid-manager/torbox-key.txt`, `realdebrid-token.txt` or `premiumize-token.txt`, and never sent back to the
browser. The code the console itself polls the service with never leaves the console. *Log out* deletes that
service's key only.

### Browse and download

- **TorBox** merges torrents, web downloads and usenet in one library.
- **Real-Debrid** merges torrents and earlier unrestricted download history.
- **Premiumize** shows individual cloud files, folders and unresolved transfers using the same entries. Each cloud object is a download item, like a TorBox item: **View files**, **Download all files**, a file count and an overall size. Internal paths are preserved without folder navigation. Totals are calculated from cached file metadata; completed transfers are reconciled by cloud/file IDs.

The header has one search field: **This provider** by default, optionally **All providers**. Premiumize search filters the same download groups and their included filenames. It shows loading/incomplete coverage while item file lists are still being read. Real-Debrid/TorBox searches and sorting cover loaded pages, with explicit **Load more** for unread records. Sort by title, size or date in either direction; unknown metadata stays last. PS4 + PS5 matches either platform. FPKG narrows results by filename heuristics, PKG matches `.pkg` filenames, and PPSA matches PS5 title IDs.

The library shows ready items. Library dates default to DD/MM/YY and can be changed to MM/DD/YY in Settings → Console.

The dark-only Graphite + Amber UI uses two columns when there is room and one on narrow windows. Long titles reveal on focus/hover, with their full text in Details. Console IP and actual bound port appear in the footer and **Settings → Console**.

*Show files* lists a torrent's, a transfer's or a folder's files. *Refresh* reloads.

1. **Settings → Downloads → Storage** chooses the download folder (default `/data/debrid-downloads`) or creates one under `/data/...`, `/mnt/usbN` or `/mnt/extN`. The small destination shortcut shows space **available for new downloads**, after reservations and safety headroom, rather than raw disk free space. Existing running downloads keep their destination; blocked downloads retain their recovery action.
2. *Download* one file, *Download all files* (into `<folder>/<item name>/...`), or *As one ZIP*.
3. *Downloads* shows the queue: progress, speed, time left and the connections in use, with *Pause*, *Resume*,
   *Cancel* and *Retry*. *Connections per file* (*Auto*, or 1 to 32) and *Files at a time*, on the *Settings* tab, apply to downloads that
   start from then on.
4. Close the page whenever you like. The downloads carry on.

The **Add link** dialog in *Downloads* downloads any direct `http(s)://` URL, or a hoster link through Real-Debrid ("unrestrict with
Real-Debrid") or Premiumize ("download through Premiumize").

### Completed entries

**Automatically remove completed entries**, in Settings → Downloads, is off by default. When enabled, future successful downloads leave the list after 30 seconds, even with the page closed; saved files remain. Existing completions stay until manually cleared. Archive parts remain through waiting, missing parts, password/space failures and unpacking; only a successful full set becomes eligible. Disabling the preference cancels pending automatic removal.

The active and queued count filters the list to work in progress. The need-attention count filters it to failed downloads and installs. Press the selected count again to show all entries. Search and quick filters still apply.

**Clear completed** removes successful entries only. Failed, paused, cancelled and incomplete tasks remain for review or manual removal. Stream Install delivery is inferred from transfer activity and is not authoritative proof of installation success, so these entries remain until manually removed; check the PS5 download list for final status.

## Services in detail

### TorBox

- Every download link is asked for when a download starts, and asked for again whenever the download has to retry,
  so a retry never depends on an old link.
- A TorBox download server that fails or stalls is replaced: the download asks TorBox for a fresh link and
  continues the partial file.

### Real-Debrid

- The sign-in is Real-Debrid's device code flow for open-source apps. The token it gives runs out after a few
  hours, so the console also keeps what renews it (in `realdebrid-refresh.txt`) and renews the token before it runs
  out or when Real-Debrid refuses it. When a renewal is refused for good, the error says to log in again.
- Real-Debrid gives one link per *selected* file of a torrent; the page pairs them, so *Download* next to a file
  fetches that file and *Download all files* keeps the torrent's folder structure. When the counts differ (the
  files were packed into an archive), the links are listed on their own.
- A download asks Real-Debrid to unrestrict its hoster link when it starts, and again on every retry: direct links
  expire, so none is kept on disk. Direct links are kept in memory only.
- The app stays under Real-Debrid's limit of 250 requests a minute and waits out HTTP 429. Errors are shown as text,
  for example "bad or expired API token", "permission denied (is the account premium?)", "unsupported hoster" or
  "traffic exhausted".
- Not included: adding torrents or magnets and selecting files. Do those on real-debrid.com.

### Premiumize

- The sign-in is Premiumize's device code flow. It uses this app's Premiumize OAuth client ID, a build setting (see
  *Build*); the client secret is not used. Premiumize documents no way to renew the token, so when it is refused the
  error says to sign in again.
- Each cloud object is one download item. *View files* uses the same file panel as TorBox, with the total size,
  individual downloads and *Download all files*. Internal paths are kept inside `<destination>/<item name>/...`;
  there is no cloud folder browser or Cloud button.
- *Transfers* lists your transfers with their state. A finished transfer that is one file can be downloaded (or
  installed, for a `.pkg`); one that made a folder has *Show files* and *Download all files*.
- A file's download link is asked for when its download starts, so links are never kept in the queue. A hoster
  link in the link box is resolved by Premiumize into the files it would download, and each is queued on its own.
- Errors are shown as text, for example "unsupported host", "host temporarily unavailable" or "Premiumize account
  limit reached".
- Not included: adding transfers. Do that on premiumize.me.

## Speed

Measured on the console (firmware 13.60) on the owner's network:

| Connections | TorBox | Real-Debrid |
|---|---|---|
| 8 | 51 MB/s | 85 MB/s |
| 16 | 71 MB/s (100 on another CDN server) | 84 MB/s |
| 24 | 58 MB/s | 83 MB/s |
| 32 | 68 MB/s | 78 MB/s (only about 24 connections allowed) |

**16 connections (or *Auto*, which ends up at 16) is the best setting.** Real-Debrid is already at its best with 8.
The server you get matters more than the setting. Premiumize was not measured.

- The console gives sockets a 64 KiB receive buffer by default, which held one connection at about 1.2 MB/s. The
  app asks for up to 2 MiB; the console grants 512 KiB.
- Writes go through their own thread in blocks of up to 2 MiB, so a slow disk never holds up the network.
- USB drives (usually exFAT) are written strictly in order, which exFAT needs to stay fast.
- If you get much less, check the console's own link first: open `http://<console-ip>:8089/api/speedtest?mb=200`
  on a wired PC.

## Stream Install: install a `.pkg` while it downloads

Next to every `.pkg` file there is a **Stream Install** button. The PS5's package installer reads the package
straight from the service, through this server, while it installs: no `.pkg` file is saved, so only the installed
game takes space.

- It needs **shsrv** (the shell server, port 2323) running on the console. Without it, the button says so.
- The installer reads the package in 18 MiB ranges, two at a time; the server reads ahead with up to 16 connections.
- Measured on firmware 13.60 from Real-Debrid: a 15.7 GB game installed in about 2.5 minutes (100 to 130 MB/s).
- A server restart in the middle of an install is survived: the installer continues with the same address.
- *Stop* on the page stops sending the package. The PS5's own download list has the final word.
- API: `POST /api/install` (kind `rd`, `pm`, `pmfile`, `url`, or a TorBox kind with `id=` and `file_id=`),
  `GET /api/streams`, `POST /api/stream/remove`.

## Files on the console

```
/data/debrid-manager/torbox-key.txt          TorBox API key (unencrypted, mode 600)
/data/debrid-manager/realdebrid-token.txt    Real-Debrid access token (unencrypted, mode 600)
/data/debrid-manager/realdebrid-refresh.txt  what renews that token (unencrypted, mode 600)
/data/debrid-manager/premiumize-token.txt    Premiumize access token (unencrypted, mode 600)
/data/debrid-manager/server.lock             which copy of the server runs (its process number)
/data/debrid-manager/queue.tsv               unfinished downloads: ids, folders and hoster links; never keys or direct links
/data/debrid-manager/settings.txt            connections, files at a time
/data/debrid-manager/streams.tsv             install streams; never direct links
/data/debrid-manager/log.txt                 event log (never contains a key, a token, a device code or download links)
<folder>/<name>.part(.state)             a download in progress and its segment table
```

## Security notes

- The page has no password: anyone on your network can use it while the server runs (but cannot read a key).
  Stop the server when you don't need it, and don't expose port 8089 to the internet.
- Changes need an `X-Debrid-Manager` request header, so a web page on another site cannot drive the server from your
  browser.
- The QR code of a sign-in only ever shows the service's own sign-in page, never an address that carries the
  console's secret device code.
- Folders are limited to `/data/...`, `/mnt/usbN/...` and `/mnt/extN/...`.

## Build

The PS5 toolchains are used in place, not copied into this repository. By default they are looked for in `../deps`:

- `deps/ps5-sdk-full`: payload SDK with libcurl 8 and OpenSSL 3 (for the server payload). Another PS5 payload SDK
  that has libcurl works too: set `PS5_PAYLOAD_SDK` to its folder.
- python3, clang/gcc with C++, and for the host build libcurl (`HOST_CURL`) and libarchive (`HOST_ARCHIVE`).
- **Premiumize's sign-in needs this app's Premiumize OAuth client ID**: `PREMIUMIZE_CLIENT_ID` in the environment,
  or else `PREMIUMIZE_CLIENT_ID` in the project `.env` (with `../PS5VR/.env` as a legacy fallback). Only the public client ID is parsed and compiled in; the file is never sourced. Never commit `.env`; any client
  secret in that file is ignored and is not included in the payload. Without it the build warns and Premiumize cannot be signed in to;
  TorBox and Real-Debrid are not affected.

```sh
./build.sh host      # build for the PC, for testing        -> build/host/debrid-manager
./build.sh payload   # PS5 server payload                   -> build/debrid-manager.elf
./build.sh package   # zip with payload and README          -> build/debrid-manager-<version>.zip
./build.sh all
tests/test_host.sh   # end-to-end test of the PC build against tests/mock_torbox.py
tests/test_unpack.sh # unpacking, on real zip and rar files
```

The host build and the tests also run on macOS (with Homebrew's bash). The web UI (`web/`) and the CA certificates
are compiled into the binary by `tools/embed.py`.

## Tests and code map

`tests/mock_torbox.py` imitates the TorBox, Real-Debrid and Premiumize APIs, the three device code sign-ins and
GitHub's latest-release call, and serves test files with Range support, broken connections, throttling and errors.
`tests/test_host.sh` runs the PC build against it: signing in to each service with a device code, Real-Debrid's
token renewal, Premiumize's cloud, transfers and hoster links, rest mode (the page's socket reopened, a running
download finishing, a download that waited to retry asking for a new link), a new copy replacing the running one,
lists and paging, the folder browser, single and multi-connection downloads, resume after pause and after a
restart, readable errors, partial files kept when a server misbehaves, in-order USB writes, the log (no secrets in
it), cancel and checksums.

The device code sign-ins and the rest mode handling were verified against that mock and on the PC build; the
home-screen app's files are checked there too, but its registration with the console is not. The
download speeds above were measured on a console.

```
src/main.c       start-up: one copy at a time, stopping an older server
src/httpd.c      small HTTP/1.1 server (a thread per connection); reopens its socket after rest mode; stop signals
src/api.c        JSON API: status, signin, logout, list, rd/*, pm/*, dirs, mkdir, download, jobs/*, settings,
                 sha256, speedtest, quit
src/signin.c     signing in with a device code: asking each service, polling, storing the key
src/net.c        providers, key storage, HTTPS client (libcurl), socket tuning
src/torbox.c     TorBox client and its part of the sign-in
src/realdebrid.c Real-Debrid client, its sign-in and the token renewal
src/premiumize.c Premiumize client and its part of the sign-in
src/dl.c         queue and downloads: curl_multi on one thread, connection control, link refresh, resume
src/stream.c     Stream Install
src/writer.c     disk writer thread
src/platform.c   PS5 payload / PC differences (paths, notifications, the console's address)
src/update.c     update check
web/             the page: plain HTML, CSS and JavaScript, no external resources; qrcodegen.js draws the QR code
src/tile.c       installs the home-screen app that opens the page
src/extract.c    unpacks downloaded archives (zip: the SDK's libarchive, or src/aeszip.c for AES; rar: src/rar.cpp with UnRAR)
third_party/unrar  UnRAR source from RARLAB, unmodified; its licence is third_party/unrar/license.txt
```

APIs used:
- TorBox: `GET /v1/api/user/auth/device/start`, `POST /v1/api/user/auth/device/token` (sign-in);
  `GET /user/me`, `GET /{torrents,webdl,usenet}/mylist`, `GET /{torrents,webdl,usenet}/requestdl`.
- Real-Debrid: `/oauth/v2/device/code`, `/oauth/v2/device/credentials`, `/oauth/v2/token` (sign-in and renewal);
  `/rest/1.0/user`, `/torrents`, `/torrents/info/{id}`, `/downloads`, `/unrestrict/link`.
- Premiumize: `POST /token` (sign-in); `/api/account/info`, `/api/folder/list`, `/api/item/details`,
  `/api/transfer/list`, `/api/transfer/directdl`.
- GitHub: the latest release of this repository (update check).

## Credits and license

RAR archives are read with [UnRAR](https://www.rarlab.com/rar_add.htm) by Alexander Roshal: UnRAR source code may be
used in any software to handle RAR archives without limitations free of charge, but cannot be used to develop RAR
(WinRAR) compatible archiver and to re-create RAR compression algorithm, which is proprietary. Some RAR test files in
`tests/fixtures` come from libarchive (BSD) and SharpCompress (MIT).

Debrid Manager is based on [torbox-ps5](https://github.com/roieeedouek/torbox-ps5). The download engine of its
version 1.1 (curl_multi, the disk writer thread, connection control, link refresh, USB in-order mode) was written
by [temp-latif07](https://github.com/temp-latif07) in a fork.

The QR code is drawn by the QR Code generator library of [Project Nayuki](https://www.nayuki.io/page/qr-code-generator-library)
(MIT license), in `web/qrcodegen.js`. The way the server survives rest mode and replaces a running copy follows
[PS5 Homebrew Starter](https://github.com/MiladRTX/ps5-homebrew-starter), whose patterns come from Breeze.
