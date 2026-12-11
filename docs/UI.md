# Interface and provider libraries

Debrid Manager uses a dark-only Graphite + Amber interface. The provider names, a single search field and round Downloads/Settings buttons share one compact navigation rail. Quick filters appear below search. The destination shortcut shows space available for new downloads and opens Settings; the full storage picker lives there.

## One item model

TorBox torrents, web downloads and usenet share a library. Real-Debrid torrents and download history share another. Premiumize cloud objects use the same item summary and View files panel as TorBox, with overall size, file count, Download all and per-file actions. A provider-side container packages the files of an item; there is no Cloud button or folder-navigation view.

Premiumize group inventories are cached and loaded with at most two metadata requests in flight. Internal paths are flattened in the file list and retained by Download all. Totals include all included files. Missing sizes remain unavailable; failed, cyclic or oversized inventories cannot be presented as complete. Finished transfers are reconciled with cloud items using stable container/file IDs, including internal container IDs.

## Search and sorting

Search defaults to the selected provider; All providers is explicit. Premiumize searches the same groups and their included filenames. Loading or failed inventories remain visibly incomplete. Real-Debrid and TorBox have explicit pagination: search and sorting cover loaded entries until more pages are read. A short page cannot override an authoritative remaining total, and repeated or prematurely exhausted pages report incomplete coverage.

Title, size and date can be sorted in either direction. Unknown values stay last. PS4 + PS5 matches either platform; FPKG narrows results by release-name/file-extension heuristics.

## Downloads and cleanup

Local progress updates preserve focused controls. Full paths and network/installer diagnostics are in Details. Add link opens a focused dialog; rejected inputs stay editable with an inline error, and successful submissions close it. Dialogs trap focus in the topmost layer and restore their trigger. Overflowing names reveal on focus/hover, with full text available in Details and a reduced-motion fallback.

Automatic completed-entry removal is off by default. When enabled, future fully successful completions leave the list after 30 seconds; saved files remain. Existing completed entries are not swept. Waiting parts, password/space failures, failed or cancelled jobs, and unfinished nested extraction remain. Stream Install delivery inference is not authoritative installation confirmation, so those entries remain for manual review.

Completed history is memory-only and resets when the payload restarts. Saved files, account credentials and persistent preferences are separate from that list history.

## Verification boundary

The host integration and real archive gates, page/model probes, configured host/payload builds, and desktop/narrow browser acceptance cover the implementation. UI screenshots use synthetic host data. Refreshed embedded-webview/controller behavior and home-screen icon refresh have not been qualified on a physical PS5 for this release.
