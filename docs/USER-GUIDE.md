# Using Debrid Manager

[Home](../README.md) · [Getting started](GETTING-STARTED.md)

## Find a download

Choose **TorBox**, **Real-Debrid** or **Premiumize** along the top. Each service has one library: TorBox combines torrents, web and usenet; Real-Debrid combines torrents and download history; Premiumize shows cloud items and unresolved transfers as download items. A Premiumize item opens the same **View files** panel as a TorBox item, with file count, overall size, individual files and **Download all files**. Paths inside an item are preserved when downloaded; you do not browse a separate cloud folder tree.

Use the single search field to search the selected provider. Switch its scope to **All providers** when you want to search across connected services. Sort by **Title**, **Size** or **Date**, ascending or descending. The **PS4**, **PS5**, **FPKG**, **PKG** and **PPSA** buttons narrow the visible results. PS4 and PS5 together include either platform; the other selected buttons further narrow the set. PKG matches `.pkg` names and PPSA matches PS5 title IDs. These filters inspect names and included filenames, so they do not prove package type or compatibility.

Large libraries load in pages. Search and sorting cover items and included-file details loaded so far; use **Load more** where offered and watch for an incomplete-coverage message. Missing size or date remains unknown rather than being estimated.

![TorBox library with the PS5 quick filter selected](ui/live-torbox-ps5.png)

*Live payload view in a TV-sized browser. Item names are blurred; seven loaded entries match the PS5 filter.*

## Download and manage files

Open **View files**, then choose **Download** for one file or **Download all files** for a whole item. The latter preserves its internal paths under a folder named for the item. TorBox also offers **As one ZIP** where supported. **Downloads** opens the queue, where you can see live speed, progress and time remaining, and pause, resume, cancel, retry or remove an entry. Closing the page does not stop the payload's downloads.

![Live Downloads screen with progress and speed](ui/live-downloads.png)

*Active TorBox transfer on the owner's wired PS5, displaying 111.4 MB/s at capture time. File names are blurred; this is one observed transfer, not a speed guarantee.*

A direct `http(s)://` link can be added from **Downloads → Add link**. Supported hoster links can be passed through Real-Debrid or Premiumize. To add new torrents, magnets or provider transfers, use the provider's website first.

A `.pkg` file may offer **Stream Install** when shsrv is running. It streams into the PS5 installer without keeping the package as a separate download. Check the PS5 download list for final install status. You can instead download the `.pkg` file normally.

## Storage, archives and completed entries

Open **Settings → Downloads** to choose the default destination (`/data/debrid-downloads` initially), including supported `/data`, USB and extended-storage paths. The compact storage shortcut at the top opens this setting and shows space available for new downloads after reservations and safety headroom. Downloads already running keep their destination; a download blocked for space offers recovery options.

ZIP and RAR unpacking is on by default, including supported passwords, multipart RAR and up to three nested levels beyond the downloaded archive. Successfully unpacked archives are removed by default. Change these settings if you want to keep originals or disable automatic unpacking. Missing parts, password prompts and extraction failures remain visible for action.

**Automatically remove completed entries** is off by default. If enabled, future fully successful jobs leave the list after 30 seconds; files on disk stay. Manual **Clear completed** also affects the list, not saved files. Unfinished and failed entries remain for review.

## Updates and reconnection

Open **Settings → About → Check for updates**. If a newer version is offered, the update action asks Payload Manager to refresh the configured source, install the new payload and launch it. This requires an enabled compatible Payload Manager API and a copy installed from the Debrid Manager catalog. Finish active downloads and installs first. The page reloads when the newer server responds; if it does not, start the updated copy from Payload Manager.

On first opening a new stable version in a browser, **What's new** displays bundled release notes. Dismissal is remembered for that browser and version. Reopen the notes from **Settings → About**.

After a console reboot, load the payload again unless your loader autoloads it. The tile opens the page once the server is available. If the page reports the console offline after a network interruption, let it reconnect, or use the address in the startup notification after restarting the payload. Unfinished downloads can resume from partial files.

For service details, limitations and troubleshooting data, see the [technical reference](TECHNICAL.md).
