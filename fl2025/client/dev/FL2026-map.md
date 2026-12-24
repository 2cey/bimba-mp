# FL 2026 (26.2.3.5893) in the flim engine: address map

Groundwork only. **Nothing here is compiled in**, so FL 2026 cannot join a FL 2025 host yet.

Source: `FLEngine_x64.dll` from Image-Line's `flstudio_win64_26.2.3.5893.exe` (DigiCert signature
valid, SHA-256 `a7708437471850888b86bee3f6a4261640d6a477b61b62c6bd1e1b597976704a`). Addresses are Ghidra
VAs (image base 0x400000), for that build only. Two methods: `sigscan.py` from 25.2.3.5171, and the
FL 2026 signatures in the Pulp engine (`client/engine/fl_addrs.h`).

62 addresses: 54 agree in both, 7 come from one method, 1 to settle: PLREFRESH.
None of them has been run.

| name | address | found by |
|---|---|---|
| REC | 0x100fea0 | sigscan only |
| MUTE | 0x126e700 | both methods |
| MIXARR | 0x15f4568 | Pulp signature only |
| MIXCNT | 0x15f5f68 | both methods |
| MAINFORM | 0x15f5200 | both methods |
| SAVEPRESET | 0xf14d50 | both methods |
| LOADPRESET | 0xf14f40 | both methods |
| HASPLUGIN | 0x13293b0 | both methods |
| GETPLUGIN | 0x132af70 | both methods |
| INTFCLEAR | 0x41a9d0 | both methods |
| ADDCHAN | 0xfc9520 | both methods |
| DELCHAN | 0xfc9d50 | both methods |
| RESOLVER | 0xfcaa40 | both methods |
| CHANLIST | 0x15f5fd8 | both methods |
| MOVECHAN | 0x100bc50 | both methods |
| MOVEOBJ | 0x15f52f0 | both methods |
| MOVEARG | 0x15f7760 | both methods |
| CHANFILT | 0x15f4020 | both methods |
| PATARR | 0x15f6810 | both methods |
| NOTEARR | 0x12ca2f0 | both methods |
| NOTEDEL | 0x1029880 | both methods |
| NOTELOCK | 0x15f5dc8 | both methods |
| GRIDREFRESH | 0x12cf5c0 | both methods |
| FLPROJ | 0x15f8420 | both methods |
| MAINOBJ | 0x15f4e50 | both methods |
| SETPROJ | 0x11c60b0 | Pulp signature only |
| SAVEPROJ | 0x11cbd20 | both methods |
| BUSYBEGIN | 0x11bc680 | both methods |
| BUSYEND | 0x11bc6d0 | both methods |
| PROJNAME | 0x16cc9f0 | both methods |
| ARRS | 0x199e0a8 | both methods |
| ARRCUR | 0x15eaf1c | both methods |
| PLFORM | 0x15f72e8 | both methods |
| PLREFRESH | 0xd7ae70 or 0xd897c0 | **the two methods disagree** |
| HINT | 0x11e7290 | both methods |
| MIXNAME | 0x12b6e90 | both methods |
| MIXCOLOR | 0x12b9f70 | Pulp signature only |
| UIUPDATE | 0xb62360 | both methods |
| MIXOBJ | 0x15f6098 | both methods |
| SETROUTE | 0x129a760 | both methods |
| ROUTEUPD | 0x1299c90 | both methods |
| PATNAME | 0x12c9bd0 | both methods |
| PATCOLOR | 0x12ca0c0 | both methods |
| PATREFRESH | 0xde8ad0 | Pulp signature only |
| PLTRACK | 0x12df360 | both methods |
| MARKADD | 0x102cce0 | both methods |
| MARKTYPE | 0x101d720 | both methods |
| DYNSETLEN | 0x418180 | both methods |
| MARKREFRESH | 0xd951a0 | both methods |
| MARKSORT | 0x102c650 | both methods |
| PATLENUPD | 0x12ca3b0 | both methods |
| PATMARKS | 0x12c9770 | both methods |
| SONGLOCK | 0x15f7a28 | both methods |
| MODIFIED | 0x11c21c0 | both methods |
| TSNUM | 0x15f76d0 | both methods |
| TSDEN | 0x15f5a60 | both methods |
| TSSET | 0x1362c70 | sigscan only |
| TSCTLS | 0x1362de0 | sigscan only |
| MSGBOX | 0x8df4e0 | both methods |
| MSGBOX_CORE | 0x8df450 | both methods |
| PRFORM | 0x15f6240 | both methods |
| CURPAT | 0x15f7cd8 | both methods |

## Object layout that differs from FL 2025 (25.2.3.5171)

From sigscan's offset drift and the Pulp engine's FL 2026 layout. To check by hand before use.

| what | FL 2025 | FL 2026 |
|---|---|---|
| mixer track stride | 0x1474 | 0x1578 |
| mixer track fields | | +8 |
| effect slots per track | | 25 |
| mixer route array | | 0x39c |
| channel object fields | | +8 |
| form fields | | +0x18 |
| channel form | | 0x150 |
| playlist clip record | 0x50 | 0x58 |
| project load vmt slot | | 0x40 |
| pattern operation vmt slots | | 0xe8, 0xf8, 0x108, 0x110, 0x118, 0x120 |
| FORM_BUSY | 0x3344 | 0x34f4 |
| PLFORM_PATS | 0xd00 | 0xd34 |
| PL_MARKSEL | 0xd58 | 0xd8c |
| ED_TICKSPERPX | 0xaec | 0xb04 |
| ED_HSCROLL | 0xafc | 0xb14 |
| PR_GRID | 0xc40 | 0xc68 |
| PL_GRID | 0xcf8 | 0xd2c |
| GRID_VSCROLL | 0x3fc | 0x3fc |

## What it takes to ship it

1. A genuine FL Studio 2026 with a licence. A trial cannot open saved projects, so it cannot test
   joining, which is the whole feature (the older FL hosts, the newer one joins).
2. Settle the rows above, add a `k_flBuilds` row and the layout fields, and let a 2025 project load in 2026.
3. In the launcher, send a FL 2025 invite opened with FL 2026 to this engine instead of `fl26\`.
4. Run `dev/feature_test.py` with a FL 2025 host and a FL 2026 joiner.
