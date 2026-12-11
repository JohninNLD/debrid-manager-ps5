# Technical reference

For installation and everyday use, see [Getting started](GETTING-STARTED.md) and [Using Debrid Manager](USER-GUIDE.md). This reference preserves the service, transfer, build and API details from the previous README.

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
