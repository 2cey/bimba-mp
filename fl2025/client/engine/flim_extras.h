// flim_extras.h - the session log (what happened, in words) and the missing-plugin warning.
// Included into flim_engine.c after the globals it uses (g_myName, g_netState, g_isLeader, flp_walk).
#pragma once

typedef int (*flpev_t)(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end);
static int flp_walk(const unsigned char *d, size_t n, flpev_t cb, void *ctx);

// Lines travel to the host and sit in a text file: no control characters, quotes or backslashes.
static void clean_line(char *s) {
    for (; *s; s++) if ((unsigned char)*s < 32 || *s == '"' || *s == '\\') *s = ' ';
}

static SRWLOCK g_slogLock = SRWLOCK_INIT;
static char g_slogPath[MAX_PATH * 2];

// Appends "time  who: line" to Documents\bimba\logs\session <date> <name>.log
static void slog_write(const char *who, const char *line) {
    SYSTEMTIME t; GetLocalTime(&t);
    AcquireSRWLockExclusive(&g_slogLock);
    if (!g_slogPath[0]) {
        char dir[MAX_PATH];
        DWORD k = GetEnvironmentVariableA("USERPROFILE", dir, MAX_PATH);
        if (k && k < MAX_PATH - 40) {
            strcat_s(dir, MAX_PATH, "\\Documents\\bimba"); CreateDirectoryA(dir, NULL);
            strcat_s(dir, MAX_PATH, "\\logs");             CreateDirectoryA(dir, NULL);
            sprintf_s(g_slogPath, sizeof(g_slogPath), "%s\\session %04d-%02d-%02d %02d.%02d.%02d %lu.log",
                      dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId());
        }
    }
    FILE *f = g_slogPath[0] ? _fsopen(g_slogPath, "a", _SH_DENYNO) : NULL;
    if (f) { fprintf(f, "%02d:%02d:%02d  %s: %s\n", t.wHour, t.wMinute, t.wSecond, who, line); fclose(f); }
    ReleaseSRWLockExclusive(&g_slogLock);
}

// One thing that happened here. A member also sends it to the host, whose file then has both sides.
// shortcut: knob turns are not logged (far too many); add them summed up if ever needed.
static void slog(const char *fmt, ...) {
    static char last[320];
    static DWORD lastAt;
    char s[320];
    int again;
    va_list ap; va_start(ap, fmt); _vsnprintf_s(s, sizeof(s), _TRUNCATE, fmt, ap); va_end(ap);
    clean_line(s);
    AcquireSRWLockExclusive(&g_slogLock);
    again = !strcmp(s, last) && GetTickCount() - lastAt < 60000;    // a knob held on one plugin: one line a minute
    if (!again) { strcpy_s(last, sizeof(last), s); lastAt = GetTickCount(); }
    ReleaseSRWLockExclusive(&g_slogLock);
    if (again) return;
    slog_write(g_myName[0] ? g_myName : "me", s);
    if (g_netState == NET_ON && !g_isLeader) {
        char m[400];
        sprintf_s(m, sizeof(m), "{\"t\":\"log\",\"line\":\"%s\"}", s);
        ws_send(m);
    }
}

// The server strips quotes and backslashes from both fields, so the next quote ends each.
static void slog_from_peer(const char *m) {
    char who[96] = "", line[320] = "";
    const char *p, *e;
    if ((p = strstr(m, "\"from\":\"")) != NULL && (e = strchr(p += 8, '"')) != NULL)
        strncpy_s(who, sizeof(who), p, min((size_t)(e - p), sizeof(who) - 1));
    if ((p = strstr(m, "\"line\":\"")) != NULL && (e = strchr(p += 8, '"')) != NULL)
        strncpy_s(line, sizeof(line), p, min((size_t)(e - p), sizeof(line) - 1));
    clean_line(who); clean_line(line);
    if (who[0] && line[0]) slog_write(who, line);
}

static const char *file_part(const wchar_t *path, char *out, int cap) {
    const wchar_t *s = wcsrchr(path, L'\\');
    out[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, s ? s + 1 : path, -1, out, cap, NULL, NULL);
    return out;
}

