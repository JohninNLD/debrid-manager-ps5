# Debrid Manager for PS5

**Three debrid services. One interface built for the TV.**

Debrid Manager downloads files from **TorBox, Real-Debrid and Premiumize** directly to a jailbroken PS5. Each service has one merged, searchable, sortable library. The same file view and download actions work across all three, so you can find a game, queue its files and return to what you were playing.

![Live Downloads screen showing an active transfer at 111.4 MB/s](docs/ui/live-downloads.png)

*Captured from the running PS5 payload in a TV-sized browser view. File names are blurred.*

## Why Debrid Manager

- **A consistent TV interface.** TorBox torrents, web downloads and usenet appear together; Real-Debrid torrents and download history appear together; Premiumize cloud items use the same download cards and file view. Sort each library by title, size or date. Search the selected service or choose **All providers**.
- **Console focused discovery.** PS4, PS5, FPKG, PKG and PPSA buttons filter by names, file extensions and title IDs. Combine them with search to narrow a large library. These are name filters, not package verification.
- **Account setup from the sofa.** Scan a QR code or enter a short device code on a phone to connect each service; there is no need to type an API key on the PS5.
- **Files ready on the console.** Download one file or all files in an item. Supported ZIP and RAR archives can unpack automatically, including multipart RAR and archives nested up to three further levels. Password protected archives ask for the password when needed.
- **Keep playing.** The downloader is a background payload. Downloads continue when you close the page or start a game, and unfinished files can resume after an interruption.
- **See transfer speed as it happens.** Downloads shows live speed, progress and time remaining. On the owner's wired PS5, the captured TorBox transfer displayed 111.4 MB/s; actual speed depends on the provider, server, network and storage.
- **Stay current.** With a compatible Payload Manager installation, update from the interface. A **What's new** panel explains changes when a new version opens.

The dark Graphite and Amber layout scales for the PS5 webview, has visible focus, and uses two columns where space allows. Downloads and Settings are always at the top; the storage shortcut shows space available for new work.

![Live TorBox library filtered to PS5 items](docs/ui/live-torbox-ps5.png)

*PS5 quick filter selected in the live TorBox library. The screen reports seven matching loaded entries and indicates that more pages may remain. Item names are blurred.*

## Start here

You need a jailbroken PS5 with a compatible ELF loader, network access, and an account with at least one supported debrid service. Provider subscriptions are separate. [Install and connect your accounts](docs/GETTING-STARTED.md), then read the short [user guide](docs/USER-GUIDE.md) for browsing, downloads, storage and updates.

**Quick path:** Install the payload from the [Debrid Manager source in Payload Manager](docs/GETTING-STARTED.md#install-with-payload-manager), start it, then open the Debrid Manager tile under Media. You can also use `http://<console-ip>:8089` from a phone or PC on the same network. The tile opens the page after the payload is running; it does not start a missing ELF.

A payload sender can load the [latest `debrid-manager.elf` release](https://github.com/JohninNLD/debrid-manager-ps5/releases/latest) directly. To use the in-app updater, install the catalog copy through Payload Manager and enable its API. The user guide explains the difference.

## What the app handles

The library shows files already available in your connected services. Add torrents, magnets or transfers and choose provider-side files on those services' websites. **Stream Install** can send a compatible `.pkg` to the PS5 installer while it downloads when shsrv is running; the PS5 download list reports the final installation result. The app can also save `.pkg` files normally.

Search and sorting cover loaded pages and item inventories; the interface shows when more is loading or results may be incomplete. Archive extraction and deleting successfully unpacked originals are on by default and can be changed in Settings. Automatic removal of completed queue entries is off by default and never deletes saved files.

## Origin and technical details

Debrid Manager is a fork of [TorBox for PS5](https://github.com/roieeedouek/torbox-ps5). It builds on that project's resumable background download engine and Stream Install work. The upstream project and [temp-latif07](https://github.com/temp-latif07) are credited for that foundation; the unified interface, device-code sign-in, archive preparation and Payload Manager update flow are additions in this fork.

The [technical reference](docs/TECHNICAL.md) covers service behavior, transfer measurements and limits, file locations, security notes, builds and APIs. The [interface notes](docs/UI.md) explain the library model and the validation boundary.
