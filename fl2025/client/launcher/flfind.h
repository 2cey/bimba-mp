// flfind.h - every FL Studio 2024 / 2025 / 2026 on this PC, so nobody has to browse for a folder.
// Looks at FL's uninstall entries and the usual Image-Line folders on every fixed drive.
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "../common/flim_config.h"
#pragma comment(lib, "version.lib")
#pragma comment(lib, "advapi32.lib")

#define FL_MAX_FOUND 6
enum { FL_WORKS, FL_UNTESTED, FL_UNSUPPORTED };
typedef struct { wchar_t dir[MAX_PATH]; wchar_t ver[32]; WORD v[4]; int support; } FlInstall;

// File version a.b.c.d of an exe/dll; 0 if it has none.
static int file_version(const wchar_t *file, WORD v[4]) {
    DWORD h = 0, n = GetFileVersionInfoSizeW(file, &h);
    VS_FIXEDFILEINFO *fi = NULL;
    UINT fl = 0;
    int ok = 0;
    void *buf;
    if (!n) return 0;
    buf = malloc(n);
    if (GetFileVersionInfoW(file, 0, n, buf) && VerQueryValueW(buf, L"\\", (void **)&fi, &fl) && fi) {
        v[0] = HIWORD(fi->dwFileVersionMS); v[1] = LOWORD(fi->dwFileVersionMS);
        v[2] = HIWORD(fi->dwFileVersionLS); v[3] = LOWORD(fi->dwFileVersionLS);
        ok = 1;
    }
    free(buf);
    return ok;
}

