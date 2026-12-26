// Host takeover, the launcher's part, for real: a spare's secret gives the same key again, and a friend who only
// knows that key and password reaches whoever serves under the secret. Uses the internet (dumbpipe).
//   tk.bat, then t_takeover.exe <app folder>\    prints OK
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include "../../common/flim_config.h"
#include "../../common/flim_res.h"
#include "../../common/bimba_skin.h"
#include "../../launcher/easyhost.h"

#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s (line %d)\n", what, __LINE__); return 1; } } while (0)

int wmain(int argc, wchar_t **argv) {
    static wchar_t invite[1024];
    wchar_t dp[MAX_PATH], spare[200], next[200], ticket[TICKET_MAX], why[256], want[80];
    WSADATA wd;
    DWORD t0;
    CHECK(argc == 2 && tool_path(argv[1], L"dumbpipe.exe", dp), "usage: the app folder (dumbpipe.exe, server\\server.js)");
    WSAStartup(MAKEWORD(2, 2), &wd);
    setvbuf(stdout, NULL, _IONBF, 0);

    CHECK(make_spare(argv[1], dp, spare, 200) && spare_ok(spare), "no spare");
    CHECK(!spare_ok(L"") && !spare_ok(L"abc:def:ghijklmnop"), "a bad spare passed");
    { wchar_t bad[200]; wcscpy_s(bad, 200, spare); bad[70] = L'&'; CHECK(!spare_ok(bad), "a command character passed"); }
    printf("spare made\n");

    // another friend, already looking: only the key and the password
    swprintf_s(ticket, TICKET_MAX, L"endpointa%.52saa", spare + 65);
    CHECK(join_start_easy(argv[1], ticket, spare + 65 + KEY_LEN + 1, 0, NULL, why, 256) == 1, "couldn't open the way in");
    // the friend who takes over: the launcher's own host start, told to serve under the spare
    SetEnvironmentVariableW(L"FLIM_SPARE_USE", spare);
    CHECK(host_start_easy(argv[1], invite, 1024, why, 256) && !g_rejoined, "takeover failed");
    swprintf_s(want, 80, L"%.52s:%s", spare + 65, spare + 65 + KEY_LEN + 1);
    CHECK(wcsstr(invite, want), "the new host isn't at the key the friends have");
    CHECK(GetEnvironmentVariableW(L"FLIM_SPARE", next, 200) && spare_ok(next) && wcscmp(next, spare), "no spare for next time");
    printf("took over\n");
    for (t0 = GetTickCount(); !server_answers(g_joinPort); Sleep(2000))
        CHECK(GetTickCount() - t0 < 90000, "the friend never reached the new host");
    printf("reached the new host in %lu ms\nOK\n", GetTickCount() - t0);
    return 0;
}
