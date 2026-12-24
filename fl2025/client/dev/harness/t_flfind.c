// FL finder: which versions count as supported, best-first order, and a look at this PC.
// build.bat, then t_flfind.exe: lists what it finds, then prints OK.
#include <windows.h>
#include <stdio.h>
#include "../../launcher/flfind.h"

int main(void) {
    static FlInstall l[FL_MAX_FOUND];
    static const WORD a[4] = { 25, 2, 4, 5242 }, b[4] = { 25, 0, 0, 1 }, c[4] = { 26, 2, 4, 1 }, d[4] = { 26, 1, 0, 1 };
    FlInstall s[3];
    int i, n = fl_find(l, L"C:\\no such folder"), ok;
    for (i = 0; i < n; i++) wprintf(L"  %s  %s  support %d\n", l[i].ver, l[i].dir, l[i].support);
    ok = fl_support(a, L"25.2.4.5242") == FL_WORKS && fl_support(b, L"25.0.0.1") == FL_UNSUPPORTED
      && fl_support(c, L"26.2.4.1") == FL_UNTESTED && fl_support(d, L"26.1.0.1") == FL_UNSUPPORTED;
    {   // the 26.1.7 build Image-Line ships is one below the one the signatures were made on
        static const WORD e[4] = { 26, 1, 7, 5653 }, f[4] = { 26, 1, 6, 5639 };
        ok = ok && fl_support(e, L"26.1.7.5653") == FL_WORKS && fl_support(f, L"26.1.6.5639") == FL_UNSUPPORTED;
    }
    ZeroMemory(s, sizeof(s));
    s[0].v[0] = 26; s[0].support = FL_UNTESTED; s[1].v[0] = 26; s[1].support = FL_WORKS; s[2].v[0] = 25; s[2].support = FL_WORKS;
    qsort(s, 3, sizeof(s[0]), fl_order);
    ok = ok && s[0].v[0] == 25 && s[1].v[0] == 26 && s[1].support == FL_WORKS && s[2].support == FL_UNTESTED;
    {   // FL 2024 has a build in the engine, and comes after 2025 and 2026
        static const WORD e[4] = { 24, 2, 2, 4597 };
        ok = ok && fl_support(e, L"24.2.2.4597") == FL_WORKS;
        ZeroMemory(s, sizeof(s));
        s[0].v[0] = 24; s[1].v[0] = 26; s[2].v[0] = 25;
        qsort(s, 3, sizeof(s[0]), fl_order);
        ok = ok && s[0].v[0] == 25 && s[1].v[0] == 26 && s[2].v[0] == 24;
    }
    {   // another year's FL (stood in for by a Windows program, version 10.x): not listed, but noted
        wchar_t dir[MAX_PATH], sys[MAX_PATH], src[MAX_PATH], to[MAX_PATH];
        const wchar_t *names[2] = { L"FL64.exe", L"FLEngine_x64.dll" };
        int m = 0;
        GetTempPathW(MAX_PATH, dir);
        wcscat_s(dir, MAX_PATH, L"bimba_old_fl");
        CreateDirectoryW(dir, NULL);
        GetSystemDirectoryW(sys, MAX_PATH);
        swprintf_s(src, MAX_PATH, L"%s\\notepad.exe", sys);
        for (i = 0; i < 2; i++) { swprintf_s(to, MAX_PATH, L"%s\\%s", dir, names[i]); CopyFileW(src, to, FALSE); }
        ZeroMemory(g_flOtherV, sizeof(g_flOtherV));
        g_flOtherDir[0] = 0;
        fl_add(s, &m, dir);
        ok = ok && m == 0 && !_wcsicmp(g_flOtherDir, dir) && g_flOtherVer[0];
        for (i = 0; i < 2; i++) { swprintf_s(to, MAX_PATH, L"%s\\%s", dir, names[i]); DeleteFileW(to); }
        RemoveDirectoryW(dir);
    }
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