static int fl_ver_cmp(const WORD a[4], const WORD b[4]) {
    int i;
    for (i = 0; i < 4; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

// 2025: the builds the engine has a table for. 2026 (the fl26\ build): 26.1.7.5653 (Image-Line's 26.1.7 download) up, tested to 26.2.3.5893.
static int fl_support(const WORD v[4], const wchar_t *ver) {
    static const WORD oldest26[4] = { 26, 1, 7, 5653 }, tested26[4] = { 26, 2, 3, 5893 };
    int i;
    if (FLIM_FL_ENGINE_YEAR(v[0])) {
        for (i = 0; i < (int)(sizeof(FLIM_FL_BUILDS) / sizeof(FLIM_FL_BUILDS[0])); i++)
            if (wcscmp(ver, FLIM_FL_BUILDS[i]) == 0) return FL_WORKS;
        return FL_UNSUPPORTED;
    }
    if (v[0] != 26 || fl_ver_cmp(v, oldest26) < 0) return FL_UNSUPPORTED;
    return fl_ver_cmp(v, tested26) > 0 ? FL_UNTESTED : FL_WORKS;
}

// The newest FL seen of a year Bimba has nothing for (2023 and the like): its engine file can be sent in.
static wchar_t g_flOtherDir[MAX_PATH], g_flOtherVer[32];
static WORD g_flOtherV[4];

static void fl_other(const wchar_t *dir) {
    wchar_t f[MAX_PATH * 2];
    WORD v[4];
    swprintf_s(f, MAX_PATH * 2, L"%s\\FLEngine_x64.dll", dir);
    if (wcslen(dir) >= MAX_PATH || !file_version(f, v) || fl_ver_cmp(v, g_flOtherV) <= 0) return;
    memcpy(g_flOtherV, v, sizeof(v));
    wcscpy_s(g_flOtherDir, MAX_PATH, dir);
    swprintf_s(g_flOtherVer, 32, L"%u.%u.%u.%u", v[0], v[1], v[2], v[3]);
}

static void fl_add(FlInstall *list, int *n, const wchar_t *dir) {
    FlInstall f;
    wchar_t file[MAX_PATH * 2];
    WORD v[4];
    size_t len;
    int i;
    if (*n >= FL_MAX_FOUND || !dir[0] || wcslen(dir) >= MAX_PATH) return;
    wcscpy_s(f.dir, MAX_PATH, dir);
    while ((len = wcslen(f.dir)) > 3 && f.dir[len - 1] == L'\\') f.dir[len - 1] = 0;
    for (i = 0; i < *n; i++) if (_wcsicmp(list[i].dir, f.dir) == 0) return;
    swprintf_s(file, MAX_PATH * 2, L"%s\\FL64.exe", f.dir);
    if (!file_version(file, f.v)) return;
    if (!FLIM_FL_ENGINE_YEAR(f.v[0]) && f.v[0] != 26) { fl_other(f.dir); return; }
    swprintf_s(file, MAX_PATH * 2, L"%s\\FLEngine_x64.dll", f.dir);
    if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) return;
    if (file_version(file, v)) memcpy(f.v, v, sizeof(v));       // the engine's build is the one that matters
    swprintf_s(f.ver, 32, L"%u.%u.%u.%u", f.v[0], f.v[1], f.v[2], f.v[3]);
    f.support = fl_support(f.v, f.ver);
    list[(*n)++] = f;
}

static void fl_add_children(FlInstall *list, int *n, const wchar_t *parent) {
    wchar_t pat[MAX_PATH], dir[MAX_PATH];
    WIN32_FIND_DATAW d;
    HANDLE h;
    swprintf_s(pat, MAX_PATH, L"%s\\*", parent);
    if ((h = FindFirstFileW(pat, &d)) == INVALID_HANDLE_VALUE) return;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == L'.') continue;
        swprintf_s(dir, MAX_PATH, L"%s\\%s", parent, d.cFileName);
        fl_add(list, n, dir);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

// FL's uninstaller sits in its install folder: that covers installs in places of the user's choosing.
static void fl_add_registry(FlInstall *list, int *n, HKEY root, REGSAM view) {
    HKEY k;
    DWORD i;
    wchar_t name[256], cmd[MAX_PATH], *p, *s;
    if (RegOpenKeyExW(root, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", 0, KEY_READ | view, &k)) return;
    for (i = 0;; i++) {
        DWORD len = 256, size = sizeof(cmd) - sizeof(wchar_t), type;
        HKEY sub;
        if (RegEnumKeyExW(k, i, name, &len, NULL, NULL, NULL, NULL)) break;
        if (_wcsnicmp(name, L"FL Studio", 9) || RegOpenKeyExW(k, name, 0, KEY_READ | view, &sub)) continue;
        ZeroMemory(cmd, sizeof(cmd));
        if (!RegQueryValueExW(sub, L"UninstallString", NULL, &type, (BYTE *)cmd, &size) && type == REG_SZ) {
            p = cmd[0] == L'"' ? cmd + 1 : cmd;
            if ((s = wcsrchr(p, L'\\')) != NULL) { *s = 0; fl_add(list, n, p); }
        }
        RegCloseKey(sub);
    }
    RegCloseKey(k);
}

// 2025 before 2026 before 2024
static int fl_year_rank(WORD major) { return major == FLIM_FL_MAJOR ? 0 : major == 26 ? 1 : 2; }

static int __cdecl fl_order(const void *a, const void *b) {     // best first: works, then year, then newest
    const FlInstall *x = (const FlInstall *)a, *y = (const FlInstall *)b;
    if (x->support != y->support) return x->support - y->support;
    if (x->v[0] != y->v[0]) return fl_year_rank(x->v[0]) - fl_year_rank(y->v[0]);
    return -fl_ver_cmp(x->v, y->v);
}

// Fills list (FL_MAX_FOUND) and returns how many. `preferred` (the saved choice), if still there, is first.
static int fl_find(FlInstall *list, const wchar_t *preferred) {
    static const wchar_t *const parents[] = { L"Program Files\\Image-Line", L"Program Files (x86)\\Image-Line", L"Image-Line" };
    wchar_t p[MAX_PATH], drive[4] = L"A:\\";
    DWORD drives = GetLogicalDrives();
    int n = 0, keep, i, j;
    fl_add(list, &n, preferred);
    keep = n;
    fl_add_registry(list, &n, HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY);
    fl_add_registry(list, &n, HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY);
    fl_add_registry(list, &n, HKEY_CURRENT_USER, 0);
    for (i = 0; i < 26; i++) {
        if (!(drives & (1u << i))) continue;
        drive[0] = (wchar_t)(L'A' + i);
        if (GetDriveTypeW(drive) != DRIVE_FIXED) continue;
        for (j = 0; j < 3; j++) {
            swprintf_s(p, MAX_PATH, L"%s%s", drive, parents[j]);
            fl_add_children(list, &n, p);
        }
    }
    qsort(list + keep, (size_t)(n - keep), sizeof(FlInstall), fl_order);
    return n;
}
