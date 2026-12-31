// flim engine (native, injected into FL). v3: params + plugin state + channels.
//  - joins a named room on flim-server (first in = leader)
//  - DETECT: polls params through FL's ProcessRECEvent (f4e910, REC_GetValue)
//            and sends param.set ops keyed by REC event id. Watched: channel
//            vol/pan/on-off/route, channel plugin params, mixer vol/pan/stereo/mute,
//            mixer effect params; rescanned every few seconds for new channels/plugins
//  - PLUGINS: each channel / mixer FX slot is a "unit"; its full state (FL .fst via
//            FL's own preset saver) is sent on plugin add/replace, preset-sized param
//            bursts, or hash changes found by a slow sweep (e.g. Serum wavetables), and
//            applied with FL's preset loader. Channel add/delete are replayed too.
//  - JOIN: a member sends state.req; the leader answers with plug.full + state.full
//  - APPLY: inbound param.set is queued and executed on FL's main thread
//           (WH_GETMESSAGE hook) via ProcessRECEvent(REC_UpdateValue|REC_UpdateControl)
//  - LOCKS: a param is locked while we tweak it, released after a short idle;
//           params locked by a peer are snapped back if tweaked locally
//  - PATTERNS: insert / clone / delete / split are hooked (TFLProject vmt) and replayed as calls
//  - FOCUS: which FL window each person last used, shown next to the status
//  - NET: WinHTTP WebSocket (ws:// or wss://). Not connected at start: in FL's toolbar, Host
//         opens a session on a server (first free slot 01..08; Ctrl+click + owner key = slot 00)
//         with a password the host picks, Connect joins one by its link (https://server/NN) +
//         password (remembered in %APPDATA%\flim\flim.ini, see common/flim_config.h), with a
//         status text beside them.
// Config: user name from flim.ini (set by flim.exe). Env overrides for dev/tests:
//         FLIM_NAME, FLIM_AUTOCONNECT=<session link> (+ FLIM_PASSWORD) joins at startup;
//         with FLIM_HOST=1 it is a server address to host on instead (+ FLIM_OWNER_KEY = slot 00);
//         legacy FLIM_SERVER=host:port means FLIM_AUTOCONNECT=ws://host:port.
//         Tests only: FLIM_SAMPLE_NOLOCAL=1 (always download samples), FLIM_CURSOR_NOCOVER=1 (show
//         other people's arrows even where another window covers FL).
// Logs to %TEMP%\flim_engine.log.

#include <time.h>
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <share.h>
#include <shlobj.h>
#include "../common/flim_config.h"
#include "../common/flim_res.h"
#include "../common/bimba_skin.h"
#include "../common/flim_version.h"
#include "../common/flim_notes_crdt.h"
#include <bcrypt.h>
#include <commctrl.h>
#include <commdlg.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")

#define FL_MODULE    L"FLEngine_x64.dll"
#define IMG_BASE     0x400000      // Ghidra image base; runtime addr = module + (VA - IMG_BASE)

// ---------------- FL builds ----------------
// Everything flim uses inside FLEngine_x64.dll: function / global addresses (Ghidra VAs, image base
// IMG_BASE) and the object offsets that differ between builds. One row per supported FL build; the
// engine picks the row whose version matches the loaded FLEngine_x64.dll (no row = flim stays off).
// 25.2.3.5171 is the reference, found by hand. Other rows are mapped from it with dev/sigscan.py
// (function signatures, call sites, function order, globals by their references, offset drift) and
// then tested in FL.
typedef struct {
    const wchar_t *build;
    int msgbox;            // FL's message box: 1 = wrapper MSGBOX (text, flags, cb) -> MSGBOX_CORE (text, flags, 3, cb);
                           // 2 = no wrapper: MSGBOX is the core itself (text, flags, cb)
    uint64_t REC, MUTE, MIXARR, MIXCNT, MAINFORM, SAVEPRESET, LOADPRESET, HASPLUGIN, GETPLUGIN, INTFCLEAR, ADDCHAN, DELCHAN, RESOLVER, CHANLIST, MOVECHAN, MOVEOBJ, MOVEARG, CHANFILT, PATARR, NOTEARR, NOTEDEL, NOTELOCK, GRIDREFRESH, FLPROJ, MAINOBJ, SETPROJ, SAVEPROJ, BUSYBEGIN, BUSYEND, PROJNAME, ARRS, ARRCUR, PLFORM, PLREFRESH, HINT, MIXNAME, MIXCOLOR, UIUPDATE, MIXOBJ, SETROUTE, ROUTEUPD, PATNAME, PATCOLOR, PATREFRESH, PLTRACK, MARKADD, MARKTYPE, DYNSETLEN, MARKREFRESH, MARKSORT, PATLENUPD, PATMARKS, SONGLOCK, MODIFIED, TSNUM, TSDEN, TSSET, TSCTLS, MSGBOX, MSGBOX_CORE, PRFORM, CURPAT;
    uint32_t CH_SELECTED, CH_GRID, FORM_BUSY, PAT_STRIDE, PLFORM_PATS, PL_MARKSEL, ED_TICKSPERPX, ED_HSCROLL, PR_GRID, PL_GRID, GRID_VSCROLL, MIX_STRIDE, MIX_SLOTS_OFF;
    uint32_t FIXED_MIXER;  // FL 2024: its fixed track count (no MIXCNT global), and its own id numbering; 0 = 2025
    uint32_t PROJ_SHIFT;   // TFLProject vmt: how many bytes lower than 2025 its methods sit (FL 2024: 0x10)
    uint32_t PAT_SHIFT;    // and how much lower again its pattern operations sit (FL 2024.2.0: 0x10)
} FlBuild;

static const FlBuild k_flBuilds[] = {
    {   // FL Studio 2025 (25.2.3.5171): the reference
        .build = L"25.2.3.5171", .msgbox = 1,
        .REC           = 0xf4e910,
        .MUTE          = 0x1176be0,
        .MIXARR        = 0x1496718,
        .MIXCNT        = 0x14980b8,
        .MAINFORM      = 0x1497368,
        .SAVEPRESET    = 0xe71f20,
        .LOADPRESET    = 0xe72110,
        .HASPLUGIN     = 0x12204f0,
        .GETPLUGIN     = 0x1222030,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1ceb0,
        .DELCHAN       = 0xf1d6c0,
        .RESOLVER      = 0xf1e370,
        .CHANLIST      = 0x1498140,
        .MOVECHAN      = 0xf4a780,
        .MOVEOBJ       = 0x1497460,
        .MOVEARG       = 0x1499868,
        .CHANFILT      = 0x14961d0,
        .PATARR        = 0x1498920,
        .NOTEARR       = 0x11cb490,
        .NOTEDEL       = 0xf665d0,
        .NOTELOCK      = 0x1497f30,
        .GRIDREFRESH   = 0x11d04f0,
        .FLPROJ        = 0x149a508,
        .MAINOBJ       = 0x1496fb8,
        .SETPROJ       = 0x10cb1e0,
        .SAVEPROJ      = 0x10cdf80,
        .BUSYBEGIN     = 0x10c1e70,
        .BUSYEND       = 0x10c1ec0,
        .PROJNAME      = 0x156f2a0,
        .ARRS          = 0x18209d8,
        .ARRCUR        = 0x148d1dc,
        .PLFORM        = 0x14993e8,
        .PLREFRESH     = 0xd40250,
        .HINT          = 0x10e49f0,
        .MIXNAME       = 0x11b9ce0,
        .MIXCOLOR      = 0x11bcd60,
        .UIUPDATE      = 0xb69db0,
        .MIXOBJ        = 0x1498208,
        .SETROUTE      = 0x119e180,
        .ROUTEUPD      = 0x119d6d0,
        .PATNAME       = 0x11cad70,
        .PATCOLOR      = 0x11cb260,
        .PATREFRESH    = 0xd9a9e0,
        .PLTRACK       = 0x11dec90,
        .MARKADD       = 0xf69960,
        .MARKTYPE      = 0xf5bf38,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd4bc60,
        .MARKSORT      = 0xf692d0,
        .PATLENUPD     = 0x11cb550,
        .PATMARKS      = 0x11ca910,
        .SONGLOCK      = 0x1499b38,
        .MODIFIED      = 0x10c7570,
        .TSNUM         = 0x14997d0,
        .TSDEN         = 0x1497bd0,
        .TSSET         = 0x1255160,
        .TSCTLS        = 0x12552d0,
        .MSGBOX        = 0xa885e0,
        .MSGBOX_CORE   = 0xa88560,
        .PRFORM        = 0x1498380,
        .CURPAT        = 0x1499de0,
        .CH_SELECTED   = 0x35c,
        .CH_GRID       = 0x7bc,
        .FORM_BUSY     = 0x3344,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd00,
        .PL_MARKSEL    = 0xd58,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xcf8,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.2.0.5125): dev/sigscan.py from 5171, channel object 0x10 shorter; not yet run in FL
        .build = L"25.2.0.5125", .msgbox = 1,
        .REC           = 0xf4c170,
        .MUTE          = 0x116ffe0,
        .MIXARR        = 0x148da38,
        .MIXCNT        = 0x148f3c8,
        .MAINFORM      = 0x148e680,
        .SAVEPRESET    = 0xe70220,
        .LOADPRESET    = 0xe70410,
        .HASPLUGIN     = 0x1219120,
        .GETPLUGIN     = 0x121ac60,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1a940,
        .DELCHAN       = 0xf1b150,
        .RESOLVER      = 0xf1be50,
        .CHANLIST      = 0x148f458,
        .MOVECHAN      = 0xf47fe0,
        .MOVEOBJ       = 0x148e778,
        .MOVEARG       = 0x1490b78,
        .CHANFILT      = 0x148d4e8,
        .PATARR        = 0x148fc38,
        .NOTEARR       = 0x11c4160,
        .NOTEDEL       = 0xf617a0,
        .NOTELOCK      = 0x148f248,
        .GRIDREFRESH   = 0x11c91c0,
        .FLPROJ        = 0x1491820,
        .MAINOBJ       = 0x148e2d0,
        .SETPROJ       = 0x10c4690,
        .SAVEPROJ      = 0x10c7430,
        .BUSYBEGIN     = 0x10bb300,
        .BUSYEND       = 0x10bb350,
        .PROJNAME      = 0x15672a0,
        .ARRS          = 0x18189d8,
        .ARRCUR        = 0x14844f4,
        .PLFORM        = 0x1490700,
        .PLREFRESH     = 0xd3e800,
        .HINT          = 0x10ddc70,
        .MIXNAME       = 0x11b29b0,
        .MIXCOLOR      = 0x11b5a30,
        .UIUPDATE      = 0xb69d00,
        .MIXOBJ        = 0x148f520,
        .SETROUTE      = 0x1197400,
        .ROUTEUPD      = 0x1196950,
        .PATNAME       = 0x11c3a40,
        .PATCOLOR      = 0x11c3f30,
        .PATREFRESH    = 0xd991e0,
        .PLTRACK       = 0x11d7990,
        .MARKADD       = 0xf64ab0,
        .MARKTYPE      = 0xf59798,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd4a2c0,
        .MARKSORT      = 0xf64420,
        .PATLENUPD     = 0x11c4220,
        .PATMARKS      = 0x11c35e0,
        .SONGLOCK      = 0x1490e50,
        .MODIFIED      = 0x10c0a20,
        .TSNUM         = 0x1490ae8,
        .TSDEN         = 0x148eee8,
        .TSSET         = 0x124dd20,
        .TSCTLS        = 0x124de90,
        .MSGBOX        = 0xa888d0,
        .MSGBOX_CORE   = 0xa88850,
        .PRFORM        = 0x148f698,
        .CURPAT        = 0x14910f8,
        .CH_SELECTED   = 0x34c,
        .CH_GRID       = 0x7ac,
        .FORM_BUSY     = 0x333c,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd00,
        .PL_MARKSEL    = 0xd58,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xcf8,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.2.1.5145): dev/sigscan.py from 5171, channel object 0x10 shorter; not yet run in FL
        .build = L"25.2.1.5145", .msgbox = 1,
        .REC           = 0xf4c720,
        .MUTE          = 0x11746d0,
        .MIXARR        = 0x1493b48,
        .MIXCNT        = 0x14954d8,
        .MAINFORM      = 0x1494790,
        .SAVEPRESET    = 0xe70720,
        .LOADPRESET    = 0xe70910,
        .HASPLUGIN     = 0x121d990,
        .GETPLUGIN     = 0x121f4d0,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1af30,
        .DELCHAN       = 0xf1b740,
        .RESOLVER      = 0xf1c440,
        .CHANLIST      = 0x1495568,
        .MOVECHAN      = 0xf48590,
        .MOVEOBJ       = 0x1494888,
        .MOVEARG       = 0x1496c88,
        .CHANFILT      = 0x14935f8,
        .PATARR        = 0x1495d48,
        .NOTEARR       = 0x11c88d0,
        .NOTEDEL       = 0xf643e0,
        .NOTELOCK      = 0x1495358,
        .GRIDREFRESH   = 0x11cd930,
        .FLPROJ        = 0x1497930,
        .MAINOBJ       = 0x14943e0,
        .SETPROJ       = 0x10c8bc0,
        .SAVEPROJ      = 0x10cb960,
        .BUSYBEGIN     = 0x10bf850,
        .BUSYEND       = 0x10bf8a0,
        .PROJNAME      = 0x156d2a0,
        .ARRS          = 0x181e9d8,
        .ARRCUR        = 0x148a604,
        .PLFORM        = 0x1496810,
        .PLREFRESH     = 0xd3ec80,
        .HINT          = 0x10e22a0,
        .MIXNAME       = 0x11b7120,
        .MIXCOLOR      = 0x11ba1a0,
        .UIUPDATE      = 0xb69810,
        .MIXOBJ        = 0x1495630,
        .SETROUTE      = 0x119baf0,
        .ROUTEUPD      = 0x119b040,
        .PATNAME       = 0x11c81b0,
        .PATCOLOR      = 0x11c86a0,
        .PATREFRESH    = 0xd996d0,
        .PLTRACK       = 0x11dc100,
        .MARKADD       = 0xf67770,
        .MARKTYPE      = 0xf59d48,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd4a740,
        .MARKSORT      = 0xf670e0,
        .PATLENUPD     = 0x11c8990,
        .PATMARKS      = 0x11c7d50,
        .SONGLOCK      = 0x1496f60,
        .MODIFIED      = 0x10c4f50,
        .TSNUM         = 0x1496bf8,
        .TSDEN         = 0x1494ff8,
        .TSSET         = 0x12525e0,
        .TSCTLS        = 0x1252750,
        .MSGBOX        = 0xa884a0,
        .MSGBOX_CORE   = 0xa88420,
        .PRFORM        = 0x14957a8,
        .CURPAT        = 0x1497208,
        .CH_SELECTED   = 0x34c,
        .CH_GRID       = 0x7ac,
        .FORM_BUSY     = 0x3344,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd00,
        .PL_MARKSEL    = 0xd58,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xcf8,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.2.2.5154): dev/sigscan.py from 5171, offsets as 5171; not yet run in FL
        .build = L"25.2.2.5154", .msgbox = 1,
        .REC           = 0xf4deb0,
        .MUTE          = 0x1175e30,
        .MIXARR        = 0x1495588,
        .MIXCNT        = 0x1496f18,
        .MAINFORM      = 0x14961d0,
        .SAVEPRESET    = 0xe71920,
        .LOADPRESET    = 0xe71b10,
        .HASPLUGIN     = 0x121f7d0,
        .GETPLUGIN     = 0x1221310,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1c6c0,
        .DELCHAN       = 0xf1ced0,
        .RESOLVER      = 0xf1dbd0,
        .CHANLIST      = 0x1496fa8,
        .MOVECHAN      = 0xf49d20,
        .MOVEOBJ       = 0x14962c8,
        .MOVEARG       = 0x14986c8,
        .CHANFILT      = 0x1495038,
        .PATARR        = 0x1497788,
        .NOTEARR       = 0x11ca710,
        .NOTEDEL       = 0xf65b70,
        .NOTELOCK      = 0x1496d98,
        .GRIDREFRESH   = 0x11cf770,
        .FLPROJ        = 0x1499370,
        .MAINOBJ       = 0x1495e20,
        .SETPROJ       = 0x10ca470,
        .SAVEPROJ      = 0x10cd210,
        .BUSYBEGIN     = 0x10c1100,
        .BUSYEND       = 0x10c1150,
        .PROJNAME      = 0x156e2a0,
        .ARRS          = 0x181f9d8,
        .ARRCUR        = 0x148c044,
        .PLFORM        = 0x1498250,
        .PLREFRESH     = 0xd3fbe0,
        .HINT          = 0x10e3c30,
        .MIXNAME       = 0x11b8f60,
        .MIXCOLOR      = 0x11bbfe0,
        .UIUPDATE      = 0xb69850,
        .MIXOBJ        = 0x1497070,
        .SETROUTE      = 0x119d3e0,
        .ROUTEUPD      = 0x119c930,
        .PATNAME       = 0x11c9ff0,
        .PATCOLOR      = 0x11ca4e0,
        .PATREFRESH    = 0xd9a650,
        .PLTRACK       = 0x11ddf40,
        .MARKADD       = 0xf68f00,
        .MARKTYPE      = 0xf5b4d8,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd4b6a0,
        .MARKSORT      = 0xf68870,
        .PATLENUPD     = 0x11ca7d0,
        .PATMARKS      = 0x11c9b90,
        .SONGLOCK      = 0x14989a0,
        .MODIFIED      = 0x10c6800,
        .TSNUM         = 0x1498638,
        .TSDEN         = 0x1496a38,
        .TSSET         = 0x1254420,
        .TSCTLS        = 0x1254590,
        .MSGBOX        = 0xa883f0,
        .MSGBOX_CORE   = 0xa88370,
        .PRFORM        = 0x14971e8,
        .CURPAT        = 0x1498c48,
        .CH_SELECTED   = 0x35c,
        .CH_GRID       = 0x7bc,
        .FORM_BUSY     = 0x3344,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd00,
        .PL_MARKSEL    = 0xd58,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xcf8,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.6.4997): dev/sigscan.py from 5171, checked by hand where noted
        .build = L"25.1.6.4997", .msgbox = 2,
        .REC           = 0xf53b50,
        .MUTE          = 0x117e3c0,
        .MIXARR        = 0x149b8c0,
        .MIXCNT        = 0x149d258,
        .MAINFORM      = 0x149c510,
        .SAVEPRESET    = 0xe723a0,
        .LOADPRESET    = 0xe72590,
        .HASPLUGIN     = 0x122aef0,
        .GETPLUGIN     = 0x122ca30,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1fd70,
        .DELCHAN       = 0xf20580,
        .RESOLVER      = 0xf21270,
        .CHANLIST      = 0x149d2e0,
        .MOVECHAN      = 0xf4fa00,
        .MOVEOBJ       = 0x149c610,
        .MOVEARG       = 0x149e9f0,
        .CHANFILT      = 0x149b368,
        .PATARR        = 0x149dab8,
        .NOTEARR       = 0x11d66a0,
        .NOTEDEL       = 0xf690d0,
        .NOTELOCK      = 0x149d0d0,
        .GRIDREFRESH   = 0x11db2a0,
        .FLPROJ        = 0x149f690,
        .MAINOBJ       = 0x149c158,
        .SETPROJ       = 0x10c88f0,
        .SAVEPROJ      = 0x10d00e0,
        .BUSYBEGIN     = 0x10bf5f0,
        .BUSYEND       = 0x10bf640,
        .PROJNAME      = 0x1574240,
        .ARRS          = 0x181ec10,
        .ARRCUR        = 0x14924e4,
        .PLFORM        = 0x149e580,
        .PLREFRESH     = 0xddca90,
        .HINT          = 0x10ec200,
        .MIXNAME       = 0x11c5090,
        .MIXCOLOR      = 0x11c80d0,
        .UIUPDATE      = 0xbe9880,
        .MIXOBJ        = 0x149d3a8,
        .SETROUTE      = 0x11aa090,
        .ROUTEUPD      = 0x11a95e0,
        .PATNAME       = 0x11d5fa0,
        .PATCOLOR      = 0x11d6490,
        .PATREFRESH    = 0xe3bd20,
        .PLTRACK       = 0x11e98e0,
        .MARKADD       = 0xf6c3e0,
        .MARKTYPE      = 0xf610c8,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xde84b0,
        .MARKSORT      = 0xf6bd50,
        .PATLENUPD     = 0x11d6750,
        .PATMARKS      = 0x11d5b50,
        .SONGLOCK      = 0x149ecd0,
        .MODIFIED      = 0x10c4c80,
        .TSNUM         = 0x149e960,
        .TSDEN         = 0x149cd70,
        .TSSET         = 0x1260b70,
        .TSCTLS        = 0x1260ce0,
        .MSGBOX        = 0xa88000,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x149d520,
        .CURPAT        = 0x149ef68,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.0.4868): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.0.4868", .msgbox = 2,
        .REC           = 0xf528c0,
        .MUTE          = 0x1187970,
        .MIXARR        = 0x14a1b20,
        .MIXCNT        = 0x14a34a8,
        .MAINFORM      = 0x14a2768,
        .SAVEPRESET    = 0xe708a0,
        .LOADPRESET    = 0xe70a90,
        .HASPLUGIN     = 0x1234380,
        .GETPLUGIN     = 0x1235ec0,
        .INTFCLEAR     = 0x41a7d0,
        .ADDCHAN       = 0xf1e980,
        .DELCHAN       = 0xf1f190,
        .RESOLVER      = 0xf1fe70,
        .CHANLIST      = 0x14a3530,
        .MOVECHAN      = 0xf4e7b0,
        .MOVEOBJ       = 0x14a2868,
        .MOVEARG       = 0x14a4c38,
        .CHANFILT      = 0x14a15d0,
        .PATARR        = 0x14a3d08,
        .NOTEARR       = 0x11dfc10,
        .NOTEDEL       = 0xf67e40,
        .NOTELOCK      = 0x14a3320,
        .GRIDREFRESH   = 0x11e3ee0,
        .FLPROJ        = 0x14a58d0,
        .MAINOBJ       = 0x14a23b0,
        .SETPROJ       = 0x10d0e10,
        .SAVEPROJ      = 0x10d8f60,
        .BUSYBEGIN     = 0x10c7b20,
        .BUSYEND       = 0x10c7b70,
        .PROJNAME      = 0x157b220,
        .ARRS          = 0x1822d10,
        .ARRCUR        = 0x1498710,
        .PLFORM        = 0x14a47c8,
        .PLREFRESH     = 0xdda8f0,
        .HINT          = 0x10f5c30,
        .MIXNAME       = 0x11ce6e0,
        .MIXCOLOR      = 0x11d1720,
        .UIUPDATE      = 0xbe7da0,
        .MIXOBJ        = 0x14a35f8,
        .SETROUTE      = 0x11b3c60,
        .ROUTEUPD      = 0x11b31b0,
        .PATNAME       = 0x11df510,
        .PATCOLOR      = 0x11dfa00,
        .PATREFRESH    = 0xe39d70,
        .PLTRACK       = 0x11f2ef0,
        .MARKADD       = 0xf6af40,
        .MARKTYPE      = 0xf5fe38,
        .DYNSETLEN     = 0x418020,
        .MARKREFRESH   = 0xde6270,
        .MARKSORT      = 0xf6a9c0,
        .PATLENUPD     = 0x11dfcc0,
        .PATMARKS      = 0x11df0c0,
        .SONGLOCK      = 0x14a4f10,
        .MODIFIED      = 0x10cd1c0,
        .TSNUM         = 0x14a4ba8,
        .TSDEN         = 0x14a2fc0,
        .TSSET         = 0x126a980,
        .TSCTLS        = 0x126aaf0,
        .MSGBOX        = 0xa866b0,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14a3770,
        .CURPAT        = 0x14a51a8,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xce8,
        .PL_MARKSEL    = 0xd40,
        .ED_TICKSPERPX = 0xad4,
        .ED_HSCROLL    = 0xae4,
        .PR_GRID       = 0xc28,
        .PL_GRID       = 0xce0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.1.4879): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.1.4879", .msgbox = 2,
        .REC           = 0xf542c0,
        .MUTE          = 0x1189750,
        .MIXARR        = 0x14a41d0,
        .MIXCNT        = 0x14a5b60,
        .MAINFORM      = 0x14a4e20,
        .SAVEPRESET    = 0xe71ad0,
        .LOADPRESET    = 0xe71cc0,
        .HASPLUGIN     = 0x1236640,
        .GETPLUGIN     = 0x1238180,
        .INTFCLEAR     = 0x41a7d0,
        .ADDCHAN       = 0xf1fcb0,
        .DELCHAN       = 0xf204c0,
        .RESOLVER      = 0xf211a0,
        .CHANLIST      = 0x14a5be8,
        .MOVECHAN      = 0xf50170,
        .MOVEOBJ       = 0x14a4f20,
        .MOVEARG       = 0x14a72f0,
        .CHANFILT      = 0x14a3c78,
        .PATARR        = 0x14a63c0,
        .NOTEARR       = 0x11e1af0,
        .NOTEDEL       = 0xf69840,
        .NOTELOCK      = 0x14a59d8,
        .GRIDREFRESH   = 0x11e5e60,
        .FLPROJ        = 0x14a7f88,
        .MAINOBJ       = 0x14a4a68,
        .SETPROJ       = 0x10d2ab0,
        .SAVEPROJ      = 0x10dac00,
        .BUSYBEGIN     = 0x10c97c0,
        .BUSYEND       = 0x10c9810,
        .PROJNAME      = 0x157d220,
        .ARRS          = 0x1826c50,
        .ARRCUR        = 0x149adb8,
        .PLFORM        = 0x14a6e80,
        .PLREFRESH     = 0xddb980,
        .HINT          = 0x10f7960,
        .MIXNAME       = 0x11d04e0,
        .MIXCOLOR      = 0x11d3520,
        .UIUPDATE      = 0xbe86e0,
        .MIXOBJ        = 0x14a5cb0,
        .SETROUTE      = 0x11b5a60,
        .ROUTEUPD      = 0x11b4fb0,
        .PATNAME       = 0x11e13d0,
        .PATCOLOR      = 0x11e18c0,
        .PATREFRESH    = 0xe3ae90,
        .PLTRACK       = 0x11f5000,
        .MARKADD       = 0xf6c940,
        .MARKTYPE      = 0xf61838,
        .DYNSETLEN     = 0x418020,
        .MARKREFRESH   = 0xde7320,
        .MARKSORT      = 0xf6c3c0,
        .PATLENUPD     = 0x11e1bb0,
        .PATMARKS      = 0x11e0f70,
        .SONGLOCK      = 0x14a75c8,
        .MODIFIED      = 0x10cee60,
        .TSNUM         = 0x14a7260,
        .TSDEN         = 0x14a5678,
        .TSSET         = 0x126cc40,
        .TSCTLS        = 0x126cdb0,
        .MSGBOX        = 0xa86e30,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14a5e28,
        .CURPAT        = 0x14a7860,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.2.4896): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.2.4896", .msgbox = 2,
        .REC           = 0xf54a60,
        .MUTE          = 0x118a010,
        .MIXARR        = 0x14a57a8,
        .MIXCNT        = 0x14a7138,
        .MAINFORM      = 0x14a63f8,
        .SAVEPRESET    = 0xe72240,
        .LOADPRESET    = 0xe72430,
        .HASPLUGIN     = 0x1236ed0,
        .GETPLUGIN     = 0x1238a10,
        .INTFCLEAR     = 0x41a7d0,
        .ADDCHAN       = 0xf20430,
        .DELCHAN       = 0xf20c40,
        .RESOLVER      = 0xf21930,
        .CHANLIST      = 0x14a71c0,
        .MOVECHAN      = 0xf50900,
        .MOVEOBJ       = 0x14a64f8,
        .MOVEARG       = 0x14a88c8,
        .CHANFILT      = 0x14a5250,
        .PATARR        = 0x14a7998,
        .NOTEARR       = 0x11e24b0,
        .NOTEDEL       = 0xf69fe0,
        .NOTELOCK      = 0x14a6fb0,
        .GRIDREFRESH   = 0x11e70e0,
        .FLPROJ        = 0x14a9560,
        .MAINOBJ       = 0x14a6040,
        .SETPROJ       = 0x10d3370,
        .SAVEPROJ      = 0x10db4c0,
        .BUSYBEGIN     = 0x10ca080,
        .BUSYEND       = 0x10ca0d0,
        .PROJNAME      = 0x157e220,
        .ARRS          = 0x1827c50,
        .ARRCUR        = 0x149c390,
        .PLFORM        = 0x14a8458,
        .PLREFRESH     = 0xddbc60,
        .HINT          = 0x10f8220,
        .MIXNAME       = 0x11d0e80,
        .MIXCOLOR      = 0x11d3ec0,
        .UIUPDATE      = 0xbe8ad0,
        .MIXOBJ        = 0x14a7288,
        .SETROUTE      = 0x11b6200,
        .ROUTEUPD      = 0x11b5750,
        .PATNAME       = 0x11e1d90,
        .PATCOLOR      = 0x11e2280,
        .PATREFRESH    = 0xe3b220,
        .PLTRACK       = 0x11f5890,
        .MARKADD       = 0xf6d1e0,
        .MARKTYPE      = 0xf61fd8,
        .DYNSETLEN     = 0x418020,
        .MARKREFRESH   = 0xde7600,
        .MARKSORT      = 0xf6cc60,
        .PATLENUPD     = 0x11e2570,
        .PATMARKS      = 0x11e1930,
        .SONGLOCK      = 0x14a8ba0,
        .MODIFIED      = 0x10cf720,
        .TSNUM         = 0x14a8838,
        .TSDEN         = 0x14a6c50,
        .TSSET         = 0x126d4d0,
        .TSCTLS        = 0x126d640,
        .MSGBOX        = 0xa87250,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14a7400,
        .CURPAT        = 0x14a8e38,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.3.4922): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.3.4922", .msgbox = 2,
        .REC           = 0xf55c40,
        .MUTE          = 0x118ba50,
        .MIXARR        = 0x14a8608,
        .MIXCNT        = 0x14a9f98,
        .MAINFORM      = 0x14a9258,
        .SAVEPRESET    = 0xe732f0,
        .LOADPRESET    = 0xe734e0,
        .HASPLUGIN     = 0x12389f0,
        .GETPLUGIN     = 0x123a530,
        .INTFCLEAR     = 0x41a7d0,
        .ADDCHAN       = 0xf214d0,
        .DELCHAN       = 0xf21ce0,
        .RESOLVER      = 0xf229d0,
        .CHANLIST      = 0x14aa020,
        .MOVECHAN      = 0xf51ae0,
        .MOVEOBJ       = 0x14a9358,
        .MOVEARG       = 0x14ab728,
        .CHANFILT      = 0x14a80b0,
        .PATARR        = 0x14aa7f8,
        .NOTEARR       = 0x11e3fc0,
        .NOTEDEL       = 0xf6b1c0,
        .NOTELOCK      = 0x14a9e10,
        .GRIDREFRESH   = 0x11e8bf0,
        .FLPROJ        = 0x14ac3c0,
        .MAINOBJ       = 0x14a8ea0,
        .SETPROJ       = 0x10d4930,
        .SAVEPROJ      = 0x10dca80,
        .BUSYBEGIN     = 0x10cb630,
        .BUSYEND       = 0x10cb680,
        .PROJNAME      = 0x1581220,
        .ARRS          = 0x182ac50,
        .ARRCUR        = 0x149f1ec,
        .PLFORM        = 0x14ab2b8,
        .PLREFRESH     = 0xddc780,
        .HINT          = 0x10f9a70,
        .MIXNAME       = 0x11d28d0,
        .MIXCOLOR      = 0x11d5910,
        .UIUPDATE      = 0xbe90d0,
        .MIXOBJ        = 0x14aa0e8,
        .SETROUTE      = 0x11b7c50,
        .ROUTEUPD      = 0x11b71a0,
        .PATNAME       = 0x11e38a0,
        .PATCOLOR      = 0x11e3d90,
        .PATREFRESH    = 0xe3c300,
        .PLTRACK       = 0x11f73b0,
        .MARKADD       = 0xf6e3c0,
        .MARKTYPE      = 0xf631b8,
        .DYNSETLEN     = 0x418020,
        .MARKREFRESH   = 0xde8120,
        .MARKSORT      = 0xf6de40,
        .PATLENUPD     = 0x11e4080,
        .PATMARKS      = 0x11e3440,
        .SONGLOCK      = 0x14aba00,
        .MODIFIED      = 0x10d0cc0,
        .TSNUM         = 0x14ab698,
        .TSDEN         = 0x14a9ab0,
        .TSSET         = 0x126f030,
        .TSCTLS        = 0x126f1a0,
        .MSGBOX        = 0xa87850,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14aa260,
        .CURPAT        = 0x14abc98,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.4.4951): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.4.4951", .msgbox = 2,
        .REC           = 0xf561a0,
        .MUTE          = 0x118c700,
        .MIXARR        = 0x14aa5a0,
        .MIXCNT        = 0x14abf30,
        .MAINFORM      = 0x14ab1f0,
        .SAVEPRESET    = 0xe73830,
        .LOADPRESET    = 0xe73a20,
        .HASPLUGIN     = 0x1239a90,
        .GETPLUGIN     = 0x123b5d0,
        .INTFCLEAR     = 0x41a7d0,
        .ADDCHAN       = 0xf21b40,
        .DELCHAN       = 0xf22350,
        .RESOLVER      = 0xf23040,
        .CHANLIST      = 0x14abfb8,
        .MOVECHAN      = 0xf52050,
        .MOVEOBJ       = 0x14ab2f0,
        .MOVEARG       = 0x14ad6c0,
        .CHANFILT      = 0x14aa048,
        .PATARR        = 0x14ac790,
        .NOTEARR       = 0x11e5240,
        .NOTEDEL       = 0xf6b720,
        .NOTELOCK      = 0x14abda8,
        .GRIDREFRESH   = 0x11e9e40,
        .FLPROJ        = 0x14ae358,
        .MAINOBJ       = 0x14aae38,
        .SETPROJ       = 0x10d5130,
        .SAVEPROJ      = 0x10dd280,
        .BUSYBEGIN     = 0x10cbe30,
        .BUSYEND       = 0x10cbe80,
        .PROJNAME      = 0x1583220,
        .ARRS          = 0x182dbf0,
        .ARRCUR        = 0x14a1184,
        .PLFORM        = 0x14ad250,
        .PLREFRESH     = 0xddcd50,
        .HINT          = 0x10fa6b0,
        .MIXNAME       = 0x11d3c20,
        .MIXCOLOR      = 0x11d6c60,
        .UIUPDATE      = 0xbe94d0,
        .MIXOBJ        = 0x14ac080,
        .SETROUTE      = 0x11b8c90,
        .ROUTEUPD      = 0x11b81e0,
        .PATNAME       = 0x11e4b40,
        .PATCOLOR      = 0x11e5030,
        .PATREFRESH    = 0xe3c860,
        .PLTRACK       = 0x11f8480,
        .MARKADD       = 0xf6ea30,
        .MARKTYPE      = 0xf63718,
        .DYNSETLEN     = 0x418020,
        .MARKREFRESH   = 0xde86f0,
        .MARKSORT      = 0xf6e3a0,
        .PATLENUPD     = 0x11e52f0,
        .PATMARKS      = 0x11e46f0,
        .SONGLOCK      = 0x14ad998,
        .MODIFIED      = 0x10d14c0,
        .TSNUM         = 0x14ad630,
        .TSDEN         = 0x14aba48,
        .TSSET         = 0x12700d0,
        .TSCTLS        = 0x1270240,
        .MSGBOX        = 0xa87bb0,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14ac1f8,
        .CURPAT        = 0x14adc30,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.1.5.4976): dev/sigscan.py from 25.1.6.4997; not yet run in FL
        .build = L"25.1.5.4976", .msgbox = 2,
        .REC           = 0xf55f80,
        .MUTE          = 0x11917f0,
        .MIXARR        = 0x14afad0,
        .MIXCNT        = 0x14b1468,
        .MAINFORM      = 0x14b0720,
        .SAVEPRESET    = 0xe73640,
        .LOADPRESET    = 0xe73830,
        .HASPLUGIN     = 0x123ebf0,
        .GETPLUGIN     = 0x1240730,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf21950,
        .DELCHAN       = 0xf22160,
        .RESOLVER      = 0xf22e50,
        .CHANLIST      = 0x14b14f0,
        .MOVECHAN      = 0xf51e30,
        .MOVEOBJ       = 0x14b0820,
        .MOVEARG       = 0x14b2bf8,
        .CHANFILT      = 0x14af578,
        .PATARR        = 0x14b1cc8,
        .NOTEARR       = 0x11ea3a0,
        .NOTEDEL       = 0xf6b500,
        .NOTELOCK      = 0x14b12e0,
        .GRIDREFRESH   = 0x11eefa0,
        .FLPROJ        = 0x14b3898,
        .MAINOBJ       = 0x14b0368,
        .SETPROJ       = 0x10da2c0,
        .SAVEPROJ      = 0x10e23e0,
        .BUSYBEGIN     = 0x10d0fc0,
        .BUSYEND       = 0x10d1010,
        .PROJNAME      = 0x1589228,
        .ARRS          = 0x1833bf8,
        .ARRCUR        = 0x14a66b4,
        .PLFORM        = 0x14b2788,
        .PLREFRESH     = 0xddcb10,
        .HINT          = 0x10ff800,
        .MIXNAME       = 0x11d8d90,
        .MIXCOLOR      = 0x11dbdd0,
        .UIUPDATE      = 0xbe9230,
        .MIXOBJ        = 0x14b15b8,
        .SETROUTE      = 0x11bddf0,
        .ROUTEUPD      = 0x11bd340,
        .PATNAME       = 0x11e9ca0,
        .PATCOLOR      = 0x11ea190,
        .PATREFRESH    = 0xe3c680,
        .PLTRACK       = 0x11fd5e0,
        .MARKADD       = 0xf6e810,
        .MARKTYPE      = 0xf634f8,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xde84d0,
        .MARKSORT      = 0xf6e180,
        .PATLENUPD     = 0x11ea450,
        .PATMARKS      = 0x11e9850,
        .SONGLOCK      = 0x14b2ed8,
        .MODIFIED      = 0x10d6650,
        .TSNUM         = 0x14b2b68,
        .TSDEN         = 0x14b0f80,
        .TSSET         = 0x1275230,
        .TSCTLS        = 0x12753a0,
        .MSGBOX        = 0xa87ae0,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x14b1730,
        .CURPAT        = 0x14b3170,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x78c,
        .FORM_BUSY     = 0x3004,
        .PAT_STRIDE    = 0xa4,
        .PLFORM_PATS   = 0xcf8,
        .PL_MARKSEL    = 0xd50,
        .ED_TICKSPERPX = 0xae4,
        .ED_HSCROLL    = 0xaf4,
        .PR_GRID       = 0xc38,
        .PL_GRID       = 0xcf0,
        .GRID_VSCROLL  = 0x400,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.2.4.5242): dev/sigscan.py from 5171; all addresses confirmed or unique, offsets unchanged
        .build = L"25.2.4.5242", .msgbox = 1,
        .REC           = 0xf51240,
        .MUTE          = 0x117ba40,
        .MIXARR        = 0x14a1d90,
        .MIXCNT        = 0x14a3730,
        .MAINFORM      = 0x14a29e0,
        .SAVEPRESET    = 0xe778b0,
        .LOADPRESET    = 0xe77aa0,
        .HASPLUGIN     = 0x12254f0,
        .GETPLUGIN     = 0x1227030,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf1f580,
        .DELCHAN       = 0xf1fd90,
        .RESOLVER      = 0xf20a40,
        .CHANLIST      = 0x14a37b8,
        .MOVECHAN      = 0xf4d0b0,
        .MOVEOBJ       = 0x14a2ad8,
        .MOVEARG       = 0x14a4ee8,
        .CHANFILT      = 0x14a1848,
        .PATARR        = 0x14a3fa0,
        .NOTEARR       = 0x11d0480,
        .NOTEDEL       = 0xf6aa20,
        .NOTELOCK      = 0x14a35a8,
        .GRIDREFRESH   = 0x11d54e0,
        .FLPROJ        = 0x14a5b88,
        .MAINOBJ       = 0x14a2630,
        .SETPROJ       = 0x10cff10,
        .SAVEPROJ      = 0x10d2cb0,
        .BUSYBEGIN     = 0x10c6ba0,
        .BUSYEND       = 0x10c6bf0,
        .PROJNAME      = 0x157b2b0,
        .ARRS          = 0x182c9e8,
        .ARRCUR        = 0x149878c,
        .PLFORM        = 0x14a4a68,
        .PLREFRESH     = 0xd451f0,
        .HINT          = 0x10e97a0,
        .MIXNAME       = 0x11becd0,
        .MIXCOLOR      = 0x11c1d50,
        .UIUPDATE      = 0xb69fa0,
        .MIXOBJ        = 0x14a3880,
        .SETROUTE      = 0x11a2ff0,
        .ROUTEUPD      = 0x11a2540,
        .PATNAME       = 0x11cfd60,
        .PATCOLOR      = 0x11d0250,
        .PATREFRESH    = 0xd9fa00,
        .PLTRACK       = 0x11e3c80,
        .MARKADD       = 0xf6ddf0,
        .MARKTYPE      = 0xf5e8e8,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd50c10,
        .MARKSORT      = 0xf6d760,
        .PATLENUPD     = 0x11d0540,
        .PATMARKS      = 0x11cf900,
        .SONGLOCK      = 0x14a51b8,
        .MODIFIED      = 0x10cc2a0,
        .TSNUM         = 0x14a4e50,
        .TSDEN         = 0x14a3248,
        .TSSET         = 0x125a1c0,
        .TSCTLS        = 0x125a330,
        .MSGBOX        = 0xa88730,
        .MSGBOX_CORE   = 0xa886b0,
        .PRFORM        = 0x14a3a00,
        .CURPAT        = 0x14a5460,
        .CH_SELECTED   = 0x35c,
        .CH_GRID       = 0x7bc,
        .FORM_BUSY     = 0x3344,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd00,
        .PL_MARKSEL    = 0xd58,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xcf8,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2025 (25.2.5.5319): dev/sigscan.py from 5171; all addresses confirmed or unique, playlist offsets moved
        .build = L"25.2.5.5319", .msgbox = 1,
        .REC           = 0xf53fe0,
        .MUTE          = 0x117f050,
        .MIXARR        = 0x14a7eb0,
        .MIXCNT        = 0x14a9850,
        .MAINFORM      = 0x14a8b00,
        .SAVEPRESET    = 0xe78dc0,
        .LOADPRESET    = 0xe78fb0,
        .HASPLUGIN     = 0x12297e0,
        .GETPLUGIN     = 0x122b320,
        .INTFCLEAR     = 0x41a770,
        .ADDCHAN       = 0xf215e0,
        .DELCHAN       = 0xf21df0,
        .RESOLVER      = 0xf22ac0,
        .CHANLIST      = 0x14a98d8,
        .MOVECHAN      = 0xf4fe10,
        .MOVEOBJ       = 0x14a8bf8,
        .MOVEARG       = 0x14ab008,
        .CHANFILT      = 0x14a7968,
        .PATARR        = 0x14aa0c8,
        .NOTEARR       = 0x11d4080,
        .NOTEDEL       = 0xf6d7d0,
        .NOTELOCK      = 0x14a96c8,
        .GRIDREFRESH   = 0x11d90e0,
        .FLPROJ        = 0x14abca8,
        .MAINOBJ       = 0x14a8750,
        .SETPROJ       = 0x10d2c90,
        .SAVEPROJ      = 0x10d5a60,
        .BUSYBEGIN     = 0x10c9860,
        .BUSYEND       = 0x10c98b0,
        .PROJNAME      = 0x15812a0,
        .ARRS          = 0x18329d8,
        .ARRCUR        = 0x149e8b4,
        .PLFORM        = 0x14aab88,
        .PLREFRESH     = 0xd45d90,
        .HINT          = 0x10ec570,
        .MIXNAME       = 0x11c2810,
        .MIXCOLOR      = 0x11c58a0,
        .UIUPDATE      = 0xb6a1d0,
        .MIXOBJ        = 0x14a99a0,
        .SETROUTE      = 0x11a67f0,
        .ROUTEUPD      = 0x11a5d20,
        .PATNAME       = 0x11d3960,
        .PATCOLOR      = 0x11d3e50,
        .PATREFRESH    = 0xda0a70,
        .PLTRACK       = 0x11e7940,
        .MARKADD       = 0xf70ba0,
        .MARKTYPE      = 0xf61698,
        .DYNSETLEN     = 0x417fc0,
        .MARKREFRESH   = 0xd51810,
        .MARKSORT      = 0xf70510,
        .PATLENUPD     = 0x11d4140,
        .PATMARKS      = 0x11d3500,
        .SONGLOCK      = 0x14ab2d8,
        .MODIFIED      = 0x10cefa0,
        .TSNUM         = 0x14aaf70,
        .TSDEN         = 0x14a9368,
        .TSSET         = 0x125e4c0,
        .TSCTLS        = 0x125e630,
        .MSGBOX        = 0xa88770,
        .MSGBOX_CORE   = 0xa886f0,
        .PRFORM        = 0x14a9b20,
        .CURPAT        = 0x14ab580,
        .CH_SELECTED   = 0x35c,
        .CH_GRID       = 0x7bc,
        .FORM_BUSY     = 0x334c,
        .PAT_STRIDE    = 0xc0,
        .PLFORM_PATS   = 0xd0c,
        .PL_MARKSEL    = 0xd64,
        .ED_TICKSPERPX = 0xaec,
        .ED_HSCROLL    = 0xafc,
        .PR_GRID       = 0xc40,
        .PL_GRID       = 0xd04,
        .GRID_VSCROLL  = 0x3fc,
        .MIX_STRIDE    = 0x1474,
        .MIX_SLOTS_OFF = 0x1324,
    },
    {   // FL Studio 2024 (24.2.2.4597): dev/sigscan.py from 5171; SETPROJ, MARKADD, PLREFRESH and PLTRACK read off
        // the disassembly. Smaller mixer track and pattern record than 2025; the mixer is fixed at 127 tracks.
        .build = L"24.2.2.4597", .msgbox = 2,
        .REC           = 0xe8dee0,
        .MUTE          = 0x1135280,
        .MIXARR        = 0x143b148,
        .MIXCNT        = 0x0,
        .MAINFORM      = 0x143bd60,
        .SAVEPRESET    = 0xd78fe0,
        .LOADPRESET    = 0xd791d0,
        .HASPLUGIN     = 0x11ddb90,
        .GETPLUGIN     = 0x11df6e0,
        .INTFCLEAR     = 0x41a750,
        .ADDCHAN       = 0xe62000,
        .DELCHAN       = 0xe62810,
        .RESOLVER      = 0xe63500,
        .CHANLIST      = 0x143cb08,
        .MOVECHAN      = 0xe8a580,
        .MOVEOBJ       = 0x143be60,
        .MOVEARG       = 0x143e1d0,
        .CHANFILT      = 0x143ac08,
        .PATARR        = 0x143d2b8,
        .NOTEARR       = 0x118be50,
        .NOTEDEL       = 0xea35d0,
        .NOTELOCK      = 0x143c900,
        .GRIDREFRESH   = 0x118ed70,
        .FLPROJ        = 0x143ee58,
        .MAINOBJ       = 0x143b9b8,
        .SETPROJ       = 0x106ea20,
        .SAVEPROJ      = 0x107a4b0,
        .BUSYBEGIN     = 0x10657a0,
        .BUSYEND       = 0x10657f0,
        .PROJNAME      = 0x1512e70,
        .ARRS          = 0x157bde0,
        .ARRCUR        = 0x1431d10,
        .PLFORM        = 0x143dd60,
        .PLREFRESH     = 0xcf3150,
        .HINT          = 0x1095e90,
        .MIXNAME       = 0x1179910,
        .MIXCOLOR      = 0x117c8f0,
        .UIUPDATE      = 0xbd4f20,
        .MIXOBJ        = 0x143cbc8,
        .SETROUTE      = 0x1161a90,
        .ROUTEUPD      = 0x1161350,
        .PATNAME       = 0x118b740,
        .PATCOLOR      = 0x118bc30,
        .PATREFRESH    = 0xd404d0,
        .PLTRACK       = 0x119c1d0,
        .MARKADD       = 0xea67c0,
        .MARKTYPE      = 0xe9b448,
        .DYNSETLEN     = 0x417fb0,
        .MARKREFRESH   = 0xcec620,
        .MARKSORT      = 0xea6220,
        .PATLENUPD     = 0x118bf00,
        .PATMARKS      = 0x118b320,
        .SONGLOCK      = 0x143e4a8,
        .MODIFIED      = 0x106ae80,
        .TSNUM         = 0x143e140,
        .TSDEN         = 0x143c598,
        .TSSET         = 0x12155f0,
        .TSCTLS        = 0x1215760,
        .MSGBOX        = 0xa7f920,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x143cd40,
        .CURPAT        = 0x143e730,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x748,
        .FORM_BUSY     = 0x2f14,
        .PAT_STRIDE    = 0x90,
        .PLFORM_PATS   = 0xcc0,
        .PL_MARKSEL    = 0xd18,
        .ED_TICKSPERPX = 0xad4,
        .ED_HSCROLL    = 0xae4,
        .PR_GRID       = 0xc00,
        .PL_GRID       = 0xcb8,
        .GRID_VSCROLL  = 0x3f8,
        .MIX_STRIDE    = 0x8ac,
        .MIX_SLOTS_OFF = 0x75c,
        .FIXED_MIXER   = 127,
        .PROJ_SHIFT    = 0x10,
    },
    {   // FL Studio 2024 (24.2.1.4526): dev/sigscan.py from 24.2.2.4597; not yet run in FL
        // the disassembly. Smaller mixer track and pattern record than 2025; the mixer is fixed at 127 tracks.
        .build = L"24.2.1.4526", .msgbox = 2,
        .REC           = 0xe8bcd0,
        .MUTE          = 0x1132670,
        .MIXARR        = 0x1435920,
        .MIXCNT        = 0x0,
        .MAINFORM      = 0x1436538,
        .SAVEPRESET    = 0xd76f90,
        .LOADPRESET    = 0xd77180,
        .HASPLUGIN     = 0x11daa80,
        .GETPLUGIN     = 0x11dc5d0,
        .INTFCLEAR     = 0x41a750,
        .ADDCHAN       = 0xe5fe80,
        .DELCHAN       = 0xe60630,
        .RESOLVER      = 0xe61340,
        .CHANLIST      = 0x14372e0,
        .MOVECHAN      = 0xe88370,
        .MOVEOBJ       = 0x1436638,
        .MOVEARG       = 0x14389a0,
        .CHANFILT      = 0x14353e0,
        .PATARR        = 0x1437a90,
        .NOTEARR       = 0x1189060,
        .NOTEDEL       = 0xea13c0,
        .NOTELOCK      = 0x14370d8,
        .GRIDREFRESH   = 0x118bf60,
        .FLPROJ        = 0x1439628,
        .MAINOBJ       = 0x1436190,
        .SETPROJ       = 0x106bfb0,
        .SAVEPROJ      = 0x1077a40,
        .BUSYBEGIN     = 0x1062cb0,
        .BUSYEND       = 0x1062d00,
        .PROJNAME      = 0x150ce68,
        .ARRS          = 0x1575dd8,
        .ARRCUR        = 0x142c4d8,
        .PLFORM        = 0x1438530,
        .PLREFRESH     = 0xcf1480,
        .HINT          = 0x1093420,
        .MIXNAME       = 0x1176b60,
        .MIXCOLOR      = 0x1179b40,
        .UIUPDATE      = 0xbd3470,
        .MIXOBJ        = 0x14373a0,
        .SETROUTE      = 0x115ee20,
        .ROUTEUPD      = 0x115e6e0,
        .PATNAME       = 0x1188950,
        .PATCOLOR      = 0x1188e40,
        .PATREFRESH    = 0xd3e670,
        .PLTRACK       = 0x1199070,
        .MARKADD       = 0xea45b0,
        .MARKTYPE      = 0xe99238,
        .DYNSETLEN     = 0x417fb0,
        .MARKREFRESH   = 0xcea950,
        .MARKSORT      = 0xea4010,
        .PATLENUPD     = 0x1189110,
        .PATMARKS      = 0x1188530,
        .SONGLOCK      = 0x1438c78,
        .MODIFIED      = 0x1068410,
        .TSNUM         = 0x1438910,
        .TSDEN         = 0x1436d70,
        .TSSET         = 0x12124a0,
        .TSCTLS        = 0x1212610,
        .MSGBOX        = 0x891f00,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x1437518,
        .CURPAT        = 0x1438f00,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x748,
        .FORM_BUSY     = 0x2f14,
        .PAT_STRIDE    = 0x90,
        .PLFORM_PATS   = 0xcc0,
        .PL_MARKSEL    = 0xd18,
        .ED_TICKSPERPX = 0xad4,
        .ED_HSCROLL    = 0xae4,
        .PR_GRID       = 0xc00,
        .PL_GRID       = 0xcb8,
        .GRID_VSCROLL  = 0x3f8,
        .MIX_STRIDE    = 0x8ac,
        .MIX_SLOTS_OFF = 0x75c,
        .FIXED_MIXER   = 127,
        .PROJ_SHIFT    = 0x10,
    },
    {   // FL Studio 2024 (24.2.0.4503): dev/sigscan.py from 24.2.2.4597; not yet run in FL
        // the disassembly. Smaller mixer track and pattern record than 2025; the mixer is fixed at 127 tracks.
        .build = L"24.2.0.4503", .msgbox = 2,
        .REC           = 0xe86680,
        .MUTE          = 0x1127a40,
        .MIXARR        = 0x14296b8,
        .MIXCNT        = 0x0,
        .MAINFORM      = 0x142a2d0,
        .SAVEPRESET    = 0xd71930,
        .LOADPRESET    = 0xd71b20,
        .HASPLUGIN     = 0x11cfaa0,
        .GETPLUGIN     = 0x11d15f0,
        .INTFCLEAR     = 0x41a750,
        .ADDCHAN       = 0xe5a840,
        .DELCHAN       = 0xe5aff0,
        .RESOLVER      = 0xe5bd00,
        .CHANLIST      = 0x142b080,
        .MOVECHAN      = 0xe82d20,
        .MOVEOBJ       = 0x142a3d0,
        .MOVEARG       = 0x142c740,
        .CHANFILT      = 0x1429180,
        .PATARR        = 0x142b830,
        .NOTEARR       = 0x117e410,
        .NOTEDEL       = 0xe9bd70,
        .NOTELOCK      = 0x142ae78,
        .GRIDREFRESH   = 0x1181240,
        .FLPROJ        = 0x142d3c8,
        .MAINOBJ       = 0x1429f28,
        .SETPROJ       = 0x1062b40,
        .SAVEPROJ      = 0x106e5d0,
        .BUSYBEGIN     = 0x1059840,
        .BUSYEND       = 0x1059890,
        .PROJNAME      = 0x1500e48,
        .ARRS          = 0x1569db0,
        .ARRCUR        = 0x14202a8,
        .PLFORM        = 0x142c2d0,
        .PLREFRESH     = 0xcebe60,
        .HINT          = 0x108a180,
        .MIXNAME       = 0x116bf30,
        .MIXCOLOR      = 0x116ef10,
        .UIUPDATE      = 0xbce2a0,
        .MIXOBJ        = 0x142b140,
        .SETROUTE      = 0x11541f0,
        .ROUTEUPD      = 0x1153ab0,
        .PATNAME       = 0x117dd00,
        .PATCOLOR      = 0x117e1f0,
        .PATREFRESH    = 0xd39010,
        .PLTRACK       = 0x118e350,
        .MARKADD       = 0xe9ef60,
        .MARKTYPE      = 0xe93be8,
        .DYNSETLEN     = 0x417fb0,
        .MARKREFRESH   = 0xce5500,
        .MARKSORT      = 0xe9e9c0,
        .PATLENUPD     = 0x117e4c0,
        .PATMARKS      = 0x117d8e0,
        .SONGLOCK      = 0x142ca18,
        .MODIFIED      = 0x105efa0,
        .TSNUM         = 0x142c6b0,
        .TSDEN         = 0x142ab10,
        .TSSET         = 0x1207400,
        .TSCTLS        = 0x1207570,
        .MSGBOX        = 0x891d90,
        .MSGBOX_CORE   = 0x0,
        .PRFORM        = 0x142b2b8,
        .CURPAT        = 0x142cca0,
        .CH_SELECTED   = 0x344,
        .CH_GRID       = 0x748,
        .FORM_BUSY     = 0x2ef4,
        .PAT_STRIDE    = 0x90,
        .PLFORM_PATS   = 0xcc0,
        .PL_MARKSEL    = 0xd18,
        .ED_TICKSPERPX = 0xad4,
        .ED_HSCROLL    = 0xae4,
        .PR_GRID       = 0xc00,
        .PL_GRID       = 0xcb8,
        .GRID_VSCROLL  = 0x3f8,
        .MIX_STRIDE    = 0x8ac,
        .MIX_SLOTS_OFF = 0x75c,
        .FIXED_MIXER   = 127,
        .PROJ_SHIFT    = 0x10,
        .PAT_SHIFT     = 0x10,
    },
};
static FlBuild g_fl;       // the row in use (engineMain)
#define REC_RVA      (g_fl.REC - IMG_BASE)   // ProcessRECEvent(eventId, value, flags)
#define MUTE_RVA (g_fl.MUTE - IMG_BASE) // setTrackEnabled(track, enabled: 1/0, -1 toggle)
#define MIXARR_VA (g_fl.MIXARR)     // global: pointer to mixer track array (stride 0x1474)
#define MIXCNT_VA (g_fl.MIXCNT)     // global: pointer to mixer track count (int)
#define MAINFORM_VA (g_fl.MAINFORM)     // global: pointer to FL main form pointer
#define MIX_STRIDE   (g_fl.MIX_STRIDE)
#define MIX_ENABLED  0x18          // byte: 1 = enabled (unmuted)

#define REC_UpdateValue   0x01
#define REC_GetValue      0x02
#define REC_UpdateControl 0x10
#define REC_NONE          0xffffffffu  // returned for a nonexistent target

#define MAX_CH       256
#define NSUB         16            // channel params, see SUBS
#define MAX_SLOTS    65536
#define HASH_SIZE    (MAX_SLOTS * 2)
#define MAX_PLUG_PARAMS 4096
#define MAX_MIX      512
#define MAX_FX_SLOTS 10
#define RESCAN_MS    2000

// REC id layout (FL ProcessRECEvent):
//   channel param        (ch << 16) | sub              sub: 0 vol, 1 pan, 7 on/off, 8 route
//   channel plugin param (ch << 16) | (0x8000 + p)
//   mixer track param    0x70000000 + (t << 22) + sub  sub: 0x1fc0 vol, 0x1fc1 pan, 0x1fc2 stereo
//   mixer effect param   0x70000000 + (((t << 6) | slot) << 16) + 0x8000 + p
// Mixer mute is not a REC param; it gets a pseudo id MUTE_ID(t) handled separately.
#define REC_PLUG_FIRST 0x8000
#define MIX_ID(t, sub)        (0x70000000u + ((uint32_t)(t) << 22) + (sub))
#define FX_ID(t, slot, p)     (0x70000000u + ((((uint32_t)(t) << 6) | (slot)) << 16) + REC_PLUG_FIRST + (p))
#define MUTE_ID(t)            (0xF0000000u | (uint32_t)(t))
#define IS_MUTE_ID(id)        (((id) & 0xFFF00000u) == 0xF0000000u)
#define POLL_MS      30
#define LOCK_IDLE_MS 600           // release a param lock after this much idle
#define PARAM_SEND_MS 60           // one param.set per value per this interval; the newest value always goes out

typedef uint32_t (*rec_t)(uint32_t id, uint64_t value, uint32_t flags);

// 0 vol, 1 pan, 2 filter cut, 3 resonance, 4 pitch, 5 filter type, 6 porta time, 7 on/off, 8 mixer route,
// 9 gate, 10 crop, 11 time shift, 12 swing mix, 13 sample start, 14 stretch time, 17 level
static const uint32_t SUBS[NSUB] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 17 };
// project-wide REC values (FL's midi.py: REC_Global_First = 0x4000 << 16): main volume, shuffle,
// main pitch, tempo (BPM x 1000)
#define REC_GLOBAL_FIRST 0x40000000u
static const uint32_t GLOBAL_IDS[] = { REC_GLOBAL_FIRST + 0, REC_GLOBAL_FIRST + 1, REC_GLOBAL_FIRST + 2, REC_GLOBAL_FIRST + 5 };
// vol, pan, stereo separation, then the track EQ: 3 bands of gain (1fd0), frequency (1fd8) and width (1fe0)
static const uint32_t MIX_SUBS[] = { 0x1fc0, 0x1fc1, 0x1fc2, 0x1fd0, 0x1fd1, 0x1fd2, 0x1fd8, 0x1fd9, 0x1fda,
                                     0x1fe0, 0x1fe1, 0x1fe2 };
// an effect slot's own controls: on/off and mix level
#define SLOT_ID(t, slot, sub) (0x70000000u + ((((uint32_t)(t) << 6) | (slot)) << 16) + (sub))

typedef void (*setenabled_t)(int track, int enabled);
static void retry_pending(void);
static void send_full_state(void);
static void send_notes_full(void);
static void notes_rebaseline(void);
static void proj_begin(const char *why);
static int fl_loading(void);
static void clips_rebaseline(void);
static int  unit_before_send(const char *key, int isPat, int idx, const unsigned char *d, unsigned n);
static void unit_agreed(int isPat, int idx, const unsigned char *d, unsigned n);
static void unit_revert(const char *key);
static void units_capture_all(void);
static void hint_if_held(const char *key);
static int  closing_now(void);
static int b64val(char c);
static int  plug_lock_send(int unit, int a, int b, char *key, int cap);
static void plug_agreed_set(int unit, int a, int b, const unsigned char *d, size_t n);
static void plug_agreed_reset(int channels, int fx);
static void plug_revert_state(int unit, int a, int b);
static void plug_undo(const char *key, int apply);
static void meta_rebaseline(void);
static wchar_t *dstr_keep(const wchar_t *s);
static int int_after(const char *p, const char *end, const char *key, int *out);
static void ws_send(const char *msg);
static void ws_send_samples(char *msg, const unsigned char *blob, size_t n);
static void slog(const char *fmt, ...);
static void slog_presence(const char *before, const char *after);
static void slog_from_peer(const char *m);
static void slog_unit(const char *verb, int unit, int a, int b, const unsigned char *d, size_t n, int warn);
static void samples_rewrite(unsigned char **d, size_t *n);
static void restamp_preset(unsigned char *d, size_t n, const char *mine);
static int flp_other_build(const unsigned char *d, size_t n, char *theirs, char *mine);
static int project_fit(unsigned char *d, size_t n, char *theirs, char *mine);
static void state_diff_log(const char *what, const unsigned char *a, size_t an, const unsigned char *b, size_t bn);
static void plug_diff_log(int unit, int a, int b, const unsigned char *d, size_t n);
static unsigned grp_of(const unsigned char *r, int isPat);
static int rec_cmp(const void *x, const void *y, size_t sz);
static void glow_update(void);
static void glow_param(uint32_t id, COLORREF c);
static volatile LONG g_notesMerge = 0;       // this session merges simultaneous note edits (welcome: notes)
static volatile LONG g_hostMerge = 0;        // we host with merge (host dialog / FLIM_NOTES_MODE)
static void notes_merge_local(int p);
static void notes_merge_remote(int p, const unsigned char *wire, unsigned bytes, int full);
static void notes_merge_send_full(int p, int reseed);
static void notes_merge_send_all(void);
static void notes_merge_reseed_all(void);
static void glow_note_sender(const char *m);
static void grp_local_change(int isPat, int idx, const unsigned char *cur, unsigned n, int fixup);
static void grp_remote_apply(int isPat, int idx, unsigned g, const unsigned char *recs, unsigned n);

typedef struct {
    uint32_t id;
    uint32_t last;          // last value seen/applied (REC_NONE = unknown/absent)
    volatile LONG gen;      // bumped on every apply; poller discards racing reads
    int  lockedByMe;
    DWORD lastTouch;        // tick of our last local change
    int  lockedByPeer;
    int  hasUndo;           // plugin param changed while its plugin lock was still requested:
    uint32_t undo;          //   value to restore if the lock is denied
    DWORD lastSent;         // tick of our last param.set for it (poll thread)
    uint32_t sent;          //   and the value it carried
    int  sendPending;       // changed again within PARAM_SEND_MS: the newest value is still to go out
} Slot;

static Slot   g_slots[MAX_SLOTS];
static volatile LONG g_nslot = 0;
static int    g_hash[HASH_SIZE];   // slot index + 1; 0 = empty
static setenabled_t g_setEnabled = NULL;
static char  *g_flBase = NULL;
static int    g_chanPlugN[MAX_CH];
static int    g_fxN[MAX_MIX][MAX_FX_SLOTS];
static volatile LONG g_isLeader = 0;
static volatile LONG g_mixSeen = 0;    // mixer track count the baselines were taken with
static volatile LONG g_patDepth = 0;   // a pattern op is running (main thread; its dialogs pump messages): scans wait
static rec_t  g_rec = NULL;
static HINTERNET g_ws = NULL;    // the open WebSocket (NULL = not connected); guarded by g_sendLock
static CRITICAL_SECTION g_sendLock, g_slotLock, g_qLock;
static char   g_myId[64];
static HWND   g_mainWnd = NULL;
static HHOOK  g_hook = NULL;
static HINSTANCE g_hinst = NULL;

// ---- plugin / structure sync (FL functions, Ghidra VAs) ----
#define SAVEPRESET_VA (g_fl.SAVEPRESET)     // SavePresetFile(UnicodeString file, mask, obj, flags) -> 0 ok
#define LOADPRESET_VA (g_fl.LOADPRESET)     // LoadPresetFile(UnicodeString file, mask, obj, 0) -> 0 ok (replaces plugin)
#define HASPLUGIN_VA (g_fl.HASPLUGIN)    // HasPlugin(obj) -> bool
#define GETPLUGIN_VA (g_fl.GETPLUGIN)    // GetPlugin(obj, &intf) -> plugin type; intf is AddRef'd (must release!)
#define INTFCLEAR_VA (g_fl.INTFCLEAR)     // Delphi _IntfClear(&intf): nil it and Release
#define ADDCHAN_VA (g_fl.ADDCHAN)     // AddChannel(-1, 0, 1) -> new channel obj (appended)
#define DELCHAN_VA (g_fl.DELCHAN)     // DeleteChannel(index, 0, flags); flags 1|2 = no confirmation dialog
#define DELCHAN_FLAGS 3            // bit 2 = "already confirmed" (FL's menu sets it after its own dialog)
#define RESOLVER_VA (g_fl.RESOLVER)     // ResolveChannel(index, global, &obj): global 0 = index in the rack's filter group
#define CHANLIST_VA (g_fl.CHANLIST)    // global: pointer to channel list (items +8, count +0x10)
#define MIX_SLOTS_OFF (g_fl.MIX_SLOTS_OFF) // mixer track: 10 effect slot object pointers
#define MOVECHAN_VA (g_fl.MOVECHAN)     // ReorderChannels(**MOVEOBJ, mode, **MOVEARG, flags): FL's Alt+Up/Down + sorts
#define MOVEOBJ_VA (g_fl.MOVEOBJ)    //   first arg (pointer global, deref twice)
#define MOVEARG_VA (g_fl.MOVEARG)    //   third arg (int, deref twice; -1 seen)
#define MOVE_UP       4            //   mode 4 = move selected up, 5 = down, 1..3 = sorts
#define MOVE_FLAGS    1            //   bit 1 = close undo group; bit 2 = take selection from the rack UI (not wanted)
#define CHANFILT_VA (g_fl.CHANFILT)    // global: channel list of the rack's current filter group (same layout)
#define CH_SELECTED   (g_fl.CH_SELECTED)        // channel object: selected byte (what ReorderChannels moves)
// ---- notes (per pattern: a flat array of 24-byte records, same layout as FLP event 224) ----
#define PATARR_VA (g_fl.PATARR)    // global: pointer to the static pattern table (stride 0xC0)
#define PAT_STRIDE    (g_fl.PAT_STRIDE)
#define PAT_NOTES     0x28         // pattern record: note array object (NULL until the pattern has had notes)
#define MAX_PAT       1000         // FL caps pattern numbers at 999
#define NOTES_DATA    0x08         // note array: record pointer
#define NOTES_COUNT   0x14         //             record count (u32); element size (0x18) at +0x10
#define NOTE_SIZE     24
#define NOTE_SEL_OFS  0x13         // byte: low bits = note color, bit 0x80 = SELECTED (client-only, never synced)
#define NOTE_SEL_BIT  0x80
#define NOTEARR_VA (g_fl.NOTEARR)    // NoteArray(pattern, create) -> note array object
#define NOTEDEL_VA (g_fl.NOTEDEL)     // DeleteNote(arr, index, 0)
#define NOTEADD_VSLOT 1            // arr->vmt[1](arr, &rec): add a note (vmt[2] fills a default record)
#define NOTELOCK_VA (g_fl.NOTELOCK)    // global: CRITICAL_SECTION* FL holds while editing notes (audio thread reads them)
#define GRIDREFRESH_VA (g_fl.GRIDREFRESH)   // RefreshGrid(channel->grid at +0x7bc)
#define CH_GRID       (g_fl.CH_GRID)
#define MASK_CHAN     32           // preset mask for channels (what FL's undo uses)
#define MASK_FX       48           // preset mask for mixer slots (32 faults on a slot)

// ---- project files (FL functions / globals, Ghidra VAs) ----
#define FLPROJ_VA (g_fl.FLPROJ)    // global -> holder; *(holder + 0x10) = TFLProject object
#define FLPROJ_LOAD_SLOT ((0x38 - g_fl.PROJ_SHIFT) / 8) // TFLProject vmt +0x38: LoadFile(self, path, flags) -> bool; flags bit 0 = "save changes?" prompt
#define MAINOBJ_VA (g_fl.MAINOBJ)    // global -> var -> main form object (what FL's own open/save code passes)
#define FORM_BUSY     (g_fl.FORM_BUSY)       // main form: busy object, non-NULL while an .flp load runs
#define SETPROJ_VA (g_fl.SETPROJ)    // SetProjectFile(form, path, path, addRecent): title, Ctrl+S target, recent list
#define SAVEPROJ_VA (g_fl.SAVEPROJ)    // SaveProjectTo(path, 0) -> bool: FL's project writer; current name unchanged
#define BUSYBEGIN_VA (g_fl.BUSYBEGIN)    // FL's open handler wraps an .flp load in these two
#define BUSYEND_VA (g_fl.BUSYEND)
#define PROJNAME_VA (g_fl.PROJNAME)    // UnicodeString global: current project file ('' = untitled)
#define WM_FL_OPENPROJ 0x566       // FL posts this to its main form to open a project (dialog, browser, drop)
// ---- playlist clips (current arrangement) ----
#define ARRS_VA (g_fl.ARRS)    // global -> arrangement pointer array (count as int64 at -8)
#define ARRCUR_VA (g_fl.ARRCUR)    // int global: current arrangement index
#define ARR_CLIPS     0x14         // arrangement: clip array object (same array family as notes)
#define CLIPS_DATA    0x08
#define CLIPS_COUNT   0x14
#define CLIP_SIZE     0x50         // first 32 bytes = FLP event 233 record
#define CLIP_DEL_OFS  0x04         // -1 = deleted (then purge)
#define CLIP_SEL_OFS  0x13         // bit 0x80 = SELECTED (client-only)
#define CLIP_SEL_BIT  0x80
#define CLIP_ID_OFS   0x20         // per-instance clip id (FL renumbers on add)
#define NOTE_GRP_OFS  6            // note record: rack channel (u16); clip record: playlist track field (u16, 499 - index)
#define CLIP_GRP_OFS  12
#define CLIPADD_VSLOT   1          // arr->vmt[1](arr, &rec) -> index (kept sorted by position)
#define CLIPPURGE_VSLOT 3          // arr->vmt[3](arr): drop records marked deleted, free their resources
#define PLFORM_VA (g_fl.PLFORM)    // global -> var -> playlist form
#define PLREFRESH_VA (g_fl.PLREFRESH)     // RefreshPlaylist(form): what FL's clip-properties dialog calls after an edit
#define HINT_VA (g_fl.HINT)    // ShowHint(form, UnicodeString text, 0): FL's hint bar (top left)
#define PROJ_FX_MASS  3            // this many effects gone in one scan = project close, not a delete

typedef int   (*presetfile_t)(const wchar_t *file, int mask, void *obj, int flags);
typedef char  (*hasplugin_t)(void *obj);
typedef void *(*getplugin_t)(void *obj, void **inst);
typedef void  (*intfclear_t)(void **intf);
typedef void *(*addchan_t)(int a, int b, int c);
typedef void  (*delchan_t)(unsigned idx, char force, uint64_t flags);
typedef int   (*resolver_t)(int idx, char useGlobal, void **out);
typedef void  (*movechan_t)(void *obj, uint8_t mode, int arg, uint64_t flags);
typedef void *(*notearr_t)(int pattern, char create);
typedef void  (*notedel_t)(void *arr, int index, char flag);
typedef void  (*noteadd_t)(void *arr, const void *rec);
typedef void  (*gridrefresh_t)(void *grid);
typedef char  (*projload_t)(void *self, const wchar_t *path, uint8_t flags);
typedef void  (*setproj_t)(void *form, const wchar_t *p1, const wchar_t *p2, uint8_t addRecent);
typedef char  (*saveproj_t)(const wchar_t *path, uint8_t flag);
typedef void  (*formfn_t)(void *form);
typedef int   (*clipadd_t)(void *arr, const void *rec);
typedef void  (*clippurge_t)(void *arr);
typedef void  (*hint_t)(void *form, const wchar_t *text, uint8_t flag);

static presetfile_t g_savePreset, g_loadPreset;
static hasplugin_t  g_hasPlugin;
static getplugin_t  g_getPlugin;
static intfclear_t g_intfClear;
static addchan_t    g_addChannel;
static delchan_t    g_delChannel;
static resolver_t   g_resolve;
static movechan_t   g_moveChans;
static notearr_t    g_noteArr;
static notedel_t    g_noteDel;
static gridrefresh_t g_gridRefresh;

// ---- main-thread task queue ----
// Param writes are cheap and run back to back; anything that calls into FL's
// preset/channel code is "heavy" and runs one per message-loop tick (a plugin
// often needs the message loop to run between load and the next call).
enum { T_PARAM, T_SNAP, T_LOAD, T_ADDCH, T_DELCH, T_STRUCT, T_FULL, T_ORDER, T_FXCLEAR, T_FXSYNC,
       T_NOTESNAP, T_NOTES, T_NOTESYNC, T_PROJLOAD, T_PROJDONE, T_PROJSNAP, T_MIXTRACKS, T_KEEPCOPY, T_SENDBACK, T_MOMENT,
       T_CLIPSNAP, T_CLIPS, T_UNITREVERT, T_HINT, T_METASNAP, T_META, T_PATOP, T_BACKUP, T_TAKEOVER };
enum { U_CH, U_FX };
enum { SNAP_BASELINE, SNAP_IF_DIFF, SNAP_FORCE, SNAP_ADD, SNAP_COLLECT, SNAP_SWEEP };
#define QCAP 16384
typedef struct {
    int type;
    uint32_t id, v;          // T_PARAM
    int unit, a, b;          // unit kind + (channel) or (track, slot)
    int mode;                // T_SNAP mode / T_LOAD: 1 = skip if identical
    char *path;              // T_LOAD / T_ADDCH: inbound .fst file (owned; deleted after use)
    int *order;              // T_ORDER: [n, from0..from(n-1)]; T_FXSYNC/T_NOTESYNC: bitmap;
                             // T_NOTES: note records, it->mode = count (owned)
} QItem;
static void run_task_inner(const QItem *it);
static QItem g_q[QCAP];
static int g_qh = 0, g_qt = 0;

static void logmsg(const char *fmt, ...) {
    char path[MAX_PATH];
    GetTempPathA(MAX_PATH, path);
    strcat_s(path, MAX_PATH, "bimba_engine_fl25.log");
    // shared: several FLs (and log readers) use the same file; fopen_s opens it exclusively and lines get lost
    FILE *f = _fsopen(path, "a", _SH_DENYNO);
    if (f) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(f, "%02d:%02d:%02d.%03d [%lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId());
        va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fputc('\n', f); fclose(f);
    }
    if (strstr(fmt, "faulted") || strstr(fmt, "skipped")) {
        char s[300];
        va_list ap; va_start(ap, fmt); _vsnprintf_s(s, sizeof(s), _TRUNCATE, fmt, ap); va_end(ap);
        slog("problem: %s", s);
    }
}

// Writing notes has frozen FL (BEAT inHook=1, no dump). The main thread names its step here and the watchdog
// prints one that stops moving.
#define HANG_MS 3000
static const char *volatile g_step = NULL;
static volatile DWORD g_stepAt = 0;
static void at_step(const char *s) { g_stepAt = GetTickCount(); g_step = s; }

// The step that has not moved for HANG_MS, once (else NULL).
static const char *hung_step(DWORD now) {
    static DWORD told = 0;
    const char *s = g_step;
    DWORD at = g_stepAt;
    if (!s || at == told || (LONG)(now - at) < HANG_MS) return NULL;
    told = at;
    return s;
}

static unsigned hash_id(uint32_t id) { return (id * 2654435761u) % HASH_SIZE; }

static Slot *slot_by_id(uint32_t id) {
    Slot *r = NULL;
    unsigned h = hash_id(id);
    EnterCriticalSection(&g_slotLock);
    while (g_hash[h]) {
        if (g_slots[g_hash[h] - 1].id == id) { r = &g_slots[g_hash[h] - 1]; break; }
        h = (h + 1) % HASH_SIZE;
    }
    LeaveCriticalSection(&g_slotLock);
    return r;
}

static int mix_count(void) {
    int n;
    if (g_fl.FIXED_MIXER) return (int)g_fl.FIXED_MIXER;
    __try { n = **(int **)(g_flBase + (MIXCNT_VA - IMG_BASE)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return n < 0 ? 0 : (n > MAX_MIX ? MAX_MIX : n);
}

// ProcessRECEvent dereferences FL's main form (*(*0x1497368) + 0xf30) first thing;
// it is null until FL has finished creating its UI. Calling REC before that crashes FL.
static int fl_ready(void) {
    __try {
        char **pl = *(char ***)(g_flBase + (MAINFORM_VA - IMG_BASE));
        if (!pl || !*pl) return 0;
        return *(void **)(*pl + 0xf30) != NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// FL 2024 numbers its mixer from 0x20000000 (FL 2025: 0x70000000, to fit 500 tracks) and reports a
// missing target as 0x7fffffff. The engine and the wire keep the 2025 form; only fl_rec converts.
// REC_NONE = no such target here.
static uint32_t rec_id_for(uint32_t id, uint32_t fixedMixer) {
    if (!fixedMixer || id < 0x70000000u || id >= 0xF0000000u) return id;
    if (id - 0x70000000u >= fixedMixer << 22) return REC_NONE;      // would run into FL's other ids
    return id - 0x70000000u + 0x20000000u;
}

static uint32_t fl_rec(uint32_t id, uint32_t v, int flags) {
    uint32_t r, to = rec_id_for(id, g_fl.FIXED_MIXER);
    if (to == REC_NONE) return REC_NONE;
    r = g_rec(to, v, flags);
    return g_fl.FIXED_MIXER && r == 0x7fffffffu ? REC_NONE : r;
}

// Current value of any synced id (REC param or pseudo id). REC_NONE if absent.
// SEH-guarded so a bad moment inside FL (e.g. mid project load) can't take FL down.
static uint32_t read_value(uint32_t id) {
    __try {
        if (IS_MUTE_ID(id)) {
            int t = (int)(id & 0xFFFFF);
            if (t >= mix_count()) return REC_NONE;
            char *arr = *(char **)(g_flBase + (MIXARR_VA - IMG_BASE));
            return arr[(size_t)t * MIX_STRIDE + MIX_ENABLED] ? 1u : 0u;
        }
        return fl_rec(id, 0, REC_GetValue);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return REC_NONE;
    }
}

// Must run on FL's main thread.
static uint32_t write_value(uint32_t id, uint32_t v) {
    __try {
        if (IS_MUTE_ID(id)) {
            if ((int)(id & 0xFFFFF) >= mix_count()) return REC_NONE;      // a track only a FL 2025 friend has
            g_setEnabled((int)(id & 0xFFFFF), v ? 1 : 0);
            return read_value(id);
        }
        return fl_rec(id, v, REC_UpdateValue | REC_UpdateControl);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logmsg("APPLY faulted id=0x%08x", id);
        return REC_NONE;
    }
}

// Register an id for syncing; returns 1 if it exists in FL (value != REC_NONE).
// Everyone's own listening level, never synced: the toolbar's main volume and the Master track's fader.
static int local_only(uint32_t id) { return id == REC_GLOBAL_FIRST + 0 || id == MIX_ID(0, 0x1fc0); }

static int add_slot(uint32_t id) {
    if (local_only(id)) return 0;
    if (slot_by_id(id)) return 1;
    uint32_t v = read_value(id);
    if (v == REC_NONE) return 0;
    EnterCriticalSection(&g_slotLock);
    if (g_nslot < MAX_SLOTS) {
        Slot *s = &g_slots[g_nslot];
        memset(s, 0, sizeof(*s));
        s->id = id;
        s->last = v;
        unsigned h = hash_id(id);
        while (g_hash[h]) h = (h + 1) % HASH_SIZE;
        g_hash[h] = g_nslot + 1;
        InterlockedIncrement(&g_nslot);   // publish after the slot is filled
    }
    LeaveCriticalSection(&g_slotLock);
    return 1;
}

// Discover channels, plugins and mixer slots; extend param ranges that grew.
// Cheap enough to run every few seconds (only probes past known ranges).
static void rescan(void) {
    LONG before = g_nslot;
    int c, k, t, sl;
    for (k = 0; k < (int)(sizeof(GLOBAL_IDS) / sizeof(GLOBAL_IDS[0])); k++) add_slot(GLOBAL_IDS[k]);
    for (c = 0; c < MAX_CH; c++) {
        if (read_value((uint32_t)c << 16) == REC_NONE) continue;   // no such channel
        for (k = 0; k < NSUB; k++) add_slot(((uint32_t)c << 16) | SUBS[k]);
        while (g_chanPlugN[c] < MAX_PLUG_PARAMS &&
               add_slot(((uint32_t)c << 16) | (REC_PLUG_FIRST + g_chanPlugN[c])))
            g_chanPlugN[c]++;
    }
    int nm = mix_count();
    for (t = 0; t < nm; t++) {
        for (k = 0; k < (int)(sizeof(MIX_SUBS) / sizeof(MIX_SUBS[0])); k++) add_slot(MIX_ID(t, MIX_SUBS[k]));
        add_slot(MUTE_ID(t));
        for (sl = 0; sl < MAX_FX_SLOTS; sl++) {
            add_slot(SLOT_ID(t, sl, 0x1f00));
            add_slot(SLOT_ID(t, sl, 0x1f01));
            while (g_fxN[t][sl] < MAX_PLUG_PARAMS && add_slot(FX_ID(t, sl, g_fxN[t][sl])))
                g_fxN[t][sl]++;
        }
    }
    if (g_nslot != before)
        logmsg("rescan: watching %ld params (+%ld), mixer tracks=%d", g_nslot, g_nslot - before, nm);
}

// ---------------- websocket ----------------
static void b64enc(const unsigned char *in, int n, char *out) {
    static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i, o = 0;
    for (i = 0; i < n; i += 3) {
        int a = in[i], b = (i + 1 < n) ? in[i + 1] : 0, c = (i + 2 < n) ? in[i + 2] : 0;
        out[o++] = T[a >> 2];
        out[o++] = T[((a & 3) << 4) | (b >> 4)];
        out[o++] = (i + 1 < n) ? T[((b & 15) << 2) | (c >> 6)] : '=';
        out[o++] = (i + 2 < n) ? T[c & 63] : '=';
    }
    out[o] = 0;
}

// One text message, now. WinHTTP allows one send at a time per socket: g_sendLock serializes.
// Everything else calls ws_send (samples section), which keeps ops behind ones waiting for samples.
static void ws_send_now(const char *msg) {
    DWORD e = 0;
    EnterCriticalSection(&g_sendLock);
    if (g_ws) e = WinHttpWebSocketSend(g_ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)msg, (DWORD)strlen(msg));
    LeaveCriticalSection(&g_sendLock);
    if (e) logmsg("send failed (%lu)", e);
}

// Server address as typed in the Connect dialog:
//   wss://host[:port][/path], ws://..., https:// / http:// (same as wss / ws), or host[:port].
// A bare host means wss on 443; localhost, 127.x or an explicit non-443 port mean plain ws.
typedef struct { int secure; wchar_t host[256]; INTERNET_PORT port; wchar_t path[512]; char shown[300]; } NetUrl;

static int parse_url(const char *in, NetUrl *u) {
    char buf[800], pathA[512] = "/", *p, *h, *slash, *colon;
    int scheme = -1;                                    // 1 = TLS, 0 = plain, -1 = not given
    size_t n;
    memset(u, 0, sizeof(*u));
    while (*in == ' ' || *in == '\t') in++;
    strncpy_s(buf, sizeof(buf), in, _TRUNCATE);
    n = strlen(buf);
    while (n && (unsigned char)buf[n - 1] <= ' ') buf[--n] = 0;
    p = buf;
    if (_strnicmp(p, "wss://", 6) == 0) { scheme = 1; p += 6; }
    else if (_strnicmp(p, "https://", 8) == 0) { scheme = 1; p += 8; }
    else if (_strnicmp(p, "ws://", 5) == 0) { scheme = 0; p += 5; }
    else if (_strnicmp(p, "http://", 7) == 0) { scheme = 0; p += 7; }
    else if (strstr(p, "://")) return 0;
    h = p;
    slash = strchr(h, '/');
    if (slash) { strncpy_s(pathA, sizeof(pathA), slash, _TRUNCATE); *slash = 0; }
    colon = strrchr(h, ':');
    if (colon) {
        char *e; long port = strtol(colon + 1, &e, 10);
        if (*e || port <= 0 || port > 65535) return 0;
        u->port = (INTERNET_PORT)port; *colon = 0;
    }
    if (!*h) return 0;
    for (p = h; *p; p++) if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == '_')) return 0;
    if (scheme < 0) {
        int local = _stricmp(h, "localhost") == 0 || strncmp(h, "127.", 4) == 0;
        scheme = ((u->port && u->port != 443) || local) ? 0 : 1;
        if (local && !u->port) u->port = 8080;
    }
    u->secure = scheme;
    if (!u->port) u->port = scheme ? 443 : 80;
    MultiByteToWideChar(CP_UTF8, 0, h, -1, u->host, 256);
    MultiByteToWideChar(CP_UTF8, 0, pathA, -1, u->path, 512);
    strcpy_s(u->shown, sizeof(u->shown), h);              // status text: host[:port][/path]
    if (u->port != (scheme ? 443 : 80)) sprintf_s(u->shown + strlen(u->shown), sizeof(u->shown) - strlen(u->shown), ":%u", u->port);
    if (pathA[1]) strncat_s(u->shown, sizeof(u->shown), pathA, _TRUNCATE);
    return 1;
}

// The server itself: the socket always opens at "/" (the session goes into the host / join message).
static void url_root(NetUrl *u) {
    char *slash = strchr(u->shown, '/');
    if (slash) *slash = 0;
    wcscpy_s(u->path, 512, L"/");
}

// A session link: server address + "/NN" (the slot, e.g. https://flim.fly.dev/03).
static int parse_link(const char *in, NetUrl *u, char sess[4]) {
    const wchar_t *p;
    int n = 0;
    if (!parse_url(in, u)) return 0;
    p = u->path[0] == L'/' ? u->path + 1 : u->path;
    while (p[n] >= L'0' && p[n] <= L'9') n++;
    if (n < 1 || n > 2 || (p[n] && !(p[n] == L'/' && !p[n + 1]))) return 0;
    sprintf_s(sess, 4, "%02d", _wtoi(p));
    url_root(u);
    return 1;
}

// The link people paste into Connect.
static void session_link(const NetUrl *u, const char *sess, char *out, int cap) {
    sprintf_s(out, cap, "%s://%s/%s", u->secure ? "https" : "ws", u->shown, sess);
}

typedef struct { HINTERNET ses, con, ws; } NetConn;

static void net_close_handles(NetConn *c) {
    if (c->ws) WinHttpCloseHandle(c->ws);
    if (c->con) WinHttpCloseHandle(c->con);
    if (c->ses) WinHttpCloseHandle(c->ses);
    memset(c, 0, sizeof(*c));
}

static void net_error_text(DWORD e, const NetUrl *u, char *out, int cap) {
    switch (e) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: strcpy_s(out, cap, "server not found (check the URL)"); break;
    case ERROR_WINHTTP_CANNOT_CONNECT:    strcpy_s(out, cap, "nothing answers at that address"); break;
    case ERROR_WINHTTP_TIMEOUT:           strcpy_s(out, cap, "timed out"); break;
    case ERROR_WINHTTP_SECURE_FAILURE:
        strcpy_s(out, cap, u->secure ? "secure connection failed (a local server needs ws://)" : "secure connection failed");
        break;
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
        strcpy_s(out, cap, u->secure ? "bad server response" : "bad server response (try wss://)");
        break;
    default: sprintf_s(out, cap, "network error %lu", e);
    }
}

// Open a WebSocket to the server (blocking). Returns 1 with c->ws set, or 0 + err.
static int ws_open(const NetUrl *u, NetConn *c, char *err, int errcap) {
    HINTERNET req = NULL;
    DWORD status = 0, sl = sizeof(status);
    memset(c, 0, sizeof(*c));
    c->ses = WinHttpOpen(L"flim/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c->ses)   // before Windows 8.1
        c->ses = WinHttpOpen(L"flim/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c->ses) goto fail;
    WinHttpSetTimeouts(c->ses, 0, 15000, 30000, 30000);          // resolve, connect, send, handshake reply
    c->con = WinHttpConnect(c->ses, u->host, u->port, 0);
    if (!c->con) goto fail;
    req = WinHttpOpenRequest(c->con, L"GET", u->path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             u->secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req) goto fail;
    if (!WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0)) goto fail;
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0)) goto fail;
    if (!WinHttpReceiveResponse(req, NULL)) goto fail;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &sl, WINHTTP_NO_HEADER_INDEX);
    if (status != 101) { sprintf_s(err, errcap, "not a Bimba-Multiplayer server (HTTP %lu)", status); goto out; }
    c->ws = WinHttpWebSocketCompleteUpgrade(req, 0);
    if (!c->ws) goto fail;
    WinHttpCloseHandle(req);      // idle connections are fine: the server pings every 15 s
    return 1;
fail:
    net_error_text(GetLastError(), u, err, errcap);
out:
    if (req) WinHttpCloseHandle(req);
    net_close_handles(c);
    return 0;
}

// ---------------- main-thread task queue ----------------
static void enqueue(const QItem *it) {
    EnterCriticalSection(&g_qLock);
    if (it->type == T_LOAD) {
        // a newer state for a unit that still has a load queued replaces it (latest wins), but never one
        // queued before a "clear this slot": the new state has to stay behind the clear, or it gets wiped
        int i, hit = -1;
        for (i = g_qh; i != g_qt; i = (i + 1) % QCAP) {
            QItem *q = &g_q[i];
            if (q->unit != it->unit || q->a != it->a || q->b != it->b) continue;
            if (q->type == T_LOAD) hit = i;
            else if (q->type == T_FXCLEAR) hit = -1;
        }
        if (hit >= 0) {
            QItem *q = &g_q[hit];
            DeleteFileA(q->path); free(q->path);
            q->path = it->path; q->mode = it->mode;
            LeaveCriticalSection(&g_qLock);
            logmsg("LOAD coalesced unit=%d %d/%d", it->unit, it->a, it->b);
            return;
        }
    }
    if (it->type == T_PARAM) {
        // a value still waiting to be applied, with only param writes queued after it: the newer
        // value replaces it (no point applying 131, 132 ... when 140 is already here)
        int i = g_qt, k;
        for (k = 0; k < 512 && i != g_qh; k++) {
            i = (i - 1 + QCAP) % QCAP;
            if (g_q[i].type != T_PARAM) break;
            if (g_q[i].id == it->id) { g_q[i].v = it->v; LeaveCriticalSection(&g_qLock); return; }
        }
    }
    int nt = (g_qt + 1) % QCAP;
    if (nt != g_qh) { g_q[g_qt] = *it; g_qt = nt; }
    else logmsg("queue full, dropped task type %d", it->type);
    LeaveCriticalSection(&g_qLock);
    if (g_mainWnd) PostMessageW(g_mainWnd, WM_NULL, 0, 0); // wake the main thread
}

// glow: 0, or 0x80000000 | the sender's color (their change glows here once applied)
static void enqueue_apply_glow(uint32_t id, uint32_t v, int glow) {
    QItem it; memset(&it, 0, sizeof(it));
    it.type = T_PARAM; it.id = id; it.v = v; it.mode = glow;
    enqueue(&it);
}
static void enqueue_apply(uint32_t id, uint32_t v) { enqueue_apply_glow(id, v, 0); }

static void unit_load_pending(int unit, int a, int b);

static void enqueue_unit(int type, int unit, int a, int b, int mode, char *path) {
    QItem it; memset(&it, 0, sizeof(it));
    if (type == T_LOAD) unit_load_pending(unit, a, b);
    it.type = type; it.unit = unit; it.a = a; it.b = b; it.mode = mode; it.path = path;
    enqueue(&it);
}

// ---------------- plugin / structure sync ----------------
// A "unit" is one channel or one mixer effect slot. Its full plugin state
// (identity + preset/chunk) travels as an .fst produced by FL's own preset
// saver and is applied with FL's preset loader on the other side.
typedef struct {
    void *inst;              // plugin instance seen last (identity; NULL = none)
    uint64_t hash;           // baseline state hash (0 = unknown)
    DWORD lastAct;           // last local param activity (0 = idle)
    int burst;               // a preset-sized param burst happened in this activity
    DWORD identAt;           // identity changed locally at (send after settle)
    DWORD addAt;             // channel appended locally at (send chan.add after settle)
    DWORD suppressUntil;     // remote state being applied: ignore local param changes
    DWORD absorbUntil;       // identity changes until then come from our own apply
    DWORD baselineAt;        // take a silent baseline at this tick
    DWORD baseAt;            // when the current hash baseline was taken
    uint64_t seen;           // a change the sweep found and is holding for a second look (0 = none)
    DWORD recheckAt;         // take that second look at this tick
    uint64_t zenBefore;      // local state before a remote ZENOLOGY preset, until the settled save
} Unit;

#define BURST_PARAMS     8       // params of one unit changing in one poll tick = preset load
#define SETTLE_ACT_MS    1000    // quiet time after param activity before re-hashing
#define SETTLE_IDENT_MS  1500    // let a new/replaced plugin finish loading before saving it
#define SUPPRESS_MS      600     // after applying remote state: late async param updates from the plugin
#define ABSORB_MS        2000    // identity changes this soon after our own apply are ours
#define REBASE_MS        1500    // silent re-baseline of a unit this long after a remote apply
#define INPUT_RECENT_MS  5000    // "someone is using FL": gate for sweeps and state sends
#define SWEEP_MS         700     // one round-robin state check per this interval
#define SMP_QUIET_MS     400     // input quiet this long before the focused Sampler is checked
#define STRUCT_MS        500     // channel list / plugin identity scan interval

static Unit g_chU[MAX_CH];
static Unit g_fxU[MAX_MIX][MAX_FX_SLOTS];
static void *g_chKnown[MAX_CH];
static int   g_nChKnown = -1;
static volatile LONG g_structGen = 0;     // bumped when channel indices shift
static volatile DWORD g_lastInput = 0;    // last local mouse/keyboard input (main thread queue)
static volatile HWND g_focusHwnd = NULL;   // last window that got a click / key (main thread sets it)
static char  g_tmpDir[MAX_PATH];
static char  g_fxDeletePreset[MAX_PATH];  // <FL>\Data\System\(delete) effect.fst: what FL's own Delete loads into a slot
static volatile LONG g_tmpSeq = 0;

static Unit *unit_ptr(int unit, int a, int b) {
    if (unit == U_CH) return (a >= 0 && a < MAX_CH) ? &g_chU[a] : NULL;
    return (a >= 0 && a < MAX_MIX && b >= 0 && b < MAX_FX_SLOTS) ? &g_fxU[a][b] : NULL;
}

// A remote change moved this unit's saved state (param apply, channel name / color): take the
// result as its new baseline shortly, without sending. Otherwise the next sweep sees the change,
// takes it for a local edit (anyone using FL counts as input) and sends the whole unit back: a
// full reload on the peer that can undo knob moves made there in the meantime.
#define REBASE_REMOTE_MS 400
static void unit_rebase_soon(int unit, int a, int b) {
    Unit *u = unit_ptr(unit, a, b);
    if (u) u->baselineAt = (GetTickCount() + REBASE_REMOTE_MS) | 1;
}

// A state load for this unit was queued. The poll thread must not take the params it moves for
// local tweaks: they change while the (slow) load runs, before do_load opens its after-load
// window (seen with Serum: hundreds of params "snapped back" against the incoming state).
#define LOAD_PENDING_MS 15000
static void unit_load_pending(int unit, int a, int b) {
    Unit *u = unit_ptr(unit, a, b);
    if (u) u->suppressUntil = GetTickCount() + LOAD_PENDING_MS;
}

// Unit a REC id belongs to (for activity tracking); returns 0 if none.
static int unit_of_id(uint32_t id, int *unit, int *a, int *b) {
    if (IS_MUTE_ID(id)) return 0;
    if (id < 0x70000000u) { *unit = U_CH; *a = (int)(id >> 16); *b = 0; return *a < MAX_CH; }
    if ((id & 0xFFFF) < REC_PLUG_FIRST) return 0;            // mixer track vol/pan/stereo
    uint32_t ts = (id - 0x70000000u) >> 16;
    *unit = U_FX; *a = (int)(ts >> 6); *b = (int)(ts & 63);
    return *a < MAX_MIX && *b < MAX_FX_SLOTS;
}

// Delphi x64 UnicodeString with refcount -1 (a "literal"): FL copies rather than
// references it, so we can free it after the call.
static wchar_t *dstr_new(const char *s) {
    int n = (int)strlen(s), i;
    unsigned char *m = (unsigned char *)calloc(1, 16 + (n + 1) * 2);
    *(uint16_t *)(m + 4) = 1200; *(uint16_t *)(m + 6) = 2;
    *(int32_t *)(m + 8) = -1;    *(int32_t *)(m + 12) = n;
    wchar_t *w = (wchar_t *)(m + 16);
    for (i = 0; i < n; i++) w[i] = (unsigned char)s[i];
    return w;
}
static void dstr_free(wchar_t *w) { if (w) free((unsigned char *)w - 16); }

static void *chan_obj(int i) {
    void *o = NULL;
    __try { if (!g_resolve(i, 1, &o)) o = NULL; } __except (EXCEPTION_EXECUTE_HANDLER) { o = NULL; }   // i: full channel list
    return o;
}
static void *fx_obj(int t, int s) {
    if (t < 0 || t >= mix_count() || s < 0 || s >= MAX_FX_SLOTS) return NULL;
    __try {
        char *arr = *(char **)(g_flBase + (MIXARR_VA - IMG_BASE));
        return *(void **)(arr + (size_t)t * MIX_STRIDE + MIX_SLOTS_OFF + (size_t)s * 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}
static void *unit_obj(int unit, int a, int b) { return unit == U_CH ? chan_obj(a) : fx_obj(a, b); }
static int   unit_mask(int unit) { return unit == U_CH ? MASK_CHAN : MASK_FX; }

// Identity token of the plugin in obj (NULL = none). GetPlugin hands out an
// AddRef'd interface; it must be released or the plugin can never be destroyed
// (deleting its channel then hangs inside the plugin's teardown).
static void *plugin_inst(void *obj) {
    void *intf = NULL, *id = NULL;
    if (!obj) return NULL;
    __try {
        if (g_hasPlugin(obj)) g_getPlugin(obj, &intf);
        id = intf;
        if (intf) g_intfClear(&intf);
    } __except (EXCEPTION_EXECUTE_HANDLER) { id = NULL; }
    return id;
}

static int chan_list(void ***items) {
    __try {
        char *list = **(char ***)(g_flBase + (CHANLIST_VA - IMG_BASE));
        *items = *(void ***)(list + 8);
        int n = *(int *)(list + 0x10);
        return n < 0 ? 0 : (n > MAX_CH ? MAX_CH : n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { *items = NULL; return 0; }
}

static int chan_list_filtered(void ***items) {
    __try {
        char *list = **(char ***)(g_flBase + (CHANFILT_VA - IMG_BASE));
        *items = *(void ***)(list + 8);
        int n = *(int *)(list + 0x10);
        return n < 0 ? 0 : (n > MAX_CH ? MAX_CH : n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { *items = NULL; return 0; }
}

static uint64_t fnv64(const unsigned char *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h ? h : 1;
}

typedef int (*flpev_t)(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end);
static int flp_walk(const unsigned char *d, size_t n, flpev_t cb, void *ctx);

// ---- each person's plugin windows inside saved states ----
// FL saves a plugin's window with the plugin: in the plugin record (event 212) flags +16 bit 0 =
// editor open, +36 / +40 = editor x / y, +44 / +48 = its width / height; a VST wrapper (event 201
// "Fruity Wrapper") also keeps its editor size in record 2 of its data (event 213, bytes 1..8). That is
// one person's view, so it must not count as a change, and loading someone's state must not open, close,
// move or resize our windows.
typedef struct { unsigned char *rec, *wrap; int wrapper; } WinBytes;
static int winbytes_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    WinBytes *w = (WinBytes *)ctx;
    (void)at; (void)end;
    if (id == 201) w->wrapper = n >= 28 && memcmp(p, L"Fruity Wrapper", 28) == 0;
    else if (id == 212 && n >= 52 && !w->rec) w->rec = (unsigned char *)p;
    else if (id == 213 && w->wrapper && !w->wrap) {
        size_t o = 4;                                         // 4-byte header, then [u32 id][u64 length][data]
        while (o + 12 <= n) {
            uint32_t rid = *(const uint32_t *)(p + o);
            uint64_t ln = *(const uint64_t *)(p + o + 4);
            if (ln > n - o - 12) break;
            if (rid == 2 && ln >= 9) { w->wrap = (unsigned char *)p + o + 13; break; }
            o += 12 + (size_t)ln;
        }
    }
    return 1;
}
static void winbytes_find(unsigned char *d, size_t n, WinBytes *w) { memset(w, 0, sizeof(*w)); flp_walk(d, n, winbytes_cb, w); }
// Before loading someone's state: our own window bytes (from own, our current save) go in; with
// nothing of ours to keep, the editor stays closed.
static void winbytes_keep(unsigned char *d, size_t n, unsigned char *own, size_t on) {
    WinBytes a, b;
    winbytes_find(d, n, &a);
    if (own) winbytes_find(own, on, &b); else memset(&b, 0, sizeof(b));
    if (a.rec) a.rec[16] = (unsigned char)((a.rec[16] & ~1) | (b.rec ? b.rec[16] & 1 : 0));
    if (a.rec && b.rec) memcpy(a.rec + 36, b.rec + 36, 16);
    if (a.wrap && b.wrap) memcpy(a.wrap, b.wrap, 8);
}

// Hash of a saved .fst without its window bytes, skipping the 14-byte "FLhd" header: it embeds the
// project's channel count, which would make every unit look changed on add/delete.
static uint64_t state_hash(const unsigned char *d, size_t n) {
    unsigned char *c;
    WinBytes w;
    uint64_t h;
    if (n <= 14 || memcmp(d, "FLhd", 4) != 0 || (c = (unsigned char *)malloc(n)) == NULL) return fnv64(d, n);
    memcpy(c, d, n);
    winbytes_find(c, n, &w);
    if (w.rec) { w.rec[16] &= (unsigned char)~1; w.rec[17] &= (unsigned char)~1; memset(w.rec + 36, 0, 16); }   // +17 bit 0: set by the first open
    if (w.wrap) memset(w.wrap, 0, 8);
    h = fnv64(c + 14, n - 14);
    free(c);
    return h;
}

static unsigned char *read_file(const char *path, size_t *n) {
    FILE *f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || !f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *buf = (unsigned char *)malloc(sz > 0 ? sz : 1);
    *n = fread(buf, 1, sz > 0 ? sz : 0, f);
    fclose(f);
    return buf;
}

static char *tmp_path(const char *tag) {
    char *p = (char *)malloc(MAX_PATH);
    sprintf_s(p, MAX_PATH, "%s\\%s_%ld.fst", g_tmpDir, tag, InterlockedIncrement(&g_tmpSeq));
    return p;
}

// Save a unit's full state with FL's preset saver. Main thread only.
// Returns malloc'd bytes (caller frees) or NULL (empty slot / failure).
static unsigned char *unit_save(int unit, int a, int b, size_t *n) {
    void *obj = unit_obj(unit, a, b);
    if (!obj) return NULL;
    if (unit == U_FX && !plugin_inst(obj)) return NULL;     // never save an empty slot
    char path[MAX_PATH];
    sprintf_s(path, sizeof(path), "%s\\snap.fst", g_tmpDir);
    DeleteFileA(path);
    wchar_t *w = dstr_new(path);
    int r = -1;
    __try { r = g_savePreset(w, unit_mask(unit), obj, 1); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("SAVE faulted unit=%d %d/%d", unit, a, b); r = -1; }
    dstr_free(w);
    if (r != 0) return NULL;
    return read_file(path, n);
}

static void b64enc(const unsigned char *in, int n, char *out);

// Serialize {"unit":"ch","ch":i | "unit":"fx","trk":t,"slot":s, "data":"<b64>"} fields.
static char *unit_json_fields(int unit, int a, int b, const unsigned char *data, size_t n) {
    size_t cap = 96 + (n + 2) / 3 * 4 + 1;
    char *j = (char *)malloc(cap);
    int o = unit == U_CH ? sprintf_s(j, cap, "\"unit\":\"ch\",\"ch\":%d,\"data\":\"", a)
                         : sprintf_s(j, cap, "\"unit\":\"fx\",\"trk\":%d,\"slot\":%d,\"data\":\"", a, b);
    b64enc(data, (int)n, j + o);
    strcat_s(j, cap, "\"");
    return j;
}

// key: the plugin lock the op is sent under (NULL = none); the server drops it if a peer holds it.
static void send_unit(const char *kind, int unit, int a, int b, const unsigned char *data, size_t n, const char *key) {
    char *f = unit_json_fields(unit, a, b, data, n);
    size_t cap = strlen(f) + 128;
    char *m = (char *)malloc(cap);
    if (key) sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"%s\",\"key\":\"%s\",%s}}", kind, key, f);
    else sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"%s\",%s}}", kind, f);
    ws_send_samples(m, data, n);         // lists (and uploads) the samples the state uses
    free(f);
    slog_unit(strcmp(kind, "chan.add") ? "changed" : "added", unit, a, b, data, n, 0);
    logmsg("PLUG sent %s unit=%s %d/%d (%zu bytes)", kind, unit == U_CH ? "ch" : "fx", a, b, n);
}

static HWND form_hwnd(void *obj);

// Some plugins save different bytes each time with nobody touching them (many Soundtoys, ElectraX, Hive), and
// "someone is using FL" is not "someone is using this plugin". So a change the sweep finds in a plugin whose
// window the user is not in has to look the same twice before it goes out: drift never does.
static int sweep_may_send(Unit *u, uint64_t h, int inWindow) {
    if (inWindow || u->seen == h) { u->seen = 0; return 1; }
    if (!u->seen) u->recheckAt = GetTickCount() + SETTLE_ACT_MS;   // once: a drifting one waits for the sweep
    u->seen = h;
    return 0;
}

enum { LOAD_ZEN_RETRY = 2 };
static int is_zenology(const unsigned char *d, size_t n);
static void plug_reload(int unit, int a, int b, int retry);
static int zen_retry(Unit *u, uint64_t current, int edited) {
    uint64_t before = u->zenBefore;
    u->zenBefore = 0;
    return before && before == current && !edited;
}

static void do_snap(const QItem *it) {
    Unit *u = unit_ptr(it->unit, it->a, it->b);
    size_t n = 0;
    if (!u) return;
    unsigned char *d = unit_save(it->unit, it->a, it->b, &n);
    if (!d) return;
    uint64_t h = state_hash(d, n);
    DWORD now = GetTickCount();
    // Provenance: a state goes out only if the local user did something since this
    // unit's baseline. Some plugins (Serum) never save byte-identical state twice;
    // without this gate that drift ping-pongs full reloads between the peers.
    int userSince = g_lastInput && (LONG)(g_lastInput - u->baseAt) > 0;
    int send = 0;
    char key[32];
    // A cold start can finish after the next preset load. Keep the agreed bytes until
    // the settled save, and retry once only if FL still saves the exact previous state.
    if (u->zenBefore && !userSince && u->baselineAt &&
        (it->mode == SNAP_SWEEP || it->mode == SNAP_BASELINE)) { free(d); return; }
    if (u->zenBefore && zen_retry(u, h, userSince || it->mode != SNAP_BASELINE || u->inst != plugin_inst(unit_obj(it->unit, it->a, it->b)))) {
        free(d);
        plug_reload(it->unit, it->a, it->b, 1);
        return;
    }
    switch (it->mode) {
    case SNAP_SWEEP:
    case SNAP_IF_DIFF:
        if (u->hash && h != u->hash) {
            plug_diff_log(it->unit, it->a, it->b, d, n);
            if (u->baselineAt) logmsg("PLUG remote change absorbed unit=%s %d/%d", it->unit == U_CH ? "ch" : "fx", it->a, it->b);
            else if (userSince) send = 1;
            else logmsg("PLUG drift absorbed unit=%s %d/%d (no local input)", it->unit == U_CH ? "ch" : "fx", it->a, it->b);
        }
        break;
    case SNAP_FORCE:   send = 1; break;   // identity changed: always
    case SNAP_ADD:     send_unit("chan.add", it->unit, it->a, it->b, d, n, NULL); break;
    default: break;
    }
    if (send && it->mode == SNAP_SWEEP) {
        HWND form = form_hwnd(unit_obj(it->unit, it->a, it->b)), at = g_focusHwnd;
        if (!sweep_may_send(u, h, form && (at == form || IsChild(form, at)))) { free(d); return; }   // baseline stays
    }
    if (send) {
        if (!plug_lock_send(it->unit, it->a, it->b, key, sizeof(key))) {
            // someone else is editing this plugin: put back the state everyone agreed on
            free(d);
            plug_revert_state(it->unit, it->a, it->b);
            return;
        }
        send_unit("plug.state", it->unit, it->a, it->b, d, n, key);
    }
    plug_agreed_set(it->unit, it->a, it->b, d, n);
    u->hash = h;
    u->seen = 0;
    u->baseAt = now;
    free(d);
}

static void write_bytes(const char *path, const unsigned char *d, size_t n) {
    FILE *f = NULL;
    if (fopen_s(&f, path, "wb") == 0 && f) { fwrite(d, 1, n, f); fclose(f); }
}

static void do_load(const QItem *it) {
    Unit *u = unit_ptr(it->unit, it->a, it->b);
    void *obj = unit_obj(it->unit, it->a, it->b);
    if (!u || !obj) { if (u) u->suppressUntil = GetTickCount(); logmsg("LOAD: no target unit=%d %d/%d", it->unit, it->a, it->b); return; }
    size_t n = 0;
    unsigned char *in = read_file(it->path, &n);
    uint64_t hin = in ? state_hash(in, n) : 0;
    if (in) plug_agreed_set(it->unit, it->a, it->b, in, n);   // what a plugin-lock revert restores
    if (in) slog_unit("received", it->unit, it->a, it->b, in, n, 1);
    // skip units that are already identical: a reload costs seconds, and some plugins crash on one
    {
        size_t m = 0;
        unsigned char *own = unit_save(it->unit, it->a, it->b, &m);
        uint64_t hown = own ? state_hash(own, m) : 0;
        u->zenBefore = it->unit == U_CH && it->mode != LOAD_ZEN_RETRY && in && own && hin != hown &&
                       is_zenology(in, n) && is_zenology(own, m) ? hown : 0;
        if (in) {
            winbytes_keep(in, n, own, m);                     // our windows stay as they are
            write_bytes(it->path, in, n);
        }
        free(own);
        free(in);
        if (hown && hown == hin) { u->hash = hown; u->suppressUntil = GetTickCount(); return; }
    }
    u->identAt = 0; u->lastAct = 0; u->burst = 0;
    // before the load: FL can die inside it, and then "applied" never shows
    logmsg("PLUG loading unit=%s %d/%d (%zu bytes)", it->unit == U_CH ? "ch" : "fx", it->a, it->b, n);
    wchar_t *w = dstr_new(it->path);
    int r = -1;
    __try { r = g_loadPreset(w, unit_mask(it->unit), obj, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("LOAD faulted unit=%d %d/%d", it->unit, it->a, it->b); }
    dstr_free(w);
    if (r < 0) u->zenBefore = 0;
    u->inst = plugin_inst(obj);                 // ours: the structure scan must not report it back
    // The load moved this unit's params; take them as the new truth right away
    // (instead of ignoring local edits for seconds), plus a short window for
    // plugins that update params asynchronously after a state load.
    {
        int i, k = 0, un, ua, ub;
        for (i = 0; i < g_nslot; i++) {
            Slot *s = &g_slots[i];
            if (!unit_of_id(s->id, &un, &ua, &ub) || un != it->unit || ua != it->a || ub != it->b) continue;
            EnterCriticalSection(&g_slotLock);
            s->last = read_value(s->id);
            InterlockedIncrement(&s->gen);
            LeaveCriticalSection(&g_slotLock);
            k++;
        }
        DWORD now = GetTickCount();
        u->suppressUntil = now + SUPPRESS_MS;
        u->absorbUntil = now + ABSORB_MS;
        u->baseAt = now;
        u->baselineAt = now + REBASE_MS;
        (void)k;
    }
    logmsg("PLUG applied unit=%s %d/%d ret=%d", it->unit == U_CH ? "ch" : "fx", it->a, it->b, r);
}

static void units_shift_after_delete(int idx, int n) {
    int i;
    for (i = idx; i + 1 < n && i + 1 < MAX_CH; i++) g_chU[i] = g_chU[i + 1];
    if (n - 1 >= 0 && n - 1 < MAX_CH) memset(&g_chU[n - 1], 0, sizeof(Unit));
    for (i = idx; i < MAX_CH; i++) {
        g_chanPlugN[i] = 0;          // param ranges re-probed by rescan
        g_chU[i].hash = 0;           // saved state is index-dependent: re-baseline, don't send
    }
    plug_agreed_reset(1, 0);
    InterlockedIncrement(&g_structGen);
}

static void known_from_list(void) {
    void **items; int n = chan_list(&items), i;
    for (i = 0; i < n; i++) g_chKnown[i] = items[i];
    g_nChKnown = n;
}

static void do_addch(const QItem *it) {
    void **items; int n = chan_list(&items);
    // A different count means both people added a channel before seeing the other's. Keep both: add it at
    // the end (notes must never point at a channel that isn't there), and the host resends its project,
    // which puts everyone in the same order.
    // shortcut: notes written into the new channel in that ~1 s can land on the other one; the host's copy wins.
    int clash = n != it->a;
    if (n >= MAX_CH) { logmsg("chan.add: the rack is full"); return; }
    void *obj = NULL;
    __try { obj = g_addChannel(-1, 0, 1); } __except (EXCEPTION_EXECUTE_HANDLER) { obj = NULL; }
    if (!obj) { logmsg("chan.add: AddChannel failed"); return; }
    known_from_list();
    memset(&g_chU[n], 0, sizeof(Unit));
    g_chU[n].absorbUntil = GetTickCount() + SUPPRESS_MS + SETTLE_IDENT_MS;
    logmsg("CHAN added index %d (remote)", n);
    enqueue_unit(T_LOAD, U_CH, n, 0, 0, it->path);    // load its plugin on a later tick
    if (clash && g_isLeader) {
        int i;
        // our own not-yet-sent adds are in the project: sending them too would add them twice
        for (i = 0; i < n && i < MAX_CH; i++) g_chU[i].addAt = 0;
        logmsg("CHAN added at the same time by two people (theirs %d, ours %d): resending the project", it->a, n);
        enqueue_unit(T_PROJSNAP, 0, 0, 0, 0, NULL);
    }
}

static void playlist_refresh(void);

static void do_delch(const QItem *it) {
    void **items; int n = chan_list(&items);
    if (it->a < 0 || it->a >= n) { logmsg("chan.del: index %d out of range (%d)", it->a, n); return; }
    __try { g_delChannel((unsigned)it->a, 0, DELCHAN_FLAGS); } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("chan.del faulted"); }
    playlist_refresh();      // before FL repaints: its drawn-clip list may name the channel that is gone
    units_shift_after_delete(it->a, n);
    known_from_list();
    notes_rebaseline();
    logmsg("CHAN deleted index %d (remote)", it->a);
    slog("their removal of channel %d applied", it->a + 1);
}

// Channels changed places: carry each channel's unit bookkeeping (plugin identity etc.)
// along to its new index. Saved channel state embeds the index, so moved channels
// re-baseline their hash silently; their param ranges are re-probed and every param
// is re-read without being sent (g_structGen) -- the values moved with the channels.
static void units_permute(const int *from, int n) {
    static Unit old[MAX_CH];
    int i;
    memcpy(old, g_chU, sizeof(Unit) * (size_t)n);
    for (i = 0; i < n; i++) {
        g_chU[i] = old[from[i]];
        if (from[i] != i) {
            g_chU[i].hash = 0; g_chU[i].identAt = 0; g_chU[i].lastAct = 0; g_chU[i].burst = 0;
            g_chanPlugN[i] = 0;
        }
    }
    plug_agreed_reset(1, 0);
    InterlockedIncrement(&g_structGen);
}

// Remove the effect from a mixer slot the way FL's slot menu "Delete" does: load the
// "(delete) effect" preset into it. Main thread.
static void do_fxclear(const QItem *it) {
    Unit *u = unit_ptr(U_FX, it->a, it->b);
    void *obj = fx_obj(it->a, it->b);
    if (!u || !obj || !plugin_inst(obj)) return;              // already empty
    wchar_t *w = dstr_new(g_fxDeletePreset);
    int r = -1;
    __try { r = g_loadPreset(w, MASK_FX, obj, 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("FX clear faulted %d/%d", it->a, it->b); }
    dstr_free(w);
    memset(u, 0, sizeof(Unit));
    plug_agreed_set(U_FX, it->a, it->b, NULL, 0);
    u->inst = plugin_inst(obj);
    u->absorbUntil = GetTickCount() + ABSORB_MS;
    logmsg("PLUG cleared fx %d/%d (remote) ret=%d%s", it->a, it->b, r, u->inst ? " BUT SLOT STILL OCCUPIED" : "");
}

// Join: slots the leader has empty (absent from plug.full) must be empty here too.
static void do_fxsync(const QItem *it) {
    const unsigned char *keep = (const unsigned char *)it->order;
    int t, s, n = 0, nm = mix_count();
    for (t = 0; t < nm; t++)
        for (s = 0; s < MAX_FX_SLOTS; s++) {
            if (keep[t * MAX_FX_SLOTS + s] || !plugin_inst(fx_obj(t, s))) continue;
            enqueue_unit(T_FXCLEAR, U_FX, t, s, 0, NULL);
            n++;
        }
    if (n) logmsg("PLUG join: clearing %d effect slots the leader has empty", n);
}

static int index_of(void **list, int n, void *o) {
    int i;
    for (i = 0; i < n; i++) if (list[i] == o) return i;
    return -1;
}

// Remote reorder: rebuild the peer's order with FL's own "move selected up", one
// channel at a time (select only it, move, repeat), then restore our selection.
// Works on the rack's filter-group list like FL does; channels outside the group
// must stay where they are.
static void do_order(const QItem *it) {
    int n = it->order[0], i, j, steps = 0;
    const int *from = it->order + 1;
    void **items, **filt;
    static void *M[MAX_CH], *T[MAX_CH], *D[MAX_CH];
    static unsigned char sel[MAX_CH];
    int nm = chan_list(&items);
    if (!items || nm != n || g_nChKnown != n) { logmsg("chan.order: have %d channels (known %d), peer %d; skipped", nm, g_nChKnown, n); return; }
    {
        unsigned char seen[MAX_CH] = { 0 };
        for (i = 0; i < n; i++) {
            if (from[i] < 0 || from[i] >= n || seen[from[i]]) { logmsg("chan.order: not a permutation; skipped"); return; }
            seen[from[i]] = 1;
        }
    }
    for (i = 0; i < n; i++) { M[i] = items[i]; T[i] = items[from[i]]; }
    int nf = chan_list_filtered(&filt), nd = 0;
    if (!filt) return;
    for (i = 0; i < n; i++) {
        int inF = index_of(filt, nf, M[i]) >= 0;
        if (!inF && T[i] != M[i]) { logmsg("chan.order: channel %d is outside the rack's filter group; skipped", i); return; }
        if (index_of(filt, nf, T[i]) >= 0) D[nd++] = T[i];
    }
    if (nd != nf) { logmsg("chan.order: filter list mismatch (%d vs %d); skipped", nd, nf); return; }
    void *obj = NULL; int arg = -1;
    __try {
        obj = **(void ***)(g_flBase + (MOVEOBJ_VA - IMG_BASE));
        arg = **(int **)(g_flBase + (MOVEARG_VA - IMG_BASE));
        for (i = 0; i < n; i++) sel[i] = *((unsigned char *)M[i] + CH_SELECTED);
        for (i = 0; i < nd; i++) {
            nf = chan_list_filtered(&filt);
            j = index_of(filt, nf, D[i]);
            while (j > i) {
                int k, j2;
                for (k = 0; k < nf; k++) *((unsigned char *)filt[k] + CH_SELECTED) = (unsigned char)(k == j);
                g_moveChans(obj, MOVE_UP, arg, MOVE_FLAGS);
                steps++;
                nf = chan_list_filtered(&filt);
                j2 = index_of(filt, nf, D[i]);
                if (j2 != j - 1) { logmsg("chan.order: move did not take (%d -> %d); stopping", j, j2); i = nd; break; }
                j = j2;
            }
        }
        for (i = 0; i < n; i++) *((unsigned char *)M[i] + CH_SELECTED) = sel[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("chan.order faulted after %d moves", steps); }
    nm = chan_list(&items);
    int ok = nm == n;
    for (i = 0; ok && i < n; i++) ok = items[i] == T[i];
    if (ok) units_permute(from, n);
    else {
        // out of step with the peer's order: keep our bookkeeping consistent with what FL has
        for (i = 0; i < nm; i++) { g_chU[i].hash = 0; g_chU[i].inst = plugin_inst(items[i]); g_chanPlugN[i] = 0; }
        plug_agreed_reset(1, 0);
        InterlockedIncrement(&g_structGen);
    }
    known_from_list();
    notes_rebaseline();
    logmsg("CHAN reordered (remote): %d moves, %s", steps, ok ? "order matches" : "ORDER MISMATCH");
}

// Channels added in the middle of the rack (a sample dropped between two, a clone): from[i] = where channel i
// was before, -1 if new. 0 if it wasn't only that.
static int rack_inserted(void **now, int n, void **was, int nw, int *from) {
    int i, j = 0;
    for (i = 0; i < n; i++) from[i] = j < nw && now[i] == was[j] ? j++ : -1;
    return n > nw && j == nw;
}

// Compare FL's channel list and plugin instances with what we knew.
static void do_struct(void) {
    if (mix_count() != g_mixSeen) return;    // effects have moved: do_mixtracks re-reads them, nothing is compared
    void **items; int n = chan_list(&items), i, t, s;
    DWORD now = GetTickCount();
    if (!items) return;
    if (g_nChKnown < 0) {
        known_from_list();
        for (i = 0; i < n; i++) g_chU[i].inst = plugin_inst(items[i]);
        for (t = 0; t < mix_count(); t++)
            for (s = 0; s < MAX_FX_SLOTS; s++) g_fxU[t][s].inst = plugin_inst(fx_obj(t, s));
        return;
    }
    if (g_nChKnown > 0) {
        // Every known channel gone (project load/new/close): not a series of deletes.
        int k, j, common = 0;
        for (k = 0; k < g_nChKnown && !common; k++)
            for (j = 0; j < n; j++) if (items[j] == g_chKnown[k]) { common = 1; break; }
        if (!common) { proj_begin("channel list replaced"); return; }
    }
    if (closing_now()) return;
    int prefixSame = 1;
    for (i = 0; i < n && i < g_nChKnown; i++) if (items[i] != g_chKnown[i]) { prefixSame = 0; break; }
    if (n > g_nChKnown && prefixSame) {
        for (i = g_nChKnown; i < n; i++) {
            memset(&g_chU[i], 0, sizeof(Unit));
            g_chU[i].addAt = now;
            logmsg("CHAN appended locally: index %d", i);
        }
        known_from_list();
    } else if (n != g_nChKnown || !prefixSame) {
        // find deleted channels (known objects no longer in the list), highest index first
        int k, j, deleted = 0;
        for (k = g_nChKnown - 1; k >= 0; k--) {
            for (j = 0; j < n && items[j] != g_chKnown[k]; j++) {}
            if (j == n) {
                char m[96];
                sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"chan.del\",\"ch\":%d}}", k);
                ws_send(m);
                logmsg("CHAN deleted locally: index %d (sent)", k);
                slog("removed channel %d", k + 1);
                units_shift_after_delete(k, g_nChKnown - deleted);
                deleted++;
            }
        }
        if (!deleted && n == g_nChKnown) {
            // Reorder (move up/down, sort): send the permutation; the peer replays it
            // with FL's own move, so channels keep their state and params as they travel.
            int from[MAX_CH], moved = 0, ok = 1;
            char m[64 + MAX_CH * 5];
            int len = sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"chan.order\",\"n\":%d,\"from\":[", n);
            for (i = 0; i < n; i++) {
                for (j = 0; j < n && g_chKnown[j] != items[i]; j++) {}
                if (j == n) { ok = 0; break; }
                from[i] = j;
                if (j != i) moved++;
                len += sprintf_s(m + len, sizeof(m) - len, "%s%d", i ? "," : "", j);
            }
            if (ok) {
                strcat_s(m, sizeof(m), "]}}");
                ws_send(m);
                units_permute(from, n);
                logmsg("CHAN list reordered locally: %d channels moved (sent chan.order)", moved);
                slog("moved %d channels in the rack", moved);
            } else logmsg("CHAN list reordered with unknown channels; not synced");
            known_from_list();
        } else if (!deleted) {
            static int from[MAX_CH];
            if (n <= MAX_CH && rack_inserted(items, n, g_chKnown, g_nChKnown, from)) {
                // each unit moves up with its channel, so no channel gets its neighbour's plugin state
                for (i = n - 1; i >= 0; i--) {
                    if (from[i] >= 0) g_chU[i] = g_chU[from[i]];
                    else {
                        memset(&g_chU[i], 0, sizeof(Unit));
                        // a member sends it as an add: the host appends it, sees the racks differ and resends its project
                        if (!g_isLeader) g_chU[i].addAt = now;
                    }
                    g_chU[i].inst = plugin_inst(items[i]);
                    g_chU[i].hash = 0;
                    g_chanPlugN[i] = 0;
                }
                plug_agreed_reset(1, 0);
                logmsg("CHAN inserted in the middle of the rack (%d -> %d)", g_nChKnown, n);
            } else logmsg("CHAN list changed in an unsupported way (count %d -> %d)", g_nChKnown, n);
            if (g_isLeader) enqueue_unit(T_PROJSNAP, 0, 0, 0, 0, NULL);     // everyone takes the host's rack
        }
        known_from_list();
        notes_rebaseline();          // the peer replays the same structural change
        InterlockedIncrement(&g_structGen);
    }
    // plugin identity (add/replace) per channel and mixer slot
    for (i = 0; i < n; i++) {
        void *inst = plugin_inst(items[i]);
        Unit *u = &g_chU[i];
        if (inst != u->inst) {
            u->inst = inst;
            if (now < u->absorbUntil || u->addAt) continue;
            if (inst) { u->identAt = now; logmsg("PLUG identity changed: ch %d", i); }
        }
    }
    int nm = mix_count(), gone = 0;
    for (t = 0; t < nm; t++)
        for (s = 0; s < MAX_FX_SLOTS; s++)
            if (g_fxU[t][s].inst && !plugin_inst(fx_obj(t, s)) && now >= g_fxU[t][s].absorbUntil) gone++;
    if (gone >= PROJ_FX_MASS) { proj_begin("many effects removed at once"); return; }
    for (t = 0; t < nm; t++)
        for (s = 0; s < MAX_FX_SLOTS; s++) {
            Unit *u = &g_fxU[t][s];
            void *inst = plugin_inst(fx_obj(t, s));
            if (inst == u->inst) continue;
            void *was = u->inst;
            u->inst = inst;
            if (now < u->absorbUntil) continue;
            if (inst) { u->identAt = now; logmsg("PLUG identity changed: fx %d/%d", t, s); }
            else if (was) {
                char m[112];
                sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"fx.clear\",\"trk\":%d,\"slot\":%d}}", t, s);
                ws_send(m);
                u->identAt = 0; u->lastAct = 0; u->hash = 0;
                plug_agreed_set(U_FX, t, s, NULL, 0);
                logmsg("PLUG removed from fx %d/%d (sent fx.clear)", t, s);
                slog("removed the plugin on mixer track %d slot %d", t, s + 1);
            }
        }
}

// Leader: every unit's state, then the param values (join / project load).
static void do_full(void) {
    void **items; int n = chan_list(&items), i, t, s, cnt = 0;
    size_t cap = 256, len;
    char *m = (char *)malloc(cap);
    len = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"plug.full\",\"nch\":%d,\"items\":[", n);
    for (i = 0; i < n + mix_count() * MAX_FX_SLOTS; i++) {
        int unit = i < n ? U_CH : U_FX;
        int a = i < n ? i : (i - n) / MAX_FX_SLOTS, b = i < n ? 0 : (i - n) % MAX_FX_SLOTS;
        size_t dn = 0;
        unsigned char *d = unit_save(unit, a, b, &dn);
        if (!d) continue;
        Unit *u = unit_ptr(unit, a, b);
        if (u) u->hash = state_hash(d, dn);
        char *f = unit_json_fields(unit, a, b, d, dn);
        free(d);
        size_t fl = strlen(f);
        if (len + fl + 8 > cap) { cap = (len + fl + 8) * 2; m = (char *)realloc(m, cap); }
        len += sprintf_s(m + len, cap - len, "%s{%s}", cnt ? "," : "", f);
        free(f);
        cnt++;
    }
    if (len + 8 > cap) { cap = len + 8; m = (char *)realloc(m, cap); }
    strcat_s(m, cap, "]}}");
    ws_send(m);
    free(m);
    logmsg("PLUG full state sent: %d channels, %d units", n, cnt);
    (void)t; (void)s;
    send_notes_full();
    send_full_state();
}

// ---------------- notes ----------------
// Unit = one pattern (all channels' notes in it). Detection hashes every pattern's
// note array from the poll thread (SEH-guarded, no lock: a torn read just shows up as
// a change that settles); snapshots and applies run on the main thread under FL's own
// note lock, so the audio thread never sees a half-replaced pattern.
static uint64_t g_patHash[MAX_PAT];       // last state sent or applied (0 = no notes)
static uint64_t g_patSeen[MAX_PAT];       // last state the scanner saw
static DWORD    g_patChangedAt[MAX_PAT];  // when g_patSeen last moved (0 = settled/handled)
static volatile DWORD g_patSuppress[MAX_PAT];
static volatile LONG g_notesReady = 0;    // baseline taken

#define NOTES_SCAN_MS   100
#define NOTES_SETTLE_MS 250     // a drag rewrites notes every frame: send once it stops
#define NOTES_BULK      8       // this many patterns changing at once = project load, not an edit

// Hash of note records with the selection bit masked out: selecting is not an edit.
static uint64_t notes_fnv(const unsigned char *p, unsigned n) {
    uint64_t h = 1469598103934665603ull;
    size_t i, len = (size_t)n * NOTE_SIZE;
    for (i = 0; i < len; i++) {
        unsigned char b = p[i];
        if (i % NOTE_SIZE == NOTE_SEL_OFS) b &= (unsigned char)~NOTE_SEL_BIT;
        h ^= b; h *= 1099511628211ull;
    }
    return h ? h : 1;
}

static void notes_clear_sel(unsigned char *d, unsigned n) {
    unsigned i;
    for (i = 0; i < n; i++) d[(size_t)i * NOTE_SIZE + NOTE_SEL_OFS] &= (unsigned char)~NOTE_SEL_BIT;
}

static char *pat_notes_arr(int p) {
    char *tbl = *(char **)(g_flBase + (PATARR_VA - IMG_BASE));
    return *(char **)(tbl + (size_t)p * PAT_STRIDE + PAT_NOTES);
}

static uint64_t notes_hash(int p) {
    __try {
        char *a = pat_notes_arr(p);
        if (!a) return 0;
        unsigned n = *(unsigned *)(a + NOTES_COUNT);
        if (!n) return 0;
        if (n > 1000000) return 1;
        return notes_fnv(*(unsigned char **)(a + NOTES_DATA), n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}

static CRITICAL_SECTION *note_lock(void) { return *(CRITICAL_SECTION **)(g_flBase + (NOTELOCK_VA - IMG_BASE)); }

// Copy of pattern p's note records (main thread, under FL's note lock). *n = count.
static unsigned char *notes_copy(int p, unsigned *n) {
    unsigned char *buf = NULL;
    *n = 0;
    EnterCriticalSection(note_lock());
    __try {
        char *a = pat_notes_arr(p);
        unsigned c = a ? *(unsigned *)(a + NOTES_COUNT) : 0;
        if (c && c <= 1000000) {
            buf = (unsigned char *)malloc((size_t)c * NOTE_SIZE);
            memcpy(buf, *(unsigned char **)(a + NOTES_DATA), (size_t)c * NOTE_SIZE);
            *n = c;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { free(buf); buf = NULL; *n = 0; }
    LeaveCriticalSection(note_lock());
    return buf;
}

// Take the current note state of every pattern as already known (no sends).
static void notes_rebaseline(void) {
    notes_merge_reseed_all();
    int p;
    for (p = 1; p < MAX_PAT; p++) { g_patSeen[p] = g_patHash[p] = notes_hash(p); g_patChangedAt[p] = 0; }
    clips_rebaseline();          // audio clips reference channels: same structural events
    meta_rebaseline();           // channel names/colors move with their channels
    units_capture_all();         // and it is the state a lock conflict reverts to
}

static void redraw_editors(void);

// Replace pattern p's notes with recs[0..n). Main thread. Selection is local: incoming
// selection bits are dropped, and notes this user had selected stay selected when an
// identical note (ignoring the bit) is still there after the replace.
static void timeline_changed(int arr);
static void notes_apply(int p, const unsigned char *recs, unsigned n) {
    unsigned i, j, nold = 0;
    int k;
    unsigned char *in = n ? (unsigned char *)malloc((size_t)n * NOTE_SIZE) : NULL;
    unsigned char *old = NULL;
    if (in) { memcpy(in, recs, (size_t)n * NOTE_SIZE); notes_clear_sel(in, n); }
    at_step("notes_apply: unit_agreed");
    unit_agreed(1, p, in, n);
    at_step("notes_apply: waiting for FL's note lock");
    EnterCriticalSection(note_lock());
    __try {
        at_step("notes_apply: get the pattern's note array");
        char *a = (char *)g_noteArr(p, 1);
        if (a) {
            noteadd_t add = (noteadd_t)(*(void ***)a)[NOTEADD_VSLOT];
            unsigned c = *(unsigned *)(a + NOTES_COUNT);
            if (c && c <= 1000000 && in) {
                old = (unsigned char *)malloc((size_t)c * NOTE_SIZE);
                memcpy(old, *(unsigned char **)(a + NOTES_DATA), (size_t)c * NOTE_SIZE);
                nold = c;
            }
            for (j = 0; j < nold; j++) {
                unsigned char *o = old + (size_t)j * NOTE_SIZE;
                if (!(o[NOTE_SEL_OFS] & NOTE_SEL_BIT)) continue;
                o[NOTE_SEL_OFS] &= (unsigned char)~NOTE_SEL_BIT;
                for (i = 0; i < n; i++) {
                    unsigned char *r = in + (size_t)i * NOTE_SIZE;
                    if (!(r[NOTE_SEL_OFS] & NOTE_SEL_BIT) && memcmp(r, o, NOTE_SIZE) == 0) { r[NOTE_SEL_OFS] |= NOTE_SEL_BIT; break; }
                }
            }
            at_step("notes_apply: delete the old notes");
            for (k = (int)*(unsigned *)(a + NOTES_COUNT) - 1; k >= 0; k--) g_noteDel(a, k, 0);
            at_step("notes_apply: add the new notes");
            {   // never a note on a channel this FL doesn't have (the racks can differ for a moment): FL calls
                // those invalid, and crashed a host that saved the project with one (friend's log, 24 Dec)
                void **items; int nc = chan_list(&items);
                for (i = 0; i < n; i++)
                    if (*(uint16_t *)(in + (size_t)i * NOTE_SIZE + NOTE_GRP_OFS) < nc) add(a, in + (size_t)i * NOTE_SIZE);
                    else logmsg("NOTES pattern %d: a note for a channel this FL doesn't have left out", p);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("NOTES apply faulted pat %d", p); }
    LeaveCriticalSection(note_lock());
    free(old); free(in);
    {
        at_step("notes_apply: refresh the channel grids");
        void **items; int nc = chan_list(&items);
        __try {
            for (k = 0; k < nc; k++) {
                void *grid = *(void **)((char *)items[k] + CH_GRID);
                if (grid) g_gridRefresh(grid);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("NOTES grid refresh faulted"); }
    }
    timeline_changed(-1);
    at_step("notes_apply: redraw the editors");
    redraw_editors();
    at_step("notes_apply: hash the pattern");
    g_patSeen[p] = g_patHash[p] = notes_hash(p);
    g_patChangedAt[p] = 0;
    g_patSuppress[p] = GetTickCount() + NOTES_SETTLE_MS;
    at_step(NULL);
}

static char *notes_json_item(int p, const unsigned char *d, unsigned n) {
    size_t cap = 48 + ((size_t)n * NOTE_SIZE + 2) / 3 * 4 + 1;
    char *j = (char *)malloc(cap);
    int o = sprintf_s(j, cap, "\"pat\":%d,\"data\":\"", p);
    b64enc(d ? d : (const unsigned char *)"", (int)(n * NOTE_SIZE), j + o);
    strcat_s(j, cap, "\"");
    return j;
}

static void do_notesnap(const QItem *it) {
    if (g_notesMerge) { notes_merge_local(it->a); return; }   // merge mode: no locks, a delta
    int p = it->a;
    unsigned n;
    unsigned char *d = notes_copy(p, &n);
    uint64_t h = n ? notes_fnv(d, n) : 0;
    if (d) notes_clear_sel(d, n);
    // per rack channel: lock, send, or put back what someone else is editing
    if (h != g_patHash[p]) grp_local_change(1, p, d, n, 0);
    free(d);
}

static void do_notes(const QItem *it) {
    if (it->unit == 3) { if (g_isLeader && g_notesMerge) notes_merge_send_full(it->a, 0); return; }   // a member asks
    if (it->unit) {                               // merge mode: a delta (1) or the host's full state (2)
        notes_merge_remote(it->a, (const unsigned char *)it->order, (unsigned)it->mode, it->unit == 2);
        return;
    }
    if (it->b) {                                  // one rack channel's notes (notes.part)
        grp_remote_apply(1, it->a, (unsigned)(it->b - 1), (const unsigned char *)it->order, (unsigned)it->mode);
        return;
    }
    if (g_patSeen[it->a] != g_patHash[it->a]) {   // our unsent edit is about to be replaced
        char key[16]; sprintf_s(key, sizeof(key), "pat:%d", it->a); hint_if_held(key);
    }
    notes_apply(it->a, (const unsigned char *)it->order, (unsigned)it->mode);
    logmsg("NOTES applied pattern %d (%d notes)", it->a, it->mode);
}

// Join: patterns the leader has no notes in must be empty here too.
static void do_notesync(const QItem *it) {
    const unsigned char *keep = (const unsigned char *)it->order;
    int p, n = 0;
    for (p = 1; p < MAX_PAT; p++) {
        if (keep[p] || !notes_hash(p)) continue;
        notes_apply(p, NULL, 0);
        n++;
    }
    if (n) logmsg("NOTES join: cleared %d patterns the leader has empty", n);
}

// Leader: every pattern that has notes (join / project load).
static void send_notes_full(void) {
    if (g_notesMerge) { notes_merge_send_all(); return; }
    size_t cap = 256, len;
    char *m = (char *)malloc(cap);
    int p, cnt = 0;
    len = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"notes.full\",\"items\":[");
    for (p = 1; p < MAX_PAT; p++) {
        unsigned n;
        if (!notes_hash(p)) continue;
        unsigned char *d = notes_copy(p, &n);
        g_patSeen[p] = g_patHash[p] = n ? notes_fnv(d, n) : 0;
        if (!n) { free(d); continue; }
        notes_clear_sel(d, n);
        char *f = notes_json_item(p, d, n);
        free(d);
        size_t fl = strlen(f);
        if (len + fl + 8 > cap) { cap = (len + fl + 8) * 2; m = (char *)realloc(m, cap); }
        len += sprintf_s(m + len, cap - len, "%s{%s}", cnt ? "," : "", f);
        free(f);
        cnt++;
    }
    if (len + 8 > cap) { cap = len + 8; m = (char *)realloc(m, cap); }
    strcat_s(m, cap, "]}}");
    ws_send(m);
    free(m);
    logmsg("NOTES full state sent: %d patterns", cnt);
}

static int chan_add_pending(void);

// Poll thread: find patterns whose notes changed locally and have settled.
static void scan_notes(DWORD now) {
    static DWORD last = 0;
    static int pend[MAX_PAT];
    int p, np = 0, i;
    if (now - last < NOTES_SCAN_MS || g_patDepth) return;
    last = now;
    if (!g_notesReady) { notes_rebaseline(); g_notesReady = 1; return; }
    for (p = 1; p < MAX_PAT; p++) {
        uint64_t h = notes_hash(p);
        if (h != g_patSeen[p]) { g_patSeen[p] = h; g_patChangedAt[p] = now; }
        // notes on a new channel must not get there before the channel does: FL on the other side crashes
        if (g_patChangedAt[p] && now - g_patChangedAt[p] >= NOTES_SETTLE_MS && !chan_add_pending()) {
            g_patChangedAt[p] = 0;
            if (g_patSeen[p] != g_patHash[p] && (LONG)(now - g_patSuppress[p]) >= 0) { pend[np++] = p; slog("edited notes in pattern %d", p); }
        }
    }
    if (np >= NOTES_BULK && fl_loading()) {
        // FL is inside an .flp load: never broadcast as edits (project sync sends the whole project).
        // Other loads are caught by proj_begin before notes settle; a big edit (transpose across many
        // patterns) must still go out. Fix found by cashflowbeatz (Rooms 0.2.24).
        for (i = 0; i < np; i++) g_patHash[pend[i]] = g_patSeen[pend[i]];
        logmsg("NOTES bulk change in %d patterns during a load: not sent", np);
        return;
    }
    for (i = 0; i < np; i++) enqueue_unit(T_NOTESNAP, 0, pend[i], 0, 0, NULL);
}

static unsigned char *b64dec(const char *s, size_t n, size_t *outn) {
    unsigned char *out = (unsigned char *)malloc(n / 4 * 3 + 3);
    size_t o = 0, i;
    int acc = 0, bits = 0;
    for (i = 0; i < n; i++) {
        int v = b64val(s[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (unsigned char)((acc >> bits) & 0xff); }
    }
    *outn = o;
    return out;
}

// Parse one {"pat":P,"data":"..."} starting at p; queue its apply. Returns the end or NULL.
static const char *parse_notes_item(const char *p, unsigned char *keep) {
    int pat;
    const char *q = strstr(p, "\"pat\":");
    if (!q) return NULL;
    pat = atoi(q + 6);
    const char *d = strstr(q, "\"data\":\"");
    if (!d) return NULL;
    d += 8;
    const char *e = strchr(d, '"');
    if (!e) return NULL;
    if (pat >= 1 && pat < MAX_PAT) {
        size_t n;
        unsigned char *recs = b64dec(d, (size_t)(e - d), &n);
        QItem it; memset(&it, 0, sizeof(it));
        it.type = T_NOTES; it.a = pat; it.mode = (int)(n / NOTE_SIZE); it.order = (int *)recs;
        enqueue(&it);
        if (keep) keep[pat] = 1;
    }
    return e + 1;
}

// ---------------- playlist clips ----------------
// Unit = the clip list of one arrangement (records = FLP event 233 layout + runtime tail).
// Same scheme as notes: hash from the poll thread, copy/replace on the main thread under
// FL's note lock, then FL's own playlist refresh (what its clip-properties dialog calls).
// Hashes ignore the selection bit and the per-instance clip id, and are order-independent
// (FL orders clips at the same position by insertion, which differs between peers).
static uint64_t g_clipHash = 0, g_clipSeen = 0;
static DWORD    g_clipChangedAt = 0;
static volatile DWORD g_clipSuppress = 0;
static int      g_clipArr = -1;                  // arrangement the baseline belongs to

// FL rewrites a clip's length (record +8) about half a second after the clip was added, on the
// side that added it and on the side that received it. Length-only changes this soon after an apply
// are FL finishing it: taken as agreed, never sent (else they echo back or revert real edits); a real
// edit made in that moment still goes out (grp_local_change, fixup = 1).
// Local clip edits settle longer than notes so that fixup travels with the edit (one send, not two).
#define CLIP_REBASE_MS  1200
#define CLIPS_SETTLE_MS 700
static volatile DWORD g_clipRebaseUntil = 0;

static int clip_cmp(const void *a, const void *b) { return memcmp(a, b, CLIP_SIZE); }

static char *arr_clips(int arr) {
    char *arrs = *(char **)(g_flBase + (ARRS_VA - IMG_BASE));
    if (!arrs || arr < 0 || arr >= (int)*(int64_t *)(arrs - 8)) return NULL;
    char *a = *(char **)(arrs + (size_t)arr * 8);
    return a ? *(char **)(a + ARR_CLIPS) : NULL;
}
static int cur_arr(void) {
    __try { return *(int *)(g_flBase + (ARRCUR_VA - IMG_BASE)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// Masked, sorted copy -> hash. d may be modified (it is a private copy).
static uint64_t clips_fnv(unsigned char *d, unsigned n) {
    unsigned i;
    if (!n) return 0;
    for (i = 0; i < n; i++) {
        unsigned char *r = d + (size_t)i * CLIP_SIZE;
        r[CLIP_SEL_OFS] &= (unsigned char)~CLIP_SEL_BIT;
        memset(r + CLIP_ID_OFS, 0, 4);
    }
    qsort(d, n, CLIP_SIZE, clip_cmp);
    return fnv64(d, (size_t)n * CLIP_SIZE);
}

// Called from the poll thread and the main thread: private buffer per call.
static uint64_t clips_hash(int arr) {
    unsigned char *buf = NULL;
    uint64_t h = 0;
    __try {
        char *ca = arr_clips(arr);
        unsigned n = ca ? *(unsigned *)(ca + CLIPS_COUNT) : 0;
        if (n > 200000) h = 1;
        else if (n) {
            buf = (unsigned char *)malloc((size_t)n * CLIP_SIZE);
            memcpy(buf, *(unsigned char **)(ca + CLIPS_DATA), (size_t)n * CLIP_SIZE);
            h = clips_fnv(buf, n);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { h = 1; }
    free(buf);
    return h;
}

static void clips_rebaseline(void) {
    g_clipArr = cur_arr();
    g_clipSeen = g_clipHash = clips_hash(g_clipArr);
    g_clipChangedAt = 0;
}

// Copy of an arrangement's clips (main thread, under FL's note lock).
static unsigned char *clips_copy(int arr, unsigned *n) {
    unsigned char *buf = NULL;
    *n = 0;
    EnterCriticalSection(note_lock());
    __try {
        char *ca = arr_clips(arr);
        unsigned c = ca ? *(unsigned *)(ca + CLIPS_COUNT) : 0;
        if (c && c <= 200000) {
            buf = (unsigned char *)malloc((size_t)c * CLIP_SIZE);
            memcpy(buf, *(unsigned char **)(ca + CLIPS_DATA), (size_t)c * CLIP_SIZE);
            *n = c;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { free(buf); buf = NULL; *n = 0; }
    LeaveCriticalSection(note_lock());
    return buf;
}

#include "../../../client/engine/pl_drawn.h"

static void playlist_refresh(void) {
    pl_forget_drawn(g_flBase, g_flBase + (PLFORM_VA - IMG_BASE), g_fl.PL_GRID);
    __try {
        void *form = **(void ***)(g_flBase + (PLFORM_VA - IMG_BASE));
        if (form) {
            HWND h = (HWND)(uintptr_t)*(uint32_t *)((char *)form + 0x45c);   // editor form window (ED_HWND)
            ((formfn_t)(g_flBase + (PLREFRESH_VA - IMG_BASE)))(form);
            // the refresh rebuilds FL's clip data but leaves the visible grid as it was: repaint it
            if (h && IsWindow(h)) RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("CLIPS refresh faulted"); }
}

// Replace an arrangement's clips with recs[0..n) (main thread). Selection stays local:
// clips this user had selected stay selected if an identical clip is still there.
static void clips_apply(int arr, const unsigned char *recs, unsigned n) {
    unsigned i, j, nold = 0;
    unsigned char *in = n ? (unsigned char *)malloc((size_t)n * CLIP_SIZE) : NULL;
    unsigned char *old = NULL;
    for (i = 0; i < n; i++) {
        memcpy(in + (size_t)i * CLIP_SIZE, recs + (size_t)i * CLIP_SIZE, CLIP_SIZE);
        in[(size_t)i * CLIP_SIZE + CLIP_SEL_OFS] &= (unsigned char)~CLIP_SEL_BIT;
    }
    unit_agreed(0, arr, in, n);
    EnterCriticalSection(note_lock());
    __try {
        char *ca = arr_clips(arr);
        if (ca) {
            void **vmt = *(void ***)ca;
            clipadd_t add = (clipadd_t)vmt[CLIPADD_VSLOT];
            clippurge_t purge = (clippurge_t)vmt[CLIPPURGE_VSLOT];
            unsigned c = *(unsigned *)(ca + CLIPS_COUNT);
            unsigned char *d = *(unsigned char **)(ca + CLIPS_DATA);
            if (c && c <= 200000) {
                old = (unsigned char *)malloc((size_t)c * CLIP_SIZE);
                memcpy(old, d, (size_t)c * CLIP_SIZE);
                nold = c;
            }
            for (j = 0; j < nold; j++) {
                unsigned char *o = old + (size_t)j * CLIP_SIZE;
                if (!(o[CLIP_SEL_OFS] & CLIP_SEL_BIT)) continue;
                o[CLIP_SEL_OFS] &= (unsigned char)~CLIP_SEL_BIT;
                for (i = 0; i < n; i++) {
                    unsigned char *r = in + (size_t)i * CLIP_SIZE;
                    if (!(r[CLIP_SEL_OFS] & CLIP_SEL_BIT) && memcmp(r, o, CLIP_ID_OFS) == 0 &&
                        memcmp(r + CLIP_ID_OFS + 4, o + CLIP_ID_OFS + 4, CLIP_SIZE - CLIP_ID_OFS - 4) == 0) {
                        r[CLIP_SEL_OFS] |= CLIP_SEL_BIT; break;
                    }
                }
            }
            // FL's own delete: mark every clip deleted, then purge (also frees their resources)
            for (j = 0; j < c && c <= 200000; j++) *(int32_t *)(d + (size_t)j * CLIP_SIZE + CLIP_DEL_OFS) = -1;
            if (c) purge(ca);
            {   // the same for a channel's clips (samples, automation): item < 0x5000 is a rack channel
                void **items; int nc = chan_list(&items);
                for (i = 0; i < n; i++) {
                    uint32_t item = *(const uint32_t *)(in + (size_t)i * CLIP_SIZE + 4);
                    if ((item & 0xFFFFu) == 0x5000u && (item >> 16) < 0x5000u && (int)(item >> 16) >= nc) continue;
                    add(ca, in + (size_t)i * CLIP_SIZE);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("CLIPS apply faulted arr %d", arr); }
    LeaveCriticalSection(note_lock());
    free(old); free(in);
    playlist_refresh();
    timeline_changed(arr);
    if (arr == g_clipArr) { g_clipSeen = g_clipHash = clips_hash(arr); g_clipChangedAt = 0; }
    g_clipSuppress = GetTickCount() + NOTES_SETTLE_MS;
    g_clipRebaseUntil = GetTickCount() + CLIP_REBASE_MS;
}

static void clips_diff_log(const unsigned char *d, unsigned n);

static void do_clipsnap(const QItem *it) {
    unsigned n;
    unsigned char *d = clips_copy(it->a, &n);
    unsigned char *h = n ? (unsigned char *)malloc((size_t)n * CLIP_SIZE) : NULL;
    uint64_t hv;
    unsigned i;
    if (h) memcpy(h, d, (size_t)n * CLIP_SIZE);
    hv = n ? clips_fnv(h, n) : 0;
    free(h);
    if (it->a == g_clipArr && hv != g_clipHash) {
        // mode 1: FL finishing a remote apply (its length fixup is absorbed, real edits still go out)
        clips_diff_log(d, n);
        grp_local_change(0, it->a, d, n, it->mode == 1);
    }
    (void)i;
    free(d);
}

static void do_clips(const QItem *it) {
    if (it->b) {                                  // one playlist track's clips (clips.part)
        grp_remote_apply(0, it->a, (unsigned)(it->b - 1), (const unsigned char *)it->order, (unsigned)it->mode);
        return;
    }
    if (it->a == g_clipArr && g_clipSeen != g_clipHash) {
        char key[16]; sprintf_s(key, sizeof(key), "clips:%d", it->a); hint_if_held(key);
    }
    clips_apply(it->a, (const unsigned char *)it->order, (unsigned)it->mode);
    logmsg("CLIPS applied arrangement %d (%d clips)", it->a, it->mode);
}

// A locally added channel whose chan.add has not been queued yet (poll thread).
static int chan_add_pending(void) {
    int i;
    for (i = 0; i < g_nChKnown && i < MAX_CH; i++) if (g_chU[i].addAt) return 1;
    return 0;
}

// Poll thread: the current arrangement's clips changed locally and settled?
static void scan_clips(DWORD now) {
    static DWORD last = 0;
    int arr;
    uint64_t h;
    if (now - last < NOTES_SCAN_MS || g_patDepth) return;
    last = now;
    arr = cur_arr();
    if (arr != g_clipArr) { clips_rebaseline(); return; }       // switched arrangement: new baseline
    h = clips_hash(arr);
    if (h != g_clipSeen) { g_clipSeen = h; g_clipChangedAt = now; }
    if (g_clipChangedAt && (LONG)(now - g_clipRebaseUntil) < 0) {
        g_clipChangedAt = 0;                                    // FL finishing a remote apply
        if (g_clipSeen != g_clipHash) enqueue_unit(T_CLIPSNAP, 0, arr, 0, 1, NULL);
    } else if (g_clipChangedAt && now - g_clipChangedAt >= CLIPS_SETTLE_MS) {
        // a new automation clip / audio clip channel: its chan.add must go out first
        if (chan_add_pending()) return;
        g_clipChangedAt = 0;
        if (g_clipSeen != g_clipHash && (LONG)(now - g_clipSuppress) >= 0) {
            enqueue_unit(T_CLIPSNAP, 0, arr, 0, 0, NULL);
            slog("edited the playlist");
        }
    }
}

// Inbound notes.part / clips.part (recv thread): {"pat"|"arr":i,"grp":g,"data":"<records of that group>"}
static void on_part(const char *m, int isPat) {
    const char *q = strstr(m, isPat ? "\"pat\":" : "\"arr\":"), *g = strstr(m, "\"grp\":"), *d = strstr(m, "\"data\":\""), *e;
    size_t n;
    int idx, grp;
    if (!q || !g || !d) return;
    idx = atoi(q + 6); grp = atoi(g + 6);
    if (grp < 0 || grp > 0xFFFF || (isPat && (idx < 1 || idx >= MAX_PAT))) return;
    d += 8;
    if (!(e = strchr(d, '"'))) return;
    unsigned char *recs = b64dec(d, (size_t)(e - d), &n);
    QItem it; memset(&it, 0, sizeof(it));
    it.type = isPat ? T_NOTES : T_CLIPS; it.a = idx; it.b = grp + 1;
    it.mode = (int)(n / (isPat ? NOTE_SIZE : CLIP_SIZE)); it.order = (int *)recs;
    enqueue(&it);
}

// Inbound notes.merge / notes.mergefull / notes.mergereq (recv thread): {"pat":p[,"data":"<packed>"]}
static void on_notes_merge(const char *m) {
    const char *q = strstr(m, "\"pat\":"), *d = strstr(m, "\"data\":\""), *e;
    int pat;
    size_t n = 0;
    QItem it; memset(&it, 0, sizeof(it));
    if (!q || (pat = atoi(q + 6)) < 1 || pat >= MAX_PAT) return;
    it.type = T_NOTES; it.a = pat;
    if (strstr(m, "\"kind\":\"notes.mergereq\"")) { it.unit = 3; enqueue(&it); return; }
    if (!d || !(e = strchr(d + 8, '"'))) return;
    it.order = (int *)b64dec(d + 8, (size_t)(e - d - 8), &n);
    it.mode = (int)n;
    it.unit = strstr(m, "\"kind\":\"notes.mergefull\"") ? 2 : 1;
    enqueue(&it);
}

// Inbound clips.set (recv thread).
static void on_clips_set(const char *m) {
    int arr = -1;
    const char *q = strstr(m, "\"arr\":"), *d = strstr(m, "\"data\":\"");
    if (!q || !d) return;
    arr = atoi(q + 6);
    d += 8;
    const char *e = strchr(d, '"');
    if (!e) return;
    size_t n;
    unsigned char *recs = b64dec(d, (size_t)(e - d), &n);
    QItem it; memset(&it, 0, sizeof(it));
    it.type = T_CLIPS; it.a = arr; it.mode = (int)(n / CLIP_SIZE); it.order = (int *)recs;
    enqueue(&it);
}

// ---------------- names, colors, mixer routing ("meta") ----------------
// Small per-entity state: mixer track name + color, mixer track routing (sends on/off +
// level), channel name + color, pattern name + color + length, playlist track name + color
// (every arrangement). Same scheme as notes: hashes from the poll thread, sent once settled,
// applied on the main thread with FL's own setters (the ones its Python API calls). Joins and
// project loads carry all of this in the .flp, so only live edits travel. No locks (renames
// are rare); if both sides change the same thing at once, the leader's value wins.
#define MIXNAME_VA (g_fl.MIXNAME)    // SetMixerTrackName(track, name, 1): also renames linked playlist tracks
#define MIXCOLOR_VA (g_fl.MIXCOLOR)    // SetMixerTrackColor(track record, color)
#define UIUPDATE_VA (g_fl.UIUPDATE)     // UIUpdate(what, 0); 0x18 = mixer (what FL calls after a mixer color)
#define MIXOBJ_VA (g_fl.MIXOBJ)    // global -> var -> mixer object (routing calls take it)
#define SETROUTE_VA (g_fl.SETROUTE)    // SetRoute(mixer, src, dst, on, 1) -> int
#define ROUTEUPD_VA (g_fl.ROUTEUPD)    // RoutingChanged(mixer): after route / send level edits
#define MIX_NAME      0x0c         // mixer track: UnicodeString name ('' = "Insert N")
#define MIX_COLOR     0x04
#define MIX_ROUTE     0x2e4        // + dst*8: int send level (12800 = 100%); +4: byte, 1 = routed
#define MIX_ROUTE_MAX 502
#define CH_NAME       0x50         // channel object: UnicodeString name
#define CH_COLOR      0x78
#define CH_SETNAME_VSLOT  (0x70 / 8)   // channel vmt: SetName(self, name)
#define CH_SETCOLOR_VSLOT (0x78 / 8)   //              SetColor(self, color)
#define PAT_NAME      0x00         // pattern record: UnicodeString name ('' = "Pattern N")
#define PAT_COLOR     0x08
#define PAT_LENGTH    0x10         // int, -1 = automatic
#define PATNAME_VA (g_fl.PATNAME)    // SetPatternName(pattern, name)
#define PATCOLOR_VA (g_fl.PATCOLOR)    // SetPatternColor(pattern, color): also sets the "custom color" flag
#define PATREFRESH_VA (g_fl.PATREFRESH)     // what FL calls on (playlist form +0xd00) after a pattern rename
#define PLFORM_PATS   (g_fl.PLFORM_PATS)
#define PL_TRK_STRIDE 0x114        // arrangement object: playlist track t (1..500) at + t*0x114
#define PL_TRK_NAME   0x24
#define PL_TRK_COLOR  0x2c
#define PL_TRK_MAX    500
#define PLTRACK_VA (g_fl.PLTRACK)    // SetPlaylistTrack(arrangement, track, name, color)
// playlist markers (per arrangement) and the project time signature
#define ARR_MARKERS   0x21c48      // arrangement object: dynamic array of marker records (stride 0x34)
#define MARK_SIZE     0x34         // +0 position, +4 action (8 = time signature), +8 UnicodeString name,
#define MARK_TAIL     0x10         //   +0x10.. plain data (+0x10 numerator, +0x11 denominator)
#define MARK_MAX      4096
#define MARKADD_VA (g_fl.MARKADD)     // MarkerListAdd(&list, pos, name, action, num, den): appends a record
#define MARKTYPE_VA (g_fl.MARKTYPE)     // global -> RTTI of the marker record array (for DynArraySetLength)
#define DYNSETLEN_VA (g_fl.DYNSETLEN)     // Delphi DynArraySetLength(&arr, typeinfo, 1, newLength)
#define MARKREFRESH_VA (g_fl.MARKREFRESH)    // MarkersChanged(playlist form): sort, redraw, time signature from markers
#define PL_MARKSEL    (g_fl.PL_MARKSEL)        // playlist form: index of the marker being edited (-1 = none)
// pattern markers (piano roll): same records, one list per pattern; a pattern's own time signature
// (pattern menu > Time signature) is an action-8 marker at 0 in this list
#define PAT_MARKERS   0x30         // pattern record: dynamic array of marker records
#define MARKSORT_VA (g_fl.MARKSORT)     // MarkerListSort(&list): sort + number them (builds the pattern's +0x38 table)
#define PATLENUPD_VA (g_fl.PATLENUPD)    // UpdatePatternLength(pattern, 0): bar length from the pattern's time signature
#define PATMARKS_VA (g_fl.PATMARKS)    // PatternMarkersChanged(pattern record): redraws the editors showing them
#define SONGLOCK_VA (g_fl.SONGLOCK)    // global: CRITICAL_SECTION* FL holds while editing markers / time signature
#define MODIFIED_VA (g_fl.MODIFIED)    // SetModified(1): project changed
#define TSNUM_VA (g_fl.TSNUM)    // global -> int: project time signature numerator
#define TSDEN_VA (g_fl.TSDEN)    //                                       denominator
#define TSSET_VA (g_fl.TSSET)    // TimeSigFromControls(main form): what the toolbar's time settings call
#define TSCTLS_VA (g_fl.TSCTLS)    // TimeSigToControls(main form): controls from the two globals
#define META_ARR_MAX  8
#define META_MAX      (META_ARR_MAX * 512)
#define META_SCAN_MS  150
#define META_SETTLE_MS 300         // some dialogs rename per keystroke: send once it stops
#define META_BULK     24           // this many entities changing at once = project load / pattern insert
#define META_CONFLICT_MS 1500      // leader: a remote change this soon after our own send of the same thing loses

typedef void (*mixname_t)(int track, const wchar_t *name, uint8_t update);
typedef void (*mixcolor_t)(void *rec, uint32_t color);
typedef void (*uiupdate_t)(int what, uint64_t flag);
typedef int  (*setroute_t)(void *mixer, int src, int dst, int on, int flag);
typedef void (*mixerfn_t)(void *mixer);
typedef void (*chsetname_t)(void *ch, const wchar_t *name);
typedef void (*chsetcolor_t)(void *ch, uint32_t color);
typedef void (*patname_t)(int pat, const wchar_t *name);
typedef void (*patcolor_t)(int pat, uint32_t color);
typedef void (*patrefresh_t)(void *obj, uint8_t a, uint8_t b);
typedef void (*pltrack_t)(void *arr, int track, const wchar_t *name, uint32_t color);
typedef void (*markadd_t)(void *list, int pos, const wchar_t *name, int action, uint8_t num, uint8_t den);
typedef void (*dynsetlen_t)(void *arr, void *typeinfo, int64_t dims, int64_t len);
typedef void (*setmod_t)(int on);
typedef void (*patlenupd_t)(int pat, int flag);

enum { M_MIX, M_ROUTE, M_CHAN, M_PAT, M_PLT, M_MARK, M_TSIG, M_PMARK, M_NTYPES };
static const char *const M_TAG[M_NTYPES] = { "mx", "rt", "ch", "pt", "pl", "mk", "ts", "pm" };
static uint64_t g_mHash[M_NTYPES][META_MAX];   // last state sent or applied
static uint64_t g_mSeen[M_NTYPES][META_MAX];   // last state the scanner saw
static DWORD    g_mAt[M_NTYPES][META_MAX];     // when g_mSeen last moved (0 = settled/handled)
static DWORD    g_mSentAt[M_NTYPES][META_MAX];
static volatile LONG g_metaReady = 0;

static uint64_t fnv_add(uint64_t h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    size_t i;
    for (i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
// Length of a Delphi UnicodeString (NULL = '').
static int ustr_len(const wchar_t *s) {
    int n = s ? *(const int32_t *)((const char *)s - 4) : 0;
    return n < 0 || n > 4096 ? 0 : n;
}
static uint64_t fnv_ustr(uint64_t h, const wchar_t *s) {
    int n = ustr_len(s);
    h = fnv_add(h, &n, 4);
    return n ? fnv_add(h, s, (size_t)n * 2) : h;
}
static int ustr_eq(const wchar_t *cur, const wchar_t *w) {
    int n = ustr_len(cur);
    return n == (int)wcslen(w) && (n == 0 || memcmp(cur, w, (size_t)n * 2) == 0);
}

static int meta_cap(int type) {
    switch (type) {
    case M_MIX: case M_ROUTE: return MAX_MIX;
    case M_CHAN: return MAX_CH;
    case M_PAT: case M_PMARK: return MAX_PAT;
    case M_MARK: return META_ARR_MAX;
    case M_TSIG: return 1;
    default: return META_MAX;
    }
}
static char *mix_rec(int t) { return *(char **)(g_flBase + (MIXARR_VA - IMG_BASE)) + (size_t)t * MIX_STRIDE; }
static char *pat_rec(int p) { return *(char **)(g_flBase + (PATARR_VA - IMG_BASE)) + (size_t)p * PAT_STRIDE; }
static int arr_count(void) {
    __try {
        char *arrs = *(char **)(g_flBase + (ARRS_VA - IMG_BASE));
        int n = arrs ? (int)*(int64_t *)(arrs - 8) : 0;
        return n < 0 ? 0 : (n > META_ARR_MAX ? META_ARR_MAX : n);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static char *arr_obj(int arr) {
    char *arrs = *(char **)(g_flBase + (ARRS_VA - IMG_BASE));
    return *(char **)(arrs + (size_t)arr * 8);
}
// Marker array of an arrangement (Delphi dynamic array: length as int64 at -8).
static char **mark_list(int arr) { return (char **)(arr_obj(arr) + ARR_MARKERS); }
// M_MARK: arrangement i's markers; M_PMARK: pattern i's
static char **marks_of(int type, int i) { return type == M_MARK ? mark_list(i) : (char **)(pat_rec(i) + PAT_MARKERS); }
static int mark_count(const char *a) {
    int64_t n = a ? *(const int64_t *)(a - 8) : 0;
    return n < 0 || n > MARK_MAX ? 0 : (int)n;
}
static int *ts_num(void) { return *(int **)(g_flBase + (TSNUM_VA - IMG_BASE)); }
static int *ts_den(void) { return *(int **)(g_flBase + (TSDEN_VA - IMG_BASE)); }
static CRITICAL_SECTION *song_lock(void) { return *(CRITICAL_SECTION **)(g_flBase + (SONGLOCK_VA - IMG_BASE)); }

// i = arrangement * 512 + track (1..500)
static char *pl_track(int i) {
    char *a = arr_obj(i / 512);
    return a ? a + (size_t)(i % 512) * PL_TRK_STRIDE : NULL;
}
static int meta_valid(int type, int i) {
    switch (type) {
    case M_MIX: case M_ROUTE: return i >= 0 && i < mix_count();
    case M_CHAN: return i >= 0 && i < g_nChKnown;
    case M_PAT: case M_PMARK: return i >= 1 && i < MAX_PAT;
    case M_MARK: return i >= 0 && i < arr_count();
    case M_TSIG: return i == 0;
    default: return i % 512 >= 1 && i % 512 <= PL_TRK_MAX && i / 512 < arr_count();
    }
}

// Hash of one entity's synced fields (0 = absent). Any thread: SEH-guarded unlocked reads
// (a torn read is just a change that settles).
static uint64_t meta_hash(int type, int i) {
    uint64_t h = 1469598103934665603ull;
    if (!meta_valid(type, i)) return 0;
    __try {
        switch (type) {
        case M_MIX: {
            char *r = mix_rec(i);
            h = fnv_add(h, r + MIX_COLOR, 4);
            h = fnv_ustr(h, *(wchar_t **)(r + MIX_NAME));
            break; }
        case M_ROUTE: {
            char *r = mix_rec(i);
            int d, nm = mix_count();
            for (d = 0; d < nm && d < MIX_ROUTE_MAX; d++) {
                unsigned char on = (unsigned char)r[MIX_ROUTE + d * 8 + 4];
                h = fnv_add(h, &on, 1);
                if (on) h = fnv_add(h, r + MIX_ROUTE + d * 8, 4);
            }
            break; }
        case M_CHAN: {
            void **items;
            int n = chan_list(&items);
            if (!items || i >= n) return 0;
            h = fnv_add(h, (char *)items[i] + CH_COLOR, 4);
            h = fnv_ustr(h, *(wchar_t **)((char *)items[i] + CH_NAME));
            break; }
        case M_PAT: {
            char *r = pat_rec(i);
            h = fnv_add(h, r + PAT_COLOR, 4);
            h = fnv_add(h, r + PAT_LENGTH, 4);
            h = fnv_ustr(h, *(wchar_t **)(r + PAT_NAME));
            break; }
        case M_MARK: case M_PMARK: {
            const char *a = *marks_of(type, i);
            int k, n = mark_count(a);
            h = fnv_add(h, &n, 4);
            for (k = 0; k < n; k++) {
                const char *r = a + (size_t)k * MARK_SIZE;
                h = fnv_add(h, r, 8);
                h = fnv_add(h, r + MARK_TAIL, MARK_SIZE - MARK_TAIL);
                h = fnv_ustr(h, *(wchar_t **)(r + 8));
            }
            break; }
        case M_TSIG:
            h = fnv_add(h, ts_num(), 4);
            h = fnv_add(h, ts_den(), 4);
            break;
        default: {
            char *r = pl_track(i);
            if (!r) return 0;
            h = fnv_add(h, r + PL_TRK_COLOR, 4);
            h = fnv_ustr(h, *(wchar_t **)(r + PL_TRK_NAME));
            break; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
    return h > 2 ? h : 3;
}

static void meta_rebaseline(void) {
    int t, i;
    for (t = 0; t < M_NTYPES; t++)
        for (i = 0; i < meta_cap(t); i++) { g_mSeen[t][i] = g_mHash[t][i] = meta_hash(t, i); g_mAt[t][i] = 0; }
}

// After applying a remote change: FL's setters touch other entities too (a mixer rename
// renames its linked playlist tracks). Take those as known, except where a local edit is pending.
static void meta_absorb(void) {
    int t, i;
    for (t = 0; t < M_NTYPES; t++)
        for (i = 0; i < meta_cap(t); i++) {
            if (g_mAt[t][i] || g_mSeen[t][i] != g_mHash[t][i]) continue;
            g_mSeen[t][i] = g_mHash[t][i] = meta_hash(t, i);
        }
}

// {"t":"op","op":{"kind":"meta.set","e":"<tag>","i":N, ...fields}}; name = base64 UTF-16LE.
// Main thread. NULL if the entity is gone.
static char *meta_json(int t, int i) {
    size_t cap = 32768;
    char *m;
    if (t == M_MARK || t == M_PMARK) {
        __try { cap += (size_t)mark_count(*marks_of(t, i)) * (64 + 2 * ((MARK_SIZE - MARK_TAIL + 2) / 3 * 4) + 4 * 256); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }
    m = (char *)malloc(cap);
    int o = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"meta.set\",\"e\":\"%s\",\"i\":%d", M_TAG[t], i);
    __try {
        const wchar_t *name = NULL;
        uint32_t color = 0;
        char *r = NULL;
        switch (t) {
        case M_MIX: r = mix_rec(i); color = *(uint32_t *)(r + MIX_COLOR); name = *(wchar_t **)(r + MIX_NAME); break;
        case M_CHAN: {
            void **items;
            int n = chan_list(&items);
            if (!items || i >= n) { free(m); return NULL; }
            r = (char *)items[i]; color = *(uint32_t *)(r + CH_COLOR); name = *(wchar_t **)(r + CH_NAME);
            break; }
        case M_PAT:
            r = pat_rec(i); color = *(uint32_t *)(r + PAT_COLOR); name = *(wchar_t **)(r + PAT_NAME);
            o += sprintf_s(m + o, cap - o, ",\"l\":%d", *(int32_t *)(r + PAT_LENGTH));
            break;
        case M_PLT:
            r = pl_track(i);
            if (!r) { free(m); return NULL; }
            color = *(uint32_t *)(r + PL_TRK_COLOR); name = *(wchar_t **)(r + PL_TRK_NAME);
            break;
        case M_ROUTE: {
            int d, k = 0, nm = mix_count();
            r = mix_rec(i);
            o += sprintf_s(m + o, cap - o, ",\"r\":[");
            for (d = 0; d < nm && d < MIX_ROUTE_MAX; d++)
                if (r[MIX_ROUTE + d * 8 + 4])
                    o += sprintf_s(m + o, cap - o, "%s[%d,%d]", k++ ? "," : "", d, *(int32_t *)(r + MIX_ROUTE + d * 8));
            o += sprintf_s(m + o, cap - o, "]");
            break; }
        case M_MARK: case M_PMARK: {
            // "mk":[[pos,action,"<tail b64>","<name b64>"],...]
            const char *a = *marks_of(t, i);
            int k, n = mark_count(a);
            o += sprintf_s(m + o, cap - o, ",\"mk\":[");
            for (k = 0; k < n; k++) {
                const char *r = a + (size_t)k * MARK_SIZE;
                const wchar_t *nm = *(wchar_t **)(r + 8);
                int nl = ustr_len(nm);
                if (nl > 255) nl = 255;
                o += sprintf_s(m + o, cap - o, "%s[%d,%d,\"", k ? "," : "", *(int32_t *)r, *(int32_t *)(r + 4));
                b64enc((const unsigned char *)r + MARK_TAIL, MARK_SIZE - MARK_TAIL, m + o);
                o += (int)strlen(m + o);
                o += sprintf_s(m + o, cap - o, "\",\"");
                b64enc(nl ? (const unsigned char *)nm : (const unsigned char *)"", nl * 2, m + o);
                o += (int)strlen(m + o);
                o += sprintf_s(m + o, cap - o, "\"]");
            }
            o += sprintf_s(m + o, cap - o, "]");
            break; }
        case M_TSIG:
            o += sprintf_s(m + o, cap - o, ",\"nu\":%d,\"de\":%d", *ts_num(), *ts_den());
            break;
        }
        if (t != M_ROUTE && t != M_MARK && t != M_TSIG && t != M_PMARK) {
            int nl = ustr_len(name);
            o += sprintf_s(m + o, cap - o, ",\"c\":%u,\"n\":\"", color);
            b64enc(nl ? (const unsigned char *)name : (const unsigned char *)"", nl * 2, m + o);
            o += (int)strlen(m + o);
            m[o++] = '"'; m[o] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { free(m); return NULL; }
    sprintf_s(m + o, cap - o, "}}");
    return m;
}

static void do_metasnap(const QItem *it) {
    int t = it->unit, i = it->a;
    uint64_t h = meta_hash(t, i);
    if (!h || h == g_mHash[t][i]) return;
    char *m = meta_json(t, i);
    if (!m) return;
    ws_send(m);
    free(m);
    g_mHash[t][i] = h;
    g_mSentAt[t][i] = GetTickCount();
    logmsg("META sent %s %d", M_TAG[t], i);
}

// Poll thread: find entities that changed locally and settled.
static void scan_meta(DWORD now) {
    static DWORD last = 0;
    static int pend[M_NTYPES * META_MAX];
    int t, i, np = 0;
    if (now - last < META_SCAN_MS || g_patDepth) return;
    last = now;
    if (!g_metaReady) { meta_rebaseline(); g_metaReady = 1; return; }
    for (t = 0; t < M_NTYPES; t++)
        for (i = 0; i < meta_cap(t); i++) {
            uint64_t h = meta_hash(t, i);
            if (h != g_mSeen[t][i]) { g_mSeen[t][i] = h; g_mAt[t][i] = now; }
            if (!g_mAt[t][i] || now - g_mAt[t][i] < META_SETTLE_MS) continue;
            g_mAt[t][i] = 0;
            if (g_mSeen[t][i] == g_mHash[t][i]) continue;
            if (!g_mSeen[t][i] || !g_mHash[t][i] ||   // gone / just appeared: structural sync handles it
                (t == M_CHAN && (g_chU[i].addAt || (LONG)(now - g_chU[i].absorbUntil) < 0))) {
                g_mHash[t][i] = g_mSeen[t][i];        // new / remotely loaded channel: its name came with its state
                continue;
            }
            pend[np++] = t * META_MAX + i;
        }
    if (np >= META_BULK) {
        for (i = 0; i < np; i++) g_mHash[pend[i] / META_MAX][pend[i] % META_MAX] = g_mSeen[pend[i] / META_MAX][pend[i] % META_MAX];
        logmsg("META bulk change in %d entities: not sent", np);
        return;
    }
    for (i = 0; i < np; i++) enqueue_unit(T_METASNAP, pend[i] / META_MAX, pend[i] % META_MAX, 0, 0, NULL);
}

// Inbound meta.set: the whole message goes to the main thread.
static void on_meta_set(const char *m) {
    QItem q; memset(&q, 0, sizeof(q));
    q.type = T_META; q.path = _strdup(m);
    enqueue(&q);
}

static wchar_t *meta_name_arg(const wchar_t *w) { return w[0] ? dstr_keep(w) : NULL; }   // '' = nil string

// Replace a marker list (arrangement or pattern) with the ones in "mk":[...] (main thread, inside
// do_meta's SEH): empty the array the way FL's own delete shrinks it, re-add each with FL's adder,
// then FL's refresh for that kind of list.
static void marks_apply(int t, int i, const char *m) {
    const char *q = strstr(m, "\"mk\":["), *e;
    char **list = marks_of(t, i);
    void *ti = *(void **)(g_flBase + (MARKTYPE_VA - IMG_BASE));
    markadd_t add = (markadd_t)(g_flBase + (MARKADD_VA - IMG_BASE));
    int n = 0;
    if (!q) return;
    q += 6;
    EnterCriticalSection(song_lock());
    __try {
    ((dynsetlen_t)(g_flBase + (DYNSETLEN_VA - IMG_BASE)))(list, ti, 1, 0);
    while (*q == '[' && n < MARK_MAX) {
        char *x;
        int pos = (int)strtol(q + 1, &x, 10), action;
        size_t tn = 0, nn = 0;
        unsigned char *tail = NULL, *nb = NULL;
        wchar_t name[256];
        if (*x != ',') break;
        action = (int)strtol(x + 1, &x, 10);
        if (strncmp(x, ",\"", 2) != 0 || !(e = strchr(x + 2, '"'))) break;
        tail = b64dec(x + 2, (size_t)(e - x - 2), &tn);
        x = (char *)e + 1;
        if (strncmp(x, ",\"", 2) != 0 || !(e = strchr(x + 2, '"'))) { free(tail); break; }
        nb = b64dec(x + 2, (size_t)(e - x - 2), &nn);
        nn = nn / 2 > 255 ? 255 : nn / 2;
        memcpy(name, nb, nn * 2); name[nn] = 0;
        add(list, pos, nn ? dstr_keep(name) : NULL, action,
            tn > 0 ? tail[0] : 4, tn > 1 ? tail[1] : 4);
        if (tn == MARK_SIZE - MARK_TAIL && mark_count(*list) == n + 1)
            memcpy(*list + (size_t)n * MARK_SIZE + MARK_TAIL, tail, MARK_SIZE - MARK_TAIL);
        free(tail); free(nb);
        n++;
        q = e + 1;
        if (*q == ']') q++;
        if (*q == ',') q++;
    }
    } __finally { LeaveCriticalSection(song_lock()); }
    if (t == M_PMARK) {
        // what the piano roll's MarkersChanged does for its pattern, for any pattern
        ((formfn_t)(g_flBase + (MARKSORT_VA - IMG_BASE)))(list);
        ((patlenupd_t)(g_flBase + (PATLENUPD_VA - IMG_BASE)))(i, 0);
        ((formfn_t)(g_flBase + (PATMARKS_VA - IMG_BASE)))(pat_rec(i));
        playlist_refresh();                                          // pattern clips change length
    } else if (i == cur_arr()) {
        char *form = **(char ***)(g_flBase + (PLFORM_VA - IMG_BASE));
        if (form) {
            *(int32_t *)(form + PL_MARKSEL) = -1;
            ((formfn_t)(g_flBase + (MARKREFRESH_VA - IMG_BASE)))(form);
        }
    }
    ((setmod_t)(g_flBase + (MODIFIED_VA - IMG_BASE)))(1);
}

// Project time signature: FL's setter reads the toolbar's time controls, so put the new values in
// the controls (from the globals), put the old globals back, and let the setter see the change.
static void tsig_apply(int nu, int de) {
    char *form = **(char ***)(g_flBase + (MAINFORM_VA - IMG_BASE));
    int *pn = ts_num(), *pd = ts_den(), on = *pn, od = *pd;
    if (!form || nu < 1 || nu > 16 || de < 1 || de > 16 || (nu == on && de == od)) return;
    *pn = nu; *pd = de;
    ((formfn_t)(g_flBase + (TSCTLS_VA - IMG_BASE)))(form);
    *pn = on; *pd = od;
    ((formfn_t)(g_flBase + (TSSET_VA - IMG_BASE)))(form);
    if (*pn != nu || *pd != de) logmsg("META time signature %d/%d came out as %d/%d", nu, de, *pn, *pd);
}

static void do_meta(const QItem *it) {
    const char *m = it->path, *e = strstr(m, "\"e\":\""), *q;
    int t, i = -1, len = 0, hasL, hasC = 0;
    uint32_t color = 0;
    wchar_t *name = NULL;
    DWORD now = GetTickCount();
    if (!e) return;
    for (t = 0; t < M_NTYPES && strncmp(e + 5, M_TAG[t], 2) != 0; t++) {}
    if (t == M_NTYPES || !int_after(m, NULL, "\"i\":", &i) || !meta_valid(t, i)) { logmsg("META %.2s %d: no such target here", e + 5, i); return; }
    if (g_isLeader && g_mSentAt[t][i] && now - g_mSentAt[t][i] < META_CONFLICT_MS) {
        // both changed it at once: the leader's value wins; send ours again so the peer converges
        g_mHash[t][i] = 0;
        enqueue_unit(T_METASNAP, t, i, 0, 0, NULL);
        logmsg("META %s %d: changed here too, keeping ours", M_TAG[t], i);
        return;
    }
    if ((q = strstr(m, "\"n\":\"")) != NULL) {
        const char *qe = strchr(q + 5, '"');
        if (qe) {
            size_t bn;
            unsigned char *b = b64dec(q + 5, (size_t)(qe - q - 5), &bn);
            name = (wchar_t *)calloc(bn / 2 + 1, 2);
            memcpy(name, b, bn / 2 * 2);
            free(b);
        }
    }
    if ((q = strstr(m, "\"c\":")) != NULL) { color = (uint32_t)strtoul(q + 4, NULL, 10); hasC = 1; }
    hasL = int_after(m, NULL, "\"l\":", &len);
    __try {
        switch (t) {
        case M_MIX: {
            char *r = mix_rec(i);
            if (name && !ustr_eq(*(wchar_t **)(r + MIX_NAME), name))
                ((mixname_t)(g_flBase + (MIXNAME_VA - IMG_BASE)))(i, meta_name_arg(name), 1);
            if (hasC && *(uint32_t *)(r + MIX_COLOR) != color) {
                ((mixcolor_t)(g_flBase + (MIXCOLOR_VA - IMG_BASE)))(r, color);
                ((uiupdate_t)(g_flBase + (UIUPDATE_VA - IMG_BASE)))(0x18, 0);
            }
            break; }
        case M_ROUTE: {
            static unsigned char on[MIX_ROUTE_MAX];
            static int lvl[MIX_ROUTE_MAX];
            char *r = mix_rec(i), *end;
            void *mixer = **(void ***)(g_flBase + (MIXOBJ_VA - IMG_BASE));
            int d, nm = mix_count(), changed = 0;
            memset(on, 0, sizeof(on));
            q = strstr(m, "\"r\":[");
            if (!q || !mixer) break;
            q += 5;
            while (*q == '[') {
                int l;
                d = (int)strtol(q + 1, &end, 10);
                if (*end != ',') break;
                l = (int)strtol(end + 1, &end, 10);
                if (*end != ']') break;
                if (d >= 0 && d < MIX_ROUTE_MAX) { on[d] = 1; lvl[d] = l; }
                q = end + 1;
                if (*q == ',') q++;
            }
            for (d = 0; d < nm && d < MIX_ROUTE_MAX; d++) {
                int cur = r[MIX_ROUTE + d * 8 + 4] != 0;
                if (cur != on[d]) { ((setroute_t)(g_flBase + (SETROUTE_VA - IMG_BASE)))(mixer, i, d, on[d], 1); changed = 1; }
                if (on[d] && *(int32_t *)(r + MIX_ROUTE + d * 8) != lvl[d]) { *(int32_t *)(r + MIX_ROUTE + d * 8) = lvl[d]; changed = 1; }
            }
            if (changed) {
                ((mixerfn_t)(g_flBase + (ROUTEUPD_VA - IMG_BASE)))(mixer);
                ((uiupdate_t)(g_flBase + (UIUPDATE_VA - IMG_BASE)))(0x18, 0);
            }
            break; }
        case M_CHAN: {
            char *o = (char *)chan_obj(i);
            void **vmt;
            if (!o) break;
            vmt = *(void ***)o;
            if (name && !ustr_eq(*(wchar_t **)(o + CH_NAME), name)) ((chsetname_t)vmt[CH_SETNAME_VSLOT])(o, meta_name_arg(name));
            if (hasC && *(uint32_t *)(o + CH_COLOR) != color) ((chsetcolor_t)vmt[CH_SETCOLOR_VSLOT])(o, color);
            unit_rebase_soon(U_CH, i, 0);       // name / color are part of the channel's saved state
            break; }
        case M_PAT: {
            char *r = pat_rec(i);
            int changed = 0;
            if (name && !ustr_eq(*(wchar_t **)(r + PAT_NAME), name)) { ((patname_t)(g_flBase + (PATNAME_VA - IMG_BASE)))(i, meta_name_arg(name)); changed = 1; }
            if (hasC && *(uint32_t *)(r + PAT_COLOR) != color) { ((patcolor_t)(g_flBase + (PATCOLOR_VA - IMG_BASE)))(i, color); changed = 1; }
            if (hasL && *(int32_t *)(r + PAT_LENGTH) != len) { *(int32_t *)(r + PAT_LENGTH) = len; changed = 1; }
            if (changed) {
                char *form = **(char ***)(g_flBase + (PLFORM_VA - IMG_BASE));
                void *pats = form ? *(void **)(form + PLFORM_PATS) : NULL;
                if (pats) ((patrefresh_t)(g_flBase + (PATREFRESH_VA - IMG_BASE)))(pats, 1, 0);
                playlist_refresh();
            }
            break; }
        case M_PLT: {
            char *r = pl_track(i);
            if (!r) break;
            if ((name && !ustr_eq(*(wchar_t **)(r + PL_TRK_NAME), name)) || (hasC && *(uint32_t *)(r + PL_TRK_COLOR) != color))
                ((pltrack_t)(g_flBase + (PLTRACK_VA - IMG_BASE)))(arr_obj(i / 512), i % 512,
                    name ? meta_name_arg(name) : *(wchar_t **)(r + PL_TRK_NAME),
                    hasC ? color : *(uint32_t *)(r + PL_TRK_COLOR));
            break; }
        case M_MARK: case M_PMARK:
            marks_apply(t, i, m);
            break;
        case M_TSIG: {
            int nu = 0, de = 0;
            if (int_after(m, NULL, "\"nu\":", &nu) && int_after(m, NULL, "\"de\":", &de)) tsig_apply(nu, de);
            break; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("META apply faulted %s %d", M_TAG[t], i); }
    free(name);
    g_mSeen[t][i] = g_mHash[t][i] = meta_hash(t, i);
    g_mAt[t][i] = 0;
    meta_absorb();
    logmsg("META applied %s %d", M_TAG[t], i);
}

// ---------------- window guard ----------------
// Window state is client-only: what is open, where, and in which order is never
// synced. FL's preset loader opens/raises the plugin editor, so around every
// remote-originated heavy op we snapshot FL's floating forms and put things back
// afterwards (and keep doing so for a moment, as FL shows some windows late).
// Local input during that time ends the guard: the user's own actions win.
#define WG_MAX       128
#define WG_GUARD_MS  2000
typedef struct { HWND h; RECT r; int plugin; } WinRec;
typedef struct { int n; WinRec w[WG_MAX]; HWND fg, focus; DWORD at; } WinSnap;
static WinSnap g_wsnap;
static DWORD   g_wguardUntil = 0, g_wguardLast = 0;
static HWND    g_mainForm = NULL;

static int wnd_class_is(HWND h, const char *cls) {
    char c[64]; GetClassNameA(h, c, sizeof(c)); return strcmp(c, cls) == 0;
}
// FL's floating forms (plugin wrappers, channel rack, mixer, playlist, browser...)
static int is_fl_form(HWND h) {
    char c[64]; size_t n;
    GetClassNameA(h, c, sizeof(c)); n = strlen(c);
    return n > 5 && c[0] == 'T' && strcmp(c + n - 4, "Form") == 0 && strcmp(c, "TFruityLoopsMainForm") != 0;
}
static void rect_in_parent(HWND h, RECT *r) {
    GetWindowRect(h, r);
    MapWindowPoints(NULL, GetParent(h), (POINT *)r, 2);
}

typedef struct { HWND list[WG_MAX]; int n; } HwndList;
static BOOL CALLBACK collect_forms(HWND h, LPARAM lp) {
    HwndList *L = (HwndList *)lp;
    if (L->n < WG_MAX && IsWindowVisible(h) && is_fl_form(h)) L->list[L->n++] = h;
    return TRUE;
}
// visible FL forms, topmost first (EnumChildWindows walks siblings in z-order)
static void visible_forms(HwndList *L) {
    L->n = 0;
    if (g_mainForm) EnumChildWindows(g_mainForm, collect_forms, (LPARAM)L);
}

static BOOL CALLBACK redraw_cb(HWND h, LPARAM lp) {
    (void)lp;
    if (wnd_class_is(h, "TEventEditForm")) RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    return TRUE;
}
static void redraw_editors(void) {
    if (g_mainForm) EnumChildWindows(g_mainForm, redraw_cb, 0);
}

// An editor the remote op opens is closed again by wguard_pass, but it would flash on screen first. So it gets
// an empty window region on its way to being shown: visible to FL and to us, with nothing of it drawn. Delphi
// reuses these forms, so the region must come off again, or the user's next open would show nothing.
#define WG_HIDE_MAX  16
static HHOOK g_wgHook = NULL;
static HWND  g_wgHidden[WG_HIDE_MAX];
static int   g_wgHiddenN = 0;

static int snap_index(HWND h);

static void wg_hide(HWND h) {
    RECT r;
    HRGN rgn;
    if (g_wgHiddenN >= WG_HIDE_MAX || !IsChild(g_mainForm, h) || !wnd_class_is(h, "TPluginForm") || snap_index(h) >= 0) return;
    if (g_lastInput && (LONG)(g_lastInput - g_wsnap.at) > 0) return;   // the user is opening it
    if (GetWindowRgnBox(h, &r) != ERROR) return;                       // a shape of its own, or hidden already
    rgn = CreateRectRgn(0, 0, 0, 0);
    g_wgHidden[g_wgHiddenN++] = h;
    if (!SetWindowRgn(h, rgn, FALSE)) { DeleteObject(rgn); g_wgHiddenN--; }
}

static void wg_unhide(HWND h) {
    int i;
    for (i = 0; i < g_wgHiddenN; i++)
        if (g_wgHidden[i] == h) {
            g_wgHidden[i] = g_wgHidden[--g_wgHiddenN];
            if (IsWindow(h)) SetWindowRgn(h, NULL, TRUE);
            return;
        }
}

// Delphi shows a form with either ShowWindow or SetWindowPos; both are caught before the window is on screen.
static LRESULT CALLBACK wg_show_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        const CWPSTRUCT *m = (const CWPSTRUCT *)lp;
        if ((m->message == WM_SHOWWINDOW && m->wParam) ||
            (m->message == WM_WINDOWPOSCHANGING && (((const WINDOWPOS *)m->lParam)->flags & SWP_SHOWWINDOW)))
            wg_hide(m->hwnd);
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static void wguard_end(void) {
    g_wguardUntil = 0;
    if (g_wgHook) { UnhookWindowsHookEx(g_wgHook); g_wgHook = NULL; }
    while (g_wgHiddenN) wg_unhide(g_wgHidden[0]);
}

static void wguard_begin(void) {
    DWORD now = GetTickCount();
    if (now < g_wguardUntil) { g_wguardUntil = now + WG_GUARD_MS; return; }   // extend, keep first snapshot
    HwndList L; int i;
    visible_forms(&L);
    g_wsnap.n = L.n;
    for (i = 0; i < L.n; i++) {
        g_wsnap.w[i].h = L.list[i];
        g_wsnap.w[i].plugin = wnd_class_is(L.list[i], "TPluginForm");
        rect_in_parent(L.list[i], &g_wsnap.w[i].r);
    }
    g_wsnap.fg = GetForegroundWindow();
    g_wsnap.focus = GetFocus();
    g_wsnap.at = now;
    g_wguardUntil = now + WG_GUARD_MS;
    if (!g_wgHook) g_wgHook = SetWindowsHookExW(WH_CALLWNDPROC, wg_show_hook, NULL, GetCurrentThreadId());
}

static int snap_index(HWND h) {
    int i;
    for (i = 0; i < g_wsnap.n; i++) if (g_wsnap.w[i].h == h) return i;
    return -1;
}

static void wguard_pass(void) {
    DWORD now = GetTickCount();
    HwndList L; int i, j, changedOrder = 0;
    if (!g_wguardUntil || now >= g_wguardUntil) { wguard_end(); return; }
    if (g_lastInput && (LONG)(g_lastInput - g_wsnap.at) > 0) { wguard_end(); return; }  // user took over
    visible_forms(&L);
    // windows that newly appeared: a replaced plugin's editor takes over its old
    // window's place; anything else the remote op opened gets closed again
    for (i = 0; i < L.n; i++) {
        HWND h = L.list[i];
        if (snap_index(h) >= 0 || !wnd_class_is(h, "TPluginForm")) continue;
        int heir = -1;
        for (j = 0; j < g_wsnap.n; j++)
            if (g_wsnap.w[j].plugin && (!IsWindow(g_wsnap.w[j].h) || !IsWindowVisible(g_wsnap.w[j].h))) { heir = j; break; }
        if (heir >= 0) {
            RECT r = g_wsnap.w[heir].r;
            SetWindowPos(h, NULL, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            g_wsnap.w[heir].h = h;            // it now stands in for the old one
            wg_unhide(h);
            logmsg("WINDOW kept replaced plugin editor in place");
        } else {
            SendMessageW(h, WM_CLOSE, 0, 0);  // same as the user closing it
            if (!IsWindowVisible(h)) wg_unhide(h);
            logmsg("WINDOW closed editor opened by a remote op");
        }
    }
    // positions
    for (i = 0; i < g_wsnap.n; i++) {
        HWND h = g_wsnap.w[i].h; RECT r;
        if (!IsWindow(h) || !IsWindowVisible(h)) continue;
        rect_in_parent(h, &r);
        if (r.left != g_wsnap.w[i].r.left || r.top != g_wsnap.w[i].r.top)
            SetWindowPos(h, NULL, g_wsnap.w[i].r.left, g_wsnap.w[i].r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // stacking order: compare current order of the snapshot windows with the snapshot
    visible_forms(&L);
    {
        int k = 0;
        for (i = 0; i < L.n; i++) {
            int si = snap_index(L.list[i]);
            if (si < 0) continue;
            while (k < g_wsnap.n && !IsWindowVisible(g_wsnap.w[k].h)) k++;
            if (k >= g_wsnap.n || g_wsnap.w[k].h != L.list[i]) { changedOrder = 1; break; }
            k++;
        }
    }
    if (changedOrder) {
        for (i = g_wsnap.n - 1; i >= 0; i--)          // bottom-most first, so the old top ends on top
            if (IsWindow(g_wsnap.w[i].h) && IsWindowVisible(g_wsnap.w[i].h))
                SetWindowPos(g_wsnap.w[i].h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        logmsg("WINDOW restored stacking order");
    }
    if (g_wsnap.fg && GetForegroundWindow() != g_wsnap.fg && IsWindow(g_wsnap.fg)) SetForegroundWindow(g_wsnap.fg);
    if (g_wsnap.focus && GetFocus() != g_wsnap.focus && IsWindow(g_wsnap.focus)) SetFocus(g_wsnap.focus);
    g_wguardLast = now;
}

// ---------------- toolbar: Connect button + connection status ----------------
// Our own child window in FL's top toolbar row (FL's Delphi code doesn't know about it),
// filling the empty stretch after the meters:   [ Connect ] [ Host ]  * Not connected      TIME LEFT
// Connect opens the join dialog (session link + password), or offers to disconnect; Host opens
// the host dialog (hidden while connected). Clicking the status while hosting shows the link again.
enum { NET_OFF, NET_CONNECTING, NET_ON, NET_ERR };
#define WM_FLIM_STATUS  (WM_APP + 0x31)
#define WM_FLIM_HOSTED  (WM_APP + 0x32)    // net thread: our session is open, show its link
#define WM_FLIM_ALERT   (WM_APP + 0x33)    // net thread: show g_alert in a message box
#define WM_FLIM_ATTACHED (WM_APP + 0x35)   // the app has the connection ready (wp = 1: we host)
#define BAR_H_REF       26         // bar height at FL's 41 px toolbar row; sizes below scale with it
#define BTN_W_REF       48         // Join, Host
#define DISC_W_REF      82         // Disconnect
#define TIGHT_W_REF     40         // Join, Host, Leave when the toolbar has next to no room
static HWND     g_netBar = NULL, g_netRow = NULL;
#define MAX_ROWS 4
static HWND     g_rows[MAX_ROWS];   // FL's toolbar rows
static int      g_nrows = 0;
static int      g_btnHover = 0, g_btnDown = 0;   // 1 Join / Disconnect, 2 Host
#define ANIM_TIMER    3            // net bar timer: runs only while something on the bar moves
#define ANIM_MS       16
#define JOIN_MS       2800         // how long the bar celebrates someone joining
static float     g_hovA[3];        // hover glow of each button, eased 0..1
static ULONGLONG g_joinAt = 0;     // someone joined at this tick (0 = no celebration running)
static wchar_t   g_joinName[64];   // guarded by g_netTextLock
static int      g_btnX = 0, g_btnW = BTN_W_REF, g_hostX = 0, g_hostW = BTN_W_REF;
// How much room the toolbar leaves, see bar_layout: 0 everything, 1 no version, 2 no status text, 3 small buttons and the dot
static int      g_level = 0;
static HWND     g_tip = NULL;      // tooltips: the timer, and the status when it has no room
static RECT     g_timerRc;         // where the timer was drawn (empty = none)

// Public sessions end after 15 minutes (server); whoever was in one then waits 5 minutes before
// hosting / joining another public one. Both counted down at the right end of the bar.
#define LIMIT_TEXT  "To avoid hogging, sessions are limited to 15 minutes for testing. " \
                    "You will keep all progress on your client when time runs out."
#define LIMIT_TEXTW L"To avoid hogging, sessions are limited to 15 minutes for testing. " \
                    L"You will keep all progress on your client when time runs out."
static volatile ULONGLONG g_endsAt = 0;      // GetTickCount64 when our session ends (0 = no limit)
static volatile ULONGLONG g_coolUntil = 0;   // GetTickCount64 when our cooldown ends
static HFONT    g_verFont = NULL;
static int      g_verFontH = 0;
static HICON    g_bean = NULL;
#define BEAN_SZ(h) ((h) * 4 / 3)
static int      g_beanSz = 0;
static COLORREF g_toolbarBg = RGB(0x4b, 0x55, 0x5c);
static HFONT    g_barFont = NULL;
static int      g_barFontH = 0;
static volatile LONG g_uiWanted = 0;
static volatile LONG g_netState = NET_OFF;
static CRITICAL_SECTION g_netTextLock;
static wchar_t  g_netText[256] = L"Not connected";
static char     g_myName[96];      // UTF-8, sanitized

static void net_connect(const char *url, const char *pw, int host, const char *owner);
static void samples_key(const char *hex);
static void net_disconnect(void);
static void focus_summary(char *out, int cap, const char *sep);
static void json_esc(const char *in, char *out, int cap);
static void fl_hint(const char *msg);
static void cursor_update(void);
#define CUR_TIMER     2            // net bar timer: other people's mouse arrows
#define CUR_TIMER_MS  15           // arrows glide, so draw them often

// Any thread: set the status text (UTF-8) and repaint the bar.
#include "flim_extras.h"

static int is_zenology(const unsigned char *d, size_t n) {
    PlugInfo pi;
    plug_info(d, n, &pi);
    return !_stricmp(pi.vst[0] ? pi.vst : pi.shown, "ZENOLOGY") && !strcmp(pi.internal, "Fruity Wrapper");
}

static void slog_unit(const char *verb, int unit, int a, int b, const unsigned char *d, size_t n, int warn) {
    PlugInfo pi;
    char where[48];
    plug_info(d, n, &pi);
    if (unit == U_CH) sprintf_s(where, sizeof(where), "channel %d", a + 1);
    else if (a == 0) sprintf_s(where, sizeof(where), "master slot %d", b + 1);
    else sprintf_s(where, sizeof(where), "mixer track %d slot %d", a, b + 1);
    if (pi.shown[0]) slog("%s %s on %s", verb, pi.shown, where);
    else slog("%s %s", verb, where);
    if (warn) warn_if_missing(&pi);
}

static void net_status(int state, const char *fmt, ...) {
    char a[256];
    va_list ap; va_start(ap, fmt); vsprintf_s(a, sizeof(a), fmt, ap); va_end(ap);
    EnterCriticalSection(&g_netTextLock);
    MultiByteToWideChar(CP_UTF8, 0, a, -1, g_netText, 256);
    LeaveCriticalSection(&g_netTextLock);
    InterlockedExchange(&g_netState, state);
    logmsg("NET %s", a);
    if (state == NET_ERR) slog("connection problem: %s", a);
    if (g_netBar) PostMessageW(g_netBar, WM_FLIM_STATUS, 0, 0);
}

static char g_netShown[300];       // the server as shown in the status ("host[:port]", then "host[:port]/NN")
static char g_netRoot[300];        // the server alone ("host[:port]")
static NetUrl g_netUrl;            // the server of the current connection
static char g_netErr[160];         // why the server ended the current connection, if it said so
static char g_session[4];          // our session's slot ("03") once welcomed
static char g_hostPw[256];         // hosting: the session password, until the welcome
static char g_hostedText[1600];     // hosting: session + link + password, for the "you're hosting" dialog
static int  g_hostedInvite;        // g_hostedText is the one-click invite, not a link
static char g_alert[400];          // message box text (g_netTextLock)
static int  g_alertInfo;           // ... shown as information, not a warning
static volatile LONG g_hosting = 0;  // this connection hosts (vs joins)

static int bar_host_shown(void) { int st = g_netState; return !(st == NET_ON || st == NET_CONNECTING); }
// Which button is at x: 1 = Connect / Disconnect, 2 = Host, 3 = Rooms, 0 = none.
static int bar_btn_at(int x) {
    if (x >= g_btnX && x < g_btnX + g_btnW) return 1;
    if (bar_host_shown() && x >= g_hostX && x < g_hostX + g_hostW) return 2;
    return 0;
}
static int bar_btns_end(void) { return bar_host_shown() ? g_hostX + g_hostW : g_btnX + g_btnW; }

// Any thread: a message box on FL's main thread.
static void net_alert_v(int info, const char *fmt, va_list ap) {
    EnterCriticalSection(&g_netTextLock);
    vsprintf_s(g_alert, sizeof(g_alert), fmt, ap);
    g_alertInfo = info;
    LeaveCriticalSection(&g_netTextLock);
    if (g_netBar) PostMessageW(g_netBar, WM_FLIM_ALERT, 0, 0);
}
static void net_alert(const char *fmt, ...) { va_list ap; va_start(ap, fmt); net_alert_v(0, fmt, ap); va_end(ap); }
static void net_info(const char *fmt, ...) { va_list ap; va_start(ap, fmt); net_alert_v(1, fmt, ap); va_end(ap); }

// The bar's timer: time left in a timed session, else a running cooldown. 0 = nothing to show.
static int bar_timer_text(wchar_t *out, int cap, int *cool, int *last) {
    ULONGLONG now = GetTickCount64(), end = g_endsAt, cu = g_coolUntil, left;
    unsigned s;
    *cool = *last = 0;
    if (g_netState == NET_ON && end) left = end > now ? end - now : 0;
    else if (cu > now) { left = cu - now; *cool = 1; }
    else { out[0] = 0; return 0; }
    s = (unsigned)((left + 999) / 1000);
    *last = s <= 60;
    swprintf_s(out, cap, L"%s %02u:%02u", *cool ? L"COOLDOWN:" : L"TIME LEFT:", s / 60, s % 60);
    return 1;
}
static unsigned cooldown_secs(void) {
    ULONGLONG now = GetTickCount64(), cu = g_coolUntil;
    return cu > now ? (unsigned)((cu - now + 999) / 1000) : 0;
}

// welcome / presence: "Connected to <server> · leader · 3 people"
static void net_show_connected(const char *m) {
    const char *p = strstr(m, "\"peers\":[");
    int n = 0;
    while (p && (p = strstr(p + 1, "\"role\":\"")) != NULL) n++;
    char where[600];
    focus_summary(where, sizeof(where), " \xC2\xB7 ");
    net_status(NET_ON, "Connected to %s \xC2\xB7 %s \xC2\xB7 %d %s%s%s", g_netShown, g_isLeader ? "leader" : "member",
               n, n == 1 ? "person" : "people", where[0] ? " \xC2\xB7 " : "", where);
}

static COLORREF bar_mix(COLORREF a, COLORREF b, float k) {
    if (k < 0) k = 0; else if (k > 1) k = 1;
    return RGB(GetRValue(a) + (int)((GetRValue(b) - GetRValue(a)) * k), GetGValue(a) + (int)((GetGValue(b) - GetGValue(a)) * k),
               GetBValue(a) + (int)((GetBValue(b) - GetBValue(a)) * k));
}
// A left-to-right gradient in a rounded box.
static void bar_grad(HDC dc, const RECT *r, int round, COLORREF a, COLORREF b) {
    TRIVERTEX v[2] = { { r->left, r->top, (COLOR16)(GetRValue(a) << 8), (COLOR16)(GetGValue(a) << 8), (COLOR16)(GetBValue(a) << 8), 0 },
                       { r->right, r->bottom, (COLOR16)(GetRValue(b) << 8), (COLOR16)(GetGValue(b) << 8), (COLOR16)(GetBValue(b) << 8), 0 } };
    GRADIENT_RECT g = { 0, 1 };
    HRGN clip = CreateRoundRectRgn(r->left, r->top, r->right + 1, r->bottom + 1, round, round);
    SelectClipRgn(dc, clip);
    GradientFill(dc, v, 2, &g, 1, GRADIENT_FILL_RECT_H);
    SelectClipRgn(dc, NULL);
    DeleteObject(clip);
}
static void bar_dot(HDC dc, int cx, int cy, int rad, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, cx - rad, cy - rad, cx + rad + 2, cy + rad + 2);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b);
}
static void bar_animate(HWND h) { SetTimer(h, ANIM_TIMER, ANIM_MS, NULL); }
// One animation step; stops its own timer when nothing is moving.
static void bar_anim_tick(HWND h) {
    int b, busy = g_netState == NET_CONNECTING;
    for (b = 1; b <= 2; b++) {
        float want = g_btnHover == b ? 1.0f : 0.0f, d = want - g_hovA[b];
        if (d > 0.02f || d < -0.02f) { g_hovA[b] += d * 0.28f; busy = 1; }
        else g_hovA[b] = want;
    }
    if (g_joinAt) {
        if (GetTickCount64() - g_joinAt < JOIN_MS) busy = 1;
        else g_joinAt = 0;
    }
    if (!busy) KillTimer(h, ANIM_TIMER);
    InvalidateRect(h, NULL, FALSE);
}

static void bar_paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc; GetClientRect(h, &rc);
    int W = rc.right, H = rc.bottom, st = g_netState;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
    HGDIOBJ oldBmp = SelectObject(mem, bmp), oldFont;
    HBRUSH bg = CreateSolidBrush(g_toolbarBg);
    FillRect(mem, &rc, bg); DeleteObject(bg);
    if (!g_barFont || g_barFontH != H) {
        if (g_barFont) DeleteObject(g_barFont);
        g_barFontH = H;
        g_barFont = CreateFontW(-(H * 14 / BAR_H_REF), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
    if (!g_verFont || g_verFontH != H) {
        if (g_verFont) DeleteObject(g_verFont);
        g_verFontH = H;
        g_verFont = CreateFontW(-(H * 12 / BAR_H_REF), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
    SetBkMode(mem, TRANSPARENT);
    {   // badge: the bean + "Bimba-Multiplayer v.YY.MM.DD" in small gray text
        RECT vr;
        int S = BEAN_SZ(H);                 // the bean is wide: its square icon is drawn taller than the bar
        if (!g_bean || g_beanSz != S) {
            if (g_bean) DestroyIcon(g_bean);
            g_beanSz = S;
            g_bean = (HICON)LoadImageW(g_hinst, MAKEINTRESOURCEW(IDI_BEAN), IMAGE_ICON, S, S, 0);
        }
        if (g_bean && g_level < 3) DrawIconEx(mem, 0, (H - S) / 2, g_bean, S, S, 0, NULL, DI_NORMAL);
        oldFont = SelectObject(mem, g_verFont);
        SetTextColor(mem, RGB(0x9a, 0xa3, 0xa9));
        SetRect(&vr, S + H / 8, 0, g_btnX, H);
        if (!g_level) DrawTextW(mem, L"Bimba-Multiplayer v." FLIM_VERSION_W, -1, &vr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, g_barFont);
    }
    {   // buttons
        int b, on = (st == NET_ON || st == NET_CONNECTING);
        for (b = 1; b <= (on ? 1 : 2); b++) {
            int r = H / 3, bx = b == 1 ? g_btnX : g_hostX, bw = b == 1 ? g_btnW : g_hostW;
            float hov = g_hovA[b];
            RECT br = { bx, 0, bx + bw, H };
            // the app's purple to pink; brighter under the mouse, darker while held
            COLORREF lift = g_btnDown == b ? RGB(0x20, 0x08, 0x40) : RGB(0xff, 0xff, 0xff);
            float k = g_btnDown == b ? 0.35f : 0.16f * hov;
            bar_grad(mem, &br, r, bar_mix(bar_mix(RGB(0x7a, 0x22, 0xe6), RGB(0xb0, 0x4d, 0xff), hov), lift, k),
                                  bar_mix(bar_mix(RGB(0xb8, 0x36, 0xb0), RGB(0xff, 0x2f, 0xb3), hov), lift, k));
            SetTextColor(mem, RGB(0xff, 0xff, 0xff));
            if (g_btnDown == b) OffsetRect(&br, 0, 1);
            DrawTextW(mem, b == 2 ? L"Host" : on ? (g_level == 3 ? L"Leave" : L"Disconnect") : L"Join", -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    {   // status dot + text
        COLORREF dot = st == NET_ON ? RGB(0x5c, 0xd6, 0x6b) : st == NET_CONNECTING ? RGB(0xf2, 0xb7, 0x3a)
                     : st == NET_ERR ? RGB(0xf0, 0x6a, 0x5f) : RGB(0x8d, 0x97, 0x9e);
        int d = H * 8 / BAR_H_REF, x = bar_btns_end() + (g_level == 3 ? H / 8 : H / 2);
        int cx = x + d / 2, cy = H / 2;
        ULONGLONG since = g_joinAt ? GetTickCount64() - g_joinAt : JOIN_MS;
        float party = since < JOIN_MS ? (since < 2100 ? 1.0f : (JOIN_MS - since) / 700.0f) : 0;   // full, then fades out
        RECT tr;
        if (party > 0 && g_level < 2) {                 // a purple-to-pink light behind the news
            RECT gl = { x - H / 4, 0, x + H * 7, H };
            float in = since < 250 ? since / 250.0f : 1;
            if (gl.right > W) gl.right = W;
            bar_grad(mem, &gl, H / 2, bar_mix(g_toolbarBg, RGB(0x8a, 0x3f, 0xfc), 0.75f * party * in), bar_mix(g_toolbarBg, RGB(0xff, 0x2f, 0xb3), 0.30f * party * in));
        } else if (st == NET_ON || st == NET_CONNECTING) {      // a soft halo; it breathes while connecting
            unsigned ph = (unsigned)(GetTickCount64() % 1200);
            float breathe = st == NET_CONNECTING ? (ph < 600 ? ph : 1200 - ph) / 600.0f : 0.5f;
            bar_dot(mem, cx, cy, d / 2 + 1 + (int)(breathe * d / 3), bar_mix(g_toolbarBg, dot, 0.28f));
        }
        if (party > 0) {                                // two rings burst from the dot
            int i;
            for (i = 0; i < 2; i++) {
                float u = ((float)since - i * 180) / 620.0f;
                if (u > 0 && u < 1) {
                    HPEN pen = CreatePen(PS_SOLID, 2, bar_mix(RGB(0xff, 0xc4, 0xec), g_toolbarBg, u));
                    HGDIOBJ op = SelectObject(mem, pen), ob = SelectObject(mem, GetStockObject(NULL_BRUSH));
                    int rr2 = d / 2 + (int)(u * H / 2);
                    Ellipse(mem, cx - rr2, cy - rr2, cx + rr2 + 2, cy + rr2 + 2);
                    SelectObject(mem, op); SelectObject(mem, ob); DeleteObject(pen);
                }
            }
        }
        bar_dot(mem, cx, cy, d / 2, party > 0 ? RGB(0xff, 0xc4, 0xec) : dot);
        {   // timer at the right end (with a tooltip)
            wchar_t tt[48];
            int cool, last;
            RECT rr = { 0, 0, 0, 0 };
            if (g_level < 2 && bar_timer_text(tt, 48, &cool, &last)) {
                SIZE sz;
                GetTextExtentPoint32W(mem, tt, (int)wcslen(tt), &sz);
                SetRect(&rr, W - sz.cx - H / 4, 0, W - H / 4, H);
                SetTextColor(mem, cool ? RGB(0xf2, 0xb7, 0x3a) : last ? RGB(0xff, 0xa0, 0x96) : RGB(0xd4, 0xda, 0xde));
                DrawTextW(mem, tt, -1, &rr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            if (!EqualRect(&rr, &g_timerRc)) {
                g_timerRc = rr;
                if (g_tip) {
                    TOOLINFOW ti; memset(&ti, 0, sizeof(ti));
                    ti.cbSize = TTTOOLINFOW_V2_SIZE; ti.hwnd = h; ti.uId = 1; ti.rect = rr;
                    SendMessageW(g_tip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
                }
            }
        }
        if (g_level < 2) {
        SetRect(&tr, x + d + H / 4, 0, g_timerRc.right ? g_timerRc.left - H / 2 : W, H);
        SetTextColor(mem, st == NET_ERR ? RGB(0xff, 0xa0, 0x96) : RGB(0xd4, 0xda, 0xde));
        EnterCriticalSection(&g_netTextLock);
        if (party > 0) {
            wchar_t news[96];
            swprintf_s(news, 96, L"%s joined", g_joinName);
            SetTextColor(mem, bar_mix(g_toolbarBg, RGB(0xff, 0xff, 0xff), 0.35f + 0.65f * party));
            if (since < 250) OffsetRect(&tr, 0, (int)((250 - since) * H / 500));   // it rises into place
            DrawTextW(mem, news, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        else DrawTextW(mem, g_netText, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        LeaveCriticalSection(&g_netTextLock);
        }
    }
    BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldFont); SelectObject(mem, oldBmp); DeleteObject(bmp); DeleteDC(mem);
    EndPaint(h, &ps);
}

// The widest stretch of [*l, *r] in the row that none of FL's own controls covers, whatever the toolbar layout.
static void bar_free(HWND row, int *l, int *r, HWND spl) {
    struct { int a, b; } used[64], k;
    int n = 0, i, j, at = *l, best = 0, bestAt = *l;
    HWND c;
    for (c = GetWindow(row, GW_CHILD); c && n < 64; c = GetWindow(c, GW_HWNDNEXT)) {
        RECT cr;
        if (c == spl || c == g_netBar || !IsWindowVisible(c)) continue;
        GetWindowRect(c, &cr);
        MapWindowPoints(NULL, row, (POINT *)&cr, 2);
        if (cr.right <= *l || cr.left >= *r || cr.right - cr.left >= *r - *l) continue;   // outside, or a backdrop
        used[n].a = cr.left; used[n].b = cr.right; n++;
    }
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && used[j - 1].a > used[j].a; j--) { k = used[j]; used[j] = used[j - 1]; used[j - 1] = k; }
    for (i = 0; i <= n; i++) {
        int end = i < n ? used[i].a : *r;
        if (end - at > best) { best = end - at; bestAt = at; }
        if (i < n && used[i].b > at) at = used[i].b;
    }
    *l = bestAt; *r = bestAt + best;
}

// The free stretch of a toolbar row: its flexible gap ("Splitter_1"), or its right half when it has none. The top
// row ends in FL's own minimise / maximise / close buttons, so nothing right of `limit` is ever used there.
static void row_gap(HWND row, int isTop, int *l, int *r) {
    RECT rr, sr;
    HWND spl = FindWindowExW(row, NULL, L"TQuickEditToolbarPanel", L"Splitter_1");
    int rowH, limit;
    GetClientRect(row, &rr);
    rowH = rr.bottom > 0 ? rr.bottom : 41;
    limit = isTop ? rr.right - rowH * 5 / 2 : rr.right;
    *l = rr.right / 2; *r = limit;
    if (spl && IsWindowVisible(spl)) {
        GetWindowRect(spl, &sr);
        MapWindowPoints(NULL, row, (POINT *)&sr, 2);
        *l = sr.left; *r = min(sr.right, limit);
    }
    bar_free(row, l, r, spl);
}

// Shows as much as fits in the roomiest free stretch of FL's toolbar rows.
static void bar_layout(void) {
    RECT rr, cur, wr;
    HWND row = NULL;
    int rowH, h, w, l = 0, r = 0, gap, level, bean, ver, btns, status, tight, level_w[4], i, top = 0, topY = 0x7fffffff;
    int best = 5, bestGap = -0x7fffffff;
    if (!g_netBar || !IsWindow(g_netRow)) return;
    for (i = 0; i < g_nrows; i++) {
        if (!IsWindow(g_rows[i]) || !IsWindowVisible(g_rows[i])) continue;
        GetWindowRect(g_rows[i], &wr);
        if (wr.top < topY) { topY = wr.top; top = i; }
    }
    GetClientRect(g_nrows ? g_rows[top] : g_netRow, &rr);
    rowH = rr.bottom > 0 ? rr.bottom : 41;
    h = rowH * BAR_H_REF / 41; if (h < 18) h = 18;
    {   // width of the version text
        HDC dc = GetDC(g_netBar);
        HFONT f = CreateFontW(-(h * 12 / BAR_H_REF), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f);
        SIZE sz = { 0, 0 };
        GetTextExtentPoint32W(dc, L"Bimba-Multiplayer v." FLIM_VERSION_W, (int)wcslen(L"Bimba-Multiplayer v." FLIM_VERSION_W), &sz);
        SelectObject(dc, of); DeleteObject(f); ReleaseDC(g_netBar, dc);
        ver = sz.cx + h * 2 / 3;
    }
    bean = BEAN_SZ(h) + h / 4;
    g_btnW = h * (bar_host_shown() ? BTN_W_REF : DISC_W_REF) / BAR_H_REF;
    g_hostW = h * BTN_W_REF / BAR_H_REF;
    btns = g_btnW + (bar_host_shown() ? g_hostW + h / 6 : 0);
    status = h * 7;                                             // room enough to read a status
    level_w[0] = bean + ver + btns + status;
    level_w[1] = bean + btns + status;
    level_w[2] = bean + btns + h;                               // just the dot
    tight = h * TIGHT_W_REF / BAR_H_REF;
    level_w[3] = tight + (bar_host_shown() ? tight + h / 6 : 0) + h / 2;

    // the row that fits the most; a tie goes to the row the bar is on (so it doesn't jump), else the top one
    for (i = -1; i < g_nrows; i++) {
        HWND c = i < 0 ? (g_nrows ? g_rows[top] : g_netRow) : g_rows[i];
        int cl, cr, cg, lv;
        if (!IsWindow(c) || !IsWindowVisible(c)) continue;
        row_gap(c, c == (g_nrows ? g_rows[top] : g_netRow), &cl, &cr);
        cl += h / 4; cr -= h / 4; cg = cr - cl;
        // 4 = not even the small buttons. FL also paints icons that are no window of their own beside its panels
        // (bar_free can't see them), so anything bigger than the small buttons wants air on both sides.
        for (lv = 0; lv < 4 && level_w[lv] + (lv < 3 ? 3 * h : 0) > cg; lv++) {}
        if (lv < best || (lv == best && lv == 4 && cg > bestGap) || (lv == best && lv < 4 && c == g_netRow)) {
            best = lv; bestGap = cg; row = c; l = cl; r = cr;
        }
    }
    if (!row) return;
    gap = r - l;
    level = best < 4 ? best : 3;
    w = best < 4 && level_w[level] < gap ? level_w[level] : gap;
    l += (gap - w) / 2;              // only as wide as it needs, in the middle of the free stretch
    if (best == 4) {                 // no room anywhere: leftwards over FL's own, still clear of the close buttons
        w = level_w[3];
        l = max(0, r - w);
    }
    if (row != g_netRow) {
        SetParent(g_netBar, row);
        g_netRow = row;
        g_level = -1;                // place it again
    }
    GetClientRect(row, &rr);
    if (rr.bottom > 0) rowH = rr.bottom;
    if (level == 3) g_btnW = g_hostW = tight;
    g_btnX = level == 3 ? 0 : level == 0 ? bean + ver : bean;
    g_hostX = g_btnX + g_btnW + h / 6;
    if (g_tip) {                               // hovering the dot says what the status is
        TOOLINFOW ti; memset(&ti, 0, sizeof(ti));
        ti.cbSize = TTTOOLINFOW_V2_SIZE; ti.hwnd = g_netBar; ti.uId = 2;
        if (level >= 2) SetRect(&ti.rect, bar_btns_end(), 0, w, h);
        SendMessageW(g_tip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }
    GetWindowRect(g_netBar, &cur);
    MapWindowPoints(NULL, g_netRow, (POINT *)&cur, 2);
    if (level != g_level || cur.left != l || cur.right - cur.left != w || cur.bottom - cur.top != h) {
        g_level = level;
        SetWindowPos(g_netBar, HWND_TOP, l, (rowH - h) / 2, w, h, SWP_NOACTIVATE);
        InvalidateRect(g_netBar, NULL, FALSE);
        logmsg("UI bar level %d join %d+%d host %d+%d in %dx%d at %d", level, g_btnX, g_btnW, g_hostX, g_hostW, w, h, l);
    }
}

// ---- Host / Join from the toolbar ----
// The app beside this DLL does the networking (it starts the server and dumbpipe, and stays while FL runs).
// It answers on its stdout: server address, session password, owner key, invite link, "end".
static volatile LONG g_attaching = 0;
static char g_selfAddr[64], g_selfPw[64], g_selfOwner[64];       // our own server once it runs: Host goes back to it
static char g_attach[5][1100];                                   // the answer, for the main thread

typedef struct { HANDLE out; int host; } Attach;

static void net_self_host(void) {
    wchar_t wm[16] = L"";
    flimcfg_get(L"notes_mode", wm, 16);
    InterlockedExchange(&g_hostMerge, wcscmp(wm, L"merge") == 0);
    net_connect(g_selfAddr, g_selfPw, 1, g_selfOwner);
}

static char  g_peersJson[4096];        // last welcome/presence message (id -> name for hints)
// ---- host takeover: see the launcher's easyhost.h for what a spare is ----
static char g_spare[200];              // from the host: how to carry on without them
static char g_gaveAway[200];           // we hosted, and left friends behind with this spare

static int spare_ok(const char *s) {
    int i, n;
    for (i = 0; i < 64; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    if (s[64] != ':') return 0;
    for (i = 65; i < 65 + 52; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '2' && s[i] <= '7'))) return 0;
    if (s[i++] != ':') return 0;
    for (n = 0; s[i + n] && n <= 32; n++) if (!isalnum((unsigned char)s[i + n])) return 0;
    return n >= 8 && n <= 32;
}

// The first friend in the list (joining order) takes over; everyone works that out from the same list.
// FL 2026 friends can't.
static int first_member_is(const char *peers, const char *me) {
    const char *list = strstr(peers, "\"peers\":["), *m, *p, *id = NULL;
    char want[96];
    for (m = list; m && (m = strstr(m, "\"role\":\"member\"")) != NULL && !strncmp(m + 15, ",\"fl26\":true", 12); m += 15) {}
    if (!m) return 0;
    for (p = list; (p = strstr(p, "\"id\":\"")) != NULL && p < m; p += 6) id = p + 6;
    sprintf_s(want, sizeof(want), "%s\"", me);
    return id && strncmp(id, want, strlen(want)) == 0;
}

// Host: a friend is here, give them the spare. Remember where to look if we disappear.
static void spare_send(void) {
    char s[200], m[300];
    wchar_t saved[128];
    DWORD n = GetEnvironmentVariableA("FLIM_SPARE", s, sizeof(s));
    if (!n || n >= sizeof(s) || !spare_ok(s) || !strstr(g_peersJson, "\"role\":\"member\"")) return;
    sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"spare\",\"s\":\"%s\"}}", s);
    ws_send(m);
    swprintf_s(saved, 128, L"%.52S:%S:%llu", s + 65, s + 118, (unsigned long long)time(NULL));
    flimcfg_set(L"rejoin", saved);
}

static DWORD WINAPI attach_thread(LPVOID p) {
    Attach a = *(Attach *)p;
    static char buf[4096];                                       // one of these at a time (g_attaching)
    DWORD used = 0, got;
    char *s, *nl;
    int i;
    free(p);
    buf[0] = 0;
    while (used < sizeof(buf) - 1 && !strstr(buf, "\nend\n") && ReadFile(a.out, buf + used, sizeof(buf) - 1 - used, &got, NULL) && got) {
        used += got;
        buf[used] = 0;
    }
    CloseHandle(a.out);
    memset(g_attach, 0, sizeof(g_attach));
    // 4 lines from an app without host takeover, 5 with: an update can leave the older app beside this engine
    for (s = buf, i = 0; i < 5 && strncmp(s, "end\n", 4) && (nl = strchr(s, '\n')) != NULL; i++, s = nl + 1) {
        *nl = 0;
        strncpy_s(g_attach[i], sizeof(g_attach[i]), s, _TRUNCATE);
    }
    if (i >= 4 && !strncmp(s, "end", 3)) PostMessageW(g_netBar, WM_FLIM_ATTACHED, a.host, 0);
    else net_status(NET_OFF, "Not connected");                   // the app has said why
    SecureZeroMemory(buf, sizeof(buf));
    InterlockedExchange(&g_attaching, 0);
    return 0;
}

// how: 0 join an invite, 1 host, 2 take over from the host, 3 join whoever took over
static void attach_start(int host) {
    static const wchar_t *const HOW[] = { L"--join", L"--host", L"--takeover", L"--follow" };
    wchar_t app[MAX_PATH], cmd[MAX_PATH + 64], *s;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE rd, wr, th;
    Attach *a;
    if (InterlockedExchange(&g_attaching, 1)) return;
    GetModuleFileNameW(g_hinst, app, MAX_PATH);
    if ((s = wcsrchr(app, L'\\')) != NULL) s[1] = 0;
    wcscat_s(app, MAX_PATH, L"bimba-multiplayer.exe");
    swprintf_s(cmd, MAX_PATH + 64, L"\"%s\" --attach %lu %s", app, GetCurrentProcessId(), HOW[host]);
    if (host >= 2) SetEnvironmentVariableA("FLIM_SPARE_USE", g_gaveAway[0] ? g_gaveAway : g_spare);
    if (host == 3) g_gaveAway[0] = 0;     // tried once: if the friends are gone, the next Host is our own session
    if (!CreatePipe(&rd, &wr, &sa, 0)) { InterlockedExchange(&g_attaching, 0); return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = wr;
    if (!CreateProcessW(app, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        logmsg("ATTACH couldn't start the app (%lu)", GetLastError());
        net_alert("Couldn't start bimba-multiplayer.exe. Run Bimba-Multiplayer and start your session from there.");
        CloseHandle(rd); CloseHandle(wr);
        InterlockedExchange(&g_attaching, 0);
        return;
    }
    SetEnvironmentVariableA("FLIM_SPARE_USE", NULL);
    SetEnvironmentVariableA("FLIM_OLD", NULL);
    SetEnvironmentVariableA("FLIM_OLD_PW", NULL);
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(wr); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    net_status(NET_OFF, host == 1 || host == 2 ? "Starting your session..." : "Finding your friend...");
    a = (Attach *)malloc(sizeof(*a));
    a->out = rd; a->host = host;
    if ((th = CreateThread(NULL, 0, attach_thread, a, 0, NULL)) != NULL) CloseHandle(th);
}

// Main thread: the answer is in g_attach.
static void attach_done(int host) {
    if (!bar_host_shown()) return;                               // something else connected meanwhile
    g_gaveAway[0] = 0;
    if ((host == 1 || host == 2) && g_attach[2][0]) {            // with an owner key we serve; without, a friend does and we join
        wchar_t inv[1100];
        SetEnvironmentVariableA("FLIM_SPARE", g_attach[4][0] ? g_attach[4] : NULL);
        strncpy_s(g_selfAddr, sizeof(g_selfAddr), g_attach[0], _TRUNCATE);
        strncpy_s(g_selfPw, sizeof(g_selfPw), g_attach[1], _TRUNCATE);
        strncpy_s(g_selfOwner, sizeof(g_selfOwner), g_attach[2], _TRUNCATE);
        MultiByteToWideChar(CP_UTF8, 0, g_attach[3], -1, inv, 1100);
        SetEnvironmentVariableW(L"FLIM_INVITE", inv[0] ? inv : NULL);      // what hosted_ready shows
        net_self_host();
    } else
        net_connect(g_attach[0], g_attach[1], 0, NULL);
    SecureZeroMemory(g_attach, sizeof(g_attach));
}

// "You're hosting": session, link and password, with a Copy button.
static INT_PTR CALLBACK hosted_proc(HWND dlg, UINT m, WPARAM wp, LPARAM lp) {
    (void)lp;
    if (m == WM_INITDIALOG) {
        wchar_t w[1600];
        EnterCriticalSection(&g_netTextLock);
        MultiByteToWideChar(CP_UTF8, 0, g_hostedText, -1, w, 1600);
        LeaveCriticalSection(&g_netTextLock);
        SetDlgItemTextW(dlg, IDC_HINFO, w);
        if (g_hostedInvite) SetDlgItemTextW(dlg, -1, L"Copy this whole invite and send it. They copy it, open Bimba-Multiplayer and click \"Join your friend\".");
        SecureZeroMemory(w, sizeof(w));
        SetDlgItemTextW(dlg, IDC_HNOTE, g_endsAt ? LIMIT_TEXTW : L"");
        skin_dialog(dlg);
        SetFocus(GetDlgItem(dlg, IDOK));
        return FALSE;
    }
    if (m == WM_COMMAND && LOWORD(wp) == IDC_HCOPY) {
        wchar_t w[1600];
        int n = GetDlgItemTextW(dlg, IDC_HINFO, w, 1600);
        if (OpenClipboard(dlg)) {
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(wchar_t));
            EmptyClipboard();
            if (g) {
                memcpy(GlobalLock(g), w, (n + 1) * sizeof(wchar_t));
                GlobalUnlock(g);
                if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
            }
            CloseClipboard();
            SetDlgItemTextW(dlg, IDC_HCOPY, L"Copied");
        }
        SecureZeroMemory(w, sizeof(w));
        return TRUE;
    }
    if (m == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) { EndDialog(dlg, IDOK); return TRUE; }
    return FALSE;
}

// Main thread (the bar's click).
static void bar_clicked(HWND h) {
    int st = g_netState;
    HWND owner = g_mainForm ? g_mainForm : h;
    if (st == NET_ON || st == NET_CONNECTING) {
        if (skin_box(owner, L"Disconnect from the Bimba-Multiplayer session?\n\n"
                     L"Your FL project stays as it is; nothing is synced until you connect again.",
                     L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            char s[200];
            DWORD n = GetEnvironmentVariableA("FLIM_SPARE", s, sizeof(s));
            if (g_hosting && n && n < sizeof(s) && spare_ok(s) && strstr(g_peersJson, "\"role\":\"member\""))
                strcpy_s(g_gaveAway, sizeof(g_gaveAway), s);      // they carry on; Host brings us back to them
            net_disconnect();
        }
        return;
    }
    attach_start(0);
}

static void host_clicked(void) {
    if (!bar_host_shown() || g_attaching) return;
    if (g_gaveAway[0]) attach_start(3);                          // a friend has our session now
    else if (g_selfAddr[0]) net_self_host();
    else attach_start(1);
}

// The button can sit on FL's own icons on a small screen: right-click hides it, Ctrl+Alt+B brings it back.
static int g_barOff = 0;
static void bar_set_off(int off) {
    g_barOff = off;
    flimcfg_set(L"hide_button", off ? L"1" : NULL);
    if (g_netBar) ShowWindow(g_netBar, off ? SW_HIDE : SW_SHOWNA);
    fl_hint(off ? "Bimba-Multiplayer button hidden. Ctrl+Alt+B shows it again." : "Bimba-Multiplayer button shown.");
}

static LRESULT CALLBACK bar_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: bar_paint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_FLIM_STATUS:
        bar_layout(); InvalidateRect(h, NULL, FALSE);
        if (g_joinAt || g_netState == NET_CONNECTING) bar_animate(h);
        return 0;
    case WM_FLIM_ATTACHED: attach_done((int)wp); return 0;
    case WM_FLIM_HOSTED: {
        static int showing = 0;
        if (showing || !g_hostedText[0]) return 0;
        showing = 1;
        DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_HOSTED), g_mainForm ? g_mainForm : h, hosted_proc, 0);
        showing = 0;
        return 0;
    }
    case WM_FLIM_ALERT: {
        wchar_t w[400];
        EnterCriticalSection(&g_netTextLock);
        int info;
        MultiByteToWideChar(CP_UTF8, 0, g_alert, -1, w, 400);
        g_alert[0] = 0;
        info = g_alertInfo;
        LeaveCriticalSection(&g_netTextLock);
        if (!w[0]) return 0;
        skin_box(g_mainForm ? g_mainForm : h, w, L"Bimba-Multiplayer", MB_OK | (info ? MB_ICONINFORMATION : MB_ICONWARNING));
        return 0;
    }
    case WM_NOTIFY:
        if (((NMHDR *)lp)->code == TTN_GETDISPINFOW && ((NMHDR *)lp)->idFrom == 2) {
            static wchar_t said[256];
            EnterCriticalSection(&g_netTextLock);
            wcscpy_s(said, 256, g_netText);
            LeaveCriticalSection(&g_netTextLock);
            ((NMTTDISPINFOW *)lp)->lpszText = said;
            return 0;
        }
        if (((NMHDR *)lp)->code == TTN_GETDISPINFOW) {
            int cool = !(g_netState == NET_ON && g_endsAt);
            ((NMTTDISPINFOW *)lp)->lpszText = (LPWSTR)(cool
                ? L"Cooldown: after a session's time runs out, everyone in it waits 5 minutes before hosting or "
                  L"joining another one.\n\n" LIMIT_TEXTW
                : LIMIT_TEXTW);
            return 0;
        }
        break;
    case WM_TIMER:
        if (wp == ANIM_TIMER) bar_anim_tick(h);
        else if (wp == CUR_TIMER) {
            static int odd;
            cursor_update();
            if ((odd ^= 1) != 0) glow_update();      // fades at half the arrows' rate
        }
        else {
            wchar_t tt[48];
            int cool, last;
            bar_layout();
            if (bar_timer_text(tt, 48, &cool, &last) || g_timerRc.right) InvalidateRect(h, NULL, FALSE);   // the countdown
        }
        return 0;
    case WM_SETCURSOR: {
        POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
        SetCursor(LoadCursor(NULL, bar_btn_at(p.x) || (p.x >= bar_btns_end() && g_hostedText[0] && g_netState == NET_ON)
                                   ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), on = bar_btn_at(x);
        if (on != g_btnHover) { g_btnHover = on; bar_animate(h); }
        if (on) { TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 }; TrackMouseEvent(&t); }
        else if (x >= bar_btns_end() && g_netState == NET_ON) {
            // over the status: what everyone is working on, in FL's hint bar (like FL's own controls)
            static char last[1200];
            char where[1200];
            focus_summary(where, sizeof(where), "   |   ");
            if (where[0] && strcmp(where, last) != 0) { strcpy_s(last, sizeof(last), where); fl_hint(where); }
        }
        return 0;
    }
    case WM_MOUSELEAVE: g_btnHover = 0; bar_animate(h); return 0;
    case WM_RBUTTONUP: {
        HMENU menu = CreatePopupMenu();
        POINT p; GetCursorPos(&p);
        AppendMenuW(menu, MF_STRING, 1, L"Hide this button\tCtrl+Alt+B");
        if (TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, h, NULL) == 1) bar_set_off(1);
        DestroyMenu(menu);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), b = bar_btn_at(x);
        if (b) { g_btnDown = b; SetCapture(h); InvalidateRect(h, NULL, FALSE); }
        else if (x >= bar_btns_end() && g_hostedText[0] && g_netState == NET_ON) PostMessageW(h, WM_FLIM_HOSTED, 0, 0);
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_btnDown) {
            RECT rc; POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
            int b = g_btnDown;
            GetClientRect(h, &rc);
            g_btnDown = 0; g_btnHover = 0; ReleaseCapture(); InvalidateRect(h, NULL, FALSE); bar_animate(h);
            if (PtInRect(&rc, p) && bar_btn_at(p.x) == b) {
                if (b == 1) bar_clicked(h);
                else host_clicked();
            }
        }
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static BOOL CALLBACK find_toolbar_row(HWND h, LPARAM lp) {
    (void)lp;
    if (wnd_class_is(h, "TQuickEditToolBar") && g_nrows < MAX_ROWS) g_rows[g_nrows++] = h;
    return TRUE;
}

// Main thread only.
static void ui_create(void) {
    HWND row = NULL;
    if (g_netBar || !g_mainForm) return;
    g_nrows = 0;
    EnumChildWindows(g_mainForm, find_toolbar_row, 0);
    row = g_nrows ? g_rows[0] : NULL;   // the first row (FILE EDIT ...)
    if (!row) { logmsg("UI: toolbar row not found"); return; }
    g_netRow = row;
    {   // sample the toolbar colour near the right end of the row (PrintWindow works even when FL is covered)
        RECT rr; GetClientRect(row, &rr);
        HDC dc = GetDC(row), full = CreateCompatibleDC(dc);
        HBITMAP fullBmp = CreateCompatibleBitmap(dc, rr.right, rr.bottom);
        HGDIOBJ of = SelectObject(full, fullBmp);
        HWND spl = FindWindowExW(row, NULL, L"TQuickEditToolbarPanel", L"Splitter_1");
        int sx = rr.right - 120;
        COLORREF c;
        if (spl) { RECT sr; GetWindowRect(spl, &sr); MapWindowPoints(NULL, row, (POINT *)&sr, 2); sx = sr.right - 20; }
        PrintWindow(row, full, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
        c = GetPixel(full, sx, rr.bottom / 2);
        if (c != CLR_INVALID) g_toolbarBg = c;
        SelectObject(full, of); DeleteObject(fullBmp); DeleteDC(full);
        ReleaseDC(row, dc);
    }
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = bar_proc;
    wc.hInstance = g_hinst;
    wc.lpszClassName = L"FlimNetBar";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_netBar = CreateWindowExW(0, L"FlimNetBar", L"Bimba-Multiplayer", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                               0, 0, 1, 1, row, NULL, g_hinst, NULL);
    if (!g_netBar) { logmsg("UI: CreateWindow failed %lu", GetLastError()); return; }
    {
        wchar_t off[4];
        flimcfg_get(L"hide_button", off, 4);
        g_barOff = off[0] == L'1';
        if (g_barOff) ShowWindow(g_netBar, SW_HIDE);
    }
    bar_layout();
    SetTimer(g_netBar, 1, 1000, NULL);       // follow FL's window resizes
    SetTimer(g_netBar, CUR_TIMER, CUR_TIMER_MS, NULL);   // other people's arrows follow our scroll / zoom
    {   // tooltip over the timer (its rect follows the paint)
        INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_WIN95_CLASSES };
        TOOLINFOW ti;
        InitCommonControlsEx(&ic);
        g_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, g_netBar, NULL, g_hinst, NULL);
        if (g_tip) skin_tip(g_tip);
        if (g_tip) {
            memset(&ti, 0, sizeof(ti));
            ti.cbSize = TTTOOLINFOW_V2_SIZE; ti.uFlags = TTF_SUBCLASS; ti.hwnd = g_netBar; ti.uId = 1;
            ti.lpszText = LPSTR_TEXTCALLBACKW;
            SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
            ti.uId = 2;                        // the status (rect set by bar_layout)
            SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
            SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 320);
            SendMessageW(g_tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 20000);
        }
    }
    if (g_hostedText[0] && !g_hostedInvite) PostMessageW(g_netBar, WM_FLIM_HOSTED, 0, 0);   // auto-connect was quicker than FL's UI
    if (g_alert[0]) PostMessageW(g_netBar, WM_FLIM_ALERT, 0, 0);
    {
        RECT b; GetWindowRect(g_netBar, &b);
        logmsg("UI net bar %p in toolbar row %p at %ld,%ld %ldx%ld (bg %06lx)", (void *)g_netBar, (void *)row,
               b.left, b.top, b.right - b.left, b.bottom - b.top, (unsigned long)g_toolbarBg);
    }
}

// ---------------- project sync ----------------
// A project load/new/close is never replayed piece by piece. The engine enters
// "project mode": nothing is sent, every param change is absorbed, and only project
// tasks run on FL's thread. When FL's load is over and things are quiet, all baselines
// are re-taken. The leader then sends the project FILE (members open the same .flp);
// a member that loaded something on its own asks the leader for its project instead.
// Both sides work on "<name>_flim_MMDD_hhmm.flp" so Ctrl+S never touches the original file
// and reopening the original never overwrites an earlier session's copy.
static volatile LONG  g_inHook = 0;
static volatile LONG  g_projBusy = 0;          // project mode
static volatile LONG  g_projRemote = 0;        // member: loading the leader's project
static volatile LONG  g_projDoneQueued = 0;
static volatile DWORD g_projSince = 0;
static volatile DWORD g_closingUntil = 0;      // FL is closing: never broadcast what teardown does
static volatile DWORD g_lastHookTick = 0;
static CRITICAL_SECTION g_heldLock;            // member: ops that arrived during a project load
static char **g_held = NULL;
static int    g_nheld = 0, g_capheld = 0;

#define PROJ_SETTLE_MS  1500    // quiet time after FL's load before baselines are re-taken
#define PROJ_MAX_MS     180000  // give up waiting for quiet after this long

static void handle_msg(const char *m);

static int closing_now(void) { return g_closingUntil && (LONG)(GetTickCount() - g_closingUntil) < 0; }

static void fl_ustr(uint64_t va, wchar_t *out, int cap);
static wchar_t g_projNameAtBegin[MAX_PATH];     // FL's project file when the project change began
static wchar_t g_hostName[64];     // the host, while we are their friend in a session ("" otherwise)
static wchar_t g_orphan[64];       // the host we lost, until this FL opens something else
static volatile LONG g_projRetryAt = 0;         // FL refused the host's project: try again at this tick
static wchar_t g_projRetry[MAX_PATH * 2];
static int g_projRetryMode, g_projRefused;

static void proj_begin(const char *why) {
    if (InterlockedExchange(&g_projBusy, 1) == 0) {
        fl_ustr(PROJNAME_VA, g_projNameAtBegin, MAX_PATH);
        g_projSince = GetTickCount();
        InterlockedExchange(&g_projRemote, 0);
        InterlockedExchange(&g_projDoneQueued, 0);
        logmsg("PROJECT change (%s): sync paused until FL settles", why);
    }
}

static void *fl_form(void) {
    __try { return **(void ***)(g_flBase + (MAINOBJ_VA - IMG_BASE)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}
static void *fl_project(void) {
    __try { char *h = **(char ***)(g_flBase + (FLPROJ_VA - IMG_BASE)); return *(void **)(h + 0x10); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}
// FL is inside an .flp load (its open handler parks a busy object on the form meanwhile).
static int fl_loading(void) {
    char *f = (char *)fl_form();
    if (!f) return 0;
    __try { return *(void **)(f + FORM_BUSY) != NULL; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Copy of one of FL's UnicodeString globals ('' if empty).
static void fl_ustr(uint64_t va, wchar_t *out, int cap) {
    out[0] = 0;
    __try {
        const wchar_t *s = *(const wchar_t **)(g_flBase + (va - IMG_BASE));
        if (s) wcsncpy_s(out, cap, s, _TRUNCATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
}
// A Delphi literal string FL may keep a pointer to: never freed (a few hundred bytes per load).
static wchar_t *dstr_keep(const wchar_t *s) {
    int n = (int)wcslen(s);
    unsigned char *m = (unsigned char *)calloc(1, 16 + (n + 1) * 2);
    *(uint16_t *)(m + 4) = 1200; *(uint16_t *)(m + 6) = 2;
    *(int32_t *)(m + 8) = -1;    *(int32_t *)(m + 12) = n;
    memcpy(m + 16, s, (size_t)n * 2);
    return (wchar_t *)(m + 16);
}

static unsigned char *read_file_w(const wchar_t *path, size_t *n) {
    FILE *f = NULL;
    *n = 0;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *buf = (unsigned char *)malloc(sz > 0 ? sz : 1);
    *n = fread(buf, 1, sz > 0 ? sz : 0, f);
    fclose(f);
    return buf;
}
static int write_file_w(const wchar_t *path, const unsigned char *d, size_t n) {
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return 0;
    size_t w = fwrite(d, 1, n, f);
    fclose(f);
    return w == n;
}
static int file_exists_w(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static int ends_with_ci(const wchar_t *s, const wchar_t *suf) {
    size_t a = wcslen(s), b = wcslen(suf);
    return a >= b && _wcsicmp(s + a - b, suf) == 0;
}
static const wchar_t *base_name(const wchar_t *p) {
    const wchar_t *b = wcsrchr(p, L'\\'), *c = wcsrchr(p, L'/');
    if (c && (!b || c > b)) b = c;
    return b ? b + 1 : p;
}

// "<stem>_flim.flp" or "<stem>_flim_MMDD_hhmm.flp": already a session copy, work on it directly.
static int is_flim_name(const wchar_t *p) {
    size_t n = wcslen(p);
    int i;
    if (ends_with_ci(p, L"_bimba.flp")) return 1;
    if (n < 20 || _wcsicmp(p + n - 4, L".flp") != 0) return 0;
    const wchar_t *t = p + n - 20;                     // "_bimba_MMDD_hhmm.flp"
    if (_wcsnicmp(t, L"_bimba_", 7) != 0 || t[11] != L'_') return 0;
    for (i = 7; i < 16; i++) if (i != 11 && !iswdigit(t[i])) return 0;
    return 1;
}
// path with its extension replaced by "_bimba_MMDD_hhmm.flp" (local time).
static void flim_name(const wchar_t *path, wchar_t *out, int cap) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wcscpy_s(out, cap, path);
    wchar_t *dot = wcsrchr(out, L'.'), *sl = wcsrchr(out, L'\\');
    if (dot && (!sl || dot > sl)) *dot = 0;
    size_t n = wcslen(out);
    swprintf_s(out + n, cap - n, L"_bimba_%02d%02d_%02d%02d.flp", st.wMonth, st.wDay, st.wHour, st.wMinute);
}

// An existing file at p is kept as p.bak (replacing an older .bak) before p is rewritten.
static void backup_existing(const wchar_t *p) {
    wchar_t bak[MAX_PATH + 8];
    if (!file_exists_w(p)) return;
    swprintf_s(bak, MAX_PATH + 8, L"%s.bak", p);
    if (MoveFileExW(p, bak, MOVEFILE_REPLACE_EXISTING)) logmsg("PROJECT kept the previous copy as %S", bak);
}

// Make path FL's current project (title, Ctrl+S target, recent files). Main thread.
static void set_project_file(const wchar_t *path) {
    void *form = fl_form();
    wchar_t *w = dstr_keep(path);
    if (!form) return;
    __try { ((setproj_t)(g_flBase + (SETPROJ_VA - IMG_BASE)))(form, w, w, 1); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("PROJECT set name faulted"); }
}

// Re-take every baseline after a project change (main thread). Nothing is sent.
static void send_lock(const char *t, uint32_t id);

static void proj_rebaseline(void) {
    void **items; int n = chan_list(&items), i, t, s, k;
    g_mixSeen = mix_count();
    known_from_list();
    memset(g_chU, 0, sizeof(g_chU));
    memset(g_fxU, 0, sizeof(g_fxU));
    plug_agreed_reset(1, 1);
    memset(g_chanPlugN, 0, sizeof(g_chanPlugN));
    memset(g_fxN, 0, sizeof(g_fxN));
    for (i = 0; i < n; i++) g_chU[i].inst = plugin_inst(items[i]);
    for (t = 0; t < mix_count() && t < MAX_MIX; t++)
        for (s = 0; s < MAX_FX_SLOTS; s++) g_fxU[t][s].inst = plugin_inst(fx_obj(t, s));
    notes_rebaseline();
    rescan();
    for (k = 0; k < g_nslot; k++) {
        // forgetting a lock isn't releasing it: the server would keep it and everyone else's clicks snap back
        if (g_slots[k].lockedByMe) send_lock("lock_release", g_slots[k].id);
        EnterCriticalSection(&g_slotLock);
        g_slots[k].last = read_value(g_slots[k].id);
        g_slots[k].lockedByMe = 0;
        InterlockedIncrement(&g_slots[k].gen);
        LeaveCriticalSection(&g_slotLock);
    }
    InterlockedIncrement(&g_structGen);
}

static void do_projsnap(void);

// Mixer tracks were added or removed here. Only a whole project carries that: the host sends theirs, a
// friend gets the host's back.
static void do_mixtracks(void) {
    int n = mix_count();
    if (n == g_mixSeen || !fl_ready() || fl_loading()) return;
    logmsg("MIXER track count %ld -> %d", g_mixSeen, n);
    proj_rebaseline();
    if (!g_ws) return;
    if (g_isLeader) {
        slog("added or removed mixer tracks");
        do_projsnap();
    } else {
        wchar_t *text = _wcsdup(L"Only the host can add or remove mixer tracks for now.\n\nAsk them to do it and you get "
                                L"the tracks automatically. Your mixer is being put back to the host's.");
        HANDLE th = text ? CreateThread(NULL, 0, missing_box, text, 0, NULL) : NULL;
        if (th) CloseHandle(th); else free(text);
        ws_send("{\"t\":\"op\",\"op\":{\"kind\":\"state.req\"}}");
    }
}

// {"t":"op","op":{"kind":"project.load","name":"<utf8>","data":"<b64>"}}
static void send_project(const char *kind, const unsigned char *d, size_t n, const wchar_t *name) {
    char nm[MAX_PATH * 3], esc[MAX_PATH * 6];
    int i, o = 0;
    nm[0] = 0;
    if (name && *name) WideCharToMultiByte(CP_UTF8, 0, name, -1, nm, sizeof(nm), NULL, NULL);
    for (i = 0; nm[i] && o < (int)sizeof(esc) - 7; i++) {
        unsigned char c = (unsigned char)nm[i];
        if (c == '"' || c == '\\') { esc[o++] = '\\'; esc[o++] = (char)c; }
        else if (c < 0x20) o += sprintf_s(esc + o, sizeof(esc) - o, "\\u%04x", c);
        else esc[o++] = (char)c;
    }
    esc[o] = 0;
    size_t cap = strlen(esc) + (n + 2) / 3 * 4 + 128;
    char *m = (char *)malloc(cap);
    int len = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"%s\",\"name\":\"%s\",\"data\":\"", kind, esc);
    b64enc(d, (int)n, m + len);
    strcat_s(m, cap, "\"}}");
    ws_send_samples(m, d, n);
    logmsg("PROJECT sent %S (%zu bytes)", (name && *name) ? name : L"(untitled)", n);
    { char part[MAX_PATH]; slog("sent the project %s", file_part((name && *name) ? name : L"(untitled)", part, MAX_PATH)); }
}

// ---- backups ----
// Every couple of minutes a copy of the open project goes to Documents\bimba\backups, so a crash loses little.
// FL's own file and its "unsaved" state stay as they are.
#define BACKUP_MS   120000
#define BACKUP_KEEP 60
#define BACKUP_MAX  512

typedef int (*flpev_t)(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end);
static int flp_walk(const unsigned char *d, size_t n, flpev_t cb, void *ctx);

// The project's content. Event 237 (time spent on it) changes on its own, so it doesn't count.
static int backup_hash_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    uint64_t *h = (uint64_t *)ctx;
    size_t i;
    (void)at; (void)end;
    if (id == 237) return 1;
    *h = (*h ^ (uint64_t)id) * 1099511628211ULL;
    for (i = 0; i < n; i++) *h = (*h ^ p[i]) * 1099511628211ULL;
    return 1;
}
static uint64_t backup_hash(const unsigned char *d, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    flp_walk(d, n, backup_hash_cb, &h);
    return h;
}

static int backup_cmp(const void *a, const void *b) { return _wcsicmp((const wchar_t *)a, (const wchar_t *)b); }

// Drops all but the newest `keep`. A backup someone saved over since (its time no longer matches its name,
// "backup_YYYYMMDD_HHMMSS ...") is their work now: it stays.
static void backup_prune(const wchar_t *dir, int keep) {
    static wchar_t names[BACKUP_MAX][MAX_PATH];
    wchar_t path[MAX_PATH * 2];
    WIN32_FIND_DATAW fd;
    HANDLE f;
    int n = 0, i;
    swprintf_s(path, MAX_PATH * 2, L"%s\\backup_*.flp", dir);
    if ((f = FindFirstFileW(path, &fd)) == INVALID_HANDLE_VALUE) return;
    do { if (n < BACKUP_MAX) wcscpy_s(names[n++], MAX_PATH, fd.cFileName); } while (FindNextFileW(f, &fd));
    FindClose(f);
    qsort(names, n, sizeof(names[0]), backup_cmp);                  // the name starts with the time
    for (i = 0; i < n - keep; i++) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        SYSTEMTIME utc, t;
        wchar_t stamp[20];
        swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, names[i]);
        if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) || !FileTimeToSystemTime(&a.ftLastWriteTime, &utc)
            || !SystemTimeToTzSpecificLocalTime(NULL, &utc, &t)) continue;
        swprintf_s(stamp, 20, L"%04d%02d%02d_%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        if (wcslen(names[i]) > 20 && !wcsncmp(names[i] + 7, stamp, 13)) DeleteFileW(path);
    }
}

// Leader: snapshot of the current project (FL's own project writer; the current file
// name stays as it is). Returns malloc'd bytes or NULL. Main thread.
static unsigned char *project_snapshot(size_t *n) {
    wchar_t path[MAX_PATH];
    char r = 0;
    *n = 0;
    swprintf_s(path, MAX_PATH, L"%S\\snapshot_%ld.flp", g_tmpDir, InterlockedIncrement(&g_tmpSeq));
    __try { r = ((saveproj_t)(g_flBase + (SAVEPROJ_VA - IMG_BASE)))(dstr_keep(path), 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("PROJECT snapshot faulted"); r = 0; }
    if (!r) { logmsg("PROJECT snapshot failed"); return NULL; }
    unsigned char *d = read_file_w(path, n);
    DeleteFileW(path);
    return d;
}

// Main thread.
static void do_backup(void) {
    static uint64_t last = 0;
    wchar_t dir[MAX_PATH], path[MAX_PATH * 2], cur[MAX_PATH], name[120];
    unsigned char *d;
    size_t n = 0;
    uint64_t h;
    SYSTEMTIME t;
    wchar_t *dot;
    DWORD k;
    if (g_mainWnd && !IsWindowEnabled(g_mainWnd)) return;          // a dialog is open: next time
    if ((d = project_snapshot(&n)) == NULL) return;
    h = backup_hash(d, n);
    k = GetEnvironmentVariableW(L"USERPROFILE", dir, MAX_PATH);
    if (h == last || !k || k >= MAX_PATH - 40) { free(d); return; }
    wcscat_s(dir, MAX_PATH, L"\\Documents\\bimba");
    CreateDirectoryW(dir, NULL);
    wcscat_s(dir, MAX_PATH, L"\\backups");
    CreateDirectoryW(dir, NULL);
    fl_ustr(PROJNAME_VA, cur, MAX_PATH);
    wcsncpy_s(name, 120, cur[0] ? base_name(cur) : L"untitled", _TRUNCATE);
    if ((dot = wcsrchr(name, L'.')) != NULL) *dot = 0;
    GetLocalTime(&t);
    swprintf_s(path, MAX_PATH * 2, L"%s\\backup_%04d%02d%02d_%02d%02d%02d %s.flp", dir,
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, name);
    if (write_file_w(path, d, n)) {
        last = h;
        logmsg("BACKUP %S (%zu bytes)", path, n);
        { char part[MAX_PATH]; slog("backup saved: %s", file_part(path, part, MAX_PATH)); }
        backup_prune(dir, BACKUP_KEEP);
    } else logmsg("BACKUP could not write %S", path);
    free(d);
}

// Leader, after a local load: work on <name>_flim_MMDD_hhmm.flp (a copy next to the original) and
// send that file to the members. Untitled projects (new from template) go as a snapshot.
static void leader_project_loaded(void) {
    wchar_t cur[MAX_PATH], flim[MAX_PATH + 16];
    size_t n = 0;
    unsigned char *d = NULL;
    fl_ustr(PROJNAME_VA, cur, MAX_PATH);
    if (cur[0] && file_exists_w(cur)) {
        if (!is_flim_name(cur)) {
            flim_name(cur, flim, MAX_PATH + 16);
            backup_existing(flim);                       // only if reopened within the same minute
            if (CopyFileW(cur, flim, FALSE)) {
                set_project_file(flim);
                logmsg("PROJECT working copy %S (original %S is never saved by Bimba-Multiplayer sessions)", flim, cur);
                wcscpy_s(cur, MAX_PATH, flim);
            } else logmsg("PROJECT could not create %S (error %lu); staying on the original", flim, GetLastError());
        }
        d = read_file_w(cur, &n);
        if (d) { send_project("project.load", d, n, base_name(cur)); free(d); return; }
    }
    d = project_snapshot(&n);
    if (d) { send_project("project.load", d, n, NULL); free(d); }
}

// A pause that ends with the same project can follow a moment in which FL showed everything at its defaults,
// and that went out as edits (seen: the host's master effects and EQ reset). What was sent just before the
// pause and reads differently now is sent again.
#define PROJ_RESEND_MS 3000
static int proj_stale(DWORD since, DWORD lastSent, uint32_t sent, uint32_t now) {
    return lastSent && (LONG)(since - lastSent) <= PROJ_RESEND_MS && now != REC_NONE && now != sent;
}
static void param_send(Slot *s, const char *key, uint32_t v, DWORD now);
static void proj_resend(void) {
    int i, n = 0;
    for (i = 0; i < g_nslot; i++) {
        Slot *s = &g_slots[i];
        uint32_t v = read_value(s->id);
        char key[32];
        if (!proj_stale(g_projSince, s->lastSent, s->sent, v)) continue;
        sprintf_s(key, sizeof(key), "param:%u", s->id);
        param_send(s, key, v, GetTickCount());
        n++;
    }
    if (n) logmsg("PROJECT unchanged: sent %d values again", n);
}

static void proj_end(void) {
    InterlockedExchange(&g_projDoneQueued, 0);
    InterlockedExchange(&g_projRemote, 0);
    InterlockedExchange(&g_projBusy, 0);
}

static void replay_held(void) {
    char **h;
    int n, i;
    EnterCriticalSection(&g_heldLock);
    h = g_held; n = g_nheld;
    g_held = NULL; g_nheld = g_capheld = 0;
    LeaveCriticalSection(&g_heldLock);
    if (n) logmsg("PROJECT replaying %d ops that arrived during the load", n);
    for (i = 0; i < n; i++) { handle_msg(h[i]); free(h[i]); }
    free(h);
}

static void do_projdone(void) {
    int remote = g_projRemote, same = 0;
    {
        // a real load replaces every channel object; same objects = cancelled open (or a big
        // preset change that tripped the bulk guard): nothing to send. FL can reallocate the
        // new channels at the old addresses, so a changed project file also counts as a load.
        void **items; int n = chan_list(&items), i;
        wchar_t now[MAX_PATH];
        same = items && g_nChKnown > 0 && n == g_nChKnown;
        for (i = 0; same && i < n; i++) if (items[i] != g_chKnown[i]) same = 0;
        fl_ustr(PROJNAME_VA, now, MAX_PATH);
        if (_wcsicmp(now, g_projNameAtBegin) != 0) same = 0;
    }
    proj_rebaseline();
    if (!same && !remote) g_orphan[0] = 0;      // another project now: the kept copy stays as it was
    if (same && !remote && !closing_now()) {
        logmsg("PROJECT unchanged after %lu ms (open cancelled?): nothing sent", GetTickCount() - g_projSince);
        proj_resend();
        proj_end();
        replay_held();                   // what the others did meanwhile still counts
        return;
    }
    if (closing_now()) { logmsg("PROJECT settled while FL is closing: nothing sent"); proj_end(); return; }
    logmsg("PROJECT settled after %lu ms (%d channels, %ld params)", GetTickCount() - g_projSince, g_nChKnown, g_nslot);
    if (remote) { proj_end(); replay_held(); return; }
    proj_end();
    if (g_isLeader) leader_project_loaded();
    else {
        logmsg("PROJECT loaded locally on a member: re-syncing to the leader's project");
        ws_send("{\"t\":\"op\",\"op\":{\"kind\":\"state.req\"}}");
    }
}

// Member: open the leader's project. it->path = UTF-16 path of the received file.
static void do_projload(const QItem *it) {
    const wchar_t *path = (const wchar_t *)it->path;
    void *form = fl_form(), *proj = fl_project();
    char r = 0;
    DWORD t0 = GetTickCount();
    wchar_t *w = dstr_keep(path);
    if (form && proj) __try {
        ((formfn_t)(g_flBase + (BUSYBEGIN_VA - IMG_BASE)))(form);
        r = ((projload_t)(*(void ***)proj)[FLPROJ_LOAD_SLOT])(proj, w, 0);   // flags 0: no "save changes?" prompt
        ((formfn_t)(g_flBase + (BUSYEND_VA - IMG_BASE)))(form);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("PROJECT load faulted"); }
    if (it->mode) set_project_file(path);                     // named: Ctrl+S saves the member's own copy
    g_mixSeen = mix_count();                                  // the host's tracks, not an edit made here
    logmsg("PROJECT opened %S ret=%d in %lu ms", path, r, GetTickCount() - t0);
    if (!r) {
        // FL says no while it is still starting or has a box open. What it shows isn't the host's project, so
        // applying their edits to it would crash it: keep holding them and ask again.
        wcscpy_s(g_projRetry, MAX_PATH * 2, path);
        g_projRetryMode = it->mode;
        InterlockedExchange(&g_projRetryAt, (LONG)((GetTickCount() + 2000) | 1));
        if (++g_projRefused == 10) {
            wchar_t *text = _wcsdup(L"FL Studio won't open the host's project yet.\n\nClose any box that is open in FL. "
                                    L"Still trying.");
            HANDLE th = text ? CreateThread(NULL, 0, missing_box, text, 0, NULL) : NULL;
            if (th) CloseHandle(th); else free(text);
        }
        return;
    }
    g_projRefused = 0;
    slog("got the host's project");
}

// Leader: a member asked for the project (join or re-sync).
static void do_projsnap(void) {
    wchar_t cur[MAX_PATH];
    size_t n = 0;
    unsigned char *d = project_snapshot(&n);
    if (!d) return;
    fl_ustr(PROJNAME_VA, cur, MAX_PATH);
    send_project("project.load", d, n, cur[0] ? base_name(cur) : NULL);
    free(d);
}

// Member (recv thread): store the leader's project and queue the load.
static void on_project_load(const char *m) {
    const char *nk = strstr(m, "\"name\":\""), *dk = strstr(m, "\"data\":\"");
    wchar_t name[MAX_PATH], dir[MAX_PATH], path[MAX_PATH * 2];
    char nm[MAX_PATH * 3];
    int o = 0, i;
    size_t n = 0;
    if (!dk) return;
    if (nk) {
        for (nk += 8; *nk && *nk != '"' && o < (int)sizeof(nm) - 1; nk++) {
            if (*nk == '\\' && nk[1]) nk++;
            nm[o++] = *nk;
        }
    }
    nm[o] = 0;
    name[0] = 0;
    if (o) MultiByteToWideChar(CP_UTF8, 0, nm, -1, name, MAX_PATH);
    for (i = 0; name[i]; i++) if (wcschr(L"\\/:*?\"<>|", name[i])) name[i] = L'_';
    if (name[0] && !is_flim_name(name)) {                      // members also work on a session copy
        wchar_t tmp[MAX_PATH];
        flim_name(name, tmp, MAX_PATH);
        wcscpy_s(name, MAX_PATH, tmp);
    }
    dk += 8;
    const char *e = strchr(dk, '"');
    if (!e) return;
    unsigned char *d = b64dec(dk, (size_t)(e - dk), &n);
    {
        char theirs[32], mine[32];
        if (!project_fit(d, n, theirs, mine)) {
            logmsg("PROJECT made with FL %s, this is %s: not loaded, leaving the session", theirs, mine);
            free(d);
            net_disconnect();
            net_status(NET_ERR, "Host has another FL build (%s)", theirs);
            net_alert("The host has a newer FL Studio than you: update yours, or let the person with the older FL host.\n\n"
                      "The host has %s, you have %s, so Bimba-Multiplayer left the session.", theirs, mine);
            return;
        }
    }
    samples_rewrite(&d, &n);
    if (name[0]) {
        DWORD k = GetEnvironmentVariableW(L"USERPROFILE", dir, MAX_PATH);
        if (!k || k >= MAX_PATH) wcscpy_s(dir, MAX_PATH, L"C:");
        wcscat_s(dir, MAX_PATH, L"\\Documents\\bimba");
        SHCreateDirectoryExW(NULL, dir, NULL);
        swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, name);
        backup_existing(path);
    } else swprintf_s(path, MAX_PATH * 2, L"%S\\project_%ld.flp", g_tmpDir, InterlockedIncrement(&g_tmpSeq));
    if (!write_file_w(path, d, n)) { logmsg("PROJECT could not write %S", path); free(d); return; }
    free(d);
    // supersede anything queued or held from the previous project
    EnterCriticalSection(&g_heldLock);
    for (i = 0; i < g_nheld; i++) free(g_held[i]);
    g_nheld = 0;
    LeaveCriticalSection(&g_heldLock);
    InterlockedExchange(&g_projBusy, 1);
    InterlockedExchange(&g_projRemote, 1);
    InterlockedExchange(&g_projDoneQueued, 0);
    g_projSince = GetTickCount();
    logmsg("PROJECT received %S (%zu bytes): loading", path, n);
    InterlockedExchange(&g_projRetryAt, 0);
    QItem q; memset(&q, 0, sizeof(q));
    q.type = T_PROJLOAD;
    q.mode = name[0] != 0;
    q.path = (char *)_wcsdup(path);
    enqueue(&q);
}

// ---- a friend's copy, given back ----
// A friend who loses the host keeps the project in Documents\bimba\send-back\<host>.flp (fresh while they work
// on alone) and sends it to that host the next time they join them, so a host crash loses nothing.

static int back_path(const wchar_t *host, wchar_t *path, int cap) {
    wchar_t user[MAX_PATH], name[64];
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    int i;
    if (!k || k >= MAX_PATH - 40) return 0;
    wcsncpy_s(name, 64, host, _TRUNCATE);
    for (i = 0; name[i]; i++) if (name[i] < 32 || wcschr(L"\\/:*?\"<>|", name[i])) name[i] = L'_';
    swprintf_s(path, cap, L"%s\\Documents\\bimba", user);
    CreateDirectoryW(path, NULL);
    wcscat_s(path, cap, L"\\send-back");
    CreateDirectoryW(path, NULL);
    swprintf_s(path + wcslen(path), cap - wcslen(path), L"\\%s.flp", name);
    return 1;
}

// "Save this moment": a dated copy of the project as it is now, in Documents\bimba\moments. Everyone
// in the session saves one; `mine` = we pressed the button.
static void do_moment(int mine) {
    static DWORD last = 0;
    wchar_t user[MAX_PATH], path[MAX_PATH * 2];
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    SYSTEMTIME t;
    size_t n = 0;
    unsigned char *d;
    if (!k || k >= MAX_PATH - 60 || (last && GetTickCount() - last < 3000) || fl_loading() || g_patDepth) return;
    if ((d = project_snapshot(&n)) == NULL) return;
    last = GetTickCount();
    GetLocalTime(&t);
    swprintf_s(path, MAX_PATH * 2, L"%s\\Documents\\bimba", user);
    CreateDirectoryW(path, NULL);
    wcscat_s(path, MAX_PATH * 2, L"\\moments");
    CreateDirectoryW(path, NULL);
    swprintf_s(path + wcslen(path), MAX_PATH * 2 - wcslen(path), L"\\%04d-%02d-%02d %02d.%02d.%02d.flp",
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    if (write_file_w(path, d, n)) {
        if (mine) slog("saved this moment");
        fl_hint("Moment saved to Documents\\bimba\\moments");
    } else logmsg("MOMENT could not write %S", path);
    free(d);
}

static void do_keepcopy(void) {
    wchar_t path[MAX_PATH * 2];
    size_t n = 0;
    unsigned char *d;
    if (!g_orphan[0] || !back_path(g_orphan, path, MAX_PATH * 2) || (d = project_snapshot(&n)) == NULL) return;
    if (!write_file_w(path, d, n)) logmsg("SENDBACK could not write %S", path);
    free(d);
}

// We are back with `host`: send what we kept. Runs before their project replaces ours.
static void do_sendback(const wchar_t *host) {
    wchar_t path[MAX_PATH * 2], sent[MAX_PATH * 2 + 8], me[96];
    size_t n = 0;
    unsigned char *d;
    if (!back_path(host, path, MAX_PATH * 2)) return;
    if (!_wcsicmp(host, g_orphan)) do_keepcopy();      // this FL carried on after the drop: what it has now
    g_orphan[0] = 0;
    if (!file_exists_w(path) || (d = read_file_w(path, &n)) == NULL) return;
    me[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, g_myName, -1, me, 96);
    send_project("project.back", d, n, me);
    free(d);
    swprintf_s(sent, MAX_PATH * 2 + 8, L"%s.sent", path);
    MoveFileExW(path, sent, MOVEFILE_REPLACE_EXISTING);
}

// Host (recv thread): a friend's copy. Saved beside ours and never opened by itself.
static void on_project_back(const char *m) {
    const char *nk = strstr(m, "\"name\":\""), *dk = strstr(m, "\"data\":\""), *e;
    wchar_t who[64], user[MAX_PATH], path[MAX_PATH * 2], *text;
    char theirs[32], mine[32], nm[192];
    unsigned char *d;
    size_t n = 0;
    SYSTEMTIME t;
    int o = 0, i;
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    if (!dk || !k || k >= MAX_PATH - 40 || (e = strchr(dk + 8, '"')) == NULL) return;
    if (nk) for (nk += 8; *nk && *nk != '"' && o < (int)sizeof(nm) - 1; nk++) nm[o++] = *nk;
    nm[o] = 0;
    who[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, nm, -1, who, 64);
    who[63] = 0;
    for (i = 0; who[i]; i++) if (who[i] < 32 || wcschr(L"\\/:*?\"<>|", who[i])) who[i] = L'_';
    if ((d = b64dec(dk + 8, (size_t)(e - (dk + 8)), &n)) == NULL) return;
    samples_rewrite(&d, &n);
    if (flp_other_build(d, n, theirs, mine)) restamp_preset(d, n, mine);    // a newer 25.x friend
    GetLocalTime(&t);
    swprintf_s(path, MAX_PATH * 2, L"%s\\Documents\\bimba", user);
    CreateDirectoryW(path, NULL);
    swprintf_s(path + wcslen(path), MAX_PATH * 2 - wcslen(path), L"\\from %s %02d%02d_%02d%02d%02d.flp", who[0] ? who : L"friend",
               t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    if (write_file_w(path, d, n)) {
        logmsg("SENDBACK saved %S (%zu bytes)", path, n);
        slog("got a copy of the project back, saved in Documents\\bimba");
        text = (wchar_t *)malloc(800 * sizeof(wchar_t));
        if (text) {
            swprintf_s(text, 800, L"%s sent back their copy of the project from when you disconnected:\n\n%s\n\n"
                       L"Nothing was replaced. To carry on from it, open it in FL (File > Open) and everyone gets it.",
                       who[0] ? who : L"Your friend", path);
            HANDLE th = CreateThread(NULL, 0, missing_box, text, 0, NULL);
            if (th) CloseHandle(th); else free(text);
        }
    } else logmsg("SENDBACK could not write %S", path);
    free(d);
}

// Member (recv thread): keep ops for after the load. Returns 1 if held.
static int hold_if_loading(const char *m) {
    if (!g_projBusy || g_isLeader || !strstr(m, "\"t\":\"op\"")) return 0;
    EnterCriticalSection(&g_heldLock);
    if (g_nheld == g_capheld) { g_capheld = g_capheld ? g_capheld * 2 : 64; g_held = (char **)realloc(g_held, sizeof(char *) * g_capheld); }
    g_held[g_nheld++] = _strdup(m);
    LeaveCriticalSection(&g_heldLock);
    return 1;
}

// Poll thread, project mode: absorb everything, wait for FL's load to end and go quiet.
static void proj_poll(DWORD now) {
    static uint64_t sig = 0;
    static DWORD sigSince = 0, lastRescan = 0;
    int k, n, t, s, p;
    if (fl_loading() || g_inHook) { sigSince = now; return; }          // don't touch FL mid-load
    if (g_projRetryAt) {
        if ((LONG)(now - (DWORD)g_projRetryAt) >= 0) {
            QItem q; memset(&q, 0, sizeof(q));
            q.type = T_PROJLOAD; q.mode = g_projRetryMode; q.path = (char *)_wcsdup(g_projRetry);
            InterlockedExchange(&g_projRetryAt, 0);
            g_projSince = now;
            enqueue(&q);
        }
        sigSince = now; return;
    }
    if (now - lastRescan > 500) { rescan(); lastRescan = now; }
    for (k = 0; k < g_nslot; k++) g_slots[k].last = read_value(g_slots[k].id);
    {
        void **items; uint64_t h = 1469598103934665603ull;
        n = chan_list(&items);
        for (k = 0; k < n && items; k++) { h ^= (uint64_t)(uintptr_t)items[k]; h *= 1099511628211ull; }
        for (t = 0; t < mix_count() && t < MAX_MIX; t++)
            for (s = 0; s < MAX_FX_SLOTS; s++) { h ^= (uint64_t)(uintptr_t)fx_obj(t, s); h *= 1099511628211ull; }
        for (p = 1; p < MAX_PAT; p += 1) { h ^= notes_hash(p); h *= 1099511628211ull; }
        h ^= (uint64_t)g_nslot * 0x9E3779B97F4A7C15ull;
        if (h != sig) { sig = h; sigSince = now; }
    }
    if (g_projDoneQueued) return;
    if ((now - g_projSince >= 1000 && now - sigSince >= PROJ_SETTLE_MS) || now - g_projSince > PROJ_MAX_MS) {
        InterlockedExchange(&g_projDoneQueued, 1);
        enqueue_unit(T_PROJDONE, 0, 0, 0, 0, NULL);
    }
}

// ---------------- pattern structure (insert, clone, delete, split...) ----------------
// These renumber patterns, so they can't travel as per-pattern edits (every later pattern would
// look changed). FL runs them as TFLProject virtual methods; we hook those vmt slots, send the
// call itself once FL has done it here (nothing if it was cancelled), and the peers make the same
// call. Afterwards both sides re-take their baselines: the renumbered patterns aren't edits.
// Open-array arguments arrive as (pointer, high index).
#define PATOP_N       6
static const int PATOP_SLOT[PATOP_N] = {
    0xd8,       // Clone(pats[])
    0xe0,       // Delete(pats[]): asks for confirmation
    0xe8,       // (pats[], a, target): drag-rearrange
    0xf0,       // (pats[], a, b, c)
    0xf8,       // Insert(pattern): "Insert one"
    0x100,      // SplitByChannel(pats[])
};
#define PATOP_INSERT  4            // the one slot that takes a single pattern number
#define MSGBOX_VA     (g_fl.MSGBOX)        // FL's message box (text, flags, callback) -> button id (detoured)
#define MSGBOX_CORE_VA (g_fl.MSGBOX_CORE)  //   25.2: what it calls: (text, flags, 3, callback)
typedef uint64_t (*patop_t)(void *self, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e);
typedef int (*msgcore_t)(void *text, uint32_t flags, uint8_t kind, void *cb);
typedef int (*msgbox_t)(void *text, uint32_t flags, void *cb);
static msgbox_t g_mbOrig = NULL;          // 25.1: FL's message box, through a trampoline
static patop_t g_patOrig[PATOP_N];
static volatile LONG g_patRemote = 0;     // replaying a peer's op: don't send it back
static volatile LONG g_mbAuto = 0;        // main thread: FL message boxes are answered without showing

// Detour target for FL's message box. A peer's op must not wait for a dialog here: answer
// OK / Yes (what the peer already chose) while g_mbAuto is set; otherwise FL's own code.
static int msgbox_detour(void *text, uint32_t flags, void *cb) {
    if (g_mbAuto) {
        uint32_t t = flags & 0xf;
        logmsg("PATTERN op: answered FL's dialog (flags 0x%x)", flags);
        return (t == MB_YESNO || t == MB_YESNOCANCEL) ? IDYES : IDOK;
    }
    if (g_mbOrig) return g_mbOrig(text, flags, cb);
    return ((msgcore_t)(g_flBase + (MSGBOX_CORE_VA - IMG_BASE)))(text, flags, 3, cb);
}

// Everything a pattern op can renumber: notes, names, colors, lengths, markers.
static uint64_t pat_sig(void) {
    uint64_t h = 1469598103934665603ull, x;
    int p;
    for (p = 1; p < MAX_PAT; p++) {
        x = notes_hash(p); h = fnv_add(h, &x, 8);
        x = meta_hash(M_PAT, p); h = fnv_add(h, &x, 8);
        x = meta_hash(M_PMARK, p); h = fnv_add(h, &x, 8);
    }
    return h;
}

static uint64_t patop_common(int k, void *self, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    int send = !g_patRemote && !g_patDepth && g_ws && !g_projBusy && !closing_now();
    uint64_t sig = send ? pat_sig() : 0, r;
    InterlockedIncrement(&g_patDepth);
    r = g_patOrig[k](self, a, b, c, d, e);
    InterlockedDecrement(&g_patDepth);
    if (!send) return r;
    if (pat_sig() == sig) { logmsg("PATTERN op 0x%x: nothing changed (cancelled?), not sent", PATOP_SLOT[k]); return r; }
    {
        char m[8192];
        int o = sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"pat.op\",\"s\":%d,\"p\":[", PATOP_SLOT[k]);
        if (k == PATOP_INSERT) o += sprintf_s(m + o, sizeof(m) - o, "%d", (int)a);
        else {
            int i, n = (int)b + 1;
            __try { for (i = 0; i < n && i < MAX_PAT; i++) o += sprintf_s(m + o, sizeof(m) - o, "%s%d", i ? "," : "", ((int *)a)[i]); }
            __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("PATTERN op 0x%x: bad pattern list, not sent", PATOP_SLOT[k]); return r; }
        }
        sprintf_s(m + o, sizeof(m) - o, "],\"a\":%d,\"b\":%d,\"c\":%u}}", (int)c, (int)d, (unsigned)(uint16_t)e);
        ws_send(m);
        logmsg("PATTERN op sent: %.200s", m);
    }
    notes_rebaseline();
    return r;
}
#define PATOP_HOOK(k) static uint64_t patop_hook##k(void *s, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) \
    { return patop_common(k, s, a, b, c, d, e); }
PATOP_HOOK(0) PATOP_HOOK(1) PATOP_HOOK(2) PATOP_HOOK(3) PATOP_HOOK(4) PATOP_HOOK(5)
static const patop_t PATOP_HOOKS[PATOP_N] = { patop_hook0, patop_hook1, patop_hook2, patop_hook3, patop_hook4, patop_hook5 };

// Once, when FL's project object exists: hook the vmt slots and detour the message box.
static void patops_install(void) {
    void **vmt;
    unsigned char *mb = (unsigned char *)(g_flBase + (MSGBOX_VA - IMG_BASE));
    unsigned char jmp[12] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0 };   // mov rax, imm64; jmp rax
    void *target = (void *)msgbox_detour;
    DWORD old;
    int k;
    char *proj = (char *)fl_project();
    if (!proj) { logmsg("PATTERN ops: no project object, not hooked"); return; }
    vmt = *(void ***)proj;
    // 25.2: the detour replaces the whole 12-byte wrapper. 25.1 has no wrapper: the detour goes over
    // the core's first 12 bytes (push r13 / rdi / rsi / rbx; sub rsp, 0x38; mov rbx, rcx - nothing
    // position-dependent), which run from a trampoline that jumps back behind them.
    // Either way: only over the exact bytes we know.
    if (memcmp(mb, g_fl.msgbox == 2 ? "\x41\x55\x57\x56\x53\x48\x83\xec\x38\x48\x89\xcb"
                                    : "\x48\x83\xec\x28\xb0\x03\x4d\x89\xc1\x41\x89\xc0", 12) != 0) {
        logmsg("PATTERN ops: FL's message box looks different, not hooked");
        return;
    }
    if (g_fl.msgbox == 2 && !g_mbOrig) {
        unsigned char *t = (unsigned char *)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        void *back = mb + 12;
        if (!t) { logmsg("PATTERN ops: no trampoline memory, not hooked"); return; }
        memcpy(t, mb, 12);
        memcpy(t + 12, "\xFF\x25\x00\x00\x00\x00", 6);      // jmp [rip+0]
        memcpy(t + 18, &back, 8);
        FlushInstructionCache(GetCurrentProcess(), t, 26);
        g_mbOrig = (msgbox_t)t;
    }
    if (!VirtualProtect(vmt + (0xd8 - g_fl.PROJ_SHIFT - g_fl.PAT_SHIFT) / 8, 8 * PATOP_N, PAGE_EXECUTE_READWRITE, &old)) { logmsg("PATTERN ops: vmt not writable"); return; }
    for (k = 0; k < PATOP_N; k++) {
        int at = (PATOP_SLOT[k] - (int)g_fl.PROJ_SHIFT - (int)g_fl.PAT_SHIFT) / 8;     // PATOP_SLOT is 2025's, also on the wire
        g_patOrig[k] = (patop_t)vmt[at];
        vmt[at] = (void *)PATOP_HOOKS[k];
    }
    VirtualProtect(vmt + (0xd8 - g_fl.PROJ_SHIFT - g_fl.PAT_SHIFT) / 8, 8 * PATOP_N, old, &old);
    memcpy(jmp + 2, &target, 8);
    if (VirtualProtect(mb, sizeof(jmp), PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(mb, jmp, sizeof(jmp));
        VirtualProtect(mb, sizeof(jmp), old, &old);
        FlushInstructionCache(GetCurrentProcess(), mb, sizeof(jmp));
    }
    logmsg("PATTERN ops hooked (vmt %p)", (void *)vmt);
}

// Main thread, from the message hook (also inside modal loops): while a peer's op is replayed,
// FL's follow-up dialogs (Insert opens a rename box) are closed as if cancelled. The peer's
// own choice (e.g. the name) arrives as its own edit.
static BOOL CALLBACK close_name_dlg(HWND h, LPARAM lp) {
    DWORD pid = 0;
    (void)lp;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && wnd_class_is(h, "TNameEditForm")) {
        PostMessageW(h, WM_CLOSE, 0, 0);
        logmsg("PATTERN op: closed FL's rename box");
    }
    return TRUE;
}
static void patop_dialogs(void) {
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (!g_mbAuto || now - last < 50) return;
    last = now;
    EnumWindows(close_name_dlg, 0);
}

static void on_pat_op(const char *m) {
    QItem q; memset(&q, 0, sizeof(q));
    q.type = T_PATOP; q.path = _strdup(m);
    enqueue(&q);
}

// A peer's pattern op (main thread): the same call here, dialogs answered as the peer did.
static void do_patop(const QItem *it) {
    const char *m = it->path, *q = strstr(m, "\"p\":[");
    int slot = 0, k, n = 0, a = 0, b = 0, c = 0;
    static int pats[MAX_PAT];
    void *proj = fl_project();
    if (!q || !proj || !int_after(m, NULL, "\"s\":", &slot)) return;
    for (k = 0; k < PATOP_N && PATOP_SLOT[k] != slot; k++) {}
    if (k == PATOP_N || !g_patOrig[k]) { logmsg("PATTERN op 0x%x: not supported here", slot); return; }
    for (q += 5; *q && *q != ']' && n < MAX_PAT; ) {
        char *e;
        pats[n++] = (int)strtol(q, &e, 10);
        if (e == q) break;
        q = e;
        if (*q == ',') q++;
    }
    if (!n) return;
    int_after(m, NULL, "\"a\":", &a);
    int_after(m, NULL, "\"b\":", &b);
    int_after(m, NULL, "\"c\":", &c);
    InterlockedExchange(&g_patRemote, 1);
    InterlockedExchange(&g_mbAuto, 1);
    InterlockedIncrement(&g_patDepth);
    __try {
        if (k == PATOP_INSERT) g_patOrig[k](proj, (uint64_t)(int64_t)pats[0], 0, 0, 0, 0);
        else g_patOrig[k](proj, (uint64_t)pats, (uint64_t)(int64_t)(n - 1), (uint64_t)(int64_t)a, (uint64_t)(int64_t)b, (uint64_t)(uint16_t)c);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("PATTERN op 0x%x faulted", slot); }
    InterlockedDecrement(&g_patDepth);
    InterlockedExchange(&g_mbAuto, 0);
    InterlockedExchange(&g_patRemote, 0);
    notes_rebaseline();
    logmsg("PATTERN op applied: slot 0x%x, %d patterns (first %d)", slot, n, pats[0]);
}

// ---------------- unit locks (mutexing) ----------------
// Notes of a pattern ("pat:<n>") and the clips of an arrangement ("clips:<a>") sync as whole
// units, so two people editing the same unit at once would overwrite each other. Whoever
// changes a unit first takes its lock (server-arbitrated; ops carry the key and the server
// drops ops on keys someone else holds). While someone else holds it, a local change is
// reverted to the last agreed state and FL's hint bar says who is editing. A lock is released
// ULOCK_IDLE_MS after its owner's last change. Params keep their own per-param locks.
#define ULOCK_MAX      2048
#define ULOCK_IDLE_MS  1000
#define HINT_EVERY_MS  1500
typedef struct {
    char  key[32];
    int   mine;              // we hold it (granted or optimistically requested)
    int   granted;           // the server confirmed it
    int   peer;              // someone else holds it
    DWORD lastLocal;         // our last change under it
    DWORD lastHint;
    int   stateSent;         // plugin key: a plug.state went out under it before the grant
    char  owner[64];
} ULock;
static ULock g_ulocks[ULOCK_MAX];
static int   g_nulocks = 0;
static CRITICAL_SECTION g_ulockLock;   // also guards the last/pending state buffers below

// Last agreed state per unit (what a revert restores) and our sent-but-unconfirmed state.
typedef struct { unsigned char *d; unsigned n; int known; } UState;
static UState g_patLast[MAX_PAT], g_patPend[MAX_PAT];
static UState g_clipLast, g_clipPend;
static int    g_clipLastArr = -1;

static void ustate_set(UState *s, const unsigned char *d, unsigned n, size_t rec) {
    free(s->d);
    s->d = n ? (unsigned char *)malloc((size_t)n * rec) : NULL;
    if (n) memcpy(s->d, d, (size_t)n * rec);
    s->n = n; s->known = 1;
}
static void ustate_move(UState *dst, UState *src) { free(dst->d); *dst = *src; memset(src, 0, sizeof(*src)); }

static ULock *ulock_get(const char *key, int create) {
    int i;
    for (i = 0; i < g_nulocks; i++) if (strcmp(g_ulocks[i].key, key) == 0) return &g_ulocks[i];
    if (!create || g_nulocks >= ULOCK_MAX) return NULL;
    memset(&g_ulocks[g_nulocks], 0, sizeof(ULock));
    strcpy_s(g_ulocks[g_nulocks].key, sizeof(g_ulocks[0].key), key);
    return &g_ulocks[g_nulocks++];
}

static void peer_name(const char *id, char *out, int cap) {
    char pat[96];
    const char *p, *q;
    sprintf_s(pat, sizeof(pat), "\"id\":\"%s\",\"name\":\"", id);
    p = strstr(g_peersJson, pat);
    if (p && (p += strlen(pat), q = strchr(p, '"')) && q - p < cap) { memcpy(out, p, q - p); out[q - p] = 0; }
    else strcpy_s(out, cap, "another user");
}

// FL's hint bar (top left). Main thread. The string is kept: FL may hold on to it.
static void fl_hint(const char *msg) {
    wchar_t w[256];
    void *form = fl_form();
    if (!form) return;
    MultiByteToWideChar(CP_UTF8, 0, msg, -1, w, 256);
    __try { ((hint_t)(g_flBase + (HINT_VA - IMG_BASE)))(form, dstr_keep(w), 0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("hint faulted"); }
}

// "plug:ch:<i>" / "plug:fx:<track>:<slot>" -> unit. Returns 0 if key is no plugin key.
static int plug_parse(const char *key, int *unit, int *a, int *b) {
    *b = 0;
    if (sscanf_s(key, "plug:ch:%d", a) == 1) { *unit = U_CH; return *a >= 0 && *a < MAX_CH; }
    if (sscanf_s(key, "plug:fx:%d:%d", a, b) == 2) { *unit = U_FX; return *a >= 0 && *a < MAX_MIX && *b >= 0 && *b < MAX_FX_SLOTS; }
    return 0;
}

static void unit_label(const char *key, char *out, int cap) {
    int unit, a, b, g;
    if (sscanf_s(key, "pat:%d:%d", &a, &g) == 2) sprintf_s(out, cap, "Channel %d in pattern %d", g + 1, a);
    else if (sscanf_s(key, "clips:%d:%d", &a, &g) == 2) sprintf_s(out, cap, "Playlist track %d", 500 - g);
    else if (strncmp(key, "pat:", 4) == 0) sprintf_s(out, cap, "Pattern %d", atoi(key + 4));
    else if (strncmp(key, "clips:", 6) == 0) strcpy_s(out, cap, "The playlist");
    else if (plug_parse(key, &unit, &a, &b)) {
        if (unit == U_FX) _snprintf_s(out, cap, _TRUNCATE, "Mixer insert %d slot %d", a, b + 1);
        else {
            char name[48] = "";
            __try {
                const wchar_t *w = *(const wchar_t **)((char *)chan_obj(a) + 0x50);   // CH_NAME
                if (w && !WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof(name), NULL, NULL)) name[0] = 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) { name[0] = 0; }
            if (name[0]) _snprintf_s(out, cap, _TRUNCATE, "Channel '%s'", name);
            else _snprintf_s(out, cap, _TRUNCATE, "Channel %d", a + 1);
        }
    }
    else strcpy_s(out, cap, key);
}

static void hint_locked(ULock *l) {
    char who[64], what[96], msg[200];
    DWORD now = GetTickCount();
    if (now - l->lastHint < HINT_EVERY_MS) return;
    l->lastHint = now;
    peer_name(l->owner, who, sizeof(who));
    unit_label(l->key, what, sizeof(what));
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "%s is being edited by %s", what, who);
    fl_hint(msg);
}

// Before sending a local change of unit `key` (main thread). Returns 1 = go ahead (lock
// requested/held, op must carry the key), 0 = someone else holds it: caller reverts.
static int ulock_local(const char *key, int *already) {
    int r = 1;
    char m[96];
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(key, 1);
    *already = 0;
    if (!l) { LeaveCriticalSection(&g_ulockLock); return 1; }
    if (l->peer) { hint_locked(l); r = 0; }
    else {
        *already = l->granted;
        if (!l->mine) {
            l->mine = 1;
            sprintf_s(m, sizeof(m), "{\"t\":\"lock_acquire\",\"key\":\"%s\"}", key);
            ws_send(m);
        }
        l->lastLocal = GetTickCount();
    }
    LeaveCriticalSection(&g_ulockLock);
    return r;
}

// Poll thread: give back locks we stopped using.
static void ulock_release_idle(DWORD now) {
    int i;
    char m[96];
    EnterCriticalSection(&g_ulockLock);
    for (i = 0; i < g_nulocks; i++) {
        ULock *l = &g_ulocks[i];
        if (l->mine && now - l->lastLocal > ULOCK_IDLE_MS) {
            sprintf_s(m, sizeof(m), "{\"t\":\"lock_release\",\"key\":\"%s\"}", l->key);
            ws_send(m);
            l->mine = 0; l->granted = 0;
        }
    }
    LeaveCriticalSection(&g_ulockLock);
}

// State bookkeeping for a unit key. commit: our pending state becomes the agreed one.
static void unit_commit(const char *key) {
    if (strncmp(key, "pat:", 4) == 0) {
        int p = atoi(key + 4);
        if (p >= 1 && p < MAX_PAT && g_patPend[p].known) ustate_move(&g_patLast[p], &g_patPend[p]);
    } else if (strncmp(key, "clips:", 6) == 0 && g_clipPend.known) {
        ustate_move(&g_clipLast, &g_clipPend);
        g_clipLastArr = atoi(key + 6);
    }
}

// Main thread: restore the last agreed state of a unit (our change lost the lock race or
// was made while someone else held the lock).
static void unit_revert(const char *key) {
    unsigned char *d = NULL;
    unsigned n = 0;
    int known = 0, idx = -1, isPat = strncmp(key, "pat:", 4) == 0;
    int unit, a, b, g;
    if (sscanf_s(key, "pat:%d:%d", &a, &g) == 2 || sscanf_s(key, "clips:%d:%d", &a, &g) == 2) {
        // one channel's notes / one track's clips: the holder's op for that group replaces ours here
        logmsg("LOCK %s: our change lost the race; the holder's version replaces it", key);
        return;
    }
    if (plug_parse(key, &unit, &a, &b)) {
        // params were snapped back already (plug_undo); a state we sent was dropped by the server
        int sent = 0;
        EnterCriticalSection(&g_ulockLock);
        ULock *l = ulock_get(key, 0);
        if (l) { sent = l->stateSent; l->stateSent = 0; }
        LeaveCriticalSection(&g_ulockLock);
        if (sent) plug_revert_state(unit, a, b);
        logmsg("LOCK %s held by another user: local change reverted%s", key, sent ? " (state)" : "");
        return;
    }
    EnterCriticalSection(&g_ulockLock);
    if (isPat) {
        idx = atoi(key + 4);
        if (idx >= 1 && idx < MAX_PAT && g_patLast[idx].known) {
            known = 1; n = g_patLast[idx].n;
            if (n) { d = (unsigned char *)malloc((size_t)n * NOTE_SIZE); memcpy(d, g_patLast[idx].d, (size_t)n * NOTE_SIZE); }
            free(g_patPend[idx].d); memset(&g_patPend[idx], 0, sizeof(UState));
        }
    } else if (strncmp(key, "clips:", 6) == 0) {
        idx = atoi(key + 6);
        if (g_clipLast.known && g_clipLastArr == idx) {
            known = 1; n = g_clipLast.n;
            if (n) { d = (unsigned char *)malloc((size_t)n * CLIP_SIZE); memcpy(d, g_clipLast.d, (size_t)n * CLIP_SIZE); }
            free(g_clipPend.d); memset(&g_clipPend, 0, sizeof(UState));
        }
    }
    LeaveCriticalSection(&g_ulockLock);
    if (!known) { logmsg("LOCK %s: no agreed state to revert to", key); return; }
    if (isPat) notes_apply(idx, d, n); else clips_apply(idx, d, n);
    free(d);
    logmsg("LOCK %s held by another user: local change reverted", key);
}

static void do_unitrevert(const QItem *it) {
    unit_revert(it->path);
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(it->path, 0);
    if (l) hint_locked(l);
    LeaveCriticalSection(&g_ulockLock);
}

// Inbound lock messages for unit keys (recv thread). Returns 1 if handled.
static int on_unit_lock(const char *m) {
    const char *k = strstr(m, "\"key\":\"");
    char key[32], owner[64] = "";
    int i = 0, granted, released = strstr(m, "\"t\":\"lock_released\"") != NULL;
    if (!k) return 0;
    k += 7;
    if (strncmp(k, "pat:", 4) != 0 && strncmp(k, "clips:", 6) != 0 && strncmp(k, "plug:", 5) != 0) return 0;
    while (k[i] && k[i] != '"' && i < (int)sizeof(key) - 1) { key[i] = k[i]; i++; }
    key[i] = 0;
    granted = strstr(m, "\"granted\":true") != NULL;
    {
        const char *o = strstr(m, "\"owner\":\"");
        if (o) { o += 9; for (i = 0; o[i] && o[i] != '"' && i < (int)sizeof(owner) - 1; i++) owner[i] = o[i]; owner[i] = 0; }
    }
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(key, 1);
    if (l) {
        if (released) l->peer = 0;
        else if (strcmp(owner, g_myId) == 0) {
            if (granted) { l->mine = 1; l->granted = 1; l->peer = 0; l->stateSent = 0; unit_commit(key); plug_undo(key, 0); }
        } else {
            int lost = !granted;                     // denials go only to the side that asked: our change lost
            l->peer = 1; l->mine = 0; l->granted = 0;
            strcpy_s(l->owner, sizeof(l->owner), owner);
            if (lost) plug_undo(key, 1);             // plugin params we changed meanwhile: snap back
            if (lost) {
                QItem q; memset(&q, 0, sizeof(q));
                q.type = T_UNITREVERT; q.path = _strdup(key);
                enqueue(&q);
                logmsg("LOCK %s denied (held by %s): reverting our change", key, owner);
            }
        }
    }
    LeaveCriticalSection(&g_ulockLock);
    return 1;
}

// A remote change replaced a unit we had an unsent edit in: say who is editing it.
static void hint_if_held(const char *key) {
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(key, 0);
    if (l && l->peer) { hint_locked(l); logmsg("LOCK %s: our unsent edit was replaced by the lock holder's", key); }
    LeaveCriticalSection(&g_ulockLock);
}

// ---- plugin lock ----
// One lock per plugin (channel generator or mixer effect slot): "plug:ch:<i>" / "plug:fx:<t>:<s>".
// Any local change of the plugin takes it (a param tweak or a state change); param.set and
// plug.state ops carry it, so the server drops them while a peer holds it. While a peer holds
// it, local param tweaks snap back and a local state change is undone by reloading the last
// agreed state. A denied request (race) snaps back the params changed while it was pending.
static UState g_plugLastCh[MAX_CH];
static UState g_plugLastFx[MAX_MIX][MAX_FX_SLOTS];
static volatile DWORD g_hintQueuedAt = 0;

static void plug_key(int unit, int a, int b, char *key, int cap) {
    if (unit == U_CH) sprintf_s(key, cap, "plug:ch:%d", a);
    else sprintf_s(key, cap, "plug:fx:%d:%d", a, b);
}
static UState *plug_last(int unit, int a, int b) {
    if (unit == U_CH) return (a >= 0 && a < MAX_CH) ? &g_plugLastCh[a] : NULL;
    return (a >= 0 && a < MAX_MIX && b >= 0 && b < MAX_FX_SLOTS) ? &g_plugLastFx[a][b] : NULL;
}
// Diagnostics: log how a unit's new state differs from its last agreed one. Main thread.
static void plug_diff_log(int unit, int a, int b, const unsigned char *d, size_t n) {
    char what[48];
    unsigned char *old = NULL;
    size_t on = 0;
    EnterCriticalSection(&g_ulockLock);
    UState *ls = plug_last(unit, a, b);
    if (ls && ls->known && ls->n) { old = (unsigned char *)malloc(ls->n); memcpy(old, ls->d, ls->n); on = ls->n; }
    LeaveCriticalSection(&g_ulockLock);
    sprintf_s(what, sizeof(what), "%s %d/%d", unit == U_CH ? "ch" : "fx", a, b);
    if (old) state_diff_log(what, old, on, d, n);
    else logmsg("DIFF %s: no agreed state to compare", what);
    free(old);
}
// Plugin param id -> its unit. 0 for channel/mixer basics (vol, pan, route...).
static int plug_param_unit(uint32_t id, int *unit, int *a, int *b) {
    return !IS_MUTE_ID(id) && (id & 0xFFFF) >= REC_PLUG_FIRST && unit_of_id(id, unit, a, b);
}
// Someone else holds the plugin's lock (they are loading a preset / sending its state). key = its key.
static int plug_held_by_peer(int unit, int a, int b, char *key, int cap) {
    int r;
    plug_key(unit, a, b, key, cap);
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(key, 0);
    r = l && l->peer;
    LeaveCriticalSection(&g_ulockLock);
    return r;
}

// Last agreed state of a plugin (.fst bytes): set on baseline, send and remote apply. NULL clears.
static void plug_agreed_set(int unit, int a, int b, const unsigned char *d, size_t n) {
    EnterCriticalSection(&g_ulockLock);
    UState *s = plug_last(unit, a, b);
    if (s) {
        if (d && n) ustate_set(s, d, (unsigned)n, 1);
        else { free(s->d); memset(s, 0, sizeof(*s)); }
    }
    LeaveCriticalSection(&g_ulockLock);
}
// Channel indices moved / project replaced: stored states no longer belong to their index.
static void plug_agreed_reset(int channels, int fx) {
    int i, j;
    EnterCriticalSection(&g_ulockLock);
    if (channels) for (i = 0; i < MAX_CH; i++) { free(g_plugLastCh[i].d); memset(&g_plugLastCh[i], 0, sizeof(UState)); }
    if (fx)
        for (i = 0; i < MAX_MIX; i++)
            for (j = 0; j < MAX_FX_SLOTS; j++) { free(g_plugLastFx[i][j].d); memset(&g_plugLastFx[i][j], 0, sizeof(UState)); }
    LeaveCriticalSection(&g_ulockLock);
}

static int load_queued(int unit, int a, int b) {
    int i, r = 0;
    EnterCriticalSection(&g_qLock);
    for (i = g_qh; i != g_qt && !r; i = (i + 1) % QCAP)
        r = g_q[i].type == T_LOAD && g_q[i].unit == unit && g_q[i].a == a && g_q[i].b == b;
    LeaveCriticalSection(&g_qLock);
    return r;
}

// Main thread: reload the plugin's last agreed state (our state change lost to the lock holder).
static void plug_revert_state(int unit, int a, int b) {
    plug_reload(unit, a, b, 0);
}
static void plug_reload(int unit, int a, int b, int retry) {
    unsigned char *d = NULL;
    unsigned n = 0;
    if (load_queued(unit, a, b)) return;         // the holder's newer state is about to replace ours anyway
    EnterCriticalSection(&g_ulockLock);
    UState *s = plug_last(unit, a, b);
    if (s && s->known && s->n) {
        d = (unsigned char *)malloc(s->n);
        if (d) { memcpy(d, s->d, s->n); n = s->n; }
    }
    LeaveCriticalSection(&g_ulockLock);
    if (!d) { logmsg("PLUG %s %d/%d: no agreed state to revert to", unit == U_CH ? "ch" : "fx", a, b); return; }
    char *path = tmp_path("rv");
    FILE *f = NULL;
    if (fopen_s(&f, path, "wb") == 0 && f) {
        size_t written = fwrite(d, 1, n, f);
        if (fclose(f) || written != n || load_queued(unit, a, b)) {
            DeleteFileA(path); free(path); free(d); return;
        }
        if (retry) {
            QItem item = {0};
            item.unit = unit; item.a = a; item.b = b; item.path = path; item.mode = LOAD_ZEN_RETRY;
            logmsg("PLUG ZENOLOGY ch %d still on previous state, retrying once", a);
            do_load(&item);
            DeleteFileA(path); free(path); free(d); return;
        }
        enqueue_unit(T_LOAD, unit, a, b, 0, path);
        logmsg("PLUG %s %d/%d: reverting to the agreed state (%u bytes)", unit == U_CH ? "ch" : "fx", a, b, n);
    } else free(path);
    free(d);
}

// Main thread, before sending a plug.state: 1 = go ahead under *key, 0 = a peer holds the plugin.
static int plug_lock_send(int unit, int a, int b, char *key, int cap) {
    int already;
    plug_key(unit, a, b, key, cap);
    if (!ulock_local(key, &already)) return 0;
    if (!already) {
        EnterCriticalSection(&g_ulockLock);
        ULock *l = ulock_get(key, 0);
        if (l) l->stateSent = 1;
        LeaveCriticalSection(&g_ulockLock);
    }
    return 1;
}

// Poll thread, a local plugin param change: 1 = send it under *key, 0 = a peer holds the
// plugin (the caller snaps the param back). Changes made before the grant remember their
// previous value in case the request is denied.
static int plug_lock_param(int unit, int a, int b, Slot *s, uint32_t prev, char *key, int cap) {
    int r = 1;
    char m[96];
    plug_key(unit, a, b, key, cap);
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(key, 1);
    if (l && l->peer) r = 0;
    else if (l) {
        if (!l->mine) {
            l->mine = 1;
            sprintf_s(m, sizeof(m), "{\"t\":\"lock_acquire\",\"key\":\"%s\"}", key);
            ws_send(m);
        }
        if (!l->granted && !s->hasUndo) { s->undo = prev; s->hasUndo = 1; }
        l->lastLocal = GetTickCount();
    }
    LeaveCriticalSection(&g_ulockLock);
    return r;
}

// Lock answer for a plugin key: granted -> forget the undo values; denied -> apply them.
static void plug_undo(const char *key, int apply) {
    int unit, a, b, k, n = 0;
    if (!plug_parse(key, &unit, &a, &b)) return;
    for (k = 0; k < g_nslot; k++) {
        Slot *s = &g_slots[k];
        int u2, a2, b2;
        if (!s->hasUndo || !plug_param_unit(s->id, &u2, &a2, &b2) || u2 != unit || a2 != a || b2 != b) continue;
        if (apply) { enqueue_apply(s->id, s->undo); n++; }
        s->hasUndo = 0;
    }
    if (n) logmsg("LOCK %s denied: %d params snapped back", key, n);
}

// Poll thread: show the hint for a held plugin (throttled; FL calls happen on the main thread).
static void enqueue_hint(const char *key) {
    DWORD now = GetTickCount();
    if (now - g_hintQueuedAt < HINT_EVERY_MS) return;
    g_hintQueuedAt = now;
    QItem q; memset(&q, 0, sizeof(q));
    q.type = T_HINT; q.path = _strdup(key);
    enqueue(&q);
}

static void do_hint(const QItem *it) {
    EnterCriticalSection(&g_ulockLock);
    ULock *l = ulock_get(it->path, 0);
    if (l && l->peer) hint_locked(l);
    LeaveCriticalSection(&g_ulockLock);
}

// ---- where everyone is working ----
// Each client tells the others which FL window it last clicked or typed in (its caption, e.g.
// "Piano roll - Kick · Pattern 3", "Mixer - Insert 2", a plugin's name). Shown after the status
// text, and in full in FL's hint bar when the mouse is over the flim status.
#define FOCUS_MAX     32
#define FOCUS_POLL_MS 300
typedef struct { char id[64]; char where[200]; } PeerFocus;
static PeerFocus g_focus[FOCUS_MAX];
static int g_nfocus = 0;                   // guarded by g_netTextLock
static volatile LONG g_focusResend = 0;    // someone joined: tell them where we are

// Caption of the FL form h is in, without FL's icon glyphs (private-use characters).
static int focus_label(char *out, int cap) {
    HWND h = g_focusHwnd;
    wchar_t t[200], c[200];
    int i, o = 0;
    while (h && h != g_mainForm && !is_fl_form(h)) h = GetParent(h);
    if (!h || h == g_mainForm) return 0;                // toolbar, menus...: keep the last place
    InternalGetWindowText(h, t, 200);
    for (i = 0; t[i] && o < 190; i++) if (t[i] < 0xE000 || t[i] > 0xF8FF) c[o++] = t[i];
    while (o && (c[o - 1] == L' ' || c[o - 1] == L'-')) o--;
    c[o] = 0;
    if (!o) return 0;
    if (wnd_class_is(h, "TEventEditForm") && wcsncmp(c, L"Piano roll", 10) == 0) {
        int pat = 0;
        wchar_t nm[64] = L"";
        __try {
            pat = **(int **)(g_flBase + (g_fl.CURPAT - IMG_BASE));        // current pattern (what the piano roll edits)
            if (pat >= 1 && pat < MAX_PAT) {
                const wchar_t *n = *(const wchar_t **)(pat_rec(pat) + PAT_NAME);
                int k = ustr_len(n);
                if (k > 60) k = 60;
                if (k) { memcpy(nm, n, (size_t)k * 2); nm[k] = 0; }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { pat = 0; }
        if (pat >= 1 && pat < MAX_PAT) {
            if (nm[0]) swprintf_s(c + o, 200 - o, L" \x00B7 %s", nm);
            else swprintf_s(c + o, 200 - o, L" \x00B7 Pattern %d", pat);
        }
    }
    return WideCharToMultiByte(CP_UTF8, 0, c, -1, out, cap, NULL, NULL) > 1;
}

// Poll thread: send our place when it changed (or someone new is here).
static void focus_poll(DWORD now) {
    static DWORD last = 0;
    static char sent[200] = "";
    char cur[200], esc[420], m[512];
    if (now - last < FOCUS_POLL_MS || !g_ws) return;
    last = now;
    if (!focus_label(cur, sizeof(cur))) {
        if (!g_focusResend || !sent[0]) return;
        strcpy_s(cur, sizeof(cur), sent);
    }
    if (strcmp(cur, sent) == 0 && !InterlockedExchange(&g_focusResend, 0)) return;
    strcpy_s(sent, sizeof(sent), cur);
    json_esc(cur, esc, sizeof(esc));
    sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"focus\",\"w\":\"%s\"}}", esc);
    ws_send(m);
}

// Inbound focus op (recv thread): {"t":"op","seq":..,"from":"<id>","op":{"kind":"focus","w":"..."}}
static void on_focus(const char *m) {
    const char *f = strstr(m, "\"from\":\""), *w = strstr(m, "\"w\":\"");
    char id[64], where[200];
    int i, o = 0;
    if (!f || !w) return;
    for (f += 8, i = 0; f[i] && f[i] != '"' && i < (int)sizeof(id) - 1; i++) id[i] = f[i];
    id[i] = 0;
    for (w += 5; *w && *w != '"' && o < (int)sizeof(where) - 1; w++) {
        if (*w == '\\' && w[1]) {
            w++;
            if (*w == 'u') { for (i = 0; i < 4 && w[1]; i++) w++; continue; }   // json_esc only escapes control characters this way
        }
        where[o++] = *w;
    }
    where[o] = 0;
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_nfocus && strcmp(g_focus[i].id, id) != 0; i++) {}
    if (i == g_nfocus && g_nfocus < FOCUS_MAX) strcpy_s(g_focus[g_nfocus++].id, sizeof(g_focus[0].id), id);
    if (i < g_nfocus) strcpy_s(g_focus[i].where, sizeof(g_focus[0].where), where);
    LeaveCriticalSection(&g_netTextLock);
    if (g_peersJson[0]) net_show_connected(g_peersJson);
}

// "Alex: Piano roll - Kick<sep>Bo: Mixer" for the people in the session now (any thread).
static void focus_summary(char *out, int cap, const char *sep) {
    int i, o = 0;
    out[0] = 0;
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_nfocus; i++) {
        char pat[96], who[64];
        const char *p, *q;
        sprintf_s(pat, sizeof(pat), "\"id\":\"%s\",\"name\":\"", g_focus[i].id);
        if (!g_focus[i].where[0] || !(p = strstr(g_peersJson, pat))) continue;   // left the session
        p += strlen(pat);
        q = strchr(p, '"');
        if (!q || q - p >= (int)sizeof(who)) continue;
        memcpy(who, p, q - p); who[q - p] = 0;
        o += _snprintf_s(out + o, cap - o, _TRUNCATE, "%s%s: %s", o ? sep : "", who, g_focus[i].where);
        if (o < 0 || o >= cap - 1) break;
    }
    LeaveCriticalSection(&g_netTextLock);
}

// ---- where everyone is pointing ----
// While the mouse is over the piano roll's note grid or the playlist, its position goes out in
// song terms (tick + key, or tick + track), so it lands on the same note / bar for everyone
// whatever their zoom, scroll or window size. Each peer is shown as a small arrow with their name
// on top of our editor when it shows the same pattern / arrangement: click-through windows owned
// by FL's main form, hidden when something else covers that point of the editor.
#define PRFORM_VA (g_fl.PRFORM)    // global -> var -> piano roll form (NULL until first opened)
#define CURPAT_VA (g_fl.CURPAT)    // global -> int: current pattern (what the piano roll edits)
#define ED_HWND       0x45c        // editor form: window handle
#define ED_TICKSPERPX (g_fl.ED_TICKSPERPX)        //   double: ticks per pixel (horizontal zoom)
#define ED_HSCROLL    (g_fl.ED_HSCROLL)        //   int: horizontal scroll, pixels
#define PR_GRID       (g_fl.PR_GRID)        // piano roll form: TEventPanel_PR (note grid)
#define PL_GRID       (g_fl.PL_GRID)        // playlist form: TEventPanel_AU (clip grid)
#define CTL_BOUNDS    0x90         // control: Left, Top, Width, Height in its form's client area
#define GRID_VSCROLL  (g_fl.GRID_VSCROLL)        // grid panel: vertical scroll, pixels
#define PR_TOPKEY     0x418        // piano roll grid: y = (topkey - key) * keyh - vscroll
#define PR_KEYH       0x520
#define TRK_TOP       0xb4         // playlist track (arrangement + t * 0x114): top y and height, pixels
#define TRK_H         0xb8
#define CUR_SEND_MS   33
#define CUR_STALE_MS  30000        // nothing from them for this long: hide (they walked away)
#define CUR_KEY       RGB(255, 0, 254)   // transparent colour of the arrow windows

typedef struct { HWND h; int L, T, W, H, hs, vs, topkey, keyh; double tpp; char *arr; } EdGeom;
// sx, sy, sp, spl, drawn: where the arrow is drawn now, on which pattern / editor, and when
typedef struct { char id[64]; char w[4]; int p, x, y, why; DWORD at; HWND ov; char name[64];
                 float sx, sy; int sp, spl; DWORD drawn; } PeerCursor;
static PeerCursor g_cur[FOCUS_MAX];
static int g_curNoCover = 0;               // FLIM_CURSOR_NOCOVER=1 (tests): show arrows even where FL is covered
static int g_ncur = 0;                     // guarded by g_netTextLock

// Where an editor's grid is and how it maps (any thread; FL's own fields, SEH-guarded).
// pl: 0 = piano roll, 1 = playlist. 0 = not there / not visible.
static int ed_geom(int pl, EdGeom *g) {
    __try {
        char *form = **(char ***)(g_flBase + ((pl ? PLFORM_VA : PRFORM_VA) - IMG_BASE)), *grid;
        if (!form) return 0;
        grid = *(char **)(form + (pl ? PL_GRID : PR_GRID));
        if (!grid) return 0;
        g->h = (HWND)(uintptr_t)*(uint32_t *)(form + ED_HWND);
        g->L = *(int *)(grid + CTL_BOUNDS); g->T = *(int *)(grid + CTL_BOUNDS + 4);
        g->W = *(int *)(grid + CTL_BOUNDS + 8); g->H = *(int *)(grid + CTL_BOUNDS + 12);
        g->tpp = *(double *)(form + ED_TICKSPERPX);
        g->hs = *(int *)(form + ED_HSCROLL);
        g->vs = *(int *)(grid + GRID_VSCROLL);
        g->topkey = *(int *)(grid + PR_TOPKEY);
        g->keyh = *(int *)(grid + PR_KEYH);
        g->arr = pl ? arr_obj(cur_arr()) : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    if (!g->h || !IsWindowVisible(g->h) || g->W <= 0 || g->H <= 0 || !(g->tpp > 0) || (!pl && g->keyh <= 0) || (pl && !g->arr)) return 0;
    return 1;
}
static int cur_pat(void) {
    __try { return **(int **)(g_flBase + (CURPAT_VA - IMG_BASE)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// Playlist track t: top y and height in the grid (before scrolling).
static int trk_rows(char *arr, int t, int *top, int *h) {
    __try {
        *top = *(int *)(arr + (size_t)t * PL_TRK_STRIDE + TRK_TOP);
        *h = *(int *)(arr + (size_t)t * PL_TRK_STRIDE + TRK_H);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return 1;
}

// Screen point -> song position on editor pl: x = tick, y = key * 100 (piano roll) or
// track * 100 + percent into the track (playlist). 0 = not over that grid.
static int cur_from_screen(int pl, POINT s, int *ctx, int *x, int *y) {
    EdGeom g;
    HWND hw = WindowFromPoint(s);
    int t, top, h, yy;
    if (!ed_geom(pl, &g) || (hw != g.h && !IsChild(g.h, hw))) return 0;
    ScreenToClient(g.h, &s);
    s.x -= g.L; s.y -= g.T;
    if (s.x < 0 || s.y < 0 || s.x >= g.W || s.y >= g.H) return 0;
    *x = (int)((s.x + g.hs) * g.tpp);
    if (!pl) {
        *y = (int)(((double)g.topkey - (double)(s.y + g.vs) / g.keyh) * 100.0);
        *ctx = cur_pat();
        return *ctx >= 1;
    }
    yy = s.y + g.vs;
    for (t = 1; t <= PL_TRK_MAX && trk_rows(g.arr, t, &top, &h); t++)
        if (h > 0 && yy >= top && yy < top + h) { *y = t * 100 + (yy - top) * 100 / h; *ctx = cur_arr(); return 1; }
    return 0;
}

// Song position -> screen point on our editor pl. 1 = there, 0 = editor closed / scrolled away,
// -1 = covered by another window.
static int cur_to_screen(int pl, int x, int y, POINT *s) {
    EdGeom g;
    HWND hw;
    if (!ed_geom(pl, &g)) return 0;
    s->x = g.L + (int)(x / g.tpp) - g.hs;
    if (!pl) s->y = g.T + (int)(((double)g.topkey - y / 100.0) * g.keyh) - g.vs;
    else {
        int t = y / 100, top, h;
        if (t < 1 || t > PL_TRK_MAX || !trk_rows(g.arr, t, &top, &h)) return 0;
        s->y = g.T + top - g.vs + h * (y % 100) / 100;
    }
    if (s->x < g.L || s->y < g.T || s->x >= g.L + g.W || s->y >= g.T + g.H) return 0;
    ClientToScreen(g.h, s);
    hw = WindowFromPoint(*s);          // a plugin or another app on top? (our arrows let the point through)
    return g_curNoCover || hw == g.h || IsChild(g.h, hw) || wnd_class_is(hw, "FlimCursor") ? 1 : -1;
}

// Poll thread: tell the others where our mouse is (only while it is over a grid and moving).
static void cursor_poll(DWORD now) {
    static DWORD last = 0;
    static char sent[96] = "";
    char cur[96], m[192];
    POINT s;
    int pl, ctx = 0, x = 0, y = 0, on = 0;
    if (now - last < CUR_SEND_MS || !g_ws) return;
    last = now;
    if (GetCursorPos(&s))
        for (pl = 0; pl < 2 && !on; pl++)
            if (cur_from_screen(pl, s, &ctx, &x, &y)) {
                on = 1;
                sprintf_s(cur, sizeof(cur), "\"w\":\"%s\",\"p\":%d,\"x\":%d,\"y\":%d", pl ? "pl" : "pr", ctx, x, y);
            }
    if (!on) strcpy_s(cur, sizeof(cur), "\"w\":\"\"");
    if (strcmp(cur, sent) == 0) return;
    strcpy_s(sent, sizeof(sent), cur);
    sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"cur\",%s}}", cur);
    ws_send(m);
}

// Inbound cur op (recv thread): {"t":"op",..,"from":"<id>","op":{"kind":"cur","w":"pr","p":3,"x":..,"y":..}}
static void on_cursor(const char *m) {
    const char *f = strstr(m, "\"from\":\""), *w = strstr(m, "\"w\":\"");
    char id[64];
    int i, p = 0, x = 0, y = 0;
    if (!f || !w) return;
    for (f += 8, i = 0; f[i] && f[i] != '"' && i < (int)sizeof(id) - 1; i++) id[i] = f[i];
    id[i] = 0;
    int_after(m, NULL, "\"p\":", &p);
    int_after(m, NULL, "\"x\":", &x);
    int_after(m, NULL, "\"y\":", &y);
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_ncur && strcmp(g_cur[i].id, id) != 0; i++) {}
    if (i == g_ncur && g_ncur < FOCUS_MAX) { memset(&g_cur[i], 0, sizeof(g_cur[i])); g_cur[i].why = -1; strcpy_s(g_cur[g_ncur++].id, sizeof(g_cur[0].id), id); }
    if (i < g_ncur) {
        PeerCursor *c = &g_cur[i];
        int on = w[5] == 'p' && (w[6] == 'r' || w[6] == 'l');
        c->w[0] = on ? 'p' : 0; c->w[1] = on ? w[6] : 0; c->w[2] = 0;
        c->p = p; c->x = x; c->y = y; c->at = GetTickCount();
    }
    LeaveCriticalSection(&g_netTextLock);
}

static COLORREF cursor_color(const char *id) {
    static const COLORREF pal[] = { RGB(0xff, 0x8a, 0x3d), RGB(0x3d, 0xc8, 0xff), RGB(0xb4, 0x6c, 0xff), RGB(0x5c, 0xe0, 0x7a),
                                    RGB(0xff, 0x5c, 0x8a), RGB(0xff, 0xd2, 0x3d), RGB(0x3d, 0xff, 0xd8), RGB(0xff, 0x6c, 0xff) };
    uint64_t h = fnv_add(1469598103934665603ull, id, strlen(id));
    return pal[h % (sizeof(pal) / sizeof(pal[0]))];
}
static HFONT cursor_font(int sc) {
    return CreateFontW(-13 * sc / 100, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Segoe UI");
}

// Arrow + name label; everything in CUR_KEY is see-through. GWLP_USERDATA = colour, "sc" = scale %.
static LRESULT CALLBACK cursor_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc, lb;
        SIZE ts;
        wchar_t name[64];
        int sc = (int)(intptr_t)GetPropW(h, L"sc"), n, k;
        HBRUSH bk = CreateSolidBrush(CUR_KEY), br = CreateSolidBrush((COLORREF)GetWindowLongPtrW(h, GWLP_USERDATA));
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(0x20, 0x20, 0x20));
        HFONT f = cursor_font(sc);
        POINT arrow[7] = { {0, 0}, {0, 16}, {4, 12}, {7, 19}, {10, 18}, {7, 11}, {12, 11} };
        HGDIOBJ of, op, ob;
        GetClientRect(h, &rc);
        FillRect(dc, &rc, bk);
        for (k = 0; k < 7; k++) { arrow[k].x = arrow[k].x * sc / 100; arrow[k].y = arrow[k].y * sc / 100; }
        op = SelectObject(dc, pen); ob = SelectObject(dc, br); of = SelectObject(dc, f);
        Polygon(dc, arrow, 7);
        n = GetWindowTextW(h, name, 64);
        GetTextExtentPoint32W(dc, name, n, &ts);
        lb.left = 12 * sc / 100; lb.top = 16 * sc / 100;
        lb.right = lb.left + ts.cx + 8 * sc / 100; lb.bottom = lb.top + ts.cy + 2 * sc / 100;
        RoundRect(dc, lb.left, lb.top, lb.right, lb.bottom, 6 * sc / 100, 6 * sc / 100);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(0x10, 0x10, 0x10));
        TextOutW(dc, lb.left + 4 * sc / 100, lb.top + 1 * sc / 100, name, n);
        SelectObject(dc, of); SelectObject(dc, op); SelectObject(dc, ob);
        DeleteObject(f); DeleteObject(pen); DeleteObject(br); DeleteObject(bk);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_DESTROY) RemovePropW(h, L"sc");
    return DefWindowProcW(h, m, wp, lp);
}

static HWND cursor_window(const char *id, const char *name) {
    static int reg = 0;
    wchar_t wn[64];
    HDC dc = GetDC(g_mainForm);
    int sc = MulDiv(GetDeviceCaps(dc, LOGPIXELSY), 100, 96);
    HFONT f = cursor_font(sc);
    HGDIOBJ of = SelectObject(dc, f);
    SIZE ts;
    HWND h;
    if (!reg) {
        WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = cursor_proc; wc.hInstance = g_hinst; wc.lpszClassName = L"FlimCursor";
        RegisterClassW(&wc);
        reg = 1;
    }
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wn, 64);
    GetTextExtentPoint32W(dc, wn, (int)wcslen(wn), &ts);
    SelectObject(dc, of); DeleteObject(f);
    ReleaseDC(g_mainForm, dc);
    h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FlimCursor", wn, WS_POPUP,
                        0, 0, (12 + 8 + 2) * sc / 100 + ts.cx, (16 + 4) * sc / 100 + ts.cy, g_mainForm, NULL, g_hinst, NULL);
    if (!h) return NULL;
    SetLayeredWindowAttributes(h, CUR_KEY, 0, LWA_COLORKEY);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cursor_color(id));
    SetPropW(h, L"sc", (HANDLE)(intptr_t)sc);
    return h;
}

// Where to draw an arrow this frame: part of the way to where they are now, so their updates look like motion.
static float cur_ease(float at, int target, DWORD dt) {
    float d = (float)target - at;
    return d < 1 && d > -1 ? (float)target : at + d * (float)dt / ((float)dt + 45.0f);
}

// Main thread (net bar timer): place, show or hide every peer's arrow.
static void cursor_update(void) {
    DWORD now = GetTickCount();
    int i, live = g_netState == NET_ON && g_mainForm && !IsIconic(g_mainForm);
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_ncur; i++) {
        PeerCursor *c = &g_cur[i];
        POINT s;
        char pat[96], name[64];
        const char *p = NULL, *q;
        int pl = c->w[1] == 'l', why;
        static const char *const WHY[] = { "shown", "not connected / FL minimized", "not over a grid", "idle",
                                           "left", "other pattern / arrangement", "not in view", "covered" };
        sprintf_s(pat, sizeof(pat), "\"id\":\"%s\",\"name\":\"", c->id);
        why = !live ? 1 : !c->w[0] ? 2 : now - c->at >= CUR_STALE_MS ? 3 : !(p = strstr(g_peersJson, pat)) ? 4 :
              c->p != (pl ? cur_arr() : cur_pat()) ? 5 : 0;
        if (!why) {
            // glide within one editor and pattern; jump when the arrow appears or moves to another
            if (c->why != 0 || c->sp != c->p || c->spl != pl) { c->sx = (float)c->x; c->sy = (float)c->y; }
            else { c->sx = cur_ease(c->sx, c->x, now - c->drawn); c->sy = cur_ease(c->sy, c->y, now - c->drawn); }
            c->sp = c->p; c->spl = pl; c->drawn = now;
            int r = cur_to_screen(pl, (int)c->sx, (int)c->sy, &s);
            why = r > 0 ? 0 : r == 0 ? 6 : 7;
        }
        if (why != c->why) { c->why = why; logmsg("CURSOR %s: %s", c->id, WHY[why]); }
        if (why) {
            if (c->ov && IsWindowVisible(c->ov)) ShowWindow(c->ov, SW_HIDE);
            continue;
        }
        p += strlen(pat);
        q = strchr(p, '"');
        if (!q || q - p >= (int)sizeof(name)) continue;
        memcpy(name, p, q - p); name[q - p] = 0;
        if (c->ov && strcmp(name, c->name) != 0) { DestroyWindow(c->ov); c->ov = NULL; }   // renamed: new label size
        if (!c->ov) {
            strcpy_s(c->name, sizeof(c->name), name);
            if (!(c->ov = cursor_window(c->id, name))) continue;
        }
        SetWindowPos(c->ov, HWND_TOP, s.x, s.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    LeaveCriticalSection(&g_netTextLock);
}

// ---- what the others just changed: a glow in their color that fades out ----
// Notes (piano roll) and clips (playlist) another person added or changed get a filled rectangle in
// that person's color over our editor, fading from GLOW_ALPHA to nothing in GLOW_MS. One click-through
// per-pixel-alpha window per editor, owned by FL's main form, sized to the editor's grid.
#define GLOW_MS     1500
#define GLOW_ALPHA  170
#define GLOW_MAX    256
typedef struct { int pl, ctx, x0, x1, y; COLORREF c; DWORD at; } Glow;   // x: ticks; y: key (pr) / track (pl)
static Glow g_glow[GLOW_MAX];
static int  g_nglow = 0;                    // guarded by g_netTextLock
static HWND g_glowWnd[2];
static char g_lastFrom[64];                 // who sent the op being applied (recv thread)

// Recv thread: remember the sender of the op that is about to be queued.
static void glow_note_sender(const char *m) {
    const char *f = strstr(m, "\"from\":\"");
    int i = 0;
    if (f) for (f += 8; f[i] && f[i] != '"' && i < (int)sizeof(g_lastFrom) - 1; i++) g_lastFrom[i] = f[i];
    g_lastFrom[i] = 0;
}

static void glow_add(int pl, int ctx, int x0, int x1, int y, const char *from) {
    DWORD now = GetTickCount();
    int i, k = -1;
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_nglow; i++) if (now - g_glow[i].at >= GLOW_MS) { k = i; break; }   // reuse an expired one
    if (k < 0 && g_nglow < GLOW_MAX) k = g_nglow++;
    if (k >= 0) {
        Glow *g = &g_glow[k];
        g->pl = pl; g->ctx = ctx; g->x0 = x0; g->x1 = x1 > x0 ? x1 : x0 + 1; g->y = y;
        g->c = cursor_color(from && from[0] ? from : "?"); g->at = now;
    }
    LeaveCriticalSection(&g_netTextLock);
}

// Main thread: the records of a group that are new / changed after a remote apply glow.
// old/now: grp_sorted lists of that group before and after (records of other groups are skipped).
static void glow_changed(int isPat, int idx, unsigned grp, const unsigned char *old, unsigned no, const unsigned char *now, unsigned nn) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned i, j;
    for (i = 0; i < nn; i++) {
        const unsigned char *r = now + i * sz;
        int seen = 0;
        if (grp_of(r, isPat) != grp) continue;
        for (j = 0; j < no && !seen; j++) seen = rec_cmp(old + j * sz, r, sz) == 0;
        if (seen) continue;
        {
            int pos = *(const int32_t *)r, len = *(const int32_t *)(r + 8);
            if (len <= 0) len = 96;
            if (isPat) glow_add(0, idx, pos, pos + len, *(const uint16_t *)(r + 12), g_lastFrom);
            else glow_add(1, idx, pos, pos + len, 500 - (int)*(const uint16_t *)(r + CLIP_GRP_OFS), g_lastFrom);
        }
    }
}

static HWND glow_window(int pl) {
    static int reg = 0;
    if (!reg) {
        WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = DefWindowProcW; wc.hInstance = g_hinst; wc.lpszClassName = L"FlimGlow";
        RegisterClassW(&wc);
        reg = 1;
    }
    if (!g_glowWnd[pl])
        g_glowWnd[pl] = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FlimGlow", L"",
                                        WS_POPUP, 0, 0, 1, 1, g_mainForm, NULL, g_hinst, NULL);
    return g_glowWnd[pl];
}

// Main thread (net bar timer): draw the live glows of one editor; hide its window when none.
static void glow_paint(int pl, DWORD now) {
    EdGeom g;
    HWND w;
    POINT org = { 0, 0 };
    int i, any = 0, ctx = pl ? cur_arr() : cur_pat();
    uint32_t *px;
    BITMAPINFO bi;
    HBITMAP bmp;
    HDC sdc, mdc;
    if (!g_glowWnd[pl] && !g_nglow) return;
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_nglow; i++) if (g_glow[i].pl == pl && g_glow[i].ctx == ctx && now - g_glow[i].at < GLOW_MS) any = 1;
    LeaveCriticalSection(&g_netTextLock);
    if (!any || !ed_geom(pl, &g) || g_netState != NET_ON || IsIconic(g_mainForm)) {
        if (g_glowWnd[pl] && IsWindowVisible(g_glowWnd[pl])) ShowWindow(g_glowWnd[pl], SW_HIDE);
        return;
    }
    if (!(w = glow_window(pl))) return;
    ClientToScreen(g.h, &org);
    org.x += g.L; org.y += g.T;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = g.W; bi.bmiHeader.biHeight = -g.H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    sdc = GetDC(NULL);
    mdc = CreateCompatibleDC(sdc);
    bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (!bmp) { DeleteDC(mdc); ReleaseDC(NULL, sdc); return; }
    memset(px, 0, (size_t)g.W * g.H * 4);
    EnterCriticalSection(&g_netTextLock);
    for (i = 0; i < g_nglow; i++) {
        Glow *e = &g_glow[i];
        int x0, x1, y0, y1, x, y, a;
        if (e->pl != pl || e->ctx != ctx || now - e->at >= GLOW_MS) continue;
        a = GLOW_ALPHA * (int)(GLOW_MS - (now - e->at)) / GLOW_MS;
        x0 = (int)(e->x0 / g.tpp) - g.hs; x1 = (int)(e->x1 / g.tpp) - g.hs;
        if (!pl) { y0 = (int)(((double)g.topkey - e->y) * g.keyh) - g.vs; y1 = y0 + g.keyh; }
        else { int top, h; if (!trk_rows(g.arr, e->y, &top, &h)) continue; y0 = top - g.vs; y1 = y0 + h; }
        if (x1 - x0 < 3) x1 = x0 + 3;
        if (!g_curNoCover) {                      // under a plugin window etc.: not drawn there
            POINT c = { (x0 + x1) / 2 + g.L, (y0 + y1) / 2 + g.T };
            HWND hw;
            ClientToScreen(g.h, &c);
            hw = WindowFromPoint(c);
            if (hw != g.h && !IsChild(g.h, hw)) continue;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > g.W) x1 = g.W;
        if (y1 > g.H) y1 = g.H;
        for (y = y0; y < y1; y++)
            for (x = x0; x < x1; x++) {
                uint32_t *p = &px[(size_t)y * g.W + x];
                int edge = y == y0 || y == y1 - 1 || x == x0 || x == x1 - 1, aa = edge ? (a * 3 / 2 > 255 ? 255 : a * 3 / 2) : a;
                if ((int)(*p >> 24) >= aa) continue;
                // premultiplied BGRA
                *p = ((uint32_t)aa << 24) | ((uint32_t)(GetRValue(e->c) * aa / 255) << 16) |
                     ((uint32_t)(GetGValue(e->c) * aa / 255) << 8) | (uint32_t)(GetBValue(e->c) * aa / 255);
            }
    }
    LeaveCriticalSection(&g_netTextLock);
    {
        HGDIOBJ ob = SelectObject(mdc, bmp);
        SIZE sz = { g.W, g.H };
        POINT src = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(w, sdc, &org, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mdc, ob);
        if (!IsWindowVisible(w)) ShowWindow(w, SW_SHOWNOACTIVATE);
        SetWindowPos(w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(NULL, sdc);
}

// Knobs: FL draws most of them itself (mixer strips, channel rack rows) and a plugin's own editor is
// opaque to FL, so a knob someone else turned lights up the window it is in instead: that channel's
// plugin / settings window or that effect's window when open, else the channel rack / mixer.
// A frame plus a light tint in their color, fading like the notes. Main thread only.
#define FRAME_MAX   8
#define CHAN_FORM   0xb8          // channel / mixer slot object: its plugin window (TPluginForm)
typedef struct { HWND target, ov; COLORREF c; DWORD at; } FrameGlow;
static FrameGlow g_frame[FRAME_MAX];

static HWND form_hwnd(void *obj) {
    HWND h = NULL;
    if (!obj) return NULL;
    __try {
        char *form = *(char **)((char *)obj + CHAN_FORM);
        if (form) h = (HWND)(uintptr_t)*(uint32_t *)(form + ED_HWND);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    return h && IsWindow(h) && wnd_class_is(h, "TPluginForm") && IsWindowVisible(h) ? h : NULL;
}
static BOOL CALLBACK find_form_cb(HWND h, LPARAM lp) {
    void **a = (void **)lp;
    if (IsWindowVisible(h) && wnd_class_is(h, (const char *)a[0])) { a[1] = h; return FALSE; }
    return TRUE;
}
static HWND find_form(const char *cls) {
    void *a[2];
    a[0] = (void *)cls; a[1] = NULL;
    if (g_mainForm) EnumChildWindows(g_mainForm, find_form_cb, (LPARAM)a);
    return (HWND)a[1];
}

static void glow_param(uint32_t id, COLORREF c) {
    HWND h = NULL;
    int i, k = -1;
    DWORD now = GetTickCount();
    if (IS_MUTE_ID(id) || (id >= 0x40000000u && id < 0x70000000u)) return;   // mute bits, tempo etc.
    if (id < 0x40000000u) {
        h = form_hwnd(chan_obj((int)(id >> 16)));
        if (!h && (id & 0xFFFF) < REC_PLUG_FIRST) h = find_form("TStepSeqForm");
    } else {
        int un, t, sl;
        if (unit_of_id(id, &un, &t, &sl)) h = form_hwnd(fx_obj(t, sl));
        if (!h) h = find_form("TFXForm");
    }
    if (!h) return;
    for (i = 0; i < FRAME_MAX; i++) if (g_frame[i].target == h) { k = i; break; }
    if (k < 0) for (i = 0; i < FRAME_MAX; i++) if (!g_frame[i].target || now - g_frame[i].at >= GLOW_MS) { k = i; break; }
    if (k < 0) return;
    g_frame[k].target = h; g_frame[k].c = c; g_frame[k].at = now;
}

static void frame_paint(FrameGlow *f, DWORD now) {
    RECT r, o;
    POINT org;
    SIZE sz;
    uint32_t *px;
    BITMAPINFO bi;
    HBITMAP bmp;
    HDC sdc, mdc;
    HWND above, lvl;
    int W, H, x, y, a;
    if (!f->target) return;
    if (now - f->at >= GLOW_MS || !IsWindow(f->target) || !IsWindowVisible(f->target) || g_netState != NET_ON ||
        IsIconic(g_mainForm) || !GetWindowRect(f->target, &r)) {
        if (f->ov && IsWindowVisible(f->ov)) ShowWindow(f->ov, SW_HIDE);
        if (now - f->at >= GLOW_MS) f->target = NULL;
        return;
    }
    W = r.right - r.left; H = r.bottom - r.top;
    if (W <= 0 || H <= 0) return;
    if (!g_curNoCover) {                          // FL behind another app: not drawn
        POINT c = { (r.left + r.right) / 2, r.top + 8 };
        DWORD pid = 0;
        GetWindowThreadProcessId(WindowFromPoint(c), &pid);
        if (pid != GetCurrentProcessId()) { if (f->ov && IsWindowVisible(f->ov)) ShowWindow(f->ov, SW_HIDE); return; }
    }
    if (!f->ov) {
        glow_window(0);                           // registers the class
        f->ov = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FlimGlow", L"",
                                WS_POPUP, 0, 0, 1, 1, g_mainForm, NULL, g_hinst, NULL);
        if (!f->ov) return;
    }
    a = GLOW_ALPHA * (int)(GLOW_MS - (now - f->at)) / GLOW_MS;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    sdc = GetDC(NULL);
    mdc = CreateCompatibleDC(sdc);
    bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (!bmp) { DeleteDC(mdc); ReleaseDC(NULL, sdc); return; }
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            int edge = x < 3 || y < 3 || x >= W - 3 || y >= H - 3, aa = edge ? (a * 3 / 2 > 255 ? 255 : a * 3 / 2) : a / 5;
            px[(size_t)y * W + x] = ((uint32_t)aa << 24) | ((uint32_t)(GetRValue(f->c) * aa / 255) << 16) |
                                    ((uint32_t)(GetGValue(f->c) * aa / 255) << 8) | (uint32_t)(GetBValue(f->c) * aa / 255);
        }
    // not over windows on top of it: its siblings above it, then its parents' siblings, up to other apps
    for (lvl = f->target; lvl && lvl != GetDesktopWindow(); lvl = GetAncestor(lvl, GA_PARENT))
        for (above = GetWindow(lvl, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            RECT ar;
            int x0, y0, x1, y1;
            if (!IsWindowVisible(above) || (GetWindowLongW(above, GWL_EXSTYLE) & WS_EX_TRANSPARENT) ||
                !GetWindowRect(above, &ar) || !IntersectRect(&o, &ar, &r)) continue;
            x0 = o.left - r.left; x1 = o.right - r.left; y0 = o.top - r.top; y1 = o.bottom - r.top;
            for (y = y0; y < y1; y++) memset(&px[(size_t)y * W + x0], 0, (size_t)(x1 - x0) * 4);
        }
    {
        HGDIOBJ ob = SelectObject(mdc, bmp);
        POINT src = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        org.x = r.left; org.y = r.top; sz.cx = W; sz.cy = H;
        UpdateLayeredWindow(f->ov, sdc, &org, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mdc, ob);
        if (!IsWindowVisible(f->ov)) ShowWindow(f->ov, SW_SHOWNOACTIVATE);
        SetWindowPos(f->ov, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(NULL, sdc);
}

static void glow_update(void) {
    DWORD now = GetTickCount();
    int i;
    glow_paint(0, now);
    glow_paint(1, now);
    for (i = 0; i < FRAME_MAX; i++) frame_paint(&g_frame[i], now);
}

// Hooks for the notes / clips code ------------------------------------------------------
// Local change of a unit about to be sent (main thread). d = the records being sent.
// Returns 0 if someone else holds the unit: the caller reverts instead of sending.
static int unit_before_send(const char *key, int isPat, int idx, const unsigned char *d, unsigned n) {
    int already;
    if (!ulock_local(key, &already)) return 0;
    EnterCriticalSection(&g_ulockLock);
    ustate_set(isPat ? &g_patPend[idx] : &g_clipPend, d, n, isPat ? NOTE_SIZE : CLIP_SIZE);
    if (already) unit_commit(key);               // lock already ours: this state is agreed now
    LeaveCriticalSection(&g_ulockLock);
    return 1;
}
// A unit was replaced from outside (remote op / revert): that state is the agreed one.
static void unit_agreed(int isPat, int idx, const unsigned char *d, unsigned n) {
    EnterCriticalSection(&g_ulockLock);
    if (isPat) { if (idx >= 1 && idx < MAX_PAT) ustate_set(&g_patLast[idx], d, n, NOTE_SIZE); }
    else { ustate_set(&g_clipLast, d, n, CLIP_SIZE); g_clipLastArr = idx; }
    LeaveCriticalSection(&g_ulockLock);
}
// Baseline (start, project load, structural ops): the current state of every unit is agreed.
// Unlocked, SEH-guarded reads (as the hash scan does); selection bits cleared.
static void units_capture_all(void) {
    int p;
    unsigned i;
    EnterCriticalSection(&g_ulockLock);
    for (p = 1; p < MAX_PAT; p++) {
        __try {
            char *a = pat_notes_arr(p);
            unsigned n = a ? *(unsigned *)(a + NOTES_COUNT) : 0;
            if (n > 1000000) n = 0;
            ustate_set(&g_patLast[p], n ? *(unsigned char **)(a + NOTES_DATA) : NULL, n, NOTE_SIZE);
            for (i = 0; i < n; i++) g_patLast[p].d[(size_t)i * NOTE_SIZE + NOTE_SEL_OFS] &= (unsigned char)~NOTE_SEL_BIT;
        } __except (EXCEPTION_EXECUTE_HANDLER) { g_patLast[p].known = 0; }
    }
    __try {
        int arr = cur_arr();
        char *ca = arr_clips(arr);
        unsigned n = ca ? *(unsigned *)(ca + CLIPS_COUNT) : 0;
        if (n > 200000) n = 0;
        ustate_set(&g_clipLast, n ? *(unsigned char **)(ca + CLIPS_DATA) : NULL, n, CLIP_SIZE);
        for (i = 0; i < n; i++) g_clipLast.d[(size_t)i * CLIP_SIZE + CLIP_SEL_OFS] &= (unsigned char)~CLIP_SEL_BIT;
        g_clipLastArr = arr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_clipLast.known = 0; }
    LeaveCriticalSection(&g_ulockLock);
}

// Diagnostics: which record offsets differ between the clips about to be sent and the last
// agreed list (both masked + sorted like the hash). Main thread.
static void clips_diff_log(const unsigned char *d, unsigned n) {
    unsigned char *a = NULL, *b = NULL;
    unsigned na = 0, i, k;
    unsigned char off[CLIP_SIZE] = { 0 };
    char line[400];
    int o, any = 0;
    EnterCriticalSection(&g_ulockLock);
    if (g_clipLast.known && g_clipLast.n) { na = g_clipLast.n; a = (unsigned char *)malloc((size_t)na * CLIP_SIZE); memcpy(a, g_clipLast.d, (size_t)na * CLIP_SIZE); }
    LeaveCriticalSection(&g_ulockLock);
    o = sprintf_s(line, sizeof(line), "DIFF clips %u -> %u:", na, n);
    if (a && na == n && n) {
        b = (unsigned char *)malloc((size_t)n * CLIP_SIZE);
        memcpy(b, d, (size_t)n * CLIP_SIZE);
        clips_fnv(a, na); clips_fnv(b, n);                 // mask + sort both the same way
        for (i = 0; i < n; i++)
            for (k = 0; k < CLIP_SIZE; k++)
                if (a[(size_t)i * CLIP_SIZE + k] != b[(size_t)i * CLIP_SIZE + k]) off[k] = 1;
        for (k = 0; k < CLIP_SIZE && o < (int)sizeof(line) - 8; k++)
            if (off[k]) { o += sprintf_s(line + o, sizeof(line) - o, " %02x", k); any = 1; }
        if (!any) sprintf_s(line + o, sizeof(line) - o, " identical");
    }
    logmsg("%s", line);
    free(a); free(b);
}

// ---- finer units: a pattern's notes per rack channel, an arrangement's clips per playlist track ----
// Two people writing different instruments of one pattern (or on different playlist tracks) don't
// collide: a change locks, sends and replaces only its group ("pat:<p>:<channel>",
// "clips:<arr>:<track field>"); a remote group replaces only that group here, and unsent local edits
// in other groups are kept and sent. Groups: note record +6 (rack channel), clip record +12 (track).
#define GRP_MAX      512
static int g_grpOfs, g_grpSize;                 // qsort context (main thread only)

static unsigned grp_of(const unsigned char *r, int isPat) { return *(const uint16_t *)(r + (isPat ? NOTE_GRP_OFS : CLIP_GRP_OFS)); }

// Record order / equality ignoring a clip's per-instance id (FL's own numbering, differs per side).
static int rec_cmp(const void *x, const void *y, size_t sz) {
    int r;
    if (sz != CLIP_SIZE) return memcmp(x, y, sz);
    if ((r = memcmp(x, y, CLIP_ID_OFS)) != 0) return r;
    return memcmp((const char *)x + CLIP_ID_OFS + 4, (const char *)y + CLIP_ID_OFS + 4, sz - CLIP_ID_OFS - 4);
}

static int grp_cmp(const void *x, const void *y) {
    uint16_t a = *(const uint16_t *)((const char *)x + g_grpOfs), b = *(const uint16_t *)((const char *)y + g_grpOfs);
    if (a != b) return a < b ? -1 : 1;
    return rec_cmp(x, y, (size_t)g_grpSize);
}

// Copy without selection bits, sorted by group, then bytes (clip ids kept: FL needs them; compares skip them). NULL if n == 0.
static unsigned char *grp_sorted(const unsigned char *d, unsigned n, int isPat) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned i;
    unsigned char *c;
    if (!n || !d) return NULL;
    c = (unsigned char *)malloc((size_t)n * sz);
    memcpy(c, d, (size_t)n * sz);
    for (i = 0; i < n; i++) {
        unsigned char *r = c + (size_t)i * sz;
        if (isPat) r[NOTE_SEL_OFS] &= (unsigned char)~NOTE_SEL_BIT;
        else r[CLIP_SEL_OFS] &= (unsigned char)~CLIP_SEL_BIT;
    }
    g_grpOfs = isPat ? NOTE_GRP_OFS : CLIP_GRP_OFS; g_grpSize = (int)sz;
    qsort(c, n, sz, grp_cmp);
    return c;
}

// Groups whose records differ between two grp_sorted lists.
static int grp_changed(const unsigned char *L, unsigned nl, const unsigned char *G, unsigned ng, int isPat, uint16_t *out, int cap) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned i = 0, j = 0;
    int k = 0;
    while (i < nl || j < ng) {
        unsigned gl = i < nl ? grp_of(L + i * sz, isPat) : 0x10000, gg = j < ng ? grp_of(G + j * sz, isPat) : 0x10000;
        unsigned g = gl < gg ? gl : gg, i2 = i, j2 = j;
        while (i2 < nl && grp_of(L + i2 * sz, isPat) == g) i2++;
        while (j2 < ng && grp_of(G + j2 * sz, isPat) == g) j2++;
        int diff = i2 - i != j2 - j;
        unsigned q;
        for (q = 0; !diff && q < i2 - i; q++) diff = rec_cmp(L + (i + q) * sz, G + (j + q) * sz, sz) != 0;
        if (diff && k < cap) out[k++] = (uint16_t)g;
        i = i2; j = j2;
    }
    return k;
}

static int grp_in(unsigned g, const uint16_t *s, int n) { int i; for (i = 0; i < n; i++) if (s[i] == g) return 1; return 0; }

// Append the records of src whose group is (in = 1) / is not (in = 0) in s to *dst (realloc'd).
static void grp_take(unsigned char **dst, unsigned *nd, const unsigned char *src, unsigned n, int isPat, const uint16_t *s, int ns, int in) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned i;
    for (i = 0; i < n; i++) {
        const unsigned char *r = src + (size_t)i * sz;
        if (grp_in(grp_of(r, isPat), s, ns) != in) continue;
        *dst = (unsigned char *)realloc(*dst, (size_t)(*nd + 1) * sz);
        memcpy(*dst + (size_t)*nd * sz, r, sz);
        (*nd)++;
    }
}

// The user's last click / key went to the playlist, recently.
#define PL_INPUT_RECENT_MS 3000
static int user_in_playlist(void) {
    HWND h = g_focusHwnd;
    wchar_t t[64];
    if (!g_lastInput || GetTickCount() - g_lastInput > PL_INPUT_RECENT_MS) return 0;
    while (h && h != g_mainForm && !is_fl_form(h)) h = GetParent(h);
    if (!h || h == g_mainForm) return 0;
    InternalGetWindowText(h, t, 64);
    return wcsstr(t, L"Playlist") != NULL;
}

// Clip groups that changed only in their length field (+8): FL stretches the clips of a pattern
// when the pattern grows (a note past its end), on every side at once. Not an edit unless the user
// is working in the playlist: those groups are dropped from ch[] (they become agreed as they are).
static int clips_drop_derived(const unsigned char *L, unsigned nl, const unsigned char *G, unsigned ng, uint16_t *ch, int nc) {
    unsigned char *l2 = NULL, *g2 = NULL;
    unsigned i;
    uint16_t real[GRP_MAX];
    int nr, k, o = 0;
    if (nl) { l2 = (unsigned char *)malloc((size_t)nl * CLIP_SIZE); memcpy(l2, L, (size_t)nl * CLIP_SIZE); }
    if (ng) { g2 = (unsigned char *)malloc((size_t)ng * CLIP_SIZE); memcpy(g2, G, (size_t)ng * CLIP_SIZE); }
    for (i = 0; i < nl; i++) memset(l2 + (size_t)i * CLIP_SIZE + 8, 0, 4);
    for (i = 0; i < ng; i++) memset(g2 + (size_t)i * CLIP_SIZE + 8, 0, 4);
    g_grpOfs = CLIP_GRP_OFS; g_grpSize = CLIP_SIZE;
    if (nl) qsort(l2, nl, CLIP_SIZE, grp_cmp);
    if (ng) qsort(g2, ng, CLIP_SIZE, grp_cmp);
    nr = grp_changed(l2, nl, g2, ng, 0, real, GRP_MAX);
    for (k = 0; k < nc; k++)
        if (grp_in(ch[k], real, nr)) ch[o++] = ch[k];
        else logmsg("CLIPS track group %u: only clip lengths moved (pattern grew), not sent", ch[k]);
    free(l2); free(g2);
    return o;
}

static void grp_key(char *key, int cap, int isPat, int idx, unsigned g) {
    if (isPat) sprintf_s(key, cap, "pat:%d:%u", idx, g); else sprintf_s(key, cap, "clips:%d:%u", idx, g);
}

static unsigned char *agreed_copy(int isPat, int idx, unsigned *n) {
    unsigned char *d = NULL;
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    UState *s = isPat ? &g_patLast[idx] : &g_clipLast;
    *n = 0;
    EnterCriticalSection(&g_ulockLock);
    if (s->known && s->n && (isPat || g_clipLastArr == idx)) { *n = s->n; d = (unsigned char *)malloc((size_t)s->n * sz); memcpy(d, s->d, (size_t)s->n * sz); }
    LeaveCriticalSection(&g_ulockLock);
    return d;
}

static uint64_t grp_hash(unsigned char *d, unsigned n, int isPat) {
    if (!n) return 0;
    if (isPat) return notes_fnv(d, n);
    return clips_fnv(d, n);                       // sorts d in place (fine: a private copy)
}

// Main thread: our pattern / arrangement changed (cur = FL's records now). Sends each changed group
// under its own lock; groups someone else holds are put back to the agreed state.
// fixup = 1: right after a remote apply (FL finishing it): length-only changes are absorbed even while
// the user works in the playlist; real edits made in that moment still go out.
static void grp_local_change(int isPat, int idx, const unsigned char *cur, unsigned n, int fixup) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned ng = 0, nm = 0, nagr = 0, i;
    unsigned char *G = agreed_copy(isPat, idx, &ng);
    unsigned char *Ls = grp_sorted(cur, n, isPat), *Gs = grp_sorted(G, ng, isPat), *agr = NULL;
    uint16_t ch[GRP_MAX], held[GRP_MAX], sent[GRP_MAX];
    int nc = grp_changed(Ls, n, Gs, ng, isPat, ch, GRP_MAX), nh = 0, ns = 0, k;
    free(G);
    uint16_t take[GRP_MAX];                       // groups whose local records become agreed
    int nt = 0, nall = nc;
    memcpy(take, ch, sizeof(uint16_t) * (size_t)nc);
    if (!isPat && nc && (fixup || !user_in_playlist())) nc = clips_drop_derived(Ls, n, Gs, ng, ch, nc);
    for (k = 0; k < nall; k++) if (!grp_in(take[k], ch, nc)) take[nt++] = take[k];   // derived: as they are
    for (k = 0; k < nc; k++) {
        char key[40];
        int already;
        grp_key(key, sizeof(key), isPat, idx, ch[k]);
        if (ulock_local(key, &already)) sent[ns++] = ch[k]; else held[nh++] = ch[k];
    }
    for (k = 0; k < ns; k++) {                    // one op per group: the server checks its key
        unsigned char *part = NULL;
        unsigned np = 0;
        char key[40], *m;
        size_t cap;
        int o;
        grp_take(&part, &np, Ls, n, isPat, &sent[k], 1, 1);
        grp_key(key, sizeof(key), isPat, idx, sent[k]);
        cap = 160 + ((size_t)np * sz + 2) / 3 * 4;
        m = (char *)malloc(cap);
        o = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"%s\",\"key\":\"%s\",\"%s\":%d,\"grp\":%u,\"data\":\"",
                      isPat ? "notes.part" : "clips.part", key, isPat ? "pat" : "arr", idx, sent[k]);
        b64enc(part ? part : (const unsigned char *)"", (int)(np * sz), m + o);
        strcat_s(m, cap, "\"}}");
        ws_send(m);
        free(m); free(part);
        logmsg("%s sent %s %d group %u (%u records)", isPat ? "NOTES" : "CLIPS", isPat ? "pattern" : "arrangement", idx, sent[k], np);
    }
    // agreed now: the agreed records of unchanged and held groups + ours of the groups we sent (or derived)
    for (k = 0; k < ns; k++) take[nt++] = sent[k];
    grp_take(&agr, &nagr, Gs, ng, isPat, take, nt, 0);
    grp_take(&agr, &nagr, Ls, n, isPat, take, nt, 1);
    EnterCriticalSection(&g_ulockLock);
    if (isPat) ustate_set(&g_patLast[idx], agr, nagr, NOTE_SIZE);
    else { ustate_set(&g_clipLast, agr, nagr, CLIP_SIZE); g_clipLastArr = idx; }
    LeaveCriticalSection(&g_ulockLock);
    if (nh) {
        // someone else is editing these groups: ours go back to the agreed records
        unsigned char *back = NULL;
        unsigned nb = 0;
        char key[40];
        grp_take(&back, &nb, Ls, n, isPat, held, nh, 0);
        grp_take(&back, &nb, Gs, ng, isPat, held, nh, 1);
        if (isPat) notes_apply(idx, back, nb); else clips_apply(idx, back, nb);
        EnterCriticalSection(&g_ulockLock);       // the apply stored "back" as agreed: put the real one back
        if (isPat) ustate_set(&g_patLast[idx], agr, nagr, NOTE_SIZE);
        else { ustate_set(&g_clipLast, agr, nagr, CLIP_SIZE); g_clipLastArr = idx; }
        grp_key(key, sizeof(key), isPat, idx, held[0]);
        ULock *l = ulock_get(key, 0);
        if (l) hint_locked(l);
        LeaveCriticalSection(&g_ulockLock);
        logmsg("LOCK %s held by another user: local change reverted (%d group%s)", key, nh, nh > 1 ? "s" : "");
        free(back);
    }
    {   // what is sent / agreed now is the new reference for the change scan
        unsigned nn = 0;
        unsigned char *now = isPat ? notes_copy(idx, &nn) : clips_copy(idx, &nn);
        uint64_t h = grp_hash(now, nn, isPat);
        if (isPat) g_patHash[idx] = h; else g_clipHash = h;
        free(now);
    }
    free(Ls); free(Gs); free(agr);
    (void)i; (void)nm;
}

// Main thread: a remote group arrived (recs = all its records). Replaces that group only.
static void grp_remote_apply(int isPat, int idx, unsigned g, const unsigned char *recs, unsigned n) {
    size_t sz = isPat ? NOTE_SIZE : CLIP_SIZE;
    unsigned nc = 0, ng = 0, nm = 0, nagr = 0;
    void **items;
    // one channel's notes, for a channel we don't have (yet): nothing is recorded as agreed, so a later edit
    // here doesn't send it back as deleted
    if (isPat && (int)g >= chan_list(&items)) { logmsg("NOTES pattern %d: channel %u isn't here, left out", idx, g); return; }
    at_step("remote apply: read what is there");
    unsigned char *cur = isPat ? notes_copy(idx, &nc) : clips_copy(idx, &nc);
    unsigned char *G = agreed_copy(isPat, idx, &ng);
    unsigned char *Ls = grp_sorted(cur, nc, isPat), *Gs = grp_sorted(G, ng, isPat), *Rs = grp_sorted(recs, n, isPat);
    unsigned char *merged = NULL, *agr = NULL;
    uint16_t one = (uint16_t)g, ch[GRP_MAX];
    int nch = grp_changed(Ls, nc, Gs, ng, isPat, ch, GRP_MAX);
    char key[40];
    free(cur); free(G);
    grp_key(key, sizeof(key), isPat, idx, g);
    at_step("remote apply: merge");
    if (grp_in(g, ch, nch)) hint_if_held(key);    // our unsent edit of this group is replaced
    glow_changed(isPat, idx, g, Ls, nc, Rs, n);   // what they changed glows in their color
    grp_take(&merged, &nm, Ls, nc, isPat, &one, 1, 0);
    grp_take(&merged, &nm, Rs, n, isPat, &one, 1, 1);
    grp_take(&agr, &nagr, Gs, ng, isPat, &one, 1, 0);
    grp_take(&agr, &nagr, Rs, n, isPat, &one, 1, 1);
    if (isPat) notes_apply(idx, merged, nm); else clips_apply(idx, merged, nm);
    at_step("remote apply: store as agreed");
    EnterCriticalSection(&g_ulockLock);
    if (isPat) ustate_set(&g_patLast[idx], agr, nagr, NOTE_SIZE);
    else { ustate_set(&g_clipLast, agr, nagr, CLIP_SIZE); g_clipLastArr = idx; }
    LeaveCriticalSection(&g_ulockLock);
    if (nch > (grp_in(g, ch, nch) ? 1 : 0)) {
        // unsent local edits in other groups survived the merge: let the change scan send them
        uint64_t h = grp_hash(agr, nagr, isPat);
        if (isPat) { g_patHash[idx] = h; g_patChangedAt[idx] = GetTickCount(); }
        else { g_clipHash = h; g_clipChangedAt = GetTickCount(); g_clipRebaseUntil = 0; }
    }
    at_step(NULL);
    logmsg("%s applied %s %d group %u (%u records, %u in all)", isPat ? "NOTES" : "CLIPS", isPat ? "pattern" : "arrangement", idx, g, n, nm);
    free(Ls); free(Gs); free(Rs); free(merged); free(agr);
}

// ---- note merge mode (the host's choice; the server tells everyone in the welcome) ----
// Instead of locking a pattern + channel, every note has an identity and both people's edits are
// kept (flim_notes_crdt.h). A local edit goes out as a delta (new notes + observed removals,
// "notes.merge"); a remote delta is merged after our own unsent edits got their identities. Each
// pattern's state starts from a seed every side computes the same way from the same notes (scope =
// hash of them). The host sends its full state on join; if a merge ever fails (different seed,
// size cap), the host re-sends that pattern's full state to everyone ("notes.mergefull").
static FncState g_fnc[MAX_PAT];
static CRITICAL_SECTION g_fncLock;

static int fnc_new_id(unsigned char out[16]) {
    int i, nz = 0;
    if (BCryptGenRandom(NULL, out, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return 0;
    for (i = 0; i < 16; i++) nz |= out[i];
    return nz != 0;
}

static void fnc_scope_of(const unsigned char *notes, unsigned n, unsigned char scope[16]) {
    uint64_t a = fnv64(notes ? notes : (const unsigned char *)"", (size_t)n * NOTE_SIZE), b = fnv_add(a ^ 0x9e3779b97f4a7c15ull, "flim-notes", 10);
    memcpy(scope, &a, 8); memcpy(scope + 8, &b, 8);
}

// Seed pattern p from these notes (selection bits cleared here). Caller holds g_fncLock.
static int fnc_seed_notes(int p, const unsigned char *d, unsigned n) {
    unsigned char *c = n ? (unsigned char *)malloc((size_t)n * NOTE_SIZE) : NULL, scope[16];
    int r;
    if (n) { memcpy(c, d, (size_t)n * NOTE_SIZE); notes_clear_sel(c, n); qsort(c, n, NOTE_SIZE, fnc_notecmp); }
    fnc_scope_of(c, n, scope);
    r = fnc_seed(&g_fnc[p], c, n, scope);
    free(c);
    return r;
}

// Everything known so far is the new seed (session start, project load, structural ops).
static void notes_merge_reseed_all(void) {
    int p;
    if (!g_notesMerge) return;
    EnterCriticalSection(&g_fncLock);
    for (p = 1; p < MAX_PAT; p++) fnc_free(&g_fnc[p]);       // seeded again on first use, from the agreed notes
    LeaveCriticalSection(&g_fncLock);
}

// Pattern p's state, seeded from its agreed notes if needed. Caller holds g_fncLock.
static FncState *fnc_state(int p) {
    if (!g_fnc[p].known) {
        unsigned char *d = NULL;
        unsigned n = 0;
        EnterCriticalSection(&g_ulockLock);
        if (g_patLast[p].known && g_patLast[p].n) { n = g_patLast[p].n; d = (unsigned char *)malloc((size_t)n * NOTE_SIZE); memcpy(d, g_patLast[p].d, (size_t)n * NOTE_SIZE); }
        LeaveCriticalSection(&g_ulockLock);
        fnc_seed_notes(p, d, n);
        free(d);
    }
    return &g_fnc[p];
}

static void notes_merge_send(const char *kind, int p, const unsigned char *wire, unsigned bytes) {
    size_t cap = 96 + ((size_t)bytes + 2) / 3 * 4;
    char *m = (char *)malloc(cap);
    int o = sprintf_s(m, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"%s\",\"pat\":%d,\"data\":\"", kind, p);
    b64enc(wire, (int)bytes, m + o);
    strcat_s(m, cap, "\"}}");
    ws_send(m);
    free(m);
}

// Host: (re)seed pattern p from what FL has now and send its whole state to everyone.
static void notes_merge_send_full(int p, int reseed) {
    unsigned n = 0, bytes = 0;
    unsigned char *d = notes_copy(p, &n), *wire;
    EnterCriticalSection(&g_fncLock);
    if (reseed) fnc_seed_notes(p, d, n);
    FncState *s = fnc_state(p);
    wire = fnc_pack(s, s->entries, s->count, &bytes);
    LeaveCriticalSection(&g_fncLock);
    free(d);
    if (wire) { notes_merge_send("notes.mergefull", p, wire, bytes); logmsg("NOTES merge: full state of pattern %d sent (%u bytes)", p, bytes); }
    free(wire);
}

// Out of step: the host's state wins (members ask for it).
static void notes_merge_repair(int p, const char *why) {
    logmsg("NOTES merge: pattern %d out of step (%s): %s", p, why, g_isLeader ? "sending ours to everyone" : "asking the host");
    if (g_isLeader) notes_merge_send_full(p, 1);
    else { char m[96]; sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"notes.mergereq\",\"pat\":%d}}", p); ws_send(m); }
}

// Main thread: give our unsent edits of pattern p identities and send them. cur = FL's notes now.
static void notes_merge_capture(int p, const unsigned char *cur, unsigned n) {
    FncEntry *delta = NULL;
    unsigned cnt = 0, bytes = 0;
    unsigned char *wire = NULL;
    int ok;
    EnterCriticalSection(&g_fncLock);
    FncState *s = fnc_state(p);
    ok = fnc_capture(s, cur, n, fnc_new_id, &delta, &cnt, FNC_LIMIT);
    if (ok && cnt) wire = fnc_pack(s, delta, cnt, &bytes);
    LeaveCriticalSection(&g_fncLock);
    if (!ok) { notes_merge_repair(p, "too many edits to track"); return; }
    if (wire) { notes_merge_send("notes.merge", p, wire, bytes); logmsg("NOTES merge: sent pattern %d (%u changes)", p, cnt); }
    free(delta); free(wire);
}

// Main thread: local change of pattern p (merge mode).
static void notes_merge_local(int p) {
    unsigned n = 0;
    unsigned char *d = notes_copy(p, &n);
    if (d) notes_clear_sel(d, n);
    notes_merge_capture(p, d, n);
    unit_agreed(1, p, d, n);
    g_patHash[p] = n ? notes_fnv(d, n) : 0;
    free(d);
}

// Main thread: a remote delta (full = 0) or the host's full state (full = 1) for pattern p.
static void notes_merge_remote(int p, const unsigned char *wire, unsigned bytes, int full) {
    unsigned char scope[16], *before = NULL, *after;
    const FncEntry *in;
    unsigned cnt, nb = 0, na = 0, i, j;
    int ok;
    if (!fnc_unpack(wire, bytes, scope, &in, &cnt)) { logmsg("NOTES merge: bad data for pattern %d", p); return; }
    before = notes_copy(p, &nb);
    if (before) notes_clear_sel(before, nb);
    notes_merge_capture(p, before, nb);             // our unsent edits first get identities (and go out)
    EnterCriticalSection(&g_fncLock);
    if (full) {
        FncState mine = g_fnc[p];                   // keep ours to merge our own edits back in
        FncEntry *copy = cnt ? (FncEntry *)malloc((size_t)cnt * sizeof(FncEntry)) : NULL;
        if (cnt) memcpy(copy, in, (size_t)cnt * sizeof(FncEntry));
        memset(&g_fnc[p], 0, sizeof(FncState));
        memcpy(g_fnc[p].scope, scope, 16); g_fnc[p].entries = copy; g_fnc[p].count = cnt; g_fnc[p].known = 1;
        if (mine.known && memcmp(mine.scope, scope, 16) == 0) fnc_merge(&g_fnc[p], scope, mine.entries, mine.count);
        fnc_free(&mine);
        ok = 1;
    } else ok = fnc_merge(fnc_state(p), scope, in, cnt);
    after = ok ? fnc_materialize(&g_fnc[p], &na) : NULL;
    LeaveCriticalSection(&g_fncLock);
    if (!ok || na == UINT32_MAX) { free(before); free(after); notes_merge_repair(p, "merge failed"); return; }
    notes_apply(p, after, na);
    for (i = 0; i < na; i++) {                      // what they added glows
        const unsigned char *r = after + (size_t)i * NOTE_SIZE;
        int seen = 0;
        for (j = 0; j < nb && !seen; j++) seen = memcmp(before + (size_t)j * NOTE_SIZE, r, NOTE_SIZE) == 0;
        if (!seen) {
            int pos = *(const int32_t *)r, len = *(const int32_t *)(r + 8);
            glow_add(0, p, pos, pos + (len > 0 ? len : 96), *(const uint16_t *)(r + 12), g_lastFrom);
        }
    }
    logmsg("NOTES merge: applied %s for pattern %d (%u notes now)", full ? "the host's full state" : "a change", p, na);
    free(before); free(after);
}

// Host, join: every pattern's full state (patterns without notes start from the same empty seed).
static void notes_merge_send_all(void) {
    int p, cnt = 0;
    for (p = 1; p < MAX_PAT; p++) {
        int has;
        EnterCriticalSection(&g_fncLock);
        has = (g_fnc[p].known && g_fnc[p].count) || notes_hash(p);
        LeaveCriticalSection(&g_fncLock);
        if (has) { notes_merge_send_full(p, 0); cnt++; }
    }
    logmsg("NOTES merge: full state of %d patterns sent", cnt);
}

static void run_task(const QItem *it) {
    int remoteHeavy = it->type == T_LOAD || it->type == T_ADDCH || it->type == T_DELCH || it->type == T_FXCLEAR;
    if (remoteHeavy) wguard_begin();
    run_task_inner(it);
    if (remoteHeavy) wguard_pass();
}

// Split-by-channel can deliver clips before the notes that determine their lengths.
// Refresh the active timeline once after the batch, outside the note lock.
static int pendingTimeline = -1;
static void timeline_changed(int arr) {
    if (arr < 0 && !g_clipHash) return;
    if (arr < 0 || arr == g_clipArr) pendingTimeline = g_clipArr;
}
static int timeline_take(int active) {
    int arr = pendingTimeline;
    pendingTimeline = -1;
    return arr >= 0 && arr == active;
}
static void timeline_flush(void) {
    if (pendingTimeline < 0 || !timeline_take(cur_arr())) return;
    __try {
        void *form = **(void ***)(g_flBase + (PLFORM_VA - IMG_BASE));
        if (form) {
            ((formfn_t)(g_flBase + (MARKREFRESH_VA - IMG_BASE)))(form);
            playlist_refresh();
            ((setmod_t)(g_flBase + (MODIFIED_VA - IMG_BASE)))(1);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("CLIPS timeline refresh faulted"); }
}

static void run_task_inner(const QItem *it) {
    switch (it->type) {
    case T_SNAP:   do_snap(it); break;
    case T_LOAD:   do_load(it); DeleteFileA(it->path); free(it->path); break;
    case T_ADDCH:  do_addch(it); break;      // hands it->path on to a T_LOAD
    case T_DELCH:  do_delch(it); break;
    case T_STRUCT: do_struct(); timeline_flush(); break;
    case T_FULL:   do_full(); break;
    case T_ORDER:  do_order(it); free(it->order); break;
    case T_FXCLEAR: do_fxclear(it); break;
    case T_FXSYNC: do_fxsync(it); free(it->order); break;
    case T_NOTESNAP: do_notesnap(it); break;
    case T_NOTES:  do_notes(it); free(it->order); break;
    case T_NOTESYNC: do_notesync(it); free(it->order); break;
    case T_PROJLOAD: do_projload(it); free(it->path); break;
    case T_PROJDONE: do_projdone(); break;
    case T_PROJSNAP: do_projsnap(); break;
    case T_TAKEOVER: attach_start(it->a); break;
    case T_MIXTRACKS: do_mixtracks(); break;
    case T_KEEPCOPY: do_keepcopy(); break;
    case T_MOMENT: do_moment(it->a); break;
    case T_SENDBACK: do_sendback((const wchar_t *)it->path); free(it->path); break;
    case T_BACKUP: do_backup(); break;
    case T_CLIPSNAP: do_clipsnap(it); break;
    case T_CLIPS:  do_clips(it); free(it->order); break;
    case T_UNITREVERT: do_unitrevert(it); free(it->path); break;
    case T_HINT:   do_hint(it); free(it->path); break;
    case T_METASNAP: do_metasnap(it); break;
    case T_META:   do_meta(it); free(it->path); break;
    case T_PATOP:  do_patop(it); free(it->path); break;
    }
}

// ---------------- main-thread apply ----------------
static volatile LONG g_hookCalls = 0;

static void drain_queue_mainthread(void) {
    if (InterlockedExchange(&g_inHook, 1)) return;     // FL may pump messages inside a plugin load
    if (g_wguardUntil && GetTickCount() - g_wguardLast >= 30) wguard_pass();
    if (g_uiWanted && InterlockedExchange(&g_uiWanted, 0)) ui_create();
    for (;;) {
        QItem it;
        EnterCriticalSection(&g_qLock);
        if (g_qh == g_qt) { LeaveCriticalSection(&g_qLock); break; }
        it = g_q[g_qh]; g_qh = (g_qh + 1) % QCAP;
        LeaveCriticalSection(&g_qLock);

        if (g_projBusy && it.type != T_TAKEOVER && it.type != T_PROJLOAD && it.type != T_PROJDONE && it.type != T_PROJSNAP && it.type != T_SENDBACK) {
            if (it.type == T_LOAD) { Unit *u = unit_ptr(it.unit, it.a, it.b); if (u) u->suppressUntil = GetTickCount(); }
            if (it.type == T_LOAD || it.type == T_ADDCH) { if (it.path) { DeleteFileA(it.path); free(it.path); } }
            else if (it.type == T_UNITREVERT || it.type == T_PROJLOAD || it.type == T_HINT || it.type == T_META || it.type == T_PATOP) free(it.path);
            else if (it.type == T_ORDER || it.type == T_FXSYNC || it.type == T_NOTES || it.type == T_NOTESYNC || it.type == T_CLIPS) free(it.order);
            continue;
        }

        // before it runs: if FL freezes inside, this is the last line
        if (it.type != T_PARAM) logmsg("TASK type=%d unit=%d %d/%d id=0x%08x", it.type, it.unit, it.a, it.b, it.id);
        if (it.type != T_PARAM) {
            DWORD t0 = GetTickCount();
            run_task(&it);
            DWORD dt = GetTickCount() - t0;
            if (dt > 50) logmsg("SLOW main-thread task type=%d unit=%d %d/%d took %lu ms", it.type, it.unit, it.a, it.b, dt);
            // one heavy FL call per tick; come back for the rest
            if (g_qh != g_qt && g_mainWnd) PostMessageW(g_mainWnd, WM_NULL, 0, 0);
            break;
        }
        Slot *s = slot_by_id(it.id);
        if (s) {
            // Record the value before writing so the poller sees no change, and bump
            // gen so any poll that raced with this write is discarded.
            EnterCriticalSection(&g_slotLock);
            s->last = it.v;
            InterlockedIncrement(&s->gen);
            LeaveCriticalSection(&g_slotLock);
        }
        uint32_t r = write_value(it.id, it.v);
        if (r == REC_NONE) {
            // A refused write is not a local edit. Do not echo the old value or light up the knob.
            if (s) {
                uint32_t back = read_value(it.id);
                EnterCriticalSection(&g_slotLock);
                s->last = back;
                s->sendPending = 0;
                InterlockedIncrement(&s->gen);
                LeaveCriticalSection(&g_slotLock);
            }
            logmsg("APPLY rejected id=0x%08x v=%u", it.id, it.v);
            continue;
        }
        if (s) InterlockedIncrement(&s->gen);
        {
            int un, ua, ub;
            if (unit_of_id(it.id, &un, &ua, &ub)) unit_rebase_soon(un, ua, ub);
        }
        if (it.mode) glow_param(it.id, (COLORREF)(it.mode & 0xFFFFFF));
        logmsg("APPLY id=0x%08x v=%u ret=%u", it.id, it.v, r);
    }
    InterlockedExchange(&g_inHook, 0);
}

static LRESULT CALLBACK getMsgHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && lp) {
        const MSG *msg = (const MSG *)lp;
        // PM_REMOVE: a message only peeked at comes by again; bit 30: a held key repeats
        if (wp == PM_REMOVE && (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) && msg->wParam == 'B' &&
            !(msg->lParam & (1 << 30)) && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0 && GetKeyState(VK_RMENU) >= 0)
            bar_set_off(!g_barOff);
        switch (msg->message) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_KEYDOWN:
            g_focusHwnd = msg->hwnd;
            g_lastInput = GetTickCount();
            break;
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MOUSEWHEEL: case WM_KEYUP:
        case WM_SYSKEYDOWN: case WM_LBUTTONDBLCLK:
            g_lastInput = GetTickCount();
            break;
        case WM_MOUSEMOVE:
            if (msg->wParam & (MK_LBUTTON | MK_RBUTTON)) g_lastInput = GetTickCount();   // drags
            break;
        case WM_FL_OPENPROJ:
            if (msg->hwnd == g_mainForm) proj_begin("FL is opening a project");
            break;
        case WM_QUIT:
            g_closingUntil = GetTickCount() + 30000;
            proj_begin("FL is quitting");
            break;
        }
    }
    g_lastHookTick = GetTickCount();
    InterlockedIncrement(&g_hookCalls);
    if (g_mbAuto) patop_dialogs();
    if (code >= 0) drain_queue_mainthread();
    return CallNextHookEx(g_hook, code, wp, lp);
}

// Sent messages: closing FL (or Windows logoff) must never be broadcast as edits.
static HHOOK g_hookCwp = NULL;
static LRESULT CALLBACK callWndHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && lp) {
        const CWPSTRUCT *c = (const CWPSTRUCT *)lp;
        if ((c->message == WM_CLOSE && (c->hwnd == g_mainForm || c->hwnd == g_mainWnd)) ||
            c->message == WM_QUERYENDSESSION || c->message == WM_ENDSESSION) {
            if (!closing_now()) logmsg("FL is closing (msg 0x%x): structural changes will not be sent", c->message);
            g_closingUntil = GetTickCount() + 30000;
            proj_begin("FL is closing");
        }
    }
    return CallNextHookEx(g_hookCwp, code, wp, lp);
}

static BOOL CALLBACK findMainWnd(HWND h, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && GetWindow(h, GW_OWNER) == NULL) {
        *(HWND *)lp = h;
        return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK findMainForm(HWND h, LPARAM lp) {
    DWORD pid = 0;
    char c[64];
    GetWindowThreadProcessId(h, &pid);
    GetClassNameA(h, c, sizeof(c));
    if (pid == GetCurrentProcessId() && strcmp(c, "TFruityLoopsMainForm") == 0) { *(HWND *)lp = h; return FALSE; }
    return TRUE;
}

static int install_mainthread_hook(void) {
    HWND h = NULL;
    int tries;
    for (tries = 0; tries < 600 && !h; tries++) { EnumWindows(findMainWnd, (LPARAM)&h); if (!h) Sleep(100); }
    if (!h) { logmsg("main window not found"); return -1; }
    g_mainWnd = h;
    DWORD tid = GetWindowThreadProcessId(h, NULL);
    g_hook = SetWindowsHookExW(WH_GETMESSAGE, getMsgHook, g_hinst, tid);
    g_hookCwp = SetWindowsHookExW(WH_CALLWNDPROC, callWndHook, g_hinst, tid);
    char cls[128] = { 0 }; GetClassNameA(h, cls, sizeof(cls));
    logmsg("main window %p class=%s tid=%lu hook=%p", (void *)h, cls, tid, (void *)g_hook);
    return g_hook ? 0 : -1;
}

// ---------------- detect ----------------
static void send_lock(const char *t, uint32_t id) {
    char m[96];
    sprintf_s(m, sizeof(m), "{\"t\":\"%s\",\"key\":\"param:%u\"}", t, id);
    ws_send(m);
}

// Which "container" an id belongs to (a channel, a mixer track, one effect slot).
// Used to tell a project load (many containers change at once) from a knob
// tweak or a preset change (one container).
static uint32_t container_of(uint32_t id) {
    if (IS_MUTE_ID(id)) return 0x20000u | (id & 0xFFFF);
    if (id >= 0x70000000u) return 0x10000u | ((id - 0x70000000u) >> 16);
    return id >> 16;
}

#define BULK_MIN_CHANGES    24
#define BULK_MIN_CONTAINERS 4

// Mutes and channel on/off switches: a solo changes all of them in one go, so they don't count as a bulk change.
static int is_switch(uint32_t id) { return IS_MUTE_ID(id) || (id < 0x40000000u && (id & 0xFFFF) == 7); }

// Poll thread. A value that keeps changing (scrolling the tempo 130 -> 140, dragging a knob) goes
// out at most once per PARAM_SEND_MS; the steps in between are dropped, never the newest value.
static void param_send(Slot *s, const char *key, uint32_t v, DWORD now) {
    char op[160];
    sprintf_s(op, sizeof(op),
        "{\"t\":\"op\",\"op\":{\"kind\":\"param.set\",\"key\":\"%s\",\"id\":%u,\"v\":%u}}", key, s->id, v);
    ws_send(op);
    s->lastSent = now;
    s->sent = v;
    s->sendPending = 0;
}

// FL reuses the same parameter IDs when effects trade slots. The replacement's
// complete preset follows after settling. Sending its knobs first can fault the old effect.
static int fx_param_stale(Slot *s, Unit *u, void *current) {
    if (current && current == u->inst && !u->identAt) return 0;
    s->sendPending = 0;
    return 1;
}

static void param_send_pending(Slot *s, DWORD now) {
    char key[32];
    int unit, a, b;
    uint32_t v = s->last;
    Unit *pu = plug_param_unit(s->id, &unit, &a, &b) ? unit_ptr(unit, a, b) : NULL;
    if (pu && unit == U_FX && fx_param_stale(s, pu, plugin_inst(fx_obj(a, b)))) return;
    if (pu && pu->burst) plug_key(unit, a, b, key, sizeof(key));
    else {
        if (s->lockedByPeer) { s->sendPending = 0; return; }   // lost it meanwhile: the holder's value wins
        sprintf_s(key, sizeof(key), "param:%u", s->id);
    }
    param_send(s, key, v, now);
    logmsg("DETECT id=0x%08x -> %u (sent, coalesced)", s->id, v);
}

typedef struct { Slot *s; uint32_t prev, v; } Change;
static Change g_changes[MAX_SLOTS];

// True if FL's channel list no longer matches what the main thread last recorded.
static int chan_list_changed(void) {
    void **items; int n = chan_list(&items), i;
    if (g_nChKnown < 0 || !items) return 0;
    if (n != g_nChKnown) return 1;
    for (i = 0; i < n; i++) if (items[i] != g_chKnown[i]) return 1;
    return 0;
}

// The channel without a plugin (Sampler, audio clip) whose window the user last clicked in, or -1.
static int focused_sampler(int nch) {
    void **items; int n = chan_list(&items), i;
    HWND at = g_focusHwnd;
    for (i = 0; at && items && i < n && i < nch; i++) {
        HWND form = form_hwnd(items[i]);
        if (form && (at == form || IsChild(form, at))) return g_chU[i].inst ? -1 : i;
    }
    return -1;
}

// Decide when units need a state snapshot (runs on the poll thread; the
// snapshots themselves are queued for the main thread).
static void schedule_units(DWORD now) {
    static DWORD lastSweep = 0, lastStruct = 0;
    static int sweepPos = 0;
    int i, t, s, nch = g_nChKnown, nm = mix_count();
    if (now - lastStruct >= STRUCT_MS) { enqueue_unit(T_STRUCT, 0, 0, 0, 0, NULL); lastStruct = now; }
    if (nch < 0) return;
    // A Sampler's settings (time stretch pitch, reverse, ...) mostly move no param, so the one being worked in is
    // checked as soon as the user lets go; the sweep below would get there late, and a knob tweak would swallow it.
    static DWORD checked = 0;
    DWORD input = g_lastInput;
    int smp = focused_sampler(nch);
    if (smp >= 0 && input != checked && (LONG)(now - input) >= SMP_QUIET_MS) {
        Unit *u = &g_chU[smp];
        if (!u->lastAct && !u->identAt && !u->addAt && !u->baselineAt && now >= u->suppressUntil) {
            checked = input;
            enqueue_unit(T_SNAP, U_CH, smp, 0, u->hash ? SNAP_SWEEP : SNAP_BASELINE, NULL);
        }
    }
    for (i = 0; i < nch + nm * MAX_FX_SLOTS; i++) {
        int unit = i < nch ? U_CH : U_FX;
        int a = i < nch ? i : (i - nch) / MAX_FX_SLOTS, b = i < nch ? 0 : (i - nch) % MAX_FX_SLOTS;
        Unit *u = unit_ptr(unit, a, b);
        if (!u) continue;
        if (unit == U_FX && !u->inst && !u->identAt) continue;
        if (u->addAt && now - u->addAt > SETTLE_IDENT_MS) {
            u->addAt = 0; u->identAt = 0; u->lastAct = 0;
            enqueue_unit(T_SNAP, unit, a, b, SNAP_ADD, NULL);
        } else if (u->identAt && now - u->identAt > SETTLE_IDENT_MS) {
            u->identAt = 0; u->lastAct = 0;
            enqueue_unit(T_SNAP, unit, a, b, SNAP_FORCE, NULL);
        } else if (!u->identAt && u->lastAct && now - u->lastAct > SETTLE_ACT_MS) {
            // a preset-sized burst may carry state params don't cover; plain knob
            // tweaks only move the baseline (a full reload on the peer would glitch audio)
            enqueue_unit(T_SNAP, unit, a, b, u->burst || (unit == U_CH && a == smp) ? SNAP_IF_DIFF : SNAP_BASELINE, NULL);
            u->lastAct = 0; u->burst = 0;
        } else if (u->recheckAt && (LONG)(now - u->recheckAt) >= 0) {
            u->recheckAt = 0;
            enqueue_unit(T_SNAP, unit, a, b, SNAP_SWEEP, NULL);
        } else if (u->baselineAt && (LONG)(now - u->baselineAt) >= 0) {
            u->baselineAt = 0;
            enqueue_unit(T_SNAP, unit, a, b, SNAP_BASELINE, NULL);
        }
    }
    // Round-robin sweep: catches state changes that touch no params (e.g. Serum wavetables).
    if (now - lastSweep >= SWEEP_MS && g_lastInput && now - g_lastInput < INPUT_RECENT_MS) {
        int total = nch + nm * MAX_FX_SLOTS, tries;
        lastSweep = now;
        for (tries = 0; tries < total; tries++) {
            int k = (sweepPos++) % (total ? total : 1);
            int unit = k < nch ? U_CH : U_FX;
            int a = k < nch ? k : (k - nch) / MAX_FX_SLOTS, b = k < nch ? 0 : (k - nch) % MAX_FX_SLOTS;
            Unit *u = unit_ptr(unit, a, b);
            if (!u || (unit == U_FX && !u->inst)) continue;
            if (u->lastAct || u->identAt || u->addAt || u->baselineAt || now < u->suppressUntil) continue;
            enqueue_unit(T_SNAP, unit, a, b, u->hash ? SNAP_SWEEP : SNAP_BASELINE, NULL);
            break;
        }
    }
    (void)t; (void)s;
}

// ---------------- exporting ----------------
// While FL renders (export, consolidate) it sets knobs itself and can leave them at their defaults (seen:
// master effect mixes back at 100% on everyone). None of that is an edit: nothing is compared or sent,
// and afterwards this FL gets its own values back.
#define RENDER_SETTLE_MS 2000

// FL's render window is captioned "Rendering to <file>" (after its icon glyphs).
static int is_render_caption(const wchar_t *t) {
    while (*t == L' ' || (*t >= 0xE000 && *t <= 0xF8FF)) t++;
    return wcsncmp(t, L"Rendering to ", 13) == 0;
}
static BOOL CALLBACK render_find(HWND h, LPARAM found) {
    wchar_t t[64];
    if (IsWindowVisible(h) && InternalGetWindowText(h, t, 64) && is_render_caption(t)) *(int *)found = 1;
    return !*(int *)found;
}
static BOOL CALLBACK render_top(HWND h, LPARAM found) {
    if (render_find(h, found)) EnumChildWindows(h, render_find, found);
    return !*(int *)found;
}
static int fl_rendering(void) {
    int found = 0;
    DWORD tid = g_mainForm ? GetWindowThreadProcessId(g_mainForm, NULL) : 0;
    if (tid) EnumThreadWindows(tid, render_top, (LPARAM)&found);
    return found;
}

// Poll thread: every value the render left different goes back to what it was before.
static void render_restore(void) {
    int i, n = 0;
    for (i = 0; i < g_nslot; i++) {
        Slot *s = &g_slots[i];
        uint32_t v = read_value(s->id), was;
        EnterCriticalSection(&g_slotLock);
        was = s->last;
        if (v != was && v != REC_NONE && was != REC_NONE) s->last = v;       // not a change to send
        else was = v;
        LeaveCriticalSection(&g_slotLock);
        if (was != v) { enqueue_apply(s->id, was); n++; }
    }
    logmsg("RENDER done: %d values put back", n);
}

// A project load passes through FL's default track count on the way (seen: 18, 127, 18 within 300 ms). Only a count
// that stays is an added or removed track: acting on the flicker sent the project twice, and the joiner crashed.
#define MIX_SETTLE_MS 1500
static int mix_settled(int n, DWORD now) {
    static int seen;
    static DWORD since;
    if (n != seen) { seen = n; since = now; }
    return now - since >= MIX_SETTLE_MS;
}

static DWORD WINAPI pollThread(LPVOID p) {
    (void)p;
    DWORD renderedAt = 0;
    DWORD lastScan = GetTickCount(), lastBeat = GetTickCount(), lastBackup = GetTickCount(), lastKeep = 0;
    LONG seenGen = g_structGen;
    for (;;) {
        DWORD now = GetTickCount();
        const char *hung = hung_step(now);
        if (hung) logmsg("HANG main thread has not moved for %d s: %s", HANG_MS / 1000, hung);
        if (now - lastBeat > 30000) {
            int depth = (g_qt - g_qh + QCAP) % QCAP;
            logmsg("BEAT queue=%d inHook=%ld hookCalls=%ld chanChanged=%d known=%d", depth, g_inHook,
                   InterlockedExchange(&g_hookCalls, 0), chan_list_changed(), g_nChKnown);
            lastBeat = now;
        }
        int i, n, nc = 0;
        LONG gen0 = g_structGen;
        ulock_release_idle(now);
        if (g_projBusy) { proj_poll(now); Sleep(POLL_MS); continue; }
        if (fl_rendering()) { renderedAt = now | 1; focus_poll(now); Sleep(POLL_MS); continue; }
        if (renderedAt && now - renderedAt < RENDER_SETTLE_MS) { Sleep(POLL_MS); continue; }
        if (g_orphan[0] && now - lastKeep >= 30000 && !g_patDepth && !fl_loading()) { enqueue_unit(T_KEEPCOPY, 0, 0, 0, 0, NULL); lastKeep = now; }
        if (now - lastBackup >= BACKUP_MS && !g_patDepth && !fl_loading()) { enqueue_unit(T_BACKUP, 0, 0, 0, 0, NULL); lastBackup = now; }
        if (!g_mixSeen) g_mixSeen = mix_count();
        int tracks = mix_count(), settled = mix_settled(tracks, now);
        if (tracks != g_mixSeen && !fl_loading()) {
            // Values and effects have moved to other tracks: compare nothing until the main thread has re-read it all.
            if (settled) enqueue_unit(T_MIXTRACKS, 0, 0, 0, 0, NULL);
            Sleep(settled ? 500 : POLL_MS);
            continue;
        }
        if (chan_list_changed()) {
            // A channel was added/removed and the main thread hasn't processed it yet:
            // REC ids of later channels have shifted, so diffs would be garbage.
            int k;
            for (k = 0; k < g_nslot; k++) g_slots[k].last = read_value(g_slots[k].id);
            schedule_units(now);
            Sleep(POLL_MS);
            continue;
        }
        if (gen0 != seenGen) {
            // channel indices shifted (delete): re-read everything silently
            int k;
            for (k = 0; k < g_nslot; k++) g_slots[k].last = read_value(g_slots[k].id);
            seenGen = gen0;
        }
        if (now - lastScan > RESCAN_MS) { rescan(); retry_pending(); lastScan = now; }
        scan_notes(now);
        scan_clips(now);
        scan_meta(now);
        focus_poll(now);
        cursor_poll(now);
        if (renderedAt) { renderedAt = 0; render_restore(); Sleep(POLL_MS); continue; }
        n = g_nslot;
        for (i = 0; i < n; i++) {
            Slot *s = &g_slots[i];
            LONG g0 = s->gen;
            uint32_t v = read_value(s->id);
            if (s->gen != g0) continue;                 // raced with an apply; re-read next tick
            EnterCriticalSection(&g_slotLock);
            uint32_t prev = s->last;
            if (v != prev) s->last = v;
            LeaveCriticalSection(&g_slotLock);
            if (v != prev && v != REC_NONE && prev != REC_NONE) {
                int unit, a, b;
                Unit *u = unit_of_id(s->id, &unit, &a, &b) ? unit_ptr(unit, a, b) : NULL;
                if (u && now < u->suppressUntil) { s->sendPending = 0; continue; }
                if (u && unit == U_FX && fx_param_stale(s, u, plugin_inst(fx_obj(a, b)))) continue;
                g_changes[nc].s = s; g_changes[nc].prev = prev; g_changes[nc].v = v; nc++;
            } else if (s->sendPending && now - s->lastSent >= PARAM_SEND_MS) {
                param_send_pending(s, now);                  // a coalesced change: its newest value
            }
            if (s->lockedByMe && now - s->lastTouch > LOCK_IDLE_MS) {
                send_lock("lock_release", s->id);
                s->lockedByMe = 0;
            }
        }
        if (g_structGen != gen0) { Sleep(POLL_MS); continue; }   // indices moved mid-tick

        // per-unit activity: remember it, and flag preset-sized bursts
        // (a huge tick is a project load, handled by the bulk guard below)
        for (i = 0; i < nc && nc < 2000; i++) {
            int unit, a, b, j, cnt = 0;
            Unit *u;
            if (!unit_of_id(g_changes[i].s->id, &unit, &a, &b) || !(u = unit_ptr(unit, a, b))) continue;
            u->lastAct = now;
            for (j = 0; j < nc; j++) {
                int u2, a2, b2;
                if (unit_of_id(g_changes[j].s->id, &u2, &a2, &b2) && u2 == unit && a2 == a && b2 == b) cnt++;
            }
            if (cnt >= BURST_PARAMS) u->burst = 1;
        }
        schedule_units(now);

        int nbulk = 0;
        for (i = 0; i < nc; i++) if (!is_switch(g_changes[i].s->id)) nbulk++;
        if (nbulk >= BULK_MIN_CHANGES) {
            uint32_t seen[BULK_MIN_CONTAINERS];
            int ns = 0, j;
            for (i = 0; i < nc && ns < BULK_MIN_CONTAINERS; i++) {
                if (is_switch(g_changes[i].s->id)) continue;
                uint32_t c = container_of(g_changes[i].s->id);
                for (j = 0; j < ns && seen[j] != c; j++) {}
                if (j == ns) seen[ns++] = c;
            }
            if (ns >= BULK_MIN_CONTAINERS) {
                // Project load/new/revert: never broadcast as edits (see project sync).
                logmsg("BULK local change (%d values, >=%d containers)", nc, ns);
                proj_begin("bulk param change");
                Sleep(POLL_MS);
                continue;
            }
        }

        for (i = 0; i < nc; i++) {
            Slot *s = g_changes[i].s;
            char key[32];
            int unit, a, b;
            Unit *pu = plug_param_unit(s->id, &unit, &a, &b) ? unit_ptr(unit, a, b) : NULL;
            if (pu && (pu->burst || plug_held_by_peer(unit, a, b, key, sizeof(key)))) {
                // a preset-sized change (or someone is replacing this plugin's whole state right
                // now): under the plugin's lock, like the state that follows it
                if (!plug_lock_param(unit, a, b, s, g_changes[i].prev, key, sizeof(key))) {
                    logmsg("LOCK %s held by another user: param 0x%08x snapped back", key, s->id);
                    enqueue_apply(s->id, g_changes[i].prev);
                    enqueue_hint(key);
                    continue;
                }
            } else {
                // a knob (channel, mixer or plugin): its own lock; two people can turn different
                // knobs of the same plugin at once
                if (s->lockedByPeer) {
                    // someone else holds this knob: snap our local edit back
                    enqueue_apply(s->id, g_changes[i].prev);
                    continue;
                }
                if (!s->lockedByMe) { send_lock("lock_acquire", s->id); s->lockedByMe = 1; }
                s->lastTouch = now;
                sprintf_s(key, sizeof(key), "param:%u", s->id);
            }
            if (now - s->lastSent < PARAM_SEND_MS) { s->sendPending = 1; continue; }   // coalesced (e.g. a BPM scroll)
            param_send(s, key, g_changes[i].v, now);
            logmsg("DETECT id=0x%08x %u -> %u (sent)", s->id, g_changes[i].prev, g_changes[i].v);
        }
        Sleep(POLL_MS);
    }
}

// ---------------- inbound ----------------
static int jget_u32(const char *s, const char *name, uint32_t *out) {
    char pat[32]; sprintf_s(pat, sizeof(pat), "\"%s\":", name);
    const char *p = strstr(s, pat);
    if (!p) return 0;
    *out = (uint32_t)strtoul(p + strlen(pat), NULL, 10);
    return 1;
}
static int jget_paramkey(const char *s, uint32_t *id) {
    const char *p = strstr(s, "\"key\":\"param:");
    if (!p) return 0;
    *id = (uint32_t)strtoul(p + strlen("\"key\":\"param:"), NULL, 10);
    return 1;
}

// Leader: send every known value so a joining member converges to our state.
static void send_full_state(void) {
    int i, n = 0, cap = 64 + g_nslot * 24;
    char *buf = (char *)malloc(cap);
    int o = sprintf_s(buf, cap, "{\"t\":\"op\",\"op\":{\"kind\":\"state.full\",\"vals\":[");
    for (i = 0; i < g_nslot; i++) {
        uint32_t v = g_slots[i].last;
        if (v == REC_NONE) continue;
        o += sprintf_s(buf + o, cap - o, "%s[%u,%u]", n ? "," : "", g_slots[i].id, v);
        n++;
    }
    sprintf_s(buf + o, cap - o, "]}}");
    ws_send(buf);
    free(buf);
    logmsg("STATE sent %d values", n);
}

// Inbound values for ids this FL doesn't have yet (still loading, plugin not
// scanned yet) wait here and are retried after each rescan.
#define MAX_PEND 8192
typedef struct { uint32_t id, v; } Pend;
static Pend g_pend[MAX_PEND];
static int  g_npend = 0;

static void pend_put(uint32_t id, uint32_t v) {
    int i;
    EnterCriticalSection(&g_qLock);
    for (i = 0; i < g_npend && g_pend[i].id != id; i++) {}
    if (i < g_npend) g_pend[i].v = v;
    else if (g_npend < MAX_PEND) { g_pend[g_npend].id = id; g_pend[g_npend].v = v; g_npend++; }
    LeaveCriticalSection(&g_qLock);
}

// Apply an inbound value (queued for the main thread). onlyIfDiff skips values
// we already have (join state). Returns 1 if an apply was queued.
static int route_inbound(uint32_t id, uint32_t v, int onlyIfDiff, int glow) {
    if (local_only(id)) return 0;          // an older build still sends them
    if (!add_slot(id)) { pend_put(id, v); return 0; }
    Slot *s = slot_by_id(id);
    if (onlyIfDiff && s && s->last == v) return 0;
    enqueue_apply_glow(id, v, glow);
    return 1;
}

static void retry_pending(void) {
    int i, kept = 0, applied = 0;
    EnterCriticalSection(&g_qLock);
    for (i = 0; i < g_npend; i++) {
        Pend p = g_pend[i];
        if (add_slot(p.id)) {
            Slot *s = slot_by_id(p.id);
            if (!s || s->last != p.v) { enqueue_apply(p.id, p.v); applied++; }
        } else g_pend[kept++] = p;
    }
    g_npend = kept;
    LeaveCriticalSection(&g_qLock);
    if (applied) logmsg("pending: applied %d, still waiting %d", applied, kept);
}

// Member: apply a state.full payload ("vals":[[id,v],...]).
static void apply_full_state(const char *m) {
    const char *p = strstr(m, "\"vals\":[");
    int n = 0, diff = 0;
    if (!p) return;
    p += strlen("\"vals\":[");
    while ((p = strchr(p, '[')) != NULL) {
        char *e;
        uint32_t id = (uint32_t)strtoul(p + 1, &e, 10);
        if (*e != ',') break;
        uint32_t v = (uint32_t)strtoul(e + 1, &e, 10);
        if (route_inbound(id, v, 1, 0)) diff++;
        n++;
        p = e;
    }
    logmsg("STATE received %d values, %d differ (applying)", n, diff);
}

// ---- inbound plugin state ----
static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// FL 2024 refuses a FL 2025 preset because of two header events 2025 added (54 and 172). Without them, and
// under 2024's stamp, the plugin state loads. Presets only: a 2025 project stays refused. Returns the new size.
typedef struct { size_t at[2], end[2]; int cuts, from25; unsigned char *ver, *build; size_t verN; } To24;
static int to24_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    To24 *c = (To24 *)ctx;
    if (id == 199) { c->ver = (unsigned char *)p; c->verN = n; c->from25 = n > 3 && !memcmp(p, "25.", 3); }
    else if (id == 159 && n == 4) c->build = (unsigned char *)p;
    else if ((id == 54 || id == 172) && c->cuts < 2) { c->at[c->cuts] = at; c->end[c->cuts] = end; c->cuts++; }
    return 1;
}
static size_t preset_for_2024(unsigned char *d, size_t n, const char *mine) {
    To24 c = { 0 };
    if (strncmp(mine, "24.", 3) || !flp_walk(d, n, to24_cb, &c) || !c.from25) return n;
    if (c.verN == strlen(mine) + 1) memcpy(c.ver, mine, c.verN);
    if (c.build) { uint32_t b = (uint32_t)atoi(strrchr(mine, '.') + 1); memcpy(c.build, &b, 4); }
    size_t data = 8 + *(const uint32_t *)(d + 4) + 8;               // first event, after "FLdt" + length
    while (c.cuts--) { memmove(d + c.at[c.cuts], d + c.end[c.cuts], n - c.end[c.cuts]); n -= c.end[c.cuts] - c.at[c.cuts]; }
    *(uint32_t *)(d + data - 4) = (uint32_t)(n - data);
    return n;
}

// Decode base64 [s, s+n) into a new temp .fst; returns its path (malloc'd) or NULL.
static char *b64_to_tmpfile(const char *s, size_t n) {
    unsigned char *out = (unsigned char *)malloc(n / 4 * 3 + 3);
    size_t o = 0, i;
    int acc = 0, bits = 0;
    for (i = 0; i < n; i++) {
        int v = b64val(s[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (unsigned char)((acc >> bits) & 0xff); }
    }
    samples_rewrite(&out, &o);
    {
        char mine[32] = "";
        WideCharToMultiByte(CP_UTF8, 0, g_fl.build, -1, mine, sizeof(mine), NULL, NULL);
        restamp_preset(out, o, mine);
        o = preset_for_2024(out, o, mine);
    }
    char *path = tmp_path("in");
    FILE *f = NULL;
    if (fopen_s(&f, path, "wb") != 0 || !f) { free(out); free(path); return NULL; }
    fwrite(out, 1, o, f); fclose(f); free(out);
    return path;
}

static int int_after(const char *p, const char *end, const char *key, int *out) {
    const char *q = strstr(p, key);
    if (!q || (end && q > end)) return 0;
    *out = atoi(q + strlen(key));
    return 1;
}

// Parse one unit object starting at p ("unit":..., ids..., "data":"..."). Returns
// pointer past it, or NULL. Fields are always written in this order by unit_json_fields.
static const char *parse_unit(const char *p, int *unit, int *a, int *b, char **path) {
    const char *u = strstr(p, "\"unit\":\"");
    const char *d = u ? strstr(u, "\"data\":\"") : NULL;
    if (!u || !d) return NULL;
    *unit = strncmp(u + 8, "fx", 2) == 0 ? U_FX : U_CH;
    *a = *b = 0;
    if (*unit == U_CH) int_after(u, d, "\"ch\":", a);
    else { int_after(u, d, "\"trk\":", a); int_after(u, d, "\"slot\":", b); }
    d += 8;
    const char *e = strchr(d, '"');
    if (!e) return NULL;
    *path = b64_to_tmpfile(d, (size_t)(e - d));
    return e + 1;
}

// Member: converge channels and plugin states to the leader's.
static void apply_plug_full(const char *m) {
    int nch = 0, unit, a, b, items = 0, k;
    char *path;
    void **list;
    int local = chan_list(&list);
    int_after(m, NULL, "\"nch\":", &nch);
    for (k = local - 1; k >= nch; k--) enqueue_unit(T_DELCH, U_CH, k, 0, 0, NULL);  // extra channels
    if (local > nch) local = nch;
    const char *p = strstr(m, "\"items\":[");
    unsigned char *keep = (unsigned char *)calloc(MAX_MIX * MAX_FX_SLOTS, 1);
    while (p && (p = parse_unit(p, &unit, &a, &b, &path)) != NULL) {
        if (!path) continue;
        if (unit == U_FX && a >= 0 && a < MAX_MIX && b >= 0 && b < MAX_FX_SLOTS) keep[a * MAX_FX_SLOTS + b] = 1;
        if (unit == U_CH && a >= local) { enqueue_unit(T_ADDCH, U_CH, a, 0, 0, path); local++; }
        else enqueue_unit(T_LOAD, unit, a, b, 1, path);
        items++;
    }
    {
        QItem q; memset(&q, 0, sizeof(q));
        q.type = T_FXSYNC; q.order = (int *)keep;
        enqueue(&q);
    }
    logmsg("PLUG full state received: leader has %d channels, %d units queued", nch, items);
}

// Errors that end the connection: status text + message box.
static const struct { const char *code, *status, *alert; } k_netErrors[] = {
    { "bad_password", "Wrong session password", "Wrong session password." },
    { "no_session", "Session not found",
      "That session isn't running.\n\nCheck the link, and ask the host whether they are still hosting." },
    { "full", "All sessions are in use", "All sessions on this server are in use right now.\n\nTry again later." },
    { "owner_required", "Server password needed",
      "This server needs its password to start a session.\n\nCtrl+click Host and enter it (whoever runs the server has it)." },
    { "in_use", "Session 00 is already running", "Session 00 is already running." },
    { "bad_owner", "Wrong owner key", "Wrong owner key." },
    { "too_many_attempts", "Too many wrong passwords",
      "Too many wrong passwords from this computer.\n\nWait 10 minutes, then try again." },
    { "id_in_use", "Already in this session", "You are already in this session (from another FL?)." },
    { "session_full", "Session is full", "That session already has 8 people." },
    { "declined", "The host didn't let you in", "The host didn't let you in.\n\nAsk them, then open FL through Bimba-Multiplayer again." },
    { "data_limit", "Daily data limit reached",
      "The server's daily data limit is used up (for everyone, or for your connection). "
      "It resets at midnight UTC.\n\nTry again tomorrow." },
    { "too_many_connections", "Too many connections", "Too many Bimba-Multiplayer connections from your network right now." },
    { "bad_request", "Bad session password", "The session password must be 1 to 128 characters." },
    { "idle", "Session closed: 5 minutes idle",
      "The session was closed after 5 minutes without activity.\n\nHost again to start a new one." },
};

static void net_server_error(const char *m) {
    char pat[48];
    int i;
    uint32_t ms = 0;
    if ((jget_u32(m, "cooldown", &ms) || jget_u32(m, "retry_in", &ms)) && ms) g_coolUntil = GetTickCount64() + ms;
    if (strstr(m, "\"code\":\"time_up\"")) {
        strcpy_s(g_netErr, sizeof(g_netErr), "Time's up: session ended");
        net_info("Time's up: this session's 15 minutes are over.\n\n"
                 "Everything you made stays in your FL. You can host or join a session again in 5 minutes.");
        return;
    }
    if (strstr(m, "\"code\":\"cooldown\"")) {
        unsigned cs = cooldown_secs();
        strcpy_s(g_netErr, sizeof(g_netErr), "Cooldown");
        net_info("COOLDOWN: you can host or join a session again in %u:%02u.\n\n"
                 "After a session's time runs out, everyone in it waits 5 minutes, so others get a turn.", cs / 60, cs % 60);
        return;
    }
    for (i = 0; i < (int)(sizeof(k_netErrors) / sizeof(k_netErrors[0])); i++) {
        sprintf_s(pat, sizeof(pat), "\"code\":\"%s\"", k_netErrors[i].code);
        if (strstr(m, pat)) {
            strcpy_s(g_netErr, sizeof(g_netErr), k_netErrors[i].status);
            net_alert("%s", k_netErrors[i].alert);
            return;
        }
    }
}

// Hosting and welcomed: remember session + link + password (clicking the status shows them
// again) and show them.
static void hosted_ready(void) {
    char link[400];
    session_link(&g_netUrl, g_session, link, sizeof(link));
    EnterCriticalSection(&g_netTextLock);
    // One-click hosting: the link is this PC only, so show the launcher's invite instead.
    g_hostedInvite = 0;
    if (!strncmp(link, "ws://127.0.0.1:", 15)) {
        wchar_t inv[1600];
        DWORD len = GetEnvironmentVariableW(L"FLIM_INVITE", inv, 1600);
        if (len && len < 1600) g_hostedInvite = WideCharToMultiByte(CP_UTF8, 0, inv, -1, g_hostedText, sizeof(g_hostedText), NULL, NULL) > 0;
    }
    if (!g_hostedInvite) sprintf_s(g_hostedText, sizeof(g_hostedText), "Session: %s\r\nLink: %s\r\nPassword: %s", g_session, link, g_hostPw);
    LeaveCriticalSection(&g_netTextLock);
    SecureZeroMemory(g_hostPw, sizeof(g_hostPw));
    logmsg("hosting session %s: %s", g_session, link);
    if (g_netBar && !g_hostedInvite) PostMessageW(g_netBar, WM_FLIM_HOSTED, 0, 0);   // the launcher already showed the invite
}

// The latest reaction from someone else, for the app's window.
static volatile LONG g_reactSeq = 0;
static char g_reactName[96];          // guarded by g_netTextLock
static int  g_reactKind = 0;

static void on_react(const char *m) {
    const char *f = strstr(m, "\"from\":\"");
    char id[64], who[64];
    int i, k;
    if (!f || !int_after(m, NULL, "\"k\":", &k) || k < 0 || k > 3) return;
    for (f += 8, i = 0; f[i] && f[i] != '"' && i < (int)sizeof(id) - 1; i++) id[i] = f[i];
    id[i] = 0;
    peer_name(id, who, sizeof(who));
    EnterCriticalSection(&g_netTextLock);
    strcpy_s(g_reactName, sizeof(g_reactName), who);
    g_reactKind = k;
    LeaveCriticalSection(&g_netTextLock);
    InterlockedIncrement(&g_reactSeq);
    logmsg("REACT %d from %s", k, who);
}

// {"t":"op",..,"from":"<id>","op":{"kind":"nope","plug":"<name>"}}: someone here lacks a plugin. 1 = text is set.
static int nope_text(const char *m, wchar_t *text, int cap) {
    const char *f = strstr(m, "\"from\":\""), *p = strstr(m, "\"plug\":\"");
    char id[64] = "", plug[96] = "", who[64] = "";
    wchar_t wwho[64] = L"", wplug[96] = L"";
    int i;
    if (!f || !p) return 0;
    for (f += 8, i = 0; f[i] && f[i] != '"' && i < (int)sizeof(id) - 1; i++) id[i] = f[i];
    for (p += 8, i = 0; p[i] && p[i] != '"' && i < (int)sizeof(plug) - 1; i++) plug[i] = (unsigned char)p[i] < 32 ? ' ' : p[i];
    if (!plug[0]) return 0;
    peer_name(id, who, sizeof(who));
    MultiByteToWideChar(CP_UTF8, 0, who, -1, wwho, 63);
    MultiByteToWideChar(CP_UTF8, 0, plug, -1, wplug, 95);
    swprintf_s(text, cap, L"%s doesn't have this plugin:\n\n%s\n\nIt won't make sound for them. Ask them to install it, "
               L"or bounce that part to audio.", wwho[0] ? wwho : L"Someone", wplug);
    return 1;
}
static void on_nope(const char *m) {
    wchar_t text[600], *copy;
    HANDLE th;
    if (!nope_text(m, text, 600) || !(copy = _wcsdup(text))) return;
    logmsg("PLUGIN someone in the session lacks: %.200S", text);
    th = CreateThread(NULL, 0, missing_box, copy, 0, NULL);       // (frees it)
    if (th) CloseHandle(th); else free(copy);
}

static void handle_msg(const char *m) {
    uint32_t id, v;
    int unit, a, b;
    char *path;
    if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"project.back\"")) {
        if (g_isLeader) on_project_back(m);
        return;
    }
    if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"project.load\"")) {
        if (!g_isLeader) on_project_load(m);
        return;
    }
    if (hold_if_loading(m)) return;
    if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"state.req\"")) {
        // join / member re-sync: send the project (mid-load, the load's own broadcast covers it)
        if (g_isLeader && !g_projBusy) enqueue_unit(T_PROJSNAP, 0, 0, 0, 0, NULL);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"plug.full\"")) {
        if (!g_isLeader) apply_plug_full(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"plug.state\"")) {
        if (parse_unit(m, &unit, &a, &b, &path) && path) enqueue_unit(T_LOAD, unit, a, b, 0, path);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"chan.add\"")) {
        if (parse_unit(m, &unit, &a, &b, &path) && path) enqueue_unit(T_ADDCH, U_CH, a, 0, 0, path);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"chan.del\"")) {
        if (int_after(m, NULL, "\"ch\":", &a)) enqueue_unit(T_DELCH, U_CH, a, 0, 0, NULL);
    } else if (strstr(m, "\"t\":\"op\"") && (strstr(m, "\"kind\":\"notes.merge\"") || strstr(m, "\"kind\":\"notes.mergefull\"") ||
                                               strstr(m, "\"kind\":\"notes.mergereq\""))) {
        glow_note_sender(m);
        on_notes_merge(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"notes.set\"")) {
        parse_notes_item(strstr(m, "\"kind\":\"notes.set\""), NULL);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"notes.part\"")) {
        glow_note_sender(m);
        on_part(m, 1);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"clips.part\"")) {
        glow_note_sender(m);
        on_part(m, 0);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"clips.set\"")) {
        on_clips_set(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"meta.set\"")) {
        on_meta_set(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"pat.op\"")) {
        on_pat_op(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"react\"")) {
        on_react(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"nope\"")) {
        on_nope(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"moment\"")) {
        enqueue_unit(T_MOMENT, 0, 0, 0, 0, NULL);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"focus\"")) {
        on_focus(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"cur\"")) {
        on_cursor(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"notes.full\"")) {
        if (!g_isLeader) {
            unsigned char *keep = (unsigned char *)calloc(MAX_PAT, 1);
            const char *q = strstr(m, "\"items\":[");
            int cnt = 0;
            while (q && (q = parse_notes_item(q, keep)) != NULL) cnt++;
            QItem it; memset(&it, 0, sizeof(it));
            it.type = T_NOTESYNC; it.order = (int *)keep;
            enqueue(&it);
            logmsg("NOTES full state received: %d patterns", cnt);
        }
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"fx.clear\"")) {
        if (int_after(m, NULL, "\"trk\":", &a) && int_after(m, NULL, "\"slot\":", &b))
            enqueue_unit(T_FXCLEAR, U_FX, a, b, 0, NULL);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"chan.order\"")) {
        int n = 0;
        const char *f = strstr(m, "\"from\":[");
        if (int_after(m, NULL, "\"n\":", &n) && f && n > 0 && n <= MAX_CH) {
            QItem q; memset(&q, 0, sizeof(q));
            q.type = T_ORDER;
            q.order = (int *)malloc(sizeof(int) * (size_t)(n + 1));
            q.order[0] = n;
            f += 8;
            for (a = 0; a < n; a++) { q.order[a + 1] = (int)strtol(f, (char **)&f, 10); if (*f == ',') f++; }
            enqueue(&q);
        }
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"state.full\"")) {
        if (!g_isLeader) apply_full_state(m);
    } else if (strstr(m, "\"t\":\"op\"") && strstr(m, "\"kind\":\"spare\"")) {
        const char *s = strstr(m, "\"s\":\"");
        char got[200];
        if (!g_hosting && s && (strncpy_s(got, sizeof(got), s + 5, _TRUNCATE), strtok_s(got, "\"", &path)) && spare_ok(got))
            strcpy_s(g_spare, sizeof(g_spare), got);
    } else if (strstr(m, "\"t\":\"welcome\"")) {
        g_spare[0] = 0;
        strncpy_s(g_peersJson, sizeof(g_peersJson), m, _TRUNCATE);
        logmsg("server: %.300s", m);
        // our own role is the first "role" field; later ones belong to the peers list
        const char *r = strstr(m, "\"role\":\"");
        g_isLeader = r && strncmp(r + 8, "leader", 6) == 0;
        InterlockedExchange(&g_notesMerge, strstr(m, "\"notes\":\"merge\"") != NULL);   // the host's choice (old servers: locks)
        notes_merge_reseed_all();
        slog("connected as %s", g_isLeader ? "host" : "friend");
        g_hostName[0] = 0;
        if (!g_isLeader && leader_name(m, g_hostName, 64)) {
            QItem q; memset(&q, 0, sizeof(q));
            q.type = T_SENDBACK; q.path = (char *)_wcsdup(g_hostName);
            enqueue(&q);
        }
        logmsg("NOTES this session %s simultaneous note edits", g_notesMerge ? "merges" : "locks per pattern + channel for");
        {   // our slot, and the session's key for the sample store
            const char *q = strstr(m, "\"session\":\""), *b = strstr(m, "\"blob\":\"");
            if (q && isdigit((unsigned char)q[11]) && isdigit((unsigned char)q[12]) && q[13] == '"') {
                g_session[0] = q[11]; g_session[1] = q[12]; g_session[2] = 0;
            }
            sprintf_s(g_netShown, sizeof(g_netShown), "%s/%s", g_netRoot, g_session);
            if (b) samples_key(b + 8);
        }
        {   // time limit: counted down in the bar; members get the note now, the host in the hosted dialog
            uint32_t ms = 0;
            jget_u32(m, "ends_in", &ms);
            g_endsAt = ms ? GetTickCount64() + ms : 0;
            if (ms && !g_hosting) net_info("%s", LIMIT_TEXT);
        }
        if (g_hosting && g_isLeader) hosted_ready();
        net_show_connected(m);
        if (!g_isLeader) ws_send("{\"t\":\"op\",\"op\":{\"kind\":\"state.req\"}}");
    } else if (strstr(m, "\"t\":\"op\"")) {
        if (strstr(m, "\"kind\":\"param.set\"") && jget_u32(m, "id", &id) && jget_u32(m, "v", &v)) {
            char from[64]; const char *f = strstr(m, "\"from\":\""); int i = 0;
            if (f) for (f += 8; f[i] && f[i] != '"' && i < (int)sizeof(from) - 1; i++) from[i] = f[i];
            from[i] = 0;
            route_inbound(id, v, 0, (int)(0x80000000u | cursor_color(from[0] ? from : "?")));
        }
    } else if ((strstr(m, "\"t\":\"lock\"") || strstr(m, "\"t\":\"lock_released\"")) && on_unit_lock(m)) {
        // pattern / playlist lock (mutexing)
    } else if (strstr(m, "\"t\":\"lock\"") && jget_paramkey(m, &id)) {
        Slot *s = slot_by_id(id);
        int granted = strstr(m, "\"granted\":true") != NULL;
        char ownerPat[96]; sprintf_s(ownerPat, sizeof(ownerPat), "\"owner\":\"%s\"", g_myId);
        int mine = strstr(m, ownerPat) != NULL;
        if (s) {
            if (granted && !mine) s->lockedByPeer = 1;
            if (!granted && !mine) { s->lockedByMe = 0; s->lockedByPeer = 1; logmsg("lock denied id=0x%08x", id); }
        }
    } else if (strstr(m, "\"t\":\"lock_released\"") && jget_paramkey(m, &id)) {
        Slot *s = slot_by_id(id);
        if (s) s->lockedByPeer = 0;
    } else if (!strncmp(m, "{\"t\":\"log\",", 11)) {
        slog_from_peer(m);
    } else if (strstr(m, "\"t\":\"presence\"")) {
        slog_presence(g_peersJson, m);
        bar_celebrate(g_peersJson, m);
        strncpy_s(g_peersJson, sizeof(g_peersJson), m, _TRUNCATE);
        InterlockedExchange(&g_focusResend, 1);           // a newcomer: tell them where we are
        logmsg("server: %.300s", m);
        net_show_connected(m);
        if (g_hosting && g_isLeader) spare_send();
    } else if (strstr(m, "\"t\":\"error\"")) {
        logmsg("server: %.300s", m);
        net_server_error(m);
    } else if (strstr(m, "\"t\":\"leader_left\"")) {
        logmsg("server: %.300s", m);
        slog("the host left");
        strcpy_s(g_netErr, sizeof(g_netErr), "The host left: session ended");
        if (!g_spare[0]) net_alert("The host left: the session ended.");
    }
}

// ---------------- samples ----------------
// Sample files travel with the data that uses them. FLP event 196 (a channel's sample path,
// UTF-16) appears in .flp files and in saved channel states alike, so the same code covers
// project loads (project.load) and live channel changes (plug.state / chan.add).
// Sender (outbox thread): the op lists the samples its data references,
//   "samples":[{"p":<base64 UTF-16 path as written in the data>,"h":<sha256 hex>,"s":<bytes>}],
// after uploading the files the server doesn't have yet to its blob store (HTTP next to the
// WebSocket: /blobs/missing, /blob/<sha256>; see server/src/blobs.ts). More than
// SAMPLE_ASK_BYTES to upload at once -> Yes/No dialog first; "No" leaves those samples out
// (and they are not asked about again this session). Every op queued behind waits, so the
// order of ops is kept.
// Receiver (inbox thread): before an op that lists samples is handled, each sample is found
// locally (same path with the same content, or any file known to have that content) or
// downloaded into Documents\flim\samples\<hash>\; the paths in the op's data are then rewritten
// to the local files. Later ops wait behind it, again to keep the order.
// Samples inside plugin states (event 213, the plugin's own data) travel the same way: paths
// are found in Image-Line's tag/length/value layout (FPC and other newer IL plugins; rewritten
// with every enclosing length fixed), and as plain absolute UTF-16 / ANSI paths anywhere else in
// the data (any other plugin). Those get a local alias of exactly the same length (a hard link
// to the downloaded file), so length fields inside a format we don't know stay valid.
// Compressed / encrypted states (Kontakt...) show no paths and are left as they are.
#define EV_SAMPLE_PATH   196
#define EV_PLUGIN_DATA   213
#define SAMPLE_ASK_BYTES (50ull * 1024 * 1024)
#define SAMPLE_MAX_BYTES (2000ull * 1024 * 1024)
#define SAMPLE_PATH_MAX  1024
#define BLOB_CHUNK       (256 * 1024)

typedef struct { wchar_t *path; uint64_t size; FILETIME mt; char hex[65]; } HashEnt;
typedef struct { wchar_t *from, *to; } PathMap;
typedef struct OutItem { char *msg; unsigned char *blob; size_t blobn; struct OutItem *next; } OutItem;
typedef struct InItem { char *msg; struct InItem *next; } InItem;

static HashEnt *g_hashes;  static int g_nhash, g_caphash;    // content hash per local file (path+size+mtime)
static PathMap *g_pmap;    static int g_npmap, g_cappmap;    // receiver: path in peer data -> local file
static char (*g_declined)[65]; static int g_ndeclined, g_capdeclined;   // "No" in the upload dialog
static CRITICAL_SECTION g_sampleLock, g_outLock, g_inLock;                        // all of the above + the blob server address
static NetUrl  g_blobUrl;
static char    g_blobKey[65];                                // the session's sample store key (welcome)
static volatile LONG g_blobOn = 0;
static int     g_noLocal = 0;                                // FLIM_SAMPLE_NOLOCAL=1 (tests): ignore local copies
static OutItem *g_outHead, *g_outTail;
static int     g_outBusy;
static InItem  *g_inHead, *g_inTail;
static int     g_inBusy;
static HANDLE  g_outEvt, g_inEvt;
static volatile uint64_t g_xferDone, g_xferTotal;
static const char *g_xferWhat = "";
static DWORD   g_xferShown;

typedef struct { BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE h; } Sha;
static int sha_begin(Sha *s) {
    memset(s, 0, sizeof(*s));
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&s->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return 0;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(s->alg, &s->h, NULL, 0, NULL, 0, 0))) { BCryptCloseAlgorithmProvider(s->alg, 0); return 0; }
    return 1;
}
static void sha_add(Sha *s, const void *p, size_t n) { BCryptHashData(s->h, (PUCHAR)p, (ULONG)n, 0); }
static void sha_end(Sha *s, char hex[65]) {
    UCHAR d[32];
    int i;
    BCryptFinishHash(s->h, d, 32, 0);
    BCryptDestroyHash(s->h);
    BCryptCloseAlgorithmProvider(s->alg, 0);
    for (i = 0; i < 32; i++) sprintf_s(hex + i * 2, 3, "%02x", d[i]);
}
static void sha_hex(const void *p, size_t n, char hex[65]) {
    Sha s;
    hex[0] = 0;
    if (!sha_begin(&s)) return;
    sha_add(&s, p, n);
    sha_end(&s, hex);
}
static int is_hex64(const char *h) {
    int i;
    for (i = 0; i < 64; i++) if (!((h[i] >= '0' && h[i] <= '9') || (h[i] >= 'a' && h[i] <= 'f'))) return 0;
    return 1;
}

// Transfer progress in the toolbar status.
static void xfer_show(int force) {
    DWORD now = GetTickCount();
    if (!force && now - g_xferShown < 1000) return;
    g_xferShown = now;
    net_status(NET_ON, "%s samples: %.1f / %.1f MB", g_xferWhat, g_xferDone / 1048576.0, g_xferTotal / 1048576.0);
}
static void xfer_end(void) { if (g_peersJson[0]) net_show_connected(g_peersJson); }

static int file_info(const wchar_t *p, uint64_t *size, FILETIME *mt) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    *size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    if (mt) *mt = a.ftLastWriteTime;
    return 1;
}
static int is_abs_path(const wchar_t *p) {
    return (iswalpha(p[0]) && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) || (p[0] == L'\\' && p[1] == L'\\');
}

static int hash_file(const wchar_t *p, char hex[65]) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    unsigned char *buf;
    DWORD got;
    Sha s;
    int ok = 1;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!sha_begin(&s)) { CloseHandle(f); return 0; }
    buf = (unsigned char *)malloc(BLOB_CHUNK * 4);
    for (;;) {
        if (!ReadFile(f, buf, BLOB_CHUNK * 4, &got, NULL)) { ok = 0; break; }
        if (!got) break;
        sha_add(&s, buf, got);
    }
    sha_end(&s, hex);
    free(buf);
    CloseHandle(f);
    return ok;
}

static void hash_put(const wchar_t *p, uint64_t size, FILETIME mt, const char *hex) {
    int i;
    EnterCriticalSection(&g_sampleLock);
    for (i = 0; i < g_nhash && _wcsicmp(g_hashes[i].path, p) != 0; i++) {}
    if (i == g_nhash) {
        if (g_nhash == g_caphash) { g_caphash = g_caphash ? g_caphash * 2 : 256; g_hashes = (HashEnt *)realloc(g_hashes, sizeof(HashEnt) * g_caphash); }
        g_hashes[g_nhash].path = _wcsdup(p);
        g_nhash++;
    }
    g_hashes[i].size = size; g_hashes[i].mt = mt;
    strcpy_s(g_hashes[i].hex, sizeof(g_hashes[i].hex), hex);
    LeaveCriticalSection(&g_sampleLock);
}

// Content hash of a local file (cached while path, size and mtime stay the same).
static int sample_hash(const wchar_t *p, char hex[65], uint64_t *size) {
    FILETIME mt;
    uint64_t sz;
    int i, hit = 0;
    if (!file_info(p, &sz, &mt) || sz > SAMPLE_MAX_BYTES) return 0;
    EnterCriticalSection(&g_sampleLock);
    for (i = 0; i < g_nhash; i++)
        if (_wcsicmp(g_hashes[i].path, p) == 0 && g_hashes[i].size == sz && CompareFileTime(&g_hashes[i].mt, &mt) == 0) {
            strcpy_s(hex, 65, g_hashes[i].hex); hit = 1; break;
        }
    LeaveCriticalSection(&g_sampleLock);
    if (!hit) {
        if (!hash_file(p, hex)) return 0;
        hash_put(p, sz, mt, hex);
    }
    *size = sz;
    return 1;
}

// Any local file known to have this content (and unchanged since it was hashed).
static int find_by_hash(const char *hex, wchar_t *out, int cap) {
    int i, found = 0;
    EnterCriticalSection(&g_sampleLock);
    for (i = 0; i < g_nhash && !found; i++) {
        uint64_t sz;
        FILETIME mt;
        if (strcmp(g_hashes[i].hex, hex) != 0) continue;
        if (!file_info(g_hashes[i].path, &sz, &mt) || sz != g_hashes[i].size || CompareFileTime(&g_hashes[i].mt, &mt) != 0) continue;
        wcsncpy_s(out, cap, g_hashes[i].path, _TRUNCATE);
        found = 1;
    }
    LeaveCriticalSection(&g_sampleLock);
    return found;
}

static void map_set(const wchar_t *from, const wchar_t *to) {
    int i;
    EnterCriticalSection(&g_sampleLock);
    for (i = 0; i < g_npmap && wcscmp(g_pmap[i].from, from) != 0; i++) {}
    if (!to) {
        if (i < g_npmap) { free(g_pmap[i].from); free(g_pmap[i].to); g_pmap[i] = g_pmap[--g_npmap]; }
    } else {
        if (i == g_npmap) {
            if (g_npmap == g_cappmap) { g_cappmap = g_cappmap ? g_cappmap * 2 : 64; g_pmap = (PathMap *)realloc(g_pmap, sizeof(PathMap) * g_cappmap); }
            g_pmap[g_npmap].from = _wcsdup(from);
            g_pmap[g_npmap].to = NULL;
            g_npmap++;
        }
        free(g_pmap[i].to);
        g_pmap[i].to = _wcsdup(to);
    }
    LeaveCriticalSection(&g_sampleLock);
}

static int declined(const char *hex) {
    int i, r = 0;
    EnterCriticalSection(&g_sampleLock);
    for (i = 0; i < g_ndeclined && !r; i++) r = strcmp(g_declined[i], hex) == 0;
    LeaveCriticalSection(&g_sampleLock);
    return r;
}
static void decline(const char *hex) {
    EnterCriticalSection(&g_sampleLock);
    if (g_ndeclined == g_capdeclined) { g_capdeclined = g_capdeclined ? g_capdeclined * 2 : 64; g_declined = (char (*)[65])realloc(g_declined, 65 * (size_t)g_capdeclined); }
    strcpy_s(g_declined[g_ndeclined++], 65, hex);
    LeaveCriticalSection(&g_sampleLock);
}

// %FLStudioUserData% = <"Shared data" from FL's registry paths>\FL Studio
static void fl_user_data(wchar_t *out, int cap) {
    DWORD n = (DWORD)cap * 2;
    size_t l;
    out[0] = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Image-Line\\Shared\\Paths", L"Shared data", RRF_RT_REG_SZ, NULL, out, &n) != ERROR_SUCCESS || !out[0]) {
        DWORD k = GetEnvironmentVariableW(L"USERPROFILE", out, cap);
        if (!k || k >= (DWORD)cap) out[0] = 0;
        wcscat_s(out, cap, L"\\Documents\\Image-Line\\");
    }
    l = wcslen(out);
    if (l && out[l - 1] != L'\\') wcscat_s(out, cap, L"\\");
    wcscat_s(out, cap, L"FL Studio");
}
// A sample path as FL writes it -> a local file path. 0 = not a transferable file
// (factory data and other FL placeholders: every install has those).
static int expand_path(const wchar_t *p, wchar_t *out, int cap) {
    static const wchar_t UD[] = L"%FLStudioUserData%";
    size_t ul = wcslen(UD);
    if (p[0] != L'%') { if (wcslen(p) >= (size_t)cap) return 0; wcscpy_s(out, cap, p); return is_abs_path(out); }
    if (_wcsnicmp(p, UD, ul) != 0) return 0;
    fl_user_data(out, cap);
    if (wcslen(out) + wcslen(p + ul) >= (size_t)cap) return 0;
    wcscat_s(out, cap, p + ul);
    return 1;
}

// ---- FLP / .fst images ----
typedef int (*flpev_t)(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end);
// Walk the events of an FLP image ("FLhd" header chunk, then one "FLdt" chunk). cb gets each
// event: id, payload, and the event's byte range [at, end). Returns 0 if d is no FLP image.
static int flp_walk(const unsigned char *d, size_t n, flpev_t cb, void *ctx) {
    size_t o, hl;
    if (!d || n < 22 || memcmp(d, "FLhd", 4) != 0) return 0;
    hl = *(const uint32_t *)(d + 4);
    o = 8 + hl;
    if (o + 8 > n || memcmp(d + o, "FLdt", 4) != 0) return 0;
    o += 8;
    while (o < n) {
        size_t at = o, len = 0;
        int id = d[o++];
        if (id == 54 && o + 4 <= n && !memcmp(d + o, "F\0L\0", 4)) {     // FL 2025's version string, UTF-16Z
            while (o + len + 1 < n && (d[o + len] | d[o + len + 1])) len += 2;
            len += 2;
        }
        else if (id < 64) len = 1;
        else if (id < 128) len = 2;
        else if (id < 192) len = 4;
        else {
            int s = 0;
            for (;;) {
                unsigned char b;
                if (o >= n || s > 28) return 0;
                b = d[o++];
                len |= (size_t)(b & 0x7f) << s;
                s += 7;
                if (!(b & 0x80)) break;
            }
        }
        if (o + len > n) return 0;
        if (cb && !cb(ctx, id, d + o, len, at, o + len)) break;
        o += len;
    }
    return 1;
}

static void ev_wstr(const unsigned char *p, size_t n, wchar_t *out, int cap) {
    size_t k = n / 2;
    if (k >= (size_t)cap) k = (size_t)cap - 1;
    memcpy(out, p, k * 2);
    out[k] = 0;
}

typedef struct { wchar_t **paths; int n, cap; } PathList;
static void pathlist_add(PathList *L, const wchar_t *w) {
    int i;
    if (!w[0]) return;
    for (i = 0; i < L->n; i++) if (wcscmp(L->paths[i], w) == 0) return;
    if (L->n == L->cap) { L->cap = L->cap ? L->cap * 2 : 16; L->paths = (wchar_t **)realloc(L->paths, sizeof(wchar_t *) * L->cap); }
    L->paths[L->n++] = _wcsdup(w);
}

// ---- paths inside plugin data ----
static int audio_ext(const wchar_t *w, size_t n) {
    static const wchar_t *const EXT[] = { L".wav", L".mp3", L".ogg", L".flac", L".aif", L".aiff", L".wv", L".rx2", L".rex", L".sf2" };
    size_t i, k;
    for (i = 0; i < sizeof(EXT) / sizeof(EXT[0]); i++) {
        k = wcslen(EXT[i]);
        if (n > k && _wcsnicmp(w + n - k, EXT[i], k) == 0) return 1;
    }
    return 0;
}
// [tag u32][length u64][payload] records exactly covering v[a, b)?
static int tlv_valid(const unsigned char *v, size_t a, size_t b) {
    if (a >= b) return 0;
    while (a < b) {
        uint64_t ln;
        if (b - a < 12) return 0;
        ln = *(const uint64_t *)(v + a + 4);
        if (ln > b - a - 12) return 0;
        a += 12 + (size_t)ln;
    }
    return 1;
}
// Image-Line plugin data: a 4-byte header (FPC) or none, then TLV records. -1 = not that layout.
static int tlv_start(const unsigned char *v, size_t n) {
    if (tlv_valid(v, 4, n)) return 4;
    if (tlv_valid(v, 0, n)) return 0;
    return -1;
}
// A TLV payload that is a sample path (UTF-16, optional trailing NUL) -> out. 0 = not one.
static int tlv_path(const unsigned char *p, size_t n, wchar_t *out, int cap) {
    size_t k = n / 2, i;
    if (n < 8 || (n & 1) || k >= (size_t)cap) return 0;
    memcpy(out, p, k * 2);
    out[k] = 0;
    if (k && !out[k - 1]) k--;
    for (i = 0; i < k; i++) if (out[i] < 32) return 0;
    out[k] = 0;
    return (is_abs_path(out) || out[0] == L'%') && audio_ext(out, k);
}
static void tlv_collect(const unsigned char *v, size_t a, size_t b, int depth, PathList *L) {
    wchar_t w[SAMPLE_PATH_MAX];
    while (a < b) {
        size_t s = a + 12, e = s + (size_t)*(const uint64_t *)(v + a + 4);
        if (tlv_path(v + s, e - s, w, SAMPLE_PATH_MAX)) pathlist_add(L, w);
        else if (depth < 8 && tlv_valid(v, s, e)) tlv_collect(v, s, e, depth + 1, L);
        a = e;
    }
}
// Plain absolute paths anywhere in the data: "X:\..." / "\\..." as UTF-16LE or ANSI,
// ending in an audio extension. *wide tells which encoding was found (for the rewrite).
static size_t raw_path_at(const unsigned char *v, size_t i, size_t n, int wide, wchar_t *out, int cap) {
    size_t k = 0, step = wide ? 2 : 1;
    while (i + k * step + step <= n && k + 1 < (size_t)cap) {
        unsigned c = wide ? *(const uint16_t *)(v + i + k * step) : v[i + k * step];
        if (c < 32 || c == '"' || c == '*' || c == '?' || c == '<' || c == '>' || c == '|') break;
        out[k++] = (wchar_t)c;
    }
    out[k] = 0;
    if (!wide && k) {                                       // ANSI: decode with the system code page
        char a[SAMPLE_PATH_MAX];
        size_t j;
        for (j = 0; j < k; j++) a[j] = (char)v[i + j];
        a[k] = 0;
        if (!MultiByteToWideChar(CP_ACP, 0, a, -1, out, cap)) return 0;
    }
    while (k > 4 && !audio_ext(out, wcslen(out))) {         // the string may run on into other data
        out[--k] = 0;
        if (!wide) { out[0] = 0; return 0; }
    }
    return is_abs_path(out) && audio_ext(out, wcslen(out)) ? k : 0;
}
static int raw_starts(const unsigned char *v, size_t i, size_t n, int wide) {
    size_t st = wide ? 2 : 1;
    unsigned c0, c1, c2;
    if (i + 3 * st > n) return 0;
    c0 = wide ? *(const uint16_t *)(v + i) : v[i];
    c1 = wide ? *(const uint16_t *)(v + i + st) : v[i + st];
    c2 = wide ? *(const uint16_t *)(v + i + 2 * st) : v[i + 2 * st];
    if (wide && (v[i + 1] || v[i + 3])) return 0;
    return ((c0 | 0x20) >= 'a' && (c0 | 0x20) <= 'z' && c1 == ':' && c2 == '\\') || (c0 == '\\' && c1 == '\\');
}
static void raw_collect(const unsigned char *v, size_t n, PathList *L) {
    wchar_t w[SAMPLE_PATH_MAX];
    size_t i, k;
    int wide;
    for (wide = 1; wide >= 0; wide--)
        for (i = 0; i + 8 < n; i++)
            if (raw_starts(v, i, n, wide) && (k = raw_path_at(v, i, n, wide, w, SAMPLE_PATH_MAX)) != 0) {
                pathlist_add(L, w);
                i += k * (wide ? 2 : 1) - 1;
            }
}

static int collect_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    PathList *L = (PathList *)ctx;
    wchar_t w[SAMPLE_PATH_MAX];
    (void)at; (void)end;
    if (id == EV_PLUGIN_DATA && n >= 12) {
        int st = tlv_start(p, n);
        if (st >= 0) tlv_collect(p, (size_t)st, n, 0, L);
        raw_collect(p, n, L);
        return 1;
    }
    if (id != EV_SAMPLE_PATH || n < 4) return 1;
    ev_wstr(p, n, w, SAMPLE_PATH_MAX);
    pathlist_add(L, w);
    return 1;
}
static void pathlist_free(PathList *L) {
    int i;
    for (i = 0; i < L->n; i++) free(L->paths[i]);
    free(L->paths);
    memset(L, 0, sizeof(*L));
}

typedef struct { unsigned char *o; size_t n, cap; int changed; const unsigned char *d; } RewriteCtx;
static void rw_put(RewriteCtx *c, const void *p, size_t n) {
    if (c->n + n > c->cap) { c->cap = (c->n + n) * 2 + 1024; c->o = (unsigned char *)realloc(c->o, c->cap); }
    memcpy(c->o + c->n, p, n);
    c->n += n;
}
static void rw_event(RewriteCtx *c, int id, const unsigned char *p, size_t len) {
    unsigned char b = (unsigned char)id;
    size_t v = len;
    rw_put(c, &b, 1);
    do { b = (unsigned char)(v & 0x7f); v >>= 7; if (v) b |= 0x80; rw_put(c, &b, 1); } while (v);
    rw_put(c, p, len);
}
static const wchar_t *map_find(const wchar_t *from) {   // caller holds g_sampleLock
    int i;
    for (i = 0; i < g_npmap; i++) if (wcscmp(g_pmap[i].from, from) == 0) return g_pmap[i].to;
    return NULL;
}
// TLV records of v[a, b) into c, mapped path leaves replaced (lengths follow). Caller holds g_sampleLock.
static void tlv_rewrite(const unsigned char *v, size_t a, size_t b, int depth, RewriteCtx *c) {
    wchar_t w[SAMPLE_PATH_MAX];
    while (a < b) {
        size_t s = a + 12, e = s + (size_t)*(const uint64_t *)(v + a + 4);
        const wchar_t *to = tlv_path(v + s, e - s, w, SAMPLE_PATH_MAX) ? map_find(w) : NULL;
        RewriteCtx sub;
        uint64_t ln;
        memset(&sub, 0, sizeof(sub));
        if (to) {
            int nul = e - s >= 2 && !v[e - 1] && !v[e - 2];
            rw_put(&sub, to, wcslen(to) * 2);
            if (nul) rw_put(&sub, L"", 2);
            c->changed = 1;
        } else if (depth < 8 && tlv_valid(v, s, e)) {
            sub.d = v;
            tlv_rewrite(v, s, e, depth + 1, &sub);
            if (sub.changed) c->changed = 1;
        } else rw_put(&sub, v + s, e - s);
        ln = sub.n;
        rw_put(c, v + a, 4);
        rw_put(c, &ln, 8);
        if (sub.n) rw_put(c, sub.o, sub.n);
        free(sub.o);
        a = e;
    }
}
static void samples_dir(wchar_t *out, int cap);
// A local name for `to` that is exactly `len` characters long (plain paths in plugin data
// keep their length): <samples>\<folder>\<name>, a hard link (or copy) of the file.
static int alias_path(const wchar_t *to, size_t len, wchar_t *out, int cap) {
    wchar_t dir[MAX_PATH], name[MAX_PATH], folder[MAX_PATH], h[17];
    const wchar_t *b = to + wcslen(to), *ext;
    size_t fixed, k, i;
    uint64_t fh = 1469598103934665603ull;
    while (b > to && b[-1] != L'\\') b--;
    ext = wcsrchr(b, L'.');
    samples_dir(dir, MAX_PATH);
    wcscpy_s(name, MAX_PATH, b);
    fixed = wcslen(dir) + 2;                                // two backslashes
    if (fixed + wcslen(name) + 1 > len) {                   // too long: a short name keeps the extension
        swprintf_s(name, MAX_PATH, L"s%s", ext ? ext : L"");
        if (fixed + wcslen(name) + 1 > len) return 0;
    }
    k = len - fixed - wcslen(name);
    if (k >= MAX_PATH || len >= (size_t)cap) return 0;
    for (i = 0; to[i]; i++) { fh ^= to[i]; fh *= 1099511628211ull; }
    swprintf_s(h, 17, L"%016llx", (unsigned long long)fh);
    for (i = 0; i < k; i++) folder[i] = i < 16 ? h[i] : L'_';
    folder[k] = 0;
    swprintf_s(out, cap, L"%s\\%s\\%s", dir, folder, name);
    if (wcslen(out) != len) return 0;
    if (file_exists_w(out)) {                               // made earlier: must be this file (short names can collide)
        uint64_t sa, sb;
        if (!file_info(out, &sa, NULL) || !file_info(to, &sb, NULL) || sa != sb) return 0;
    } else {
        wchar_t d2[MAX_PATH * 2];
        swprintf_s(d2, MAX_PATH * 2, L"%s\\%s", dir, folder);
        SHCreateDirectoryExW(NULL, d2, NULL);
        if (!CreateHardLinkW(out, to, NULL) && !CopyFileW(to, out, TRUE)) return 0;
    }
    return 1;
}
// Same-length replacement of plain paths in plugin data (in place). Caller holds g_sampleLock.
static int raw_rewrite(unsigned char *v, size_t n) {
    wchar_t w[SAMPLE_PATH_MAX], al[SAMPLE_PATH_MAX];
    size_t i, k, j;
    int wide, changed = 0;
    for (wide = 1; wide >= 0; wide--)
        for (i = 0; i + 8 < n; i++) {
            const wchar_t *to;
            if (!raw_starts(v, i, n, wide) || (k = raw_path_at(v, i, n, wide, w, SAMPLE_PATH_MAX)) == 0) continue;
            to = map_find(w);
            if (to && wcslen(w) == k && alias_path(to, k, al, SAMPLE_PATH_MAX)) {
                int ascii = 1;
                for (j = 0; j < k; j++) ascii &= al[j] < 128;
                if (wide) memcpy(v + i, al, k * 2);
                else if (ascii) for (j = 0; j < k; j++) v[i + j] = (unsigned char)al[j];
                else { logmsg("SAMPLES %S: no same-length local name, it will be missing", w); i += k - 1; continue; }
                changed = 1;
                logmsg("SAMPLES plugin data: %S -> %S", w, al);
            } else if (to) logmsg("SAMPLES %S: no same-length local name, it will be missing", w);
            i += k * (wide ? 2 : 1) - 1;
        }
    return changed;
}

// Caller holds g_sampleLock.
static int rewrite_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    RewriteCtx *c = (RewriteCtx *)ctx;
    wchar_t w[SAMPLE_PATH_MAX];
    int i;
    if (id == EV_PLUGIN_DATA && n >= 12) {
        RewriteCtx t;
        int st = tlv_start(p, n), ch = 0;
        memset(&t, 0, sizeof(t));
        if (st >= 0) {
            t.d = p;
            rw_put(&t, p, (size_t)st);
            tlv_rewrite(p, (size_t)st, n, 0, &t);
            ch = t.changed;
        } else rw_put(&t, p, n);
        if (raw_rewrite(t.o, t.n)) ch = 1;
        if (ch) { rw_event(c, id, t.o, t.n); c->changed = 1; }
        else rw_put(c, c->d + at, end - at);
        free(t.o);
        return 1;
    }
    if (id == EV_SAMPLE_PATH && n >= 4) {
        ev_wstr(p, n, w, SAMPLE_PATH_MAX);
        for (i = 0; i < g_npmap; i++) {
            if (wcscmp(g_pmap[i].from, w) != 0) continue;
            rw_event(c, id, (const unsigned char *)g_pmap[i].to, (wcslen(g_pmap[i].to) + 1) * 2);   // UTF-16LE + NUL
            c->changed = 1;
            return 1;
        }
    }
    rw_put(c, c->d + at, end - at);
    return 1;
}

// Receiver: point the sample paths in an inbound .flp / .fst image at the local files.
static void samples_rewrite(unsigned char **d, size_t *n) {
    RewriteCtx c;
    size_t start;
    int ok;
    if (!g_npmap || !*d || *n < 22 || memcmp(*d, "FLhd", 4) != 0) return;
    start = 8 + *(const uint32_t *)(*d + 4) + 8;
    if (start > *n) return;
    memset(&c, 0, sizeof(c));
    c.d = *d;
    rw_put(&c, *d, start);
    EnterCriticalSection(&g_sampleLock);
    ok = flp_walk(*d, *n, rewrite_cb, &c);
    LeaveCriticalSection(&g_sampleLock);
    if (!ok || !c.changed) { free(c.o); return; }
    *(uint32_t *)(c.o + start - 4) = (uint32_t)(c.n - start);        // FLdt chunk length
    logmsg("SAMPLES paths rewritten to local files (%zu -> %zu bytes)", *n, c.n);
    free(*d);
    *d = c.o;
    *n = c.n;
}

// ---- diagnostics: which events differ between two states of one unit ----
#define DIFF_MAXEV 512
typedef struct { int n; int id[DIFF_MAXEV]; const unsigned char *p[DIFF_MAXEV]; size_t len[DIFF_MAXEV]; } EvList;

static int evlist_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    EvList *L = (EvList *)ctx;
    (void)at; (void)end;
    if (L->n >= DIFF_MAXEV) return 0;
    L->id[L->n] = id; L->p[L->n] = p; L->len[L->n] = n; L->n++;
    return 1;
}

// Main thread only (static lists).
static void state_diff_log(const char *what, const unsigned char *a, size_t an, const unsigned char *b, size_t bn) {
    static EvList A, B;
    char line[700];
    int o, i, shown = 0;
    A.n = B.n = 0;
    if (!flp_walk(a, an, evlist_cb, &A) || !flp_walk(b, bn, evlist_cb, &B)) { logmsg("DIFF %s: not FLP images", what); return; }
    o = sprintf_s(line, sizeof(line), "DIFF %s (%zu -> %zu bytes, %d -> %d events):", what, an, bn, A.n, B.n);
    for (i = 0; i < A.n && i < B.n && shown < 8 && o < (int)sizeof(line) - 80; i++) {
        size_t k, m = A.len[i] < B.len[i] ? A.len[i] : B.len[i];
        if (A.id[i] != B.id[i]) { o += sprintf_s(line + o, sizeof(line) - o, " #%d ev%d->ev%d (out of step)", i, A.id[i], B.id[i]); break; }
        if (A.len[i] == B.len[i] && memcmp(A.p[i], B.p[i], m) == 0) continue;
        for (k = 0; k < m && A.p[i][k] == B.p[i][k]; k++) {}
        o += sprintf_s(line + o, sizeof(line) - o, " #%d ev%d len %zu->%zu @%zu %02x->%02x", i, A.id[i], A.len[i], B.len[i], k,
                       k < A.len[i] ? A.p[i][k] : 0, k < B.len[i] ? B.p[i][k] : 0);
        shown++;
    }
    if (!shown && A.n == B.n) o += sprintf_s(line + o, sizeof(line) - o, " events identical (header only)");
    logmsg("%s", line);
}

// ---- same FL build for everyone ----
// An older FL asks "continue loading anyway?" in the middle of loading a project or preset saved
// by a newer FL (25.1: its own Yes / No / Get latest version box), and "Yes" there, inside a load
// flim makes, crashes FL (25.1.6.4997: a double free right after it; FL's own File > Open
// survives). Marking the data with the older version doesn't help: FL then calls the newer data
// invalid. Projects go leader -> member, but plugin / channel states go both ways. The leader's
// project carries the leader's build (FLP event 199): an older or equal one loads; states from a newer
// friend of the same year are relabelled (restamp_preset). A newer project is refused, except a newer
// patch of the same release, relabelled and tried anyway (project_fit): the owner chose that over refusing.
#define EV_FL_VERSION 199

// a.b.c.d compared numerically: <0, 0, >0
static int ver_cmp(const char *x, const char *y) {
    int i;
    for (i = 0; i < 4; i++) {
        long a = strtol(x, (char **)&x, 10), b = strtol(y, (char **)&y, 10);
        if (a != b) return a < b ? -1 : 1;
        if (*x == '.') x++;
        if (*y == '.') y++;
    }
    return 0;
}

static int version_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    char *out = (char *)ctx;
    (void)at; (void)end;
    if (id != EV_FL_VERSION) return 1;
    if (n && !p[n - 1]) n--;
    if (n > 31) n = 31;
    memcpy(out, p, n);
    out[n] = 0;
    return 0;                                   // found: stop
}

static int same_release(const char *x, const char *y) {
    int a, b, c, d;
    return sscanf_s(x, "%d.%d", &a, &b) == 2 && sscanf_s(y, "%d.%d", &c, &d) == 2 && a == c && b == d;
}

// Can this FL load a project saved by "theirs"? FL 2024's or 2025's, not newer than us (FL opens older
// projects). Never a newer one: FL can crash loading it. So a mixed session needs the host on the older build.
static int build_can_load(const char *theirs, const char *mine) {
    return (!strncmp(theirs, "24.", 3) || !strncmp(theirs, "25.", 3)) && ver_cmp(theirs, mine) <= 0;
}

// A preset from a friend on a later build of our year (25.x) carries their build, and FL then asks
// "created using a more recent version" at every load. Put our stamp on it, in place.
// shortcut: assumes 25.x releases share the preset format; 2025 and 2024 don't (preset_for_2024).
typedef struct { const char *mine; int newer; } Stamp;
static int restamp_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    Stamp *s = (Stamp *)ctx;
    char theirs[32];
    (void)at; (void)end;
    if (id == 199 && n == strlen(s->mine) + 1 && n <= sizeof(theirs)) {      // the version text
        memcpy(theirs, p, n);
        theirs[n - 1] = 0;
        if (!strncmp(theirs, s->mine, 3) && ver_cmp(theirs, s->mine) > 0) {     // same year, newer
            memcpy((unsigned char *)p, s->mine, n);
            s->newer = 1;
        }
    } else if (id == 159 && n == 4 && s->newer) {                            // the build number
        uint32_t build = (uint32_t)atoi(strrchr(s->mine, '.') + 1);
        memcpy((unsigned char *)p, &build, 4);
        return 0;
    }
    return 1;
}
static void restamp_preset(unsigned char *d, size_t n, const char *mine) {
    Stamp s = { mine, 0 };
    flp_walk(d, n, restamp_cb, &s);
}

// The FL version an .flp image was saved with ("" if none). 1 if this FL must not load it.
static int flp_other_build(const unsigned char *d, size_t n, char *theirs, char *mine) {
    theirs[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, g_fl.build, -1, mine, 32, NULL, NULL);
    flp_walk(d, n, version_cb, theirs);
    return theirs[0] && !build_can_load(theirs, mine);
}

// 1 if this FL may load the host's project. One from a newer patch of our release gets our stamp first,
// so FL doesn't ask "continue?" mid-load (that crashes).
// shortcut: assumes the patch kept the file format; if FL calls such a project invalid, refuse it again.
static int project_fit(unsigned char *d, size_t n, char *theirs, char *mine) {
    char now[32];
    if (!flp_other_build(d, n, theirs, mine)) return 1;
    if (same_release(mine, theirs) && build_can_load(mine, theirs)) restamp_preset(d, n, mine);
    if (flp_other_build(d, n, now, mine)) return 0;
    logmsg("PROJECT made with newer FL %s, loading it as %s", theirs, mine);
    return 1;
}

// ---- blob store (HTTP) ----
// One request to the server's blob store. Returns the HTTP status (0 = failed).
//   up/upSize: PUT body streamed from this file; body/bodyN: small in-memory body;
//   down: response body written to this file (downHex = its sha256); resp: small text response.
static DWORD blob_http(const wchar_t *verb, const char *what, const wchar_t *up, uint64_t upSize,
                       const char *body, DWORD bodyN, const wchar_t *down, char *downHex, char *resp, int respCap) {
    NetUrl u;
    char key[65];
    wchar_t path[700], wwhat[200], hdr[128];
    HINTERNET ses = NULL, con = NULL, req = NULL;
    DWORD status = 0, sl = sizeof(status), err = 0;
    unsigned char *buf = NULL;
    HANDLE f = INVALID_HANDLE_VALUE;
    size_t pl;
    EnterCriticalSection(&g_sampleLock);
    if (!g_blobOn) { LeaveCriticalSection(&g_sampleLock); return 0; }
    u = g_blobUrl;
    strcpy_s(key, sizeof(key), g_blobKey);
    LeaveCriticalSection(&g_sampleLock);
    wcscpy_s(path, 700, u.path);
    pl = wcslen(path);
    while (pl && path[pl - 1] == L'/') path[--pl] = 0;
    MultiByteToWideChar(CP_UTF8, 0, what, -1, wwhat, 200);
    wcscat_s(path, 700, wwhat);
    swprintf_s(hdr, 128, L"x-flim-key: %S\r\n", key);
    ses = WinHttpOpen(L"flim/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) ses = WinHttpOpen(L"flim/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) goto out;
    WinHttpSetTimeouts(ses, 0, 15000, 120000, 120000);
    con = WinHttpConnect(ses, u.host, u.port, 0);
    if (!con) goto out;
    req = WinHttpOpenRequest(con, verb, path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, u.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req) goto out;
    buf = (unsigned char *)malloc(BLOB_CHUNK);
    if (up) {
        uint64_t left = upSize;
        f = CreateFileW(up, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (f == INVALID_HANDLE_VALUE) goto out;
        if (!WinHttpSendRequest(req, hdr, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, (DWORD)upSize, 0)) goto out;
        while (left) {
            DWORD want = left > BLOB_CHUNK ? BLOB_CHUNK : (DWORD)left, got = 0, wr = 0;
            if (!ReadFile(f, buf, want, &got, NULL) || !got) goto out;
            if (!WinHttpWriteData(req, buf, got, &wr)) goto out;
            left -= got;
            g_xferDone += got;
            xfer_show(0);
        }
        CloseHandle(f);
        f = INVALID_HANDLE_VALUE;
    } else if (!WinHttpSendRequest(req, hdr, (DWORD)-1L, (LPVOID)body, bodyN, bodyN, 0)) goto out;
    if (!WinHttpReceiveResponse(req, NULL)) goto out;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &sl, WINHTTP_NO_HEADER_INDEX);
    if (status == 200 && down) {
        Sha s;
        f = CreateFileW(down, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f == INVALID_HANDLE_VALUE || !sha_begin(&s)) { err = GetLastError(); status = 0; goto out; }
        for (;;) {
            DWORD got = 0, wr = 0;
            if (!WinHttpReadData(req, buf, BLOB_CHUNK, &got)) { err = GetLastError(); status = 0; break; }
            if (!got) break;
            sha_add(&s, buf, got);
            if (!WriteFile(f, buf, got, &wr, NULL) || wr != got) { err = GetLastError(); status = 0; break; }
            g_xferDone += got;
            xfer_show(0);
        }
        sha_end(&s, downHex);
    } else if (resp && respCap > 0) {
        int o = 0;
        for (;;) {
            DWORD got = 0;
            if (o >= respCap - 1 || !WinHttpReadData(req, resp + o, (DWORD)(respCap - 1 - o), &got) || !got) break;
            o += (int)got;
        }
        resp[o] = 0;
    }
out:
    if (!status) logmsg("SAMPLES %S %s failed (%lu)", verb, what, err ? err : GetLastError());
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(buf);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return status;
}

// ---- sender ----
typedef struct { const wchar_t *p; wchar_t *full; char hex[65]; uint64_t size; int upload, skip; } SEnt;

static void group_digits(uint64_t v, wchar_t *out, int cap) {
    wchar_t t[32];
    int n, i, o = 0;
    swprintf_s(t, 32, L"%llu", (unsigned long long)v);
    n = (int)wcslen(t);
    for (i = 0; i < n && o < cap - 2; i++) {
        if (i && (n - i) % 3 == 0) out[o++] = L',';
        out[o++] = t[i];
    }
    out[o] = 0;
}

// Outbox thread: list (and upload) the samples an outgoing project / channel state uses.
// Returns the message with "samples":[...] spliced in, or NULL to send it unchanged.
static char *samples_attach(const char *msg, const unsigned char *blob, size_t n) {
    PathList L;
    SEnt *E = NULL;
    int i, j, ne = 0, nup = 0;
    uint64_t upBytes = 0;
    char *out = NULL;
    memset(&L, 0, sizeof(L));
    flp_walk(blob, n, collect_cb, &L);
    if (!L.n || !g_blobOn) goto done;
    E = (SEnt *)calloc((size_t)L.n, sizeof(SEnt));
    for (i = 0; i < L.n; i++) {
        wchar_t full[SAMPLE_PATH_MAX];
        if (!expand_path(L.paths[i], full, SAMPLE_PATH_MAX)) continue;
        if (!sample_hash(full, E[ne].hex, &E[ne].size)) { logmsg("SAMPLES %S: no such file here (or too big), not sent", full); continue; }
        E[ne].p = L.paths[i];
        E[ne].full = _wcsdup(full);
        ne++;
    }
    if (!ne) goto done;
    {   // which ones does the server lack?
        char *body = (char *)malloc((size_t)ne * 65 + 1), *resp = (char *)malloc((size_t)ne * 65 + 16), *line, *ctx = NULL;
        int o = 0;
        DWORD st;
        for (i = 0; i < ne; i++) o += sprintf_s(body + o, (size_t)ne * 65 + 1 - o, "%s\n", E[i].hex);
        st = blob_http(L"POST", "/blobs/missing", NULL, 0, body, (DWORD)o, NULL, NULL, resp, ne * 65 + 16);
        if (st != 200) { logmsg("SAMPLES the server's sample store doesn't answer (HTTP %lu): sent without samples", st); free(body); free(resp); goto done; }
        for (line = strtok_s(resp, "\r\n", &ctx); line; line = strtok_s(NULL, "\r\n", &ctx))
            for (i = 0; i < ne; i++) if (strcmp(E[i].hex, line) == 0) E[i].upload = 1;
        free(body); free(resp);
    }
    for (i = 0; i < ne; i++) {
        if (!E[i].upload) continue;
        if (declined(E[i].hex)) { E[i].upload = 0; E[i].skip = 1; continue; }
        for (j = 0; j < i && !(E[j].upload && strcmp(E[j].hex, E[i].hex) == 0); j++) {}
        if (j < i) { E[i].upload = 0; continue; }        // same content listed twice: one upload
        upBytes += E[i].size;
        nup++;
    }
    if (upBytes > SAMPLE_ASK_BYTES) {
        wchar_t q[900], grouped[40];
        group_digits(upBytes, grouped, 40);
        swprintf_s(q, 900,
            L"The other people in this session don't have %d of the samples used here.\n\n"
            L"Sending them uploads %.1f MB (%s bytes).\n\n"
            L"Send them now?\n\n"
            L"Yes: upload them (Bimba-Multiplayer sends your other changes after the upload).\n"
            L"No: don't send these samples. They will be missing for the others.",
            nup, upBytes / 1048576.0, grouped);
        logmsg("SAMPLES asking before uploading %llu bytes (%d files)", (unsigned long long)upBytes, nup);
        // Owned by FL's main window: an ownerless box from this background thread can't come to
        // the front and may open behind other windows. Flash FL's taskbar button in case FL isn't in front.
        if (g_mainForm) {
            FLASHWINFO fw = { sizeof(fw), g_mainForm, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0 };
            FlashWindowEx(&fw);
        }
        if (skin_box(g_mainForm, q, L"Bimba-Multiplayer: send samples?", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) != IDYES) {
            for (i = 0; i < ne; i++) {
                if (!E[i].upload) continue;
                decline(E[i].hex);
                for (j = 0; j < ne; j++) if (strcmp(E[j].hex, E[i].hex) == 0) E[j].skip = 1;
                E[i].upload = 0;
            }
            logmsg("SAMPLES upload declined: %d files left out", nup);
            upBytes = 0; nup = 0;
        }
    }
    if (nup) {
        char what[80];
        g_xferWhat = "Uploading"; g_xferDone = 0; g_xferTotal = upBytes;
        xfer_show(1);
        for (i = 0; i < ne; i++) {
            DWORD st;
            if (!E[i].upload) continue;
            sprintf_s(what, sizeof(what), "/blob/%s", E[i].hex);
            st = blob_http(L"PUT", what, E[i].full, E[i].size, NULL, 0, NULL, NULL, NULL, 0);
            if (st == 200 || st == 201) { char part[MAX_PATH]; logmsg("SAMPLES uploaded %S (%llu bytes)", E[i].full, (unsigned long long)E[i].size); slog("sent sample %s", file_part(E[i].full, part, MAX_PATH)); }
            else {
                logmsg("SAMPLES upload of %S failed (HTTP %lu): left out", E[i].full, st);
                for (j = 0; j < ne; j++) if (strcmp(E[j].hex, E[i].hex) == 0) E[j].skip = 1;
            }
        }
        xfer_end();
    }
    {   // splice "samples":[...] in front of the op's fields
        const char *op = strstr(msg, "\"op\":{");
        size_t cap = strlen(msg) + 64, len;
        int k = 0;
        if (!op) goto done;
        for (i = 0; i < ne; i++) cap += wcslen(E[i].p) * 3 + 120;
        out = (char *)malloc(cap);
        len = (size_t)(op + 6 - msg);
        memcpy(out, msg, len);
        len += sprintf_s(out + len, cap - len, "\"samples\":[");
        for (i = 0; i < ne; i++) {
            if (E[i].skip) continue;
            len += sprintf_s(out + len, cap - len, "%s{\"p\":\"", k++ ? "," : "");
            b64enc((const unsigned char *)E[i].p, (int)(wcslen(E[i].p) * 2), out + len);
            len += strlen(out + len);
            len += sprintf_s(out + len, cap - len, "\",\"h\":\"%s\",\"s\":%llu}", E[i].hex, (unsigned long long)E[i].size);
        }
        len += sprintf_s(out + len, cap - len, "],");
        strcpy_s(out + len, cap - len, op + 6);
        logmsg("SAMPLES op lists %d samples (%d uploaded)", k, nup);
    }
done:
    if (E) { for (i = 0; i < ne; i++) free(E[i].full); free(E); }
    pathlist_free(&L);
    return out;
}

static void out_push(char *msg, unsigned char *blob, size_t n) {   // caller holds g_outLock
    OutItem *it = (OutItem *)calloc(1, sizeof(OutItem));
    it->msg = msg; it->blob = blob; it->blobn = n;
    if (g_outTail) g_outTail->next = it; else g_outHead = it;
    g_outTail = it;
}

// Every op goes through here: straight out, unless something is queued in the outbox
// (an op waiting for its samples) -- then behind it, to keep the order.
static void ws_send(const char *msg) {
    EnterCriticalSection(&g_outLock);
    if (g_outBusy || g_outHead) out_push(_strdup(msg), NULL, 0);
    else ws_send_now(msg);
    LeaveCriticalSection(&g_outLock);
}

// An op whose data (an .flp / .fst image) may reference samples. Takes ownership of msg.
static void ws_send_samples(char *msg, const unsigned char *blob, size_t n) {
    unsigned char *copy;
    if (!g_ws) { free(msg); return; }
    copy = (unsigned char *)malloc(n ? n : 1);
    if (n) memcpy(copy, blob, n);
    EnterCriticalSection(&g_outLock);
    out_push(msg, copy, n);
    LeaveCriticalSection(&g_outLock);
    SetEvent(g_outEvt);
}

static DWORD WINAPI outThread(LPVOID p) {
    (void)p;
    for (;;) {
        WaitForSingleObject(g_outEvt, INFINITE);
        for (;;) {
            OutItem *it;
            EnterCriticalSection(&g_outLock);
            it = g_outHead;
            if (!it) { g_outBusy = 0; LeaveCriticalSection(&g_outLock); break; }
            g_outHead = it->next;
            if (!g_outHead) g_outTail = NULL;
            g_outBusy = 1;
            LeaveCriticalSection(&g_outLock);
            if (it->blob) {
                char *m2 = samples_attach(it->msg, it->blob, it->blobn);
                if (m2) { free(it->msg); it->msg = m2; }
            }
            EnterCriticalSection(&g_outLock);        // direct senders wait: nothing overtakes this one
            ws_send_now(it->msg);
            LeaveCriticalSection(&g_outLock);
            free(it->msg); free(it->blob); free(it);
        }
    }
}

// ---- receiver ----
static void samples_dir(wchar_t *out, int cap) {
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", out, cap);
    if (!k || k >= (DWORD)cap) wcscpy_s(out, cap, L"C:");
    wcscat_s(out, cap, L"\\Documents\\bimba\\samples");
}

// Where a downloaded sample is kept: samples\<first 16 hex>\<its file name>.
static void cache_path(const char *hex, const wchar_t *p, wchar_t *out, int cap) {
    wchar_t dir[MAX_PATH], name[MAX_PATH];
    const wchar_t *b = p + wcslen(p);
    int i;
    while (b > p && b[-1] != L'\\' && b[-1] != L'/') b--;
    wcsncpy_s(name, MAX_PATH, *b ? b : L"sample.wav", _TRUNCATE);
    for (i = 0; name[i]; i++) if (wcschr(L"\\/:*?\"<>|", name[i]) || name[i] < 32) name[i] = L'_';
    samples_dir(dir, MAX_PATH);
    swprintf_s(out, cap, L"%s\\%.16S\\%s", dir, hex, name);
}

typedef struct { wchar_t *p; char hex[65]; uint64_t size; wchar_t cache[MAX_PATH * 2]; int need; } REnt;

// Inbox thread: make the samples an inbound op lists available here and record the path
// rewrites for its data.
static void samples_resolve(const char *m) {
    const char *q = strstr(m, "\"samples\":[");
    REnt *R = NULL;
    int nr = 0, cap = 0, i, nneed = 0, nfail = 0;
    uint64_t total = 0;
    if (!q) return;
    q += 11;
    while (*q == '{') {
        const char *e = strchr(q, '}'), *pp = strstr(q, "\"p\":\""), *hh = strstr(q, "\"h\":\""), *ss = strstr(q, "\"s\":");
        if (!e) break;
        if (pp && pp < e && hh && hh < e && ss && ss < e) {
            const char *pe = strchr(pp + 5, '"');
            size_t bn;
            unsigned char *b;
            if (pe && pe < e && is_hex64(hh + 5)) {
                if (nr == cap) { cap = cap ? cap * 2 : 16; R = (REnt *)realloc(R, sizeof(REnt) * cap); }
                memset(&R[nr], 0, sizeof(REnt));
                b = b64dec(pp + 5, (size_t)(pe - pp - 5), &bn);
                R[nr].p = (wchar_t *)calloc(bn / 2 + 1, 2);
                memcpy(R[nr].p, b, bn / 2 * 2);
                free(b);
                memcpy(R[nr].hex, hh + 5, 64);
                R[nr].size = _strtoui64(ss + 4, NULL, 10);
                if (R[nr].p[0]) nr++; else free(R[nr].p);
            }
        }
        q = e + 1;
        if (*q == ',') q++;
    }
    for (i = 0; i < nr; i++) {
        wchar_t full[SAMPLE_PATH_MAX], found[SAMPLE_PATH_MAX];
        char hx[65];
        uint64_t sz;
        // Never open a sender's network path (\\host\share\..., //host/...): that would make this PC
        // connect to whatever host a peer names. Such samples come by content like any other.
        // Fix found by cashflowbeatz (Rooms 0.2.24).
        int remote = (R[i].p[0] == L'\\' || R[i].p[0] == L'/') && (R[i].p[1] == L'\\' || R[i].p[1] == L'/');
        if (!g_noLocal && !remote && expand_path(R[i].p, full, SAMPLE_PATH_MAX) && sample_hash(full, hx, &sz) && strcmp(hx, R[i].hex) == 0) {
            map_set(R[i].p, NULL);                      // the same file is right where the peer has it
            continue;
        }
        if (!g_noLocal && find_by_hash(R[i].hex, found, SAMPLE_PATH_MAX)) { map_set(R[i].p, found); continue; }
        cache_path(R[i].hex, R[i].p, R[i].cache, MAX_PATH * 2);
        if (sample_hash(R[i].cache, hx, &sz) && strcmp(hx, R[i].hex) == 0) { map_set(R[i].p, R[i].cache); continue; }
        R[i].need = 1;
        total += R[i].size;
        nneed++;
    }
    if (nneed) {
        g_xferWhat = "Downloading"; g_xferDone = 0; g_xferTotal = total;
        xfer_show(1);
        for (i = 0; i < nr; i++) {
            wchar_t part[MAX_PATH * 2 + 8], dir[MAX_PATH * 2];
            char what[80], got[65] = "", hx[65];
            uint64_t sz;
            DWORD st;
            wchar_t *slash;
            if (!R[i].need) continue;
            if (sample_hash(R[i].cache, hx, &sz) && strcmp(hx, R[i].hex) == 0) { map_set(R[i].p, R[i].cache); continue; }   // same content twice
            wcscpy_s(dir, MAX_PATH * 2, R[i].cache);
            slash = wcsrchr(dir, L'\\');
            if (slash) { *slash = 0; SHCreateDirectoryExW(NULL, dir, NULL); }
            swprintf_s(part, MAX_PATH * 2 + 8, L"%s.part", R[i].cache);
            sprintf_s(what, sizeof(what), "/blob/%s", R[i].hex);
            st = blob_http(L"GET", what, NULL, 0, NULL, 0, part, got, NULL, 0);
            if (st == 200 && strcmp(got, R[i].hex) == 0 && MoveFileExW(part, R[i].cache, MOVEFILE_REPLACE_EXISTING)) {
                FILETIME mt;
                if (file_info(R[i].cache, &sz, &mt)) hash_put(R[i].cache, sz, mt, R[i].hex);
                map_set(R[i].p, R[i].cache);
                { char part[MAX_PATH]; logmsg("SAMPLES downloaded %S (%llu bytes)", R[i].cache, (unsigned long long)R[i].size); slog("got sample %s", file_part(R[i].cache, part, MAX_PATH)); }
            } else {
                DeleteFileW(part);
                nfail++;
                logmsg("SAMPLES could not get %S (HTTP %lu%s): it will be missing", R[i].p, st, st == 200 ? ", content mismatch" : "");
            }
        }
        xfer_end();
    }
    logmsg("SAMPLES op lists %d samples: %d downloaded, %d missing", nr, nneed - nfail, nfail);
    for (i = 0; i < nr; i++) free(R[i].p);
    free(R);
}

// Every inbound message comes through here (receive thread).
static void inbox_msg(const char *m) {
    int queue;
    EnterCriticalSection(&g_inLock);
    queue = g_inBusy || g_inHead || strstr(m, "\"samples\":[") != NULL;
    if (queue) {
        InItem *it = (InItem *)calloc(1, sizeof(InItem));
        it->msg = _strdup(m);
        if (g_inTail) g_inTail->next = it; else g_inHead = it;
        g_inTail = it;
    }
    LeaveCriticalSection(&g_inLock);
    if (queue) SetEvent(g_inEvt);
    else handle_msg(m);
}

static DWORD WINAPI inThread(LPVOID p) {
    (void)p;
    for (;;) {
        WaitForSingleObject(g_inEvt, INFINITE);
        for (;;) {
            InItem *it;
            EnterCriticalSection(&g_inLock);
            it = g_inHead;
            if (!it) { g_inBusy = 0; LeaveCriticalSection(&g_inLock); break; }
            g_inHead = it->next;
            if (!g_inHead) g_inTail = NULL;
            g_inBusy = 1;
            LeaveCriticalSection(&g_inLock);
            if (strstr(it->msg, "\"samples\":[")) samples_resolve(it->msg);
            handle_msg(it->msg);
            free(it->msg); free(it);
        }
    }
}

// Connected: where the blob store is (same server). Usable once the welcome brings the key.
static void samples_connected(const NetUrl *u) {
    EnterCriticalSection(&g_sampleLock);
    g_blobUrl = *u;
    g_blobKey[0] = 0;
    InterlockedExchange(&g_blobOn, 0);
    LeaveCriticalSection(&g_sampleLock);
}
// welcome: the session's key for the sample store (64 hex digits).
static void samples_key(const char *hex) {
    int i;
    for (i = 0; i < 64; i++) if (!isxdigit((unsigned char)hex[i])) return;
    EnterCriticalSection(&g_sampleLock);
    memcpy(g_blobKey, hex, 64);
    g_blobKey[64] = 0;
    InterlockedExchange(&g_blobOn, 1);
    LeaveCriticalSection(&g_sampleLock);
}
// Disconnected: drop what was waiting to go out or to be applied.
static void samples_disconnected(void) {
    EnterCriticalSection(&g_sampleLock);
    InterlockedExchange(&g_blobOn, 0);
    LeaveCriticalSection(&g_sampleLock);
    EnterCriticalSection(&g_outLock);
    while (g_outHead) { OutItem *n = g_outHead->next; free(g_outHead->msg); free(g_outHead->blob); free(g_outHead); g_outHead = n; }
    g_outTail = NULL;
    LeaveCriticalSection(&g_outLock);
    EnterCriticalSection(&g_inLock);
    while (g_inHead) { InItem *n = g_inHead->next; free(g_inHead->msg); free(g_inHead); g_inHead = n; }
    g_inTail = NULL;
    LeaveCriticalSection(&g_inLock);
}

// ---------------- connection (one net thread per connect) ----------------
// net_connect starts a thread that opens the socket, hosts or joins a session and runs the
// receive loop. Each connect / disconnect bumps g_netGen; a thread whose generation is stale
// (the user disconnected or reconnected meanwhile) no longer touches the status.
typedef struct { LONG gen; int host; char url[512]; char pw[256]; char owner[256]; } NetReq;
static volatile LONG g_netGen = 0;
static volatile LONG g_pollStarted = 0;

static void json_esc(const char *in, char *out, int cap) {
    int o = 0;
    for (; *in && o < cap - 7; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20) o += sprintf_s(out + o, cap - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

// Forget every lock: they belong to the connection (the server drops them on disconnect).
static void net_reset(void) {
    EnterCriticalSection(&g_netTextLock);
    g_nfocus = 0;                                         // where the others were: belongs to the session
    g_session[0] = 0;
    g_endsAt = 0;
    SecureZeroMemory(g_hostedText, sizeof(g_hostedText));
    SecureZeroMemory(g_hostPw, sizeof(g_hostPw));
    LeaveCriticalSection(&g_netTextLock);
    int i;
    InterlockedExchange(&g_isLeader, 0);
    EnterCriticalSection(&g_slotLock);
    for (i = 0; i < g_nslot; i++) { g_slots[i].lockedByMe = 0; g_slots[i].lockedByPeer = 0; }
    LeaveCriticalSection(&g_slotLock);
    EnterCriticalSection(&g_ulockLock);
    for (i = 0; i < g_nulocks; i++) { g_ulocks[i].mine = g_ulocks[i].granted = g_ulocks[i].peer = 0; g_ulocks[i].owner[0] = 0; }
    g_peersJson[0] = 0;
    LeaveCriticalSection(&g_ulockLock);
}

#include "flim_discord.h"

static DWORD WINAPI netThread(LPVOID p) {
    NetReq *r = (NetReq *)p;
    NetUrl u;
    NetConn c;
    char err[200], name[2 * sizeof(g_myName)], pw[600], own[600], hello[2048], sess[4] = "";
    unsigned char *buf = NULL;
    DWORD cap = 0, len = 0;

    if (r->host ? !parse_url(r->url, &u) : !parse_link(r->url, &u, sess)) {
        net_status(NET_ERR, r->host ? "Bad server address" : "Bad session link");
        goto done;
    }
    url_root(&u);
    logmsg("NET connecting to %s (%s, port %u)", r->url, u.secure ? "wss" : "ws", u.port);
    if (!ws_open(&u, &c, err, sizeof(err))) {
        logmsg("NET connect to %s failed: %s", r->url, err);
        if (r->gen == g_netGen) net_status(NET_ERR, "Can't connect: %s", err);
        goto done;
    }
    EnterCriticalSection(&g_sendLock);
    if (r->gen != g_netGen) {                       // cancelled while connecting
        LeaveCriticalSection(&g_sendLock);
        net_close_handles(&c);
        goto done;
    }
    g_ws = c.ws;
    strcpy_s(g_netShown, sizeof(g_netShown), u.shown);
    strcpy_s(g_netRoot, sizeof(g_netRoot), u.shown);
    g_netUrl = u;
    g_netErr[0] = 0;
    InterlockedExchange(&g_hosting, r->host);
    EnterCriticalSection(&g_netTextLock);
    strcpy_s(g_hostPw, sizeof(g_hostPw), r->host ? r->pw : "");
    LeaveCriticalSection(&g_netTextLock);
    LeaveCriticalSection(&g_sendLock);
    samples_connected(&u);
    if (r->host) net_status(NET_CONNECTING, "Hosting on %s...", u.shown);
    else net_status(NET_CONNECTING, "Joining %s/%s...", u.shown, sess);

    json_esc(g_myName, name, sizeof(name));
    json_esc(r->pw, pw, sizeof(pw));
    if (r->host) {
        json_esc(r->owner, own, sizeof(own));
        sprintf_s(hello, sizeof(hello),
            "{\"t\":\"host\",\"password\":\"%s\"%s%s%s,\"notes\":\"%s\",\"user\":{\"id\":\"%s\",\"name\":\"%s\"}}",
            pw, own[0] ? ",\"owner\":\"" : "", own, own[0] ? "\"" : "", g_hostMerge ? "merge" : "lock", g_myId, name);
        SecureZeroMemory(own, sizeof(own));
        logmsg("hosting on %s%s as %s (%s)", u.shown, r->owner[0] ? " (owner: session 00)" : "", g_myName, g_myId);
    } else {
        sprintf_s(hello, sizeof(hello),
            "{\"t\":\"join\",\"session\":\"%s\",\"password\":\"%s\",\"caps\":[\"notes.merge\"],\"user\":{\"id\":\"%s\",\"name\":\"%s\"}}",
            sess, pw, g_myId, name);
        logmsg("joining session %s on %s as %s (%s)", sess, u.shown, g_myName, g_myId);
    }
    ws_send(hello);
    SecureZeroMemory(hello, sizeof(hello)); SecureZeroMemory(pw, sizeof(pw));
    if (!InterlockedExchange(&g_pollStarted, 1)) {
        CreateThread(NULL, 0, pollThread, NULL, 0, NULL);
        CreateThread(NULL, 0, discordThread, NULL, 0, NULL);
    }

    for (;;) {
        DWORD got = 0, e;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        if (cap - len < 65536) { cap = cap ? cap * 2 : 262144; buf = (unsigned char *)realloc(buf, cap); }
        e = WinHttpWebSocketReceive(c.ws, buf + len, cap - len - 1, &got, &type);
        if (e) { logmsg("NET receive ended (%lu)", e); break; }
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            USHORT code = 0; char reason[124] = { 0 }; DWORD rl = 0;
            WinHttpWebSocketQueryCloseStatus(c.ws, &code, reason, sizeof(reason) - 1, &rl);
            logmsg("NET server closed the connection (%u %.*s)", code, (int)rl, reason);
            break;
        }
        len += got;
        if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
            continue;                               // more of the same message follows
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) { buf[len] = 0; inbox_msg((char *)buf); }
        len = 0;
    }

    EnterCriticalSection(&g_sendLock);
    if (g_ws == c.ws) g_ws = NULL;
    LeaveCriticalSection(&g_sendLock);
    samples_disconnected();
    if (r->gen == g_netGen) {
        // gone without us asking, and not for time or cooldown: carry the session on
        int carry = !r->host && g_spare[0] && (!g_netErr[0] || strstr(g_netErr, "host left"))
                  ? (first_member_is(g_peersJson, g_myId) ? 2 : 3) : 0;
        int lost = carry && !g_netErr[0];       // no word from the host: maybe only our own connection dropped
        SetEnvironmentVariableA("FLIM_OLD", lost ? r->url : NULL);
        SetEnvironmentVariableA("FLIM_OLD_PW", lost ? r->pw : NULL);
        net_reset();
        if (g_netErr[0]) net_status(NET_ERR, "%s", g_netErr);
        else net_status(NET_ERR, "Connection to %s lost", u.shown);
        if (g_hostName[0]) {
            wcscpy_s(g_orphan, 64, g_hostName);
            g_hostName[0] = 0;
            enqueue_unit(T_KEEPCOPY, 0, 0, 0, 0, NULL);
        }
        if (carry) enqueue_unit(T_TAKEOVER, 0, carry, 0, 0, NULL);
    }
    net_close_handles(&c);
done:
    free(buf);
    SecureZeroMemory(r, sizeof(*r));
    free(r);
    return 0;
}

static void net_connect(const char *url, const char *pw, int host, const char *owner) {
    NetReq *r = (NetReq *)calloc(1, sizeof(NetReq));
    HANDLE th;
    r->gen = InterlockedIncrement(&g_netGen);
    r->host = host;
    strncpy_s(r->url, sizeof(r->url), url, _TRUNCATE);
    strncpy_s(r->pw, sizeof(r->pw), pw ? pw : "", _TRUNCATE);
    strncpy_s(r->owner, sizeof(r->owner), owner ? owner : "", _TRUNCATE);
    {
        NetUrl u;
        if (parse_url(url, &u)) net_status(NET_CONNECTING, "Connecting to %s...", u.shown);
    }
    th = CreateThread(NULL, 0, netThread, r, 0, NULL);
    if (th) CloseHandle(th);
}

// Main thread. Sends a close frame; the net thread sees the server's reply and cleans up.
static void net_disconnect(void) {
    InterlockedIncrement(&g_netGen);
    EnterCriticalSection(&g_sendLock);
    if (g_ws) {
        WinHttpWebSocketShutdown(g_ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
        g_ws = NULL;
    }
    LeaveCriticalSection(&g_sendLock);
    net_reset();
    net_status(NET_OFF, "Not connected");
}

// ---------------- splash ----------------
// FL draws its startup fruit from <FL>\Artwork\Skins\Default\Title.png (read with CreateFileW
// right after TApplication is created). In this process only, that open is redirected to the
// bean (IDR_SPLASH, written to %TEMP%\flim\<pid>\splash.png). The file on disk is untouched,
// so FL started without flim keeps its own fruit. kernel32!CreateFileW is a "jmp [rip+x]" stub
// into kernelbase: we swap the stub's pointer slot (data, not code). It must be in place
// before FL's main thread runs, so it is installed from DllMain (the launcher resumes FL only
// once LoadLibrary has returned).
typedef HANDLE (WINAPI *createfilew_t)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static createfilew_t g_realCreateFileW = NULL;
static wchar_t g_splashPath[MAX_PATH];
static volatile LONG g_splashState = 0;        // 0 not written yet, 1 ready, -1 failed

static int splash_write(void) {
    HRSRC r = FindResourceW(g_hinst, MAKEINTRESOURCEW(IDR_SPLASH), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(g_hinst, r) : NULL;
    const void *data = g ? LockResource(g) : NULL;
    DWORD n = r ? SizeofResource(g_hinst, r) : 0, wrote = 0;
    wchar_t dir[MAX_PATH];
    HANDLE f;
    if (!data || !n) return 0;
    GetTempPathW(MAX_PATH, dir);
    wcscat_s(dir, MAX_PATH, L"Bimba-Multiplayer");
    CreateDirectoryW(dir, NULL);
    swprintf_s(dir + wcslen(dir), MAX_PATH - wcslen(dir), L"\\%lu", GetCurrentProcessId());
    CreateDirectoryW(dir, NULL);
    swprintf_s(g_splashPath, MAX_PATH, L"%s\\splash.png", dir);
    f = g_realCreateFileW(g_splashPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    WriteFile(f, data, n, &wrote, NULL);
    CloseHandle(f);
    return wrote == n;
}

static int is_fl_title_png(LPCWSTR p) {
    static const wchar_t tail[] = L"\\Artwork\\Skins\\Default\\Title.png";
    size_t n, t = (sizeof(tail) / sizeof(wchar_t)) - 1;
    if (!p) return 0;
    n = wcslen(p);
    return n >= t && _wcsicmp(p + n - t, tail) == 0;
}

static HANDLE WINAPI hook_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                      DWORD disp, DWORD flags, HANDLE tmpl) {
    if (g_splashState >= 0 && disp == OPEN_EXISTING && !(access & GENERIC_WRITE) && is_fl_title_png(name)) {
        if (g_splashState == 0) InterlockedExchange(&g_splashState, splash_write() ? 1 : -1);
        if (g_splashState == 1) {
            HANDLE h = g_realCreateFileW(g_splashPath, access, share, sa, disp, flags, tmpl);
            if (h != INVALID_HANDLE_VALUE) return h;
        }
    }
    return g_realCreateFileW(name, access, share, sa, disp, flags, tmpl);
}

static void splash_hook_install(void) {
    unsigned char *stub = (unsigned char *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateFileW");
    void **slot;
    DWORD old;
    if (!stub) return;
    if (stub[0] == 0x48) stub++;                                  // optional REX.W
    if (stub[0] != 0xFF || stub[1] != 0x25) return;               // not "jmp [rip+disp32]": keep FL's fruit
    slot = (void **)(stub + 6 + *(int32_t *)(stub + 2));
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) return;
    g_realCreateFileW = (createfilew_t)*slot;
    InterlockedExchangePointer(slot, (void *)hook_CreateFileW);
    VirtualProtect(slot, sizeof(void *), old, &old);
}

// ---------------- boot ----------------
static DWORD WINAPI engineMain(LPVOID p) {
    (void)p;
    srand(GetTickCount() ^ GetCurrentProcessId());
    logmsg("=== Bimba-Multiplayer v." FLIM_VERSION " - engine v4.6 (connect button + wss; params + plugin state + channels + native move + fx clear + notes + project files + playlist clips + unit locks + names/colors/routing + plugin locks + samples + markers/time signature + pattern markers/time signatures + pattern ops + plugin samples + focus) loaded ===");

    HMODULE fl = NULL;
    int tries;
    for (tries = 0; tries < 600 && !fl; tries++) { fl = GetModuleHandleW(FL_MODULE); if (!fl) Sleep(50); }
    if (!fl) { logmsg("FLEngine module not found"); return 0; }
    {   // which FL build: its row in k_flBuilds, or nothing (flim stays off, FL runs as usual)
        wchar_t path[MAX_PATH], ver[64] = L"?";
        DWORD h = 0, n;
        int i;
        GetModuleFileNameW(fl, path, MAX_PATH);
        n = GetFileVersionInfoSizeW(path, &h);
        if (n) {
            void *buf = malloc(n);
            VS_FIXEDFILEINFO *fi = NULL;
            UINT len = 0;
            if (buf && GetFileVersionInfoW(path, 0, n, buf) && VerQueryValueW(buf, L"\\", (void **)&fi, &len) && fi)
                swprintf_s(ver, 64, L"%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS),
                           HIWORD(fi->dwFileVersionLS), LOWORD(fi->dwFileVersionLS));
            free(buf);
        }
        for (i = 0; i < (int)(sizeof(k_flBuilds) / sizeof(k_flBuilds[0])); i++)
            if (wcscmp(k_flBuilds[i].build, ver) == 0) g_fl = k_flBuilds[i];
        if (!g_fl.build) { logmsg("FL build %S is not supported: Bimba-Multiplayer stays off", ver); return 0; }
        logmsg("FL build %S: using its address table", ver);
    }
    g_flBase = (char *)fl;
    // FL frees its engine while it closes, and our threads can still be inside it then (a crash on exit, read
    // from a dump). Pinned, it stays mapped until the process ends.
    {
        HMODULE pin;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)fl, &pin);
    }
    g_rec = (rec_t)(g_flBase + REC_RVA);
    g_setEnabled = (setenabled_t)(g_flBase + MUTE_RVA);
    g_savePreset = (presetfile_t)(g_flBase + (SAVEPRESET_VA - IMG_BASE));
    g_loadPreset = (presetfile_t)(g_flBase + (LOADPRESET_VA - IMG_BASE));
    g_hasPlugin  = (hasplugin_t)(g_flBase + (HASPLUGIN_VA - IMG_BASE));
    g_getPlugin  = (getplugin_t)(g_flBase + (GETPLUGIN_VA - IMG_BASE));
    g_intfClear  = (intfclear_t)(g_flBase + (INTFCLEAR_VA - IMG_BASE));
    g_addChannel = (addchan_t)(g_flBase + (ADDCHAN_VA - IMG_BASE));
    g_delChannel = (delchan_t)(g_flBase + (DELCHAN_VA - IMG_BASE));
    g_resolve    = (resolver_t)(g_flBase + (RESOLVER_VA - IMG_BASE));
    g_moveChans  = (movechan_t)(g_flBase + (MOVECHAN_VA - IMG_BASE));
    g_noteArr    = (notearr_t)(g_flBase + (NOTEARR_VA - IMG_BASE));
    g_noteDel    = (notedel_t)(g_flBase + (NOTEDEL_VA - IMG_BASE));
    g_gridRefresh = (gridrefresh_t)(g_flBase + (GRIDREFRESH_VA - IMG_BASE));
    logmsg("FLEngine base=%p rec=%p setEnabled=%p", (void *)fl, (void *)g_rec, (void *)g_setEnabled);
    logmsg("splash hook %s, splash %ld", g_realCreateFileW ? "on" : "OFF (kernel32 stub not recognised)", g_splashState);

    // per-process scratch dir for plugin state files
    GetTempPathA(MAX_PATH, g_tmpDir);
    strcat_s(g_tmpDir, MAX_PATH, "Bimba-Multiplayer");
    CreateDirectoryA(g_tmpDir, NULL);
    sprintf_s(g_tmpDir + strlen(g_tmpDir), MAX_PATH - strlen(g_tmpDir), "\\%lu", GetCurrentProcessId());
    CreateDirectoryA(g_tmpDir, NULL);

    {
        char *slash;
        GetModuleFileNameA(NULL, g_fxDeletePreset, MAX_PATH);
        slash = strrchr(g_fxDeletePreset, '\\');
        if (slash) slash[1] = 0;
        strcat_s(g_fxDeletePreset, MAX_PATH, "Data\\System\\(delete) effect.fst");
        if (GetFileAttributesA(g_fxDeletePreset) == INVALID_FILE_ATTRIBUTES) logmsg("WARNING: %s not found", g_fxDeletePreset);
    }

    // Wait for the main window (FL fully booted), then hook its message loop.
    if (install_mainthread_hook() != 0) return 0;

    // FL loads the startup template a moment after its window appears, which
    // resets every param. Join only once params have been quiet for SETTLE_MS,
    // otherwise that reset would be taken for edits (or undo the joined state).
    {
        const DWORD SETTLE_MS = 3000, SETTLE_MAX_MS = 60000;
        DWORD start = GetTickCount(), quietSince;
        while (!fl_ready() && GetTickCount() - start < SETTLE_MAX_MS) Sleep(100);
        logmsg("FL ready after %lu ms", GetTickCount() - start);
        Sleep(500);
        quietSince = GetTickCount();
        rescan();
        while (GetTickCount() - quietSince < SETTLE_MS && GetTickCount() - start < SETTLE_MAX_MS) {
            Sleep(250);
            LONG before = g_nslot;
            int i, changed = 0;
            rescan();
            for (i = 0; i < g_nslot; i++) {
                uint32_t v = read_value(g_slots[i].id);
                if (v != g_slots[i].last) { g_slots[i].last = v; changed++; }
            }
            if (changed || g_nslot != before) quietSince = GetTickCount();
        }
        logmsg("settled after %lu ms (%ld params)", GetTickCount() - start, g_nslot);
        EnumWindows(findMainForm, (LPARAM)&g_mainForm);
        logmsg("main form %p", (void *)g_mainForm);
        patops_install();
        InterlockedExchange(&g_uiWanted, 1);
        PostMessageW(g_mainWnd, WM_NULL, 0, 0);
    }

    {   // who we are: flim.ini name (flim.exe's setup), FLIM_NAME overrides (dev: two FLs on one PC)
        wchar_t w[128], clean[FLIM_NAME_MAX + 1];
        char env[600], pw[256] = "";
        if (GetEnvironmentVariableW(L"FLIM_NAME", w, 128) == 0) flimcfg_get(L"name", w, 128);
        if (flim_sanitize_name(w, clean, FLIM_NAME_MAX + 1))
            WideCharToMultiByte(CP_UTF8, 0, clean, -1, g_myName, sizeof(g_myName), NULL, NULL);
        else sprintf_s(g_myName, sizeof(g_myName), "FL-%lu", GetCurrentProcessId());
        sprintf_s(g_myId, sizeof(g_myId), "fl-%lu-%u", GetCurrentProcessId(), (unsigned)rand());
        logmsg("I am %s (%s); not connected until Connect is clicked", g_myName, g_myId);

        // dev / tests: connect right away
        if (GetEnvironmentVariableA("FLIM_AUTOCONNECT", env, sizeof(env)) == 0) {
            char srv[256];
            if (GetEnvironmentVariableA("FLIM_SERVER", srv, sizeof(srv)) > 0) sprintf_s(env, sizeof(env), "ws://%s", srv);
            else env[0] = 0;
        }
        if (env[0]) {
            char own[256] = "", hv[8] = "";
            int host = GetEnvironmentVariableA("FLIM_HOST", hv, sizeof(hv)) > 0 && hv[0] == '1';
            GetEnvironmentVariableA("FLIM_PASSWORD", pw, sizeof(pw));
            // no FLIM_OWNER_KEY at all: the owner key saved in flim.ini (what the Host dialog fills in)
            if (host && !GetEnvironmentVariableA("FLIM_OWNER_KEY", own, sizeof(own)) && GetLastError() == ERROR_ENVVAR_NOT_FOUND)
                flimcfg_get_secret(L"owner_key", own, sizeof(own));
            if (host) {   // note mode: FLIM_NOTES_MODE=merge|lock, else the host dialog's last choice
                char nm[16] = "";
                wchar_t wm[16] = L"";
                if (GetEnvironmentVariableA("FLIM_NOTES_MODE", nm, sizeof(nm))) InterlockedExchange(&g_hostMerge, strcmp(nm, "merge") == 0);
                else { flimcfg_get(L"notes_mode", wm, 16); InterlockedExchange(&g_hostMerge, wcscmp(wm, L"merge") == 0); }
            }
            if (host && !strncmp(env, "127.0.0.1:", 10)) {
                strncpy_s(g_selfAddr, sizeof(g_selfAddr), env, _TRUNCATE);
                strncpy_s(g_selfPw, sizeof(g_selfPw), pw, _TRUNCATE);
                strncpy_s(g_selfOwner, sizeof(g_selfOwner), own, _TRUNCATE);
            }
            net_connect(env, pw, host, own);
            SecureZeroMemory(pw, sizeof(pw)); SecureZeroMemory(own, sizeof(own));
        }
    }
    // This thread installed the main-thread hooks, and Windows removes a hook when the
    // thread that set it exits: it must stay alive for as long as FL runs.
    for (;;) Sleep(INFINITE);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = h;
        DisableThreadLibraryCalls(h);
        splash_hook_install();
        InitializeCriticalSection(&g_sendLock);
        InitializeCriticalSection(&g_slotLock);
        InitializeCriticalSection(&g_qLock);
        InitializeCriticalSection(&g_heldLock);
        InitializeCriticalSection(&g_ulockLock);
    InitializeCriticalSection(&g_fncLock);
        InitializeCriticalSection(&g_netTextLock);
        InitializeCriticalSection(&g_sampleLock);
        InitializeCriticalSection(&g_outLock);
        InitializeCriticalSection(&g_inLock);
        g_outEvt = CreateEventW(NULL, FALSE, FALSE, NULL);
        g_inEvt = CreateEventW(NULL, FALSE, FALSE, NULL);
        {
            char v[8];
            g_noLocal = GetEnvironmentVariableA("FLIM_SAMPLE_NOLOCAL", v, sizeof(v)) && v[0] == '1';
            g_curNoCover = GetEnvironmentVariableA("FLIM_CURSOR_NOCOVER", v, sizeof(v)) && v[0] == '1';
        }
        CreateThread(NULL, 0, outThread, NULL, 0, NULL);
        CreateThread(NULL, 0, inThread, NULL, 0, NULL);
        CreateThread(NULL, 0, engineMain, NULL, 0, NULL);
    }
    return TRUE;
}
