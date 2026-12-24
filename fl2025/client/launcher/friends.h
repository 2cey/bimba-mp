// friends.h - the username, this PC's permanent invite, saved friends, and the newest save to recover.
// Included by easyhost.h after parse_invite.
#pragma once
#include <shlwapi.h>
#include "../common/flim_config.h"

static void random_key(wchar_t *out, int n);      // easyhost.h

#define FRIEND_MAX 4
#define TICKET_ID  60          // "endpoint" + the 52 characters that spell the PC's public key; ports follow

typedef struct { wchar_t name[FLIM_NAME_MAX + 1], ticket[TICKET_MAX], pw[64]; } Friend;

// The host's name: the end of a code, or the "from: <name>" line of an older invite ("" when there is none).
static void invite_from(const wchar_t *text, wchar_t *name) {
    const wchar_t *p = code_key(text), *e;
    wchar_t raw[128];
    name[0] = 0;
    int code = p != NULL;
    if (p) {
        for (p += KEY_LEN + 1; iswalnum(*p); p++) {}       // past the password
        if (*p++ != L':') return;
    } else {
        if (!text || (p = wcsstr(text, INVITE_TAG)) == NULL || (p = wcsstr(p, L"from: ")) == NULL) return;
        p += 6;
    }
    for (e = p; *e && *e != L'\r' && *e != L'\n' && !(code && *e == L' '); e++) {}
    wcsncpy_s(raw, 128, p, min((size_t)(e - p), 127));
    if (code) UrlUnescapeW(raw, NULL, NULL, URL_UNESCAPE_INPLACE | URL_UNESCAPE_AS_UTF8);
    if (!flim_sanitize_name(raw, name, FLIM_NAME_MAX + 1)) name[0] = 0;
}

// Puts a friend first in the list. A name belongs to the PC it was first saved with: 0 (nothing changed)
// when it is saved for another PC, unless `replace`.
static int friend_put(Friend *f, int *n, const wchar_t *name, const wchar_t *ticket, const wchar_t *pw, int replace) {
    Friend add;
    int i, at = -1;
    for (i = 0; i < *n && at < 0; i++) if (!wcsncmp(f[i].ticket, ticket, TICKET_ID)) at = i;      // the same PC
    for (i = 0; i < *n && at < 0; i++) {
        if (_wcsicmp(f[i].name, name)) continue;
        if (!replace) return 0;
        at = i;
    }
    wcscpy_s(add.name, FLIM_NAME_MAX + 1, name);
    wcscpy_s(add.ticket, TICKET_MAX, ticket);
    wcscpy_s(add.pw, 64, pw);
    if (at < 0) at = *n < FRIEND_MAX ? (*n)++ : FRIEND_MAX - 1;    // full: the one used longest ago goes
    memmove(f + 1, f, (size_t)at * sizeof(Friend));
    f[0] = add;
    return 1;
}

static int friends_load(Friend *f) {
    int i, n = 0;
    for (i = 0; i < FRIEND_MAX; i++) {
        wchar_t key[16], v[TICKET_MAX + 128], *a, *b;
        swprintf_s(key, 16, L"friend%d", i);
        flimcfg_get(key, v, TICKET_MAX + 128);
        if ((a = wcschr(v, L'|')) == NULL || (b = wcschr(a + 1, L'|')) == NULL) continue;
        *a++ = 0; *b++ = 0;
        if (!v[0] || wcslen(v) > FLIM_NAME_MAX || wcslen(a) >= TICKET_MAX || wcslen(b) >= 64) continue;
        wcscpy_s(f[n].name, FLIM_NAME_MAX + 1, v);
        wcscpy_s(f[n].ticket, TICKET_MAX, a);
        wcscpy_s(f[n].pw, 64, b);
        n++;
    }
    return n;
}

static void friends_save(const Friend *f, int n) {
    int i;
    for (i = 0; i < FRIEND_MAX; i++) {
        wchar_t key[16], v[TICKET_MAX + 128];
        swprintf_s(key, 16, L"friend%d", i);
        if (i < n) swprintf_s(v, TICKET_MAX + 128, L"%s|%s|%s", f[i].name, f[i].ticket, f[i].pw);
        flimcfg_set(key, i < n ? v : NULL);
    }
}

// This PC's hosting identity (dumbpipe's key) and session password: made once, so a saved invite keeps
// working. Settings > New invite forgets both.
static void host_identity(wchar_t *secret, wchar_t *pw) {     // secret[65], pw[13]
    flimcfg_get(L"invite_secret", secret, 65);
    flimcfg_get(L"invite_pw", pw, 13);
    if (wcslen(secret) != 64) {
        unsigned char r[32];
        int i;
        if (BCryptGenRandom(NULL, r, sizeof(r), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) ExitProcess(1);
        for (i = 0; i < 32; i++) swprintf_s(secret + 2 * i, 3, L"%02x", r[i]);
        flimcfg_set(L"invite_secret", secret);
    }
    if (wcslen(pw) != 12) { random_key(pw, 12); flimcfg_set(L"invite_pw", pw); }
}

// The newest .flp in `dir` that is newer than *when; `path` and *when are updated.
static void newest_flp(const wchar_t *dir, wchar_t *path, FILETIME *when) {
    wchar_t find[MAX_PATH * 2];
    WIN32_FIND_DATAW f;
    HANDLE h;
    swprintf_s(find, MAX_PATH * 2, L"%s\\*.flp", dir);
    if ((h = FindFirstFileW(find, &f)) == INVALID_HANDLE_VALUE) return;
    do {
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && CompareFileTime(&f.ftLastWriteTime, when) > 0
            && wcslen(dir) + wcslen(f.cFileName) + 2 < MAX_PATH) {
            swprintf_s(path, MAX_PATH, L"%s\\%s", dir, f.cFileName);
            *when = f.ftLastWriteTime;
        }
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

// The newest save FL or Bimba-Multiplayer made by itself, from the last week: what "Recover" opens.
static int newest_backup(wchar_t *path, FILETIME *when) {
    wchar_t dir[MAX_PATH * 2], docs[MAX_PATH], user[MAX_PATH];
    ULARGE_INTEGER t;
    DWORD k;
    GetSystemTimeAsFileTime(when);
    t.LowPart = when->dwLowDateTime; t.HighPart = when->dwHighDateTime;
    t.QuadPart -= 7ull * 24 * 3600 * 10000000ull;
    when->dwLowDateTime = t.LowPart; when->dwHighDateTime = t.HighPart;
    path[0] = 0;
    k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    if (k && k < MAX_PATH - 40) { swprintf_s(dir, MAX_PATH * 2, L"%s\\Documents\\bimba\\backups", user); newest_flp(dir, path, when); }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs))) {
        swprintf_s(dir, MAX_PATH * 2, L"%s\\Image-Line\\FL Studio\\Projects\\Backup", docs);
        newest_flp(dir, path, when);
    }
    return path[0] != 0;
}
