# Releasing

1. `client\build.bat`, then `fl2025\client\build.bat`. Commit.
2. `py -3.12 release.py` builds the public copy and stops if a key, the webhook or this account's name is in it.
3. Put a [VirusTotal](https://www.virustotal.com) API key (free account) in `fl2025/vt-api.key`, once.
4. `py -3.12 release.py --publish --reuse --scanned` uploads every exe and dll to VirusTotal. If Microsoft flags
   one, nothing is published. Otherwise it pushes the source to
   [2cey/bimba-mp](https://github.com/2cey/bimba-mp) and makes the latest release, which the version button in
   everyone's app sees at their next start.

**Antivirus flags.** A rebuilt program is a new file to antivirus and can be flagged even when its code is the same.
So both `build.bat` files keep an exe or dll while its sources and the script are unchanged (`keep.py`). Don't delete
the `out` folders without a reason, and don't change compiler settings without scanning the result (`vt_scan.py`).
If Microsoft flags a file, report it at <https://www.microsoft.com/en-us/wdsi/filesubmission> ("Software developer")
and publish that same build once it is cleared.

**Experimental channel** (the app's *Experimental builds* setting): `py -3.12 release.py --experimental --publish`.
It publishes flagged files too, to the pre-release tagged `experimental`, never as latest; the notes list what
Microsoft flagged. Publish a normal release first, so people have the setting. See [EXPERIMENTAL.md](EXPERIMENTAL.md).

**Pull requests** go to 2cey/bimba-mp, but each release replaces its source with this repository's. Bring a merged
one here first (`git apply` of its `.diff`); `release.py` stops if you haven't. Read the code before building it on
this PC: it runs next to `update-signing.key` and ships to everyone.

`update-signing.key` signs every release: back it up and never share it. Without it installed copies can't be
updated.

**Crash reports from the public build** need the relay deployed once: see `fl2025/report-relay/worker.mjs`.
Without `fl2025/report-url.txt` the public build sends nothing. Reports are kept 30 days; `py -3.12 fl2025\reports.py`
downloads the new ones to `Documents\bimba-logs\reports`.

**Code signing** (no Windows warnings): [SignPath Foundation](https://signpath.org/terms) signs open source for free,
but needs an OSI license on every part, which flim's code does not have yet.
