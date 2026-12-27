<p align="center"><img src="art/bimba.png" alt="Bimba, a purple fruit in a cap" width="180"></p>
<h1 align="center">Bimba-Multiplayer</h1>
<p align="center"><b>Make music together in FL Studio, live.</b><br>
Everyone runs their own FL Studio; notes, plugins, mixer, playlist and samples stay in sync.</p>
<p align="center"><a href="https://2cey.github.io/bimba-mp/"><b>Website and demo</b></a></p>
<p align="center">
  <a href="https://github.com/2cey/bimba-mp/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/2cey/bimba-mp?label=download&color=b04dff&style=for-the-badge"></a>
  <img alt="Downloads" src="https://img.shields.io/github/downloads/2cey/bimba-mp/total?color=ff4fb8&style=for-the-badge">
  <img alt="FL Studio 2024, 2025 and 2026" src="https://img.shields.io/badge/FL%20Studio-2024%20%7C%202025%20%7C%202026-7a22e6?style=for-the-badge">
  <a href="https://github.com/2cey/bimba-mp/releases/latest"><img alt="VirusTotal scan in the release notes" src="https://img.shields.io/badge/VirusTotal-scan%20in%20release%20notes-2ea44f?style=for-the-badge&logo=virustotal&logoColor=white"></a>
  <img alt="Windows" src="https://img.shields.io/badge/Windows-10%20%7C%2011-2a1c46?style=for-the-badge">
</p>

<p align="center"><img src="docs/session.gif" alt="The session window: the dancing Bimba, tempo, who is here and what they changed" width="800"></p>

| Start screen | Settings |
|---|---|
| <img src="docs/start.png" alt="Start screen: host a session, add a friend, join a friend" width="520"> | <img src="docs/settings.png" alt="Settings: username, friends, Discord status, who may join" width="300"> |

## Get it

1. Download **Bimba-Multiplayer-Setup.exe** from [the latest release](https://github.com/2cey/bimba-mp/releases/latest) and run it.
   Windows warns about it, because it is not code signed: **More info > Run anyway**.
2. Pick a username.

Some antivirus programs may flag it: see [why, and how to check it yourself](#antivirus-warnings).

## Play together

- **Host:** click *Host a session*. Your invite is copied: send it to your friend.
- **First time joining:** copy their invite, click *Add <name> and join*. They are saved as your friend.
- **After that:** click *Join <name>* while they are hosting.
- The host gets a popup for each new person. *Settings* can let friends in without asking.
- **Host gone?** (not in a released version yet) If their FL closes or crashes, the first friend takes over and the others follow. When the host is
  back and hosts again, they join that friend. New, FL 2024 / 2025 only, not tried in a live FL yet.

No port forwarding and no server to run: the PCs connect directly, encrypted, or through n0's relays when they can't.

## What you get

- Live sync of notes, patterns, playlist, mixer, channels, plugin settings and samples
- A warning when your friend doesn't have a plugin you loaded
- Join mid-session, automatic backups, *Recover after a crash*
- Reactions, a "Session Wrapped" card, optional Discord status
- A version button, bottom right: **green** current, **yellow** update, **red** very old. Click to update.

## FL Studio versions

| FL Studio | Builds | Plays with |
|---|---|---|
| 2024 | 24.2.0 to 24.2.2 | 2025 (the 2024 person hosts) |
| 2025 | 25.1.0 to 25.2.5 | 2025 and 2024 (the older FL hosts) |
| 2026 | 26.1.0 to 26.2.3 | 2026, and joining a 2025 / 2024 host (experimental) |

Not every build has been tried live. Third-party plugins must be installed on both PCs.

**FL 2026 with FL 2025 / 2024 (experimental):** the person on the older FL hosts, and the FL 2026 person picks their
FL 2026 and joins with the invite. Notes, the playlist, patterns, channels, knobs and plugins sync. Effect slots 11
to 25, new arrangements and other FL 2026-only features stay on the FL 2026 side. Don't save over the host's project
from FL 2026 if the host needs to open it: an older FL can't.

## Antivirus warnings

A few smaller engines on VirusTotal flag some of these files. Their detection names (`ml`, `Heur`, `BehavesLike`,
`Generic`) point to guesses from how a file looks or behaves, not a match with known malware. Likely reasons:

- **It is not code signed**, and each release is a new file that few people have run.
- **It runs code inside FL Studio.** The launcher starts FL and loads the engine DLL into it (`CreateRemoteThread`
  and `LoadLibraryW`), a method malware uses too. FL's files on disk are not changed.
- **It watches FL's window messages** with a Windows hook.
- **It connects PCs over the internet** (`dumbpipe.exe`), and the version button downloads and replaces the app's files.

Check it yourself instead of taking our word:

- **Scans:** the release notes link to the VirusTotal result of every exe and dll. A release is published only if
  Microsoft Defender's engine there passes all of them, or Microsoft's analysts reviewed a flagged file and removed
  the detection (the notes name it; VirusTotal may still show the older result). Other engines may still flag some.
- **Your download:** `Get-FileHash Bimba-Multiplayer-Setup.exe` in PowerShell must give the SHA-256 in the release notes.
- **Source:** it is all here, the injection is in [flim.c](fl2025/client/launcher/flim.c), and you can
  [build it yourself](#build-it-yourself).

A scan is not a guarantee, and verdicts can change after a release.

**[Experimental builds](EXPERIMENTAL.md)** (not in a released version yet) are the exception: off by default,
published even when Defender flags them, and the guide explains the exclusion they need and what it costs you.

## Privacy

- The host sees a log of what joiners change (file names, not folders).
- At first start the app asks whether it may send crash logs to the developer. Account names, invites, passwords
  and IP addresses are removed first. Say no and nothing is sent.

## Build it yourself

Windows, MSVC Build Tools and Node.js. `client\build.bat` (FL 2026), `fl2025\client\build.bat` (FL 2024 and 2025),
then `py fl2025\package.py`. To sign your own updates, delete `fl2025/client/launcher/update_key.h` before building.
More: [client](client/README.md), [fl2025](fl2025/README.md), [releasing](RELEASING.md).

## Help make it better

Have an AI agent (Claude Code, Codex, ...)? Paste it this, in an empty folder:

```
Clone https://github.com/2cey/bimba-mp, read its AGENTS.md, then help make Bimba-Multiplayer better: pick a task from it, test what you change, and open a pull request.
```

More FL Studio versions, crash fixes and plugin testing help the most: see [AGENTS.md](AGENTS.md).

## Credits

Bimba-Multiplayer is a changed version of these, and would not exist without them:

- **[flim](https://github.com/fckwader/flim) by fckwader**, where it all comes from.
- **[Pulp](https://github.com/thatrandomalt/Pulp) by thatrandomalt**, the FL Studio 2026 engine (Apache-2.0).
- **[cashflowbeatz](https://github.com/cashflowbeatz)**, note merging (`client/common/flim_notes_crdt.h`).
- dumbpipe, Node.js, ws and MakeHuman: see [THIRD-PARTY](THIRD-PARTY.md).

See [NOTICE](NOTICE) for what is whose, and [LICENSE](LICENSE). flim itself has no license: its code remains
fckwader's.

*Not made by, affiliated with or endorsed by Image-Line. FL Studio is their trademark. It runs extra code inside FL
and can crash it: keep backups.*
