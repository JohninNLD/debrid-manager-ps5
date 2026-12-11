# Getting started

[Home](../README.md) · [Using Debrid Manager](USER-GUIDE.md)

Debrid Manager runs as a PS5 payload and serves its interface in the console browser. The home-screen tile opens that page. Start the payload after a reboot before opening the tile, unless your loader is configured to start it for you.

## Before you start

Have a jailbroken PS5 with a compatible ELF loader, a network connection, and at least one TorBox, Real-Debrid or Premiumize account. Your phone can approve sign-in, but the interface also works from a PC on the same network. If another program uses port 8089, use the address shown in the startup notification; Debrid Manager may choose 8090–8098.

## Install with Payload Manager

This route enables updates from within Debrid Manager.

1. Open Payload Manager on the PS5 or at `http://<console-ip>:8084`.
2. Go to **Settings → Manage Sources → Add Source** and add `https://github.com/JohninNLD/debrid-manager-ps5/releases/latest/download/payloads.json`.
3. Open **Get Payloads** and install **Debrid Manager** from that source.
4. Start the installed payload. If desired, add that catalog-installed copy to Payload Manager's autoload list.
5. Open **Debrid Manager** under **Media**, or visit the address in the startup notification from a phone or PC.

For in-app updating, enable the Payload Manager API in its settings and use Payload Manager 0.6.5 or later. Keep the source configured. An ELF sent directly or imported locally is not associated with the source until you install and start the catalog copy.

## Install with a payload sender

Download `debrid-manager.elf` from the [latest release](https://github.com/JohninNLD/debrid-manager-ps5/releases/latest) and send it to the console using your ELF sender or elfldr. Open the address in the startup notification. The payload registers the home-screen entry; it does not make the tile a payload launcher.

You can update a directly loaded copy by sending a newer ELF. To use the in-app update button, install through Payload Manager as above.

If you are moving from TorBox for PS5 1.2.0 or earlier, stop its server first and remove its old tile if installed. Debrid Manager moves the old app data to `/data/debrid-manager` on first start, including queue and settings. Existing downloads stay in their original folder. Premiumize takes the place of AllDebrid, and the account sign-in flow changes to device codes.

## Connect a service

1. Pick TorBox, Real-Debrid or Premiumize at the top of the interface and choose **Sign in**.
2. Scan the QR code or open the displayed service URL on a phone or PC and enter the short code.
3. Approve access on the service site. The interface shows when that service is connected. Repeat for other accounts.

The code expires after a short time; request a new one if needed. Signing out of one service leaves the others connected. Credentials are stored on the console; see [Security notes](TECHNICAL.md#security-notes) for the local network boundary.

Next: [find and manage downloads](USER-GUIDE.md).
