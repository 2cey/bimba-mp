// Auto-update from the host. package.py puts update.manifest + update.sig in the app folder and the host's
// session server hands them out. Nothing is installed unless the key in update_key.h signed the manifest
// and every file has the hash it lists. A manifest is:
//   bimba-update 1          (2: an experimental build, taken only with the setting on)
//   version <number, newer is bigger>
//   <sha256 hex> <path inside the app folder, forward slashes>
#pragma once
#include <winhttp.h>
#include <bcrypt.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "update_key.h"
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

#define UPD_MAX_MANIFEST 65536
#define UPD_MAX_FILE (32u << 20)
#define UPD_MAX_FILES 32
#define UPD_PATH (MAX_PATH * 2)

static int upd_signed(const void *d, size_t n, const void *sig, size_t siglen) {
    BCRYPT_KEY_HANDLE k = NULL;
    BYTE h[32];
    int ok;
    if (siglen != 64 || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)d, (ULONG)n, h, 32)) return 0;
    if (BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, NULL, BCRYPT_ECCPUBLIC_BLOB, &k,
                            (PUCHAR)UPDATE_PUBKEY, sizeof(UPDATE_PUBKEY), 0)) return 0;
    ok = BCryptVerifySignature(k, NULL, h, 32, (PUCHAR)sig, 64, 0) == 0;
    BCryptDestroyKey(k);
    return ok;
}

static int g_updExperimental;          // Settings > Experimental builds

// Copies from before the setting read the "2" header as "nothing newer", so a host's can't reach them.
static int upd_experimental(const char *m) { return !strncmp(m, "bimba-update 2\n", 15); }

static unsigned long long upd_version(const char *m) {
    if (strncmp(m, "bimba-update ", 13) || (m[13] != '1' && m[13] != '2') || strncmp(m + 14, "\nversion ", 9)) return 0;
    return _strtoui64(m + 23, NULL, 10);
}

// The version button's colour. 1: newest (green), 2: behind (yellow), 3: a week or more behind (red).
static int upd_age(unsigned long long mine, unsigned long long newest) {
    return newest <= mine ? 1 : newest - mine < 7 * 86400 ? 2 : 3;
}

static int upd_safe(const char *s) {
    const char *p;
    if (!*s || *s == '/' || *s == '.' || strstr(s, "..") || strstr(s, "//")) return 0;
    for (p = s; *p; p++) if (!isalnum((unsigned char)*p) && !strchr("._-/", *p)) return 0;
    return 1;
}

static void upd_path(const wchar_t *here, const char *name, const wchar_t *suffix, wchar_t *out) {
    wchar_t *p;
    swprintf_s(out, UPD_PATH, L"%s%hs%s", here, name, suffix);
    for (p = out; *p; p++) if (*p == L'/') *p = L'\\';
}

// The whole file, zero-terminated. NULL: missing, unreadable or max bytes and up.
static char *upd_read(const wchar_t *path, size_t max, size_t *len) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER size;
    char *b = NULL;
    DWORD got = 0;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(f, &size) && (unsigned long long)size.QuadPart < max && (b = (char *)malloc((size_t)size.QuadPart + 1)) != NULL) {
        if (!ReadFile(f, b, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart) { free(b); b = NULL; }
        else { b[got] = 0; *len = got; }
    }
    CloseHandle(f);
    return b;
}

static int upd_write(const wchar_t *path, const void *d, size_t n) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD put = 0;
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(f, d, (DWORD)n, &put, NULL) && put == n;
    if (!CloseHandle(f)) ok = 0;
    return ok;
}

// GET /update/<name> from the host (through the local end of the connection). NULL: no such thing, or too big.
static char *upd_get(int port, const char *name, size_t max, size_t *len) {
    HINTERNET s, c = NULL, r = NULL;
    wchar_t path[300];
    DWORD status = 0, size = sizeof(status), got = 0;
    char *b = NULL;
    size_t n = 0;
    int ok = 0;
    swprintf_s(path, 300, L"/update/%hs", name);
    if ((s = WinHttpOpen(L"Bimba-Multiplayer", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0)) == NULL) return NULL;
    WinHttpSetTimeouts(s, 10000, 10000, 20000, 20000);
    if ((c = WinHttpConnect(s, L"127.0.0.1", (INTERNET_PORT)port, 0)) != NULL
        && (r = WinHttpOpenRequest(c, L"GET", path, NULL, NULL, NULL, 0)) != NULL
        && WinHttpSendRequest(r, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(r, NULL)
        && WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL)
        && status == 200 && (b = (char *)malloc(max + 1)) != NULL) {
        while (n < max && WinHttpReadData(r, b + n, (DWORD)(max - n), &got)) {
            if (!got) { ok = 1; break; }
            n += got;
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok) { free(b); return NULL; }
    b[n] = 0;
    *len = n;
    return b;
}

static int upd_has_hash(const void *d, size_t n, const char *hex) {
    BYTE h[32];
    char s[65];
    int i;
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)d, (ULONG)n, h, 32)) return 0;
    for (i = 0; i < 32; i++) sprintf_s(s + i * 2, 3, "%02x", h[i]);
    return !memcmp(s, hex, 64);
}

// The next "<hash> <name>" line; 0 at the end, -1 if it isn't one.
static int upd_next(const char **m, const char **hex, char *name, int cap) {
    const char *p = *m, *e;
    if (!*p) return 0;
    if ((e = strchr(p, '\n')) == NULL || e - p < 66 || p[64] != ' ' || e - p - 65 >= cap) return -1;
    *hex = p;
    memcpy(name, p + 65, e - p - 65);
    name[e - p - 65] = 0;
    *m = e + 1;
    return upd_safe(name) ? 1 : -1;
}

