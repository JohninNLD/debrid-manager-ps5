# Product Marketing Context

**Document version:** v2
**Last updated:** 2026-12-11

## Product overview

**One-liner:** A TV-first debrid download manager for jailbroken PS5, with a consistent library across TorBox, Real-Debrid and Premiumize.
**What it does:** Runs as a background payload, serves a dark web interface on the console and local network, and downloads provider files to console storage. It can unpack supported archives, stream compatible packages to the PS5 installer, and update through Payload Manager.
**Product type and model:** Open source homebrew; provider accounts and plans are separate.

## Audience and use

**Primary user:** A jailbroken PS5 owner with a compatible loader and one or more supported debrid accounts, using the console from a TV or a phone/PC on the same network.
**Main job:** Find an existing provider item, choose its files, and download them directly to the PS5 without keeping a browser page open.
**Other jobs:** Connect an account without entering an API key on the TV; prepare ZIP/RAR files on the console; manage storage and updates from the interface.

## Competitive landscape and differentiation

**Direct upstream:** [TorBox for PS5](https://github.com/roieeedouek/torbox-ps5). The projects share the background, resumable transfer engine and Stream Install foundation. The [dated evidence ledger](../competitor-profiles/torbox-ps5.yaml) records the source-level differences and wording limits.

**Lead difference:** One merged, searchable, sortable library per provider and one consistent TV interface across all three. TorBox categories and Real-Debrid feeds are merged; Premiumize cloud groups behave as download items. Quick buttons for PS4, PS5, FPKG, PKG and PPSA support console-focused discovery.

**Supporting differences:** QR/short-code authorization, on-console ZIP/RAR preparation, in-app updating through a compatible Payload Manager, bundled What's new notes, centralized storage controls and custom visual identity.

**Confirmed choices:** Premiumize replaces AllDebrid; device authorization replaces in-app key paste; dark-only design replaces system light adaptation. These are choices to explain plainly, not universal superiority claims.

## Message and voice

**Core message:** Three sources. One destination. Find, download and manage files in one interface designed for the PS5 TV webview.
**Voice:** Direct, practical and specific. Say what a button does and what the user needs. Credit inherited work. Avoid “fastest,” “only,” “automatic startup,” universal rest-mode promises and claims that quick filters validate packages.

**Founder language and corrections:** The user emphasizes “unified across all providers,” “each provider has its different views merged,” “sort[able],” and PS5/PS4/FPKG one-button discovery. PKG and PPSA filters are implemented. The tile opens the page; it cannot instruct elfldr to load an absent payload.

## Proof and boundaries

**Observed proof:** The running v1.8.0 page at the user's PS5 LAN address showed merged TorBox and Premiumize libraries and shared controls on 2026-12-11. A real Downloads capture showed 111.4 MB/s during one active TorBox transfer on the owner's wired setup. A real TorBox capture showed seven loaded PS5 matches with the PS5 quick filter selected. Public documentation uses these captures with file names blurred; this is not a general speed guarantee.
**Boundaries:** Search covers loaded pages and inventories. Package filters match names and title IDs. Stream Install requires shsrv and a compatible package. In-app updating requires an enabled compatible Payload Manager API and a catalog-installed copy. Credentials are stored unencrypted on the console; the LAN page has no app password. Physical PS5 controller and icon acceptance of the latest interface has not been newly verified in this documentation task.

## Goals and learnings

**Immediate goal:** A clear GitHub README and two short end-user pages that explain installation, sign-in, discovery, downloads and updates.
**Learning:** Lead documentation screenshots with Downloads when an active transfer can show progress and live speed; use the provider library next to explain the main interface difference. This is a founder preference, not an A/B test.

## Changelog

- v2 (2026-12-11) — Replaced sample-image proof with anonymized live Downloads and PS5-filter captures; recorded the observed transfer speed.
- v1 (2026-12-11) — Created positioning context from the direct-fork comparison, current source and live v1.8.0 interface.