// "name":"..." entries of a welcome / presence message's peer list.
static int peer_names(const char *m, char names[][96], int max) {
    const char *p = strstr(m, "\"peers\":["), *e;
    int n = 0;
    while (p && n < max && (p = strstr(p, "\"name\":\"")) != NULL && (e = strchr(p += 8, '"')) != NULL) {
        strncpy_s(names[n], 96, p, min((size_t)(e - p), 95));
        n++;
    }
    return n;
}

// The host notes who came and went (a member would only repeat it).
static void slog_presence(const char *before, const char *after) {
    static char a[9][96], b[9][96];
    int na = peer_names(before, a, 9), nb = peer_names(after, b, 9), i, j;
    if (!g_isLeader) return;
    for (i = 0; i < nb; i++) {
        for (j = 0; j < na && strcmp(a[j], b[i]); j++) {}
        if (j == na) slog("%s joined", b[i]);
    }
    for (j = 0; j < na; j++) {
        for (i = 0; i < nb && strcmp(a[j], b[i]); i++) {}
        if (i == nb) slog("%s left", a[j]);
    }
}

// Someone who wasn't in the list before is in it now: the toolbar bar says so for a moment (everyone sees it).
static void bar_celebrate(const char *before, const char *after) {
    static char a[9][96], b[9][96];
    int na = peer_names(before, a, 9), nb = peer_names(after, b, 9), i, j;
    for (i = 0; na && i < nb; i++) {                                   // na = 0: no list yet, nobody is "new"
        for (j = 0; j < na && strcmp(a[j], b[i]); j++) {}
        if (j < na) continue;
        EnterCriticalSection(&g_netTextLock);
        if (!MultiByteToWideChar(CP_UTF8, 0, b[i], -1, g_joinName, 64)) wcscpy_s(g_joinName, 64, L"A friend");
        g_joinAt = GetTickCount64();
        LeaveCriticalSection(&g_netTextLock);
        if (g_netBar) PostMessageW(g_netBar, WM_FLIM_STATUS, 0, 0);
    }
}

// ---- the plugin inside a saved channel / slot state (.fst = FLP events) ----
typedef struct { char shown[96], internal[96], vst[96], path[520], id[4]; } PlugInfo;   // id: a VST2's own 4 bytes

static int plug_info_cb(void *ctx, int id, const unsigned char *p, size_t n, size_t at, size_t end) {
    PlugInfo *pi = (PlugInfo *)ctx;
    (void)at; (void)end;
    if (id == 201 || id == 203) {                                   // FL's plugin name / the name shown, UTF-16
        char *out = id == 201 ? pi->internal : pi->shown;
        int o = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)p, (int)(n / 2), out, 95, NULL, NULL);
        out[o > 0 ? o : 0] = 0;
    } else if (id == 213 && !strcmp(pi->internal, "Fruity Wrapper")) {  // VST: chunks of id, length, data
        size_t o = 4;
        while (o + 12 <= n) {
            uint32_t chunk; uint64_t len;
            memcpy(&chunk, p + o, 4); memcpy(&len, p + o + 4, 8);
            o += 12;
            if (len > n - o) break;
            if (chunk == 51 && len == 4) memcpy(pi->id, p + o, 4);
            if (chunk == 54) strncpy_s(pi->vst, sizeof(pi->vst), (const char *)p + o, min((size_t)len, sizeof(pi->vst) - 1));
            if (chunk == 55) strncpy_s(pi->path, sizeof(pi->path), (const char *)p + o, min((size_t)len, sizeof(pi->path) - 1));
            o += (size_t)len;
        }
    }
    return 1;
}

static void plug_info(const unsigned char *d, size_t n, PlugInfo *pi) {
    memset(pi, 0, sizeof(*pi));
    flp_walk(d, n, plug_info_cb, pi);
    if (!pi->shown[0]) strcpy_s(pi->shown, sizeof(pi->shown), pi->vst[0] ? pi->vst : pi->internal);   // "" : none named
    clean_line(pi->shown); clean_line(pi->vst);
}