static const char *upd_files(const char *manifest) {
    const char *p = strchr(manifest, '\n');
    p = p ? strchr(p + 1, '\n') : NULL;
    return p ? p + 1 : "";
}

// Old copies an update had to set aside (the running exe can't be deleted until the next start).
static void update_cleanup(const wchar_t *here) {
    wchar_t path[UPD_PATH];
    const char *m, *hex;
    char name[200], *local;
    size_t len;
    upd_path(here, "update.manifest", L"", path);
    if ((local = upd_read(path, UPD_MAX_MANIFEST, &len)) == NULL) return;
    for (m = upd_files(local); upd_next(&m, &hex, name, 200) == 1; ) {
        upd_path(here, name, L".old", path);
        DeleteFileW(path);
    }
    free(local);
}

// Swaps every downloaded <file>.new in; on any failure puts the old files back.
static int upd_swap(const wchar_t *here, char names[][200], int n) {
    wchar_t cur[UPD_PATH], neu[UPD_PATH], old[UPD_PATH];
    int i, had;
    for (i = 0; i < n; i++) {
        upd_path(here, names[i], L"", cur); upd_path(here, names[i], L".new", neu); upd_path(here, names[i], L".old", old);
        had = GetFileAttributesW(cur) != INVALID_FILE_ATTRIBUTES;
        DeleteFileW(old);
        if (had && !MoveFileExW(cur, old, 0)) break;
        if (!MoveFileExW(neu, cur, 0)) { if (had) MoveFileExW(old, cur, 0); break; }
    }
    if (i == n) return 1;
    while (i--) {
        upd_path(here, names[i], L"", cur); upd_path(here, names[i], L".new", neu); upd_path(here, names[i], L".old", old);
        MoveFileExW(cur, neu, MOVEFILE_REPLACE_EXISTING);
        MoveFileExW(old, cur, MOVEFILE_REPLACE_EXISTING);
    }
    return 0;
}

// 1: installed the host's newer build (restart), 0: nothing to do, -1: refused or failed (see why).
static int update_from(int port, const wchar_t *here, wchar_t *why, int whycap) {
    static char names[UPD_MAX_FILES][200];
    wchar_t path[UPD_PATH], tmp[UPD_PATH];
    char name[200], *local = NULL, *remote = NULL, *sig = NULL, *data;
    const char *m, *hex;
    size_t len, mlen = 0, slen = 0;
    int n = 0, i, got, result = 0;

    upd_path(here, "update.manifest", L"", path);
    if ((local = upd_read(path, UPD_MAX_MANIFEST, &len)) == NULL) return 0;          // not a packaged copy
    if ((remote = upd_get(port, "update.manifest", UPD_MAX_MANIFEST, &mlen)) == NULL
        || upd_version(remote) <= upd_version(local)) goto done;                     // the host has nothing newer
    if (upd_experimental(remote) && !g_updExperimental) goto done;
    result = -1;
    if ((sig = upd_get(port, "update.sig", 128, &slen)) == NULL || !upd_signed(remote, mlen, sig, slen)) {
        swprintf_s(why, whycap, L"The host offered an update that isn't signed by Bimba-Multiplayer's key. It was NOT installed.");
        goto done;
    }
    swprintf_s(why, whycap, L"Couldn't install the host's update. Joining with your current version.");
    for (m = upd_files(remote); (got = upd_next(&m, &hex, name, 200)) != 0; ) {
        if (got < 0 || n >= UPD_MAX_FILES) goto fail;
        upd_path(here, name, L"", path);
        if ((data = upd_read(path, UPD_MAX_FILE, &len)) != NULL && upd_has_hash(data, len, hex)) { free(data); continue; }
        free(data);
        if ((data = upd_get(port, name, UPD_MAX_FILE, &len)) == NULL || !upd_has_hash(data, len, hex)) { free(data); goto fail; }
        upd_path(here, name, L".new", tmp);
        if (strchr(name, '/')) {                                                     // one folder deep: server/, fl26/
            wchar_t *slash;
            wcscpy_s(path, UPD_PATH, tmp);
            if ((slash = wcsrchr(path, L'\\')) != NULL) { *slash = 0; CreateDirectoryW(path, NULL); }
        }
        got = upd_write(tmp, data, len);
        free(data);
        strcpy_s(names[n++], 200, name);
        if (!got) goto fail;
    }
    if (!upd_swap(here, names, n)) goto fail;
    // the manifest last: after anything less than a full install, the next join tries again
    upd_path(here, "update.sig", L"", path);
    if (!upd_write(path, sig, slen)) goto done;
    upd_path(here, "update.manifest", L"", path);
    if (!upd_write(path, remote, mlen)) goto done;
    result = 1;
    goto done;
fail:
    for (i = 0; i < n; i++) { upd_path(here, names[i], L".new", tmp); DeleteFileW(tmp); }
done:
    free(local); free(remote); free(sig);
    return result;
}

// While `app` (FL) runs, look for a newer build from the host every `every` ms. It is installed at once but
// applies at the next start (FL has the old engine loaded). Returns once `app` ends: 1 if one was installed.
static int update_watch(HANDLE app, int port, const wchar_t *here, DWORD every, void (*installed)(void)) {
    wchar_t why[256];
    int got = 0;
    while (WaitForSingleObject(app, got ? INFINITE : every) == WAIT_TIMEOUT)      // once: the running exe is set aside
        if (update_from(port, here, why, 256) > 0) {
            got = 1;
            if (installed) installed();
        }
    return got;
}
