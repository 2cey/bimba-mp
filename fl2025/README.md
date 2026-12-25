# Bimba-Multiplayer for FL Studio 2025

Based on [flim](https://github.com/fckwader/flim) by fckwader.

A changed copy of flim v.26.10.30. **flim itself has no license**: its code remains fckwader's.
Changed: every FL build from 25.1.0 to 25.2.5 and 24.2.0 to 24.2.2 (FL 2024 may host FL 2025 friends) added (mixed 2025 builds
allowed with the older one hosting; a newer 25.2 patch host's project is relabelled for the older member), name, colours, icon, splash, data folders, a start screen with one-click Host and Join,
toolbar buttons that fit at high display scaling. Protocol names on the wire are flim's.

Reports: crash logs, and the engine file of an FL build the app doesn't support, are sent only after a yes at the
first start. A public build posts them to your relay (`report-relay/`, its URL in `report-url.txt`). A private one
may post straight to a Discord webhook in `report-webhook.txt`, which ships inside that app: friends only. To put
an engine file back together: `node report.js join FLEngine_x64.dll <parts>`, then check its Image-Line signature.

Build (MSVC Build Tools, Node.js):

    client\build.bat
    cd server && npm install && npm run build && cd ..
    python package.py

Internet invites need `dumbpipe.exe` (from n0-computer/dumbpipe releases, use 0.40.4 or newer: 0.39.0 quits after one bad connection) next to
`package.py`. Cloudflare quick tunnels were tried first: their new host names stopped resolving in Dec 2026
(cloudflared issue 1835). The zip also
gets a copy of this PC's `node.exe`, so whoever has it can host.
Tests: `client\dev\harness` (offline) and `client\dev` (`restart_test.ps1`, then `feature_test.py`).

## Friends, permanent invite, recovery, session log

- The username is picked once (local lock: a name is tied to the PC it was saved from in each friend list;
  nothing online reserves it).
- A friend who loses the host keeps the project (`Documents\bimba\send-back`) and sends it back the next time they join that host. The host gets it as `Documents\bimba\from <name> <time>.flp`; nothing is replaced until they open it.
- The app stays open while FL runs, as a small studio dashboard: the dancing Bimba on the project's tempo, who's in and what they're on, a feed of changes, reactions (keys 1-4), **Save this moment** (everyone keeps a dated copy in `Documents\bimba\moments`) and the host's invite link. Closing it only minimizes. The dancer is rendered by `art/mascot/bimba3d.py`.
- Discord status (project, BPM, who you're with): the Discord application id is `DISCORD_APP_ID` in `client/engine/flim_discord.h`; empty turns it off. Discord's activity privacy setting hides it too.
- The invite is one link, `https://2cey.github.io/bimba-join/#<key>:<password>:<name>` (page: `join-page/`). Its button opens a `bimba:` link that the app registers for the current user; it always asks before joining. Older invites still work.
- **Join** and **Host** in FL's toolbar use the same invite links: the engine starts `bimba-multiplayer.exe --attach <FL pid>`, which sets up the connection and keeps the session window open while FL runs. The bar shows as much as fits the toolbar, down to small buttons and the status dot. flim's server dialogs and Rooms button are gone.
- Popups and dialogs, inside FL too, are Windows dialogs dressed by `client/common/bimba_skin.h`. The folder and file pickers are Windows' own.
- The invite is the same every time (dumbpipe key in `bimba-fl25.ini`; Settings > New invite replaces it).
- "Recover after a crash" opens a copy of the newest backup or FL autosave.
- `Documents\bimba\logs`: what happened in words; members' lines are relayed to the host's file.
- Both adding a channel at once: both channels are kept and the host resends the project.

## Auto-update

`package.py` writes `update.manifest` and signs it with `update-signing.key` (made by the first
`client\build.bat`, ignored by git). A host's server hands those files to joiners, who install them only
if the signature and every hash match (`client/launcher/update.h`). Updates travel host to joiner, so
hand out new builds by hosting them. Keep the key private and backed up: without it, installed copies
can't be updated. Test: `client\dev\harness\update_test.py`.
