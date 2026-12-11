# Repository instructions

## Console debugging

Available services, when running on the console:

- TCP 2323: shsrv shell.
- TCP 2120: FTP server.
- TCP 3232: klogsrv kernel logs.
- TCP 9021: elfldr payload loader.
- TCP 8084: Payload Manager web interface and API.
- TCP 744: ps5debug-NG server.
- TCP 755: ps5debug-NG asynchronous debug events.
- UDP 1010: ps5debug-NG console discovery broadcast.

## Git identity

- Use `JohninNL` as the Git author and committer name.
- Use `johninnl@proton.me` as the Git author and committer email.
- Publish using the personal repository-owner GitHub account, currently `JohninNLD`. Verify the active account before pushing or releasing; the Git author and committer identity must remain `JohninNL <johninnl@proton.me>`.

## Release notes

- Keep `release-notes.txt` in sync with the release being built. The application embeds this file and displays it as What's new after an update.
- Put the release title on the first line, followed by a blank line and short, plain-language bullet points describing user-visible changes. The dialog supplies its own title and displays the remaining lines.
- Explain what changed and when it helps. Avoid internal implementation details, commit lists, unsupported claims and filler. Keep lines readable on the PS5 and on phones.
- Use the same file for the annotated release tag, for example `git tag -a vX.Y.Z -F release-notes.txt`, so the release and the app show the same notes.
- Regenerate the root `payloads.json` from the exact release ELF with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`; commit it and publish the same file as a release asset. Verify its checksum against the published ELF.