// Looks through FL's plugin database (one .fst per installed plugin) for a VST by its ID or its name. The name
// alone is not enough: the database holds the scanned one ("Electra"), a saved state the loaded one ("ElectraX").
// 1 found, 0 not there, -1 no database to judge by.
static int db_has_vst(const wchar_t *dir, const PlugInfo *want, int depth) {
    wchar_t path[MAX_PATH * 2];
    WIN32_FIND_DATAW f;
    int result = -1;
    swprintf_s(path, MAX_PATH * 2, L"%s\\*", dir);
    HANDLE h = FindFirstFileW(path, &f);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        size_t len = wcslen(f.cFileName);
        if (f.cFileName[0] == L'.' || wcslen(dir) + len + 2 >= MAX_PATH * 2) continue;
        swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, f.cFileName);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            int r = depth < 3 ? db_has_vst(path, want, depth + 1) : -1;
            if (r > result) result = r;
        } else if (len > 4 && !_wcsicmp(f.cFileName + len - 4, L".fst")) {
            unsigned char b[4096];
            DWORD got = 0;
            HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
            if (file == INVALID_HANDLE_VALUE) continue;
            if (ReadFile(file, b, sizeof(b), &got, NULL)) {
                PlugInfo pi;
                plug_info(b, got, &pi);
                if (pi.vst[0]) { if (result < 0) result = 0; if (!_stricmp(pi.vst, want->vst) || (want->id[0] && !memcmp(pi.id, want->id, 4))) result = 1; }
            }
            CloseHandle(file);
        }
    } while (result != 1 && FindNextFileW(h, &f));
    FindClose(h);
    return result;
}

static int vst_missing(const PlugInfo *pi) {
    wchar_t w[520], db[MAX_PATH * 2], docs[MAX_PATH];
    if (!pi->vst[0]) return 0;                                        // FL's own plugins come with FL
    if (pi->path[0] && MultiByteToWideChar(CP_UTF8, 0, pi->path, -1, w, 520) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES)
        return 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs))) return 0;
    swprintf_s(db, MAX_PATH * 2, L"%s\\Image-Line\\FL Studio\\Presets\\Plugin database\\Installed", docs);
    return db_has_vst(db, pi, 0) == 0;
}

// The host's name out of the server's welcome ("id","name","role" per peer). 0 when there is none.
static int leader_name(const char *welcome, wchar_t *out, int cap) {
    const char *p = strstr(welcome, "\"peers\":"), *lead = p ? strstr(p, "\"role\":\"leader\"") : NULL, *name = NULL, *q;
    int n;
    out[0] = 0;
    for (q = p; lead && (q = strstr(q, "\"name\":\"")) != NULL && q < lead; q += 8) name = q + 8;
    if (!name || (q = strchr(name, '"')) == NULL) return 0;
    n = MultiByteToWideChar(CP_UTF8, 0, name, (int)(q - name), out, cap - 1);
    out[n] = 0;
    return n > 0;
}

static DWORD WINAPI missing_box(LPVOID text) {
    skin_box(NULL, (const wchar_t *)text, L"Bimba-Multiplayer", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
    free(text);
    return 0;
}

// A plugin isn't on this PC: tell the others, so whoever added it knows (nope_text).
static void tell_missing(const char *plugin) {
    char esc[200], m[300];
    json_esc(plugin, esc, sizeof(esc));
    sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"nope\",\"plug\":\"%s\"}}", esc);
    ws_send(m);
}

// Someone else's plugin is about to load here: say so, once a plugin, if this PC doesn't have it.
static void warn_if_missing(const PlugInfo *pi) {
    static char seen[64][96];
    static int nseen;
    int i;
    wchar_t name[96], *text;
    for (i = 0; i < nseen; i++) if (!_stricmp(seen[i], pi->vst)) return;
    if (!pi->vst[0] || nseen == 64) return;
    strcpy_s(seen[nseen++], 96, pi->vst);
    if (!vst_missing(pi)) return;
    slog("missing plugin on this PC: %s", pi->vst);
    tell_missing(pi->vst);
    name[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, pi->vst, -1, name, 96);
    text = (wchar_t *)malloc(600 * sizeof(wchar_t));
    if (!text) return;
    swprintf_s(text, 600, L"The session uses a plugin that isn't on this PC:\n\n%s\n\nIt won't make sound here. "
               L"Install it (and let FL find it), then join again.", name);
    HANDLE th = CreateThread(NULL, 0, missing_box, text, 0, NULL);
    if (th) CloseHandle(th); else free(text);
}
