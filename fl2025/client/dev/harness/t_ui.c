// Offline test of where the in-app buttons land: fake toolbar rows. build.bat, then t_ui.exe: prints OK.
#include "../../engine/flim_engine.c"

static HWND mk(const wchar_t *cls, const wchar_t *title, HWND parent, int x, int y, int w, int h) {
    return CreateWindowExW(0, cls, title, parent ? WS_CHILD | WS_VISIBLE : WS_POPUP | WS_VISIBLE, x, y, w, h,
                           parent, NULL, GetModuleHandleW(NULL), NULL);
}
static RECT bar_in(HWND row) { RECT b; GetWindowRect(g_netBar, &b); MapWindowPoints(NULL, row, (POINT *)&b, 2); return b; }
// FL's toolbar is many small panels: fill [from, to) of a row with them
static void fill(HWND row, int from, int to) { for (; from < to; from += 100) mk(L"TBlock", L"", row, from, 0, min(100, to - from), 41); }

// t_ui.exe <folder>: pictures of the bar in a few states, to look at (bar1.bmp ...)
static void shot(HWND row, const char *dir, int n) {
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), 900, -41, 1, 32, BI_RGB } };
    BITMAPFILEHEADER fh = { 0x4d42, 0, 0, 0, sizeof(fh) + sizeof(BITMAPINFOHEADER) };
    void *bits; char path[MAX_PATH]; FILE *f;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    MSG msg;
    SelectObject(dc, bmp);
    InvalidateRect(g_netBar, NULL, FALSE); UpdateWindow(g_netBar);
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    Sleep(150); PrintWindow(row, dc, PW_CLIENTONLY | 2); Sleep(50); PrintWindow(row, dc, PW_CLIENTONLY | 2);
    fh.bfSize = fh.bfOffBits + 900 * 41 * 4;
    sprintf_s(path, MAX_PATH, "%s\\bar%d.bmp", dir, n);
    if (!fopen_s(&f, path, "wb")) { fwrite(&fh, sizeof(fh), 1, f); fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f); fwrite(bits, 900 * 41 * 4, 1, f); fclose(f); }
    DeleteDC(dc); DeleteObject(bmp);
}
static void shots(const char *dir) {
    WNDCLASSW wc = { 0 };
    HWND row;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = bar_proc; wc.lpszClassName = L"FlimNetBar"; RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW; wc.lpszClassName = L"TRow"; wc.hbrBackground = CreateSolidBrush(g_toolbarBg); RegisterClassW(&wc);
    InitializeCriticalSection(&g_netTextLock);
    row = mk(L"TRow", L"", NULL, -30000, -30000, 900, 41);
    g_netBar = mk(L"FlimNetBar", L"", row, 10, 7, 620, 26);
    g_hinst = GetModuleHandleW(NULL);
    g_btnX = 40; g_btnW = 48; g_hostX = 92; g_hostW = 48; g_level = 1;
    g_netState = NET_OFF; wcscpy_s(g_netText, 64, L"Not connected"); shot(row, dir, 1);
    g_hovA[1] = 1; g_btnHover = 1; shot(row, dir, 2); g_hovA[1] = 0; g_btnHover = 0;
    g_btnW = 82; g_netState = NET_ON; wcscpy_s(g_netText, 64, L"Connected \x00B7 2 people"); shot(row, dir, 3);
    wcscpy_s(g_joinName, 64, L"nova"); g_joinAt = GetTickCount64() - 420; shot(row, dir, 4);
}

int main(int argc, char **argv) {
    WNDCLASSW wc = { 0 };
    HWND form, row1, row2;
    int ok;
    RECT b;
    if (argc > 1) { shots(argv[1]); return 0; }
    wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"TQuickEditToolBar"; RegisterClassW(&wc);
    wc.lpszClassName = L"TBlock"; RegisterClassW(&wc);
    form = mk(L"TBlock", L"", NULL, -30000, -30000, 1920, 200);
    row1 = mk(L"TQuickEditToolBar", L"", form, 0, 0, 1920, 41);
    row2 = mk(L"TQuickEditToolBar", L"", form, 0, 41, 1920, 41);
    fill(row1, 0, 1000);
    fill(row2, 0, 1000);
    g_netBar = mk(L"TBlock", L"", row1, 0, 0, 1, 1);
    g_netRow = g_rows[0] = row1; g_rows[1] = row2; g_nrows = 2;

    bar_layout();                              // room on both: stays on the top row, left of the close buttons
    b = bar_in(row1);
    ok = GetParent(g_netBar) == row1 && b.left >= 1000 && b.right <= 1920 - 41 * 5 / 2;
    fill(row1, 1000, 1900);                    // top row full: the second row takes it
    bar_layout();
    b = bar_in(row2);
    ok = ok && GetParent(g_netBar) == row2 && b.left >= 1000 && b.right <= 1920;
    {   // a narrow gap between two panels (a real FL 2025 layout): clear of the icon FL paints 4..41 px into it
        HWND a = mk(L"TBlock", L"", row2, 1000, 0, 158, 41), z = mk(L"TBlock", L"", row2, 1523, 0, 397, 41);
        bar_layout();
        b = bar_in(row2);
        ok = ok && GetParent(g_netBar) == row2 && b.left > 1158 + 41 && b.right < 1523;
        DestroyWindow(a); DestroyWindow(z);
    }
    fill(row2, 1000, 1920);                    // no room anywhere: never on the close buttons
    bar_layout();
    b = bar_in(g_netRow);
    ok = ok && b.right > b.left && (g_netRow != row1 || b.right <= 1920 - 41 * 5 / 2);
    {   // the bar celebrates only someone who wasn't there
        const char *one = "{\"peers\":[{\"name\":\"1cey\"}]}", *two = "{\"peers\":[{\"name\":\"1cey\"},{\"name\":\"nova\"}]}";
        InitializeCriticalSection(&g_netTextLock);
        bar_celebrate("", two);  ok = ok && !g_joinAt;          // no list yet
        bar_celebrate(two, one); ok = ok && !g_joinAt;          // someone left
        bar_celebrate(one, two); ok = ok && g_joinAt && !wcscmp(g_joinName, L"nova");
    }
    {   // channels added mid-rack are told apart from other rack changes
        void *was[3] = { (void *)1, (void *)2, (void *)3 }, *mid[4] = { (void *)1, (void *)9, (void *)2, (void *)3 };
        void *swapped[4] = { (void *)2, (void *)1, (void *)3, (void *)9 };
        int from[4];
        ok = ok && rack_inserted(mid, 4, was, 3, from) && from[0] == 0 && from[1] == -1 && from[2] == 1 && from[3] == 2;
        ok = ok && !rack_inserted(swapped, 4, was, 3, from) && !rack_inserted(was, 3, was, 3, from);
    }
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
