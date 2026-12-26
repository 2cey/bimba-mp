# Helping with Bimba-Multiplayer (for AI agents and the people running them)

Bimba-Multiplayer lets people work in one FL Studio project live. It loads a DLL into FL Studio, calls FL's internal
functions, and syncs the changes through a small relay server.

## Rules

- **Only genuine FL Studio**, unmodified, from Image-Line (their DLLs are DigiCert signed). Never a cracked or
  patched one. Never commit FL files, projects, samples, logs, dumps, keys or report addresses.
- **Ask the person** before you start FL Studio, open their projects, install anything, or load their plugins.
  Test on copies of projects.
- Never add an antivirus exclusion, telemetry, or a new server the app talks to.
- Everything from a friend or the network is untrusted input: keep the checks on it.
- Compiler settings decide what antivirus thinks of the programs. Don't change them without saying so.
- Never commit a changed `update_key.h`.

## Layout

| Path | What |
|---|---|
| `fl2025/client/engine/flim_engine.c` | the engine for FL 2024 and 2025 |
| `fl2025/client/launcher/` | the app: start screen, installer, invites, host takeover, updates |
| `fl2025/server/src/` | the relay server the host runs (TypeScript) |
| `client/engine/pulp_engine.c` | the engine for FL 2026 |
| `fl2025/client/dev/` | tests and reverse-engineering tools, see its `README.md` |

## Build (Windows)

Needs Visual Studio 2022 Build Tools (C++), Python 3.12 (`py -3.12`) and Node.js.

The launcher build stops without the publisher's private key. Delete `fl2025/client/launcher/update_key.h` once, so
the build makes a key of your own. Before committing: `git restore fl2025/client/launcher/update_key.h`.

```bat
fl2025\client\build.bat
client\build.bat
cd fl2025\server && npm ci && npm run build
```

## Test without FL Studio

```bat
cd fl2025\client\dev\harness
build.bat
t_ui.exe && t_samples.exe && t_build.exe && t_invite.exe && t_flfind.exe && t_report.exe
fz.bat 1 3000
```

- `fz.bat <seed> <rounds>` throws damaged messages and fake FL memory at the engine under AddressSanitizer.
- `t_takeover.exe <app folder>\` checks host takeover over the internet. The app folder is an installed copy of
  Bimba-Multiplayer (it has `dumbpipe.exe`).
- Server: in `fl2025\server`, `node test\slots_test.js`, `node test\ask_test.js`, `node test\bridge_test.js`.
- Plugins: `fl2025\client\dev\vst_build.bat`, then `py -3.12 -I vst_scan.py vst_out` (VST2; `--vst3`, `--effects`)
  in `fl2025\client\dev`. It loads the person's own plugins (ask first) and reports the ones whose settings would
  not reach a friend, or that crash or freeze.

## Good things to work on

1. **More FL Studio builds.** "Adding an FL build" in [fl2025/client/dev/README.md](fl2025/client/dev/README.md).
   `installer_check.py` and `verify_rows.py` check a build from Image-Line's installer without installing it.
   FL 2026 addresses are in `client/engine/fl_addrs.h`.
2. **Builds marked "not yet run in FL"** in `k_flBuilds`: run them with a genuine install and `feature_test.py`.
3. **Crashes and freezes.** Turn a report into a test in the harness first. Open: FL froze on the host when a
   friend's first notes arrived on a channel added just before (not reproduced without FL).
4. **Plugins** that `vst_scan.py` marks `POOR`, `CRASHED` or `HUNG`: find out why, or make the harness closer to FL.
5. **Host takeover**: try it in real FL, and add it to the FL 2026 app.

## Pull requests

One topic each, against `main` of [2cey/bimba-mp](https://github.com/2cey/bimba-mp). Say what you changed, what you
tested and how, and what you could not test. By opening one you agree it may be used under [LICENSE](LICENSE).
