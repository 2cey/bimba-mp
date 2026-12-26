// Runs the auto-update step against a local session server (update_test.py drives it).
// t_update.exe <port> <app folder with a trailing \>: prints what update_from returned.
// t_update.exe <port> <app folder> exp: with experimental builds switched on.
// t_update.exe <port> <app folder> watch: stands in for a session, checking while a 4 s "FL" runs.
#include <windows.h>
#include <stdio.h>
#include "../../launcher/update.h"

int wmain(int argc, wchar_t **argv) {
    wchar_t why[256] = L"";
    int r;
    if (argc != 3 && argc != 4) return 2;
    update_cleanup(argv[2]);
    g_updExperimental = argc == 4 && !wcscmp(argv[3], L"exp");
    if (argc == 4 && !g_updExperimental) {
        HANDLE app = CreateEventW(NULL, TRUE, FALSE, NULL);                        // never signalled: times out
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        wchar_t cmd[] = L"ping.exe -n 5 127.0.0.1";
        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 2;
        CloseHandle(app);
        wprintf(L"%d\n", update_watch(pi.hProcess, _wtoi(argv[1]), argv[2], 500, NULL));
        return 0;
    }
    r = update_from(_wtoi(argv[1]), argv[2], why, 256);
    wprintf(L"%d %s\n", r, r < 0 ? why : L"");
    return 0;
}
