// The styled message box answers like MessageBoxW. With an argument it holds one window open for a screenshot:
// t_skin box | hosted   (the second needs the engine's dialog linked in).
#define UNICODE
#include <windows.h>
#include <stdio.h>
#include "../../common/flim_res.h"
#include "../../common/bimba_skin.h"
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static int failed, keys[4];

// types `keys` into the box once it is up
static DWORD WINAPI typist(LPVOID unused) {
    HWND box = NULL;
    GUITHREADINFO g = { sizeof(g) };
    int i;
    (void)unused;
    for (i = 0; i < 200 && !box; i++) { Sleep(25); box = FindWindowW(L"#32770", L"t_skin"); }
    Sleep(200);
    for (i = 0; i < 4 && keys[i]; i++) {
        GetGUIThreadInfo(GetWindowThreadProcessId(box, NULL), &g);
        PostMessageW(g.hwndFocus ? g.hwndFocus : box, WM_KEYDOWN, keys[i], 1);
        Sleep(150);
    }
    Sleep(1500);
    if (IsWindow(box)) PostMessageW(box, WM_COMMAND, 999, 0);    // still open: the keys did nothing
    return 0;
}

static void check(const char *what, UINT flags, int k0, int k1, int want) {
    HANDLE t;
    int got;
    keys[0] = k0; keys[1] = k1; keys[2] = 0;
    t = CreateThread(NULL, 0, typist, NULL, 0, NULL);
    got = skin_box(NULL, L"A question, long enough that it has to wrap onto a second line of the box. Yes or no?", L"t_skin", flags);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    printf("%s %s (%d)\n", got == want ? "ok  " : "FAIL", what, got);
    failed |= got != want;
}

static INT_PTR CALLBACK dressed(HWND dlg, UINT m, WPARAM wp, LPARAM lp) {
    (void)lp;
    if (m == WM_INITDIALOG) {
        SetDlgItemTextW(dlg, IDC_HINFO, L"Session: 03\r\nLink: https://flim.fly.dev/03\r\nPassword: k3m9q2xa");
        skin_dialog(dlg);
        return TRUE;
    }
    if (m == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) EndDialog(dlg, 0);
    return FALSE;
}

int wmain(int argc, wchar_t **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc > 1) {
        int id = !wcscmp(argv[1], L"hosted") ? IDD_HOSTED : 0;
        if (id) DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(id), NULL, dressed, 0);
        else skin_box(NULL, L"Disconnect from the Bimba-Multiplayer session?\n\nYour FL project stays as it is; nothing is synced until you connect again.",
                      L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION);
        return 0;
    }
    check("Enter on an OK box", MB_OK, VK_RETURN, 0, IDOK);
    check("Esc on an OK box", MB_OK, VK_ESCAPE, 0, IDOK);
    check("Enter takes Yes", MB_YESNO, VK_RETURN, 0, IDYES);
    check("Enter takes No when it is the default", MB_YESNO | MB_DEFBUTTON2, VK_RETURN, 0, IDNO);
    check("Esc is No", MB_YESNO, VK_ESCAPE, 0, IDNO);
    check("Tab then Enter takes the focused button", MB_YESNO | MB_DEFBUTTON2, VK_TAB, VK_RETURN, IDYES);
    check("Esc is Cancel when there is one", MB_YESNOCANCEL, VK_ESCAPE, 0, IDCANCEL);
    return failed;
}
