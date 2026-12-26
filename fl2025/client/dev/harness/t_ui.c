// Offline test of where the in-app buttons land: fake toolbar rows. build.bat, then t_ui.exe: prints OK.
#include "../../engine/flim_engine.c"

static HWND mk(const wchar_t *cls, const wchar_t *title, HWND parent, int x, int y, int w, int h) {
    return CreateWindowExW(0, cls, title, parent ? WS_CHILD | WS_VISIBLE : WS_POPUP | WS_VISIBLE, x, y, w, h,
                           parent, NULL, GetModuleHandleW(NULL), NULL);
}
// a plugin editor as FL has it: closing only hides it, and the form is used again
static LRESULT CALLBACK form_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLOSE) { ShowWindow(h, SW_HIDE); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static int fails_hidden(HWND h) { RECT r; return GetWindowRgnBox(h, &r) != NULLREGION; }
static int shaped(HWND h) { RECT r; return GetWindowRgnBox(h, &r) != ERROR; }

// editors opened by a remote change are never drawn, and are whole again afterwards
static int flicker_test(void) {
    WNDCLASSW wc = { 0 };
    HWND open, a, b;
    int bad = 0;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpfnWndProc = form_proc; wc.lpszClassName = L"TPluginForm"; RegisterClassW(&wc);
    wc.lpfnWndProc = DefWindowProcW; wc.lpszClassName = L"TFruityLoopsMainForm"; RegisterClassW(&wc);
    g_mainForm = mk(L"TFruityLoopsMainForm", L"", NULL, -30000, -30000, 600, 400);
    open = mk(L"TPluginForm", L"", g_mainForm, 0, 0, 100, 100);
    a = mk(L"TPluginForm", L"", g_mainForm, 100, 0, 100, 100); ShowWindow(a, SW_HIDE);
    b = mk(L"TPluginForm", L"", g_mainForm, 200, 0, 100, 100); ShowWindow(b, SW_HIDE);
    g_lastInput = 0;

    wguard_begin();
    ShowWindow(a, SW_SHOWNA);
    SetWindowPos(b, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    bad += fails_hidden(a) + fails_hidden(b) + shaped(open);
    wguard_pass();
    bad += IsWindowVisible(a) + IsWindowVisible(b) + !IsWindowVisible(open) + shaped(a) + shaped(b);
    wguard_end();

    // the user clicks while the guard is on: what they open is left alone, what was hidden comes back
    wguard_begin();
    ShowWindow(a, SW_SHOWNA);
    g_lastInput = g_wsnap.at + 1;
    ShowWindow(b, SW_SHOWNA);
    bad += shaped(b);
    wguard_pass();
    bad += shaped(a) + !IsWindowVisible(a) + (g_wgHook != NULL);

    // a replaced editor (the old one gone, a new one in its place) stays, whole
    ShowWindow(a, SW_HIDE); ShowWindow(b, SW_HIDE); g_lastInput = 0;
    wguard_begin();
    ShowWindow(open, SW_HIDE);
    ShowWindow(a, SW_SHOWNA);
    wguard_pass();
    bad += !IsWindowVisible(a) + shaped(a);
    wguard_end();
    DestroyWindow(g_mainForm); g_mainForm = NULL;
    return bad;
}

// the Sampler the user is working in: its window has the last click, and it holds no plugin
static int sampler_test(void) {
    static char obj[2][0x100], form[2][0x500], list[0x20], *lp = list, **pp = &lp;
    static void *items[2];
    HWND w[2], inner;
    int i, bad;
    g_mainForm = mk(L"TFruityLoopsMainForm", L"", NULL, -30000, -30000, 600, 400);
    for (i = 0; i < 2; i++) {
        w[i] = mk(L"TPluginForm", L"", g_mainForm, i * 100, 0, 100, 100);
        items[i] = obj[i];
        *(void **)(obj[i] + CHAN_FORM) = form[i];
        *(uint32_t *)(form[i] + ED_HWND) = (uint32_t)(uintptr_t)w[i];
    }
    inner = mk(L"TFruityLoopsMainForm", L"", w[0], 0, 0, 10, 10);
    *(void ***)(list + 8) = items; *(int *)(list + 0x10) = 2;
    g_flBase = (unsigned char *)&pp - (CHANLIST_VA - IMG_BASE);
    g_chU[0].inst = NULL; g_chU[1].inst = (void *)1;
    g_focusHwnd = inner; bad = focused_sampler(2) != 0;
    g_focusHwnd = w[1];  bad += focused_sampler(2) != -1;     // a plugin, not a Sampler
    g_focusHwnd = g_mainForm; bad += focused_sampler(2) != -1;
    g_focusHwnd = NULL; g_flBase = NULL; g_chU[1].inst = NULL;
    DestroyWindow(g_mainForm); g_mainForm = NULL;
    return bad;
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
    {   // the button can be hidden (laptops): a layout pass leaves it hidden, and the choice is saved
        wchar_t was[4], now[4];
        flimcfg_get(L"hide_button", was, 4);                    // this PC's own setting: put back after
        bar_set_off(1);
        bar_layout();
        flimcfg_get(L"hide_button", now, 4);
        ok = ok && !(GetWindowLongW(g_netBar, GWL_STYLE) & WS_VISIBLE) && now[0] == L'1';
        bar_set_off(0);
        flimcfg_get(L"hide_button", now, 4);
        ok = ok && (GetWindowLongW(g_netBar, GWL_STYLE) & WS_VISIBLE) && !now[0];
        flimcfg_set(L"hide_button", was[0] ? was : NULL);
    }
    {   // host takeover: the first friend in the list serves, the rest follow; only a well-formed spare is kept
        const char *p = "{\"t\":\"presence\",\"peers\":[{\"id\":\"fl-1\",\"name\":\"h\",\"role\":\"leader\"},"
                        "{\"id\":\"fl-2\",\"name\":\"a\",\"role\":\"member\"},{\"id\":\"fl-3\",\"name\":\"b\",\"role\":\"member\"}]}";
        char good[200], m[300];
        int i;
        ok = ok && !first_member_is("{\"peers\":[{\"id\":\"a\",\"role\":\"member\",\"fl26\":true},{\"id\":\"b\",\"role\":\"member\"}]}", "a")
             && first_member_is("{\"peers\":[{\"id\":\"a\",\"role\":\"member\",\"fl26\":true},{\"id\":\"b\",\"role\":\"member\"}]}", "b");
        ok = ok && first_member_is(p, "fl-2") && !first_member_is(p, "fl-3") && !first_member_is(p, "fl-1") && !first_member_is("", "fl-2");
        for (i = 0; i < 64; i++) good[i] = 'a';
        good[64] = ':';
        for (i = 0; i < 52; i++) good[65 + i] = 'b';
        strcpy_s(good + 117, sizeof(good) - 117, ":pw345678");
        ok = ok && spare_ok(good) && !spare_ok("x") && !spare_ok("") ;
        g_hosting = 0; g_spare[0] = 0;
        sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"spare\",\"s\":\"%s\"}}", good);
        handle_msg(m);
        ok = ok && !strcmp(g_spare, good);
        handle_msg("{\"t\":\"op\",\"op\":{\"kind\":\"spare\",\"s\":\"& calc\"}}");
        ok = ok && !strcmp(g_spare, good);
    }
    {   // the app's answer, from one with host takeover (5 lines) and from the released one without (4)
        static const char *const ANSWER[] = { "a:1/01\npw\nowner\ninvite\nspare\nend\n", "a:1/01\npw\nowner\ninvite\nend\n" };
        int i;
        for (i = 0; i < 2; i++) {
            Attach *a = (Attach *)malloc(sizeof(Attach));
            HANDLE rd, wr;
            DWORD put;
            MSG msg;
            PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
            ok = ok && a && CreatePipe(&rd, &wr, NULL, 0) && WriteFile(wr, ANSWER[i], (DWORD)strlen(ANSWER[i]), &put, NULL);
            CloseHandle(wr);
            a->out = rd; a->host = 1;
            attach_thread(a);
            ok = ok && !strcmp(g_attach[3], "invite") && !strcmp(g_attach[4], i ? "" : "spare")
                 && PeekMessageW(&msg, NULL, WM_FLIM_ATTACHED, WM_FLIM_ATTACHED, PM_REMOVE);
        }
    }
    {   // the sweep holds a change outside the plugin's window: drift never goes out, a real change on the second look
        Unit u = { 0 };
        ok = ok && !sweep_may_send(&u, 1, 0) && u.recheckAt && !sweep_may_send(&u, 2, 0) && !sweep_may_send(&u, 3, 0)
             && sweep_may_send(&u, 3, 0) && !u.seen && sweep_may_send(&u, 4, 1);
    }
    {   // the watchdog names a stuck step once, and nothing when the work finished
        at_step("x");
        DWORD t = g_stepAt;
        ok = ok && !hung_step(t + HANG_MS - 1) && hung_step(t + HANG_MS) && !hung_step(t + HANG_MS + 1);
        at_step(NULL);
        ok = ok && !hung_step(g_stepAt + HANG_MS);
    }
    {   int bad = flicker_test(); if (bad) printf("flicker: %d wrong\n", bad); ok = ok && !bad; }
    {   int bad = sampler_test(); if (bad) printf("sampler: %d wrong\n", bad); ok = ok && !bad; }
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
