// session_window.h - reads what the engine writes for the session window (ui.cpp): the status file and the
// session log. Names, project names and log text come from other people: every copy here is bounded.
// Included by ui.cpp and dev/harness/t_window.c.
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SESSION_TAIL  16000   // most bytes of the status file that are read
#define SESSION_PEERS 16
#define SESSION_LINE  512     // most bytes of one log line

typedef struct { wchar_t name[64], doing[128]; } SessionPeer;
typedef struct {
    wchar_t project[160], me[64];
    float bpm;
    int online, npeers;
    SessionPeer peer[SESSION_PEERS];
    int reactSeq, reactKind;             // seq 0: nobody has reacted yet
    wchar_t reactName[64];
} SessionStatus;
typedef struct { wchar_t time[6], who[64], text[400]; int change; } SessionLine;

// Up to the last `cap` bytes of a UTF-8 file as text, from a whole line on. "" when there is no file.
static void session_read(const wchar_t *path, wchar_t *out, int cap) {
    char raw[SESSION_TAIL + 1], *from = raw;
    DWORD got = 0, size;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    out[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return;
    size = GetFileSize(f, NULL);
    if (size > SESSION_TAIL) SetFilePointer(f, size - SESSION_TAIL, NULL, FILE_BEGIN);
    ReadFile(f, raw, SESSION_TAIL, &got, NULL);
    CloseHandle(f);
    raw[got] = 0;
    if (size > SESSION_TAIL && (from = strchr(raw, '\n')) != NULL) from++;
    if (!from) from = raw;
    out[MultiByteToWideChar(CP_UTF8, 0, from, (int)strlen(from), out, cap - 1)] = 0;
}

// The newest "session ... <pid>.log" in `dir`. "" when there is none yet.
static void session_log_path(const wchar_t *dir, DWORD pid, wchar_t *out, int cap) {
    wchar_t find[MAX_PATH * 2];
    WIN32_FIND_DATAW f;
    FILETIME newest = { 0, 0 };
    HANDLE h;
    out[0] = 0;
    swprintf_s(find, MAX_PATH * 2, L"%s\\session * %lu.log", dir, pid);
    if ((h = FindFirstFileW(find, &f)) == INVALID_HANDLE_VALUE) return;
    do {
        if (CompareFileTime(&f.ftLastWriteTime, &newest) > 0 && (int)(wcslen(dir) + wcslen(f.cFileName)) + 2 < cap) {
            newest = f.ftLastWriteTime;
            swprintf_s(out, cap, L"%s\\%s", dir, f.cFileName);
        }
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

static void session_folder(wchar_t *out, int cap) {
    wchar_t user[MAX_PATH];
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    out[0] = 0;
    if (k && k < MAX_PATH) swprintf_s(out, cap, L"%s\\Documents\\bimba", user);
}

// Copies up to `n` characters. Control characters become spaces; the ones that reorder text are left out.
static void session_copy(wchar_t *out, int cap, const wchar_t *s, size_t n) {
    int o = 0;
    for (; n && *s && o < cap - 1; s++, n--) {
        if ((*s >= 0x202a && *s <= 0x202e) || (*s >= 0x2066 && *s <= 0x2069) || *s == 0x200e || *s == 0x200f) continue;
        out[o++] = *s < 32 || *s == 127 ? L' ' : *s;
    }
    out[o] = 0;
}

// Only whole lines count, so a file caught half written gives 0 (as does one with no online= line).
static int session_status(const wchar_t *text, SessionStatus *s) {
    const wchar_t *p, *e, *v, *bar, *last;
    int whole = 0;
    ZeroMemory(s, sizeof(*s));
    for (p = text; (e = wcschr(p, L'\n')) != NULL; p = e + 1) {
        size_t n = (size_t)(e - p);
        if (n && p[n - 1] == L'\r') n--;
        if ((v = wmemchr(p, L'=', n)) == NULL) continue;
        v++;
        n -= (size_t)(v - p);
#define SESSION_KEY(k) (!wcsncmp(p, k L"=", sizeof(k L"=") / sizeof(wchar_t) - 1))
        if (SESSION_KEY(L"project")) session_copy(s->project, 160, v, n);
        else if (SESSION_KEY(L"bpm")) { s->bpm = (float)_wtof(v); if (!(s->bpm >= 10 && s->bpm <= 999)) s->bpm = 0; }
        else if (SESSION_KEY(L"online")) { s->online = *v == L'1'; whole = 1; }
        else if (SESSION_KEY(L"me")) session_copy(s->me, 64, v, n);
        else if (SESSION_KEY(L"peer") && s->npeers < SESSION_PEERS) {
            SessionPeer *q = &s->peer[s->npeers];
            bar = wmemchr(v, L'|', n);
            session_copy(q->name, 64, v, bar ? (size_t)(bar - v) : n);
            if (bar) session_copy(q->doing, 128, bar + 1, n - (size_t)(bar + 1 - v));
            if (q->name[0]) s->npeers++;
        } else if (SESSION_KEY(L"react") && (bar = wmemchr(v, L'|', n)) != NULL) {
            for (last = v + n - 1; *last != L'|'; last--) {}
            if (last <= bar || last[1] < L'0' || last[1] > L'3' || last + 2 != v + n) continue;
            s->reactSeq = _wtoi(v);
            s->reactKind = last[1] - L'0';
            session_copy(s->reactName, 64, bar + 1, (size_t)(last - bar - 1));
        }
    }
    return whole;
}

// One log line, "HH:MM:SS  name: text" (`n` bytes of UTF-8, no line end). 0 when it is something else.
static int session_line(const char *raw, int n, SessionLine *l) {
    static const wchar_t *const verb[] = { L"edited ", L"changed ", L"added ", L"removed ", L"moved " };
    wchar_t s[SESSION_LINE + 1], *who, *sep;
    int i;
    ZeroMemory(l, sizeof(*l));
    while (n && (raw[n - 1] == '\r' || raw[n - 1] == ' ')) n--;
    if (n > SESSION_LINE) n = SESSION_LINE;
    s[n ? MultiByteToWideChar(CP_UTF8, 0, raw, n, s, SESSION_LINE) : 0] = 0;
    if (wcslen(s) < 12 || s[2] != L':' || s[5] != L':' || s[8] != L' ') return 0;
    session_copy(l->time, 6, s, 5);
    for (who = s + 9; *who == L' '; who++) {}
    if ((sep = wcsstr(who, L": ")) == NULL || sep == who) return 0;
    session_copy(l->who, 64, who, (size_t)(sep - who));
    session_copy(l->text, 400, sep + 2, 399);
    for (i = 0; i < (int)(sizeof(verb) / sizeof(verb[0])); i++)
        if (!wcsncmp(l->text, verb[i], wcslen(verb[i]))) l->change = 1;
    return l->text[0] != 0;
}

// ---- "Session Wrapped": what the card after a session shows ----
#define RECAP_PEOPLE 6
typedef struct {
    wchar_t project[160], me[64];
    int minutes, reactions, host, n;
    struct { wchar_t name[64]; int count; unsigned color; } p[RECAP_PEOPLE];
} SessionRecap;

static int recap_total(const SessionRecap *r) {
    int i, t = 0;
    for (i = 0; i < r->n; i++) t += r->p[i].count;
    return t;
}
// A card only for a real session: company, a few changes, more than a quick test.
static int recap_worth(const SessionRecap *r) { return r->n >= 2 && recap_total(r) >= 5 && r->minutes >= 2; }

// Lines of "project=", "me=", "minutes=", "reactions=", "host=" and "p=<changes>|<colour>|<name>".
static int recap_parse(const wchar_t *text, SessionRecap *r) {
    const wchar_t *s = text, *e;
    wchar_t line[256], *end;
    memset(r, 0, sizeof(*r));
    for (; *s; s = *e ? e + 1 : e) {
        size_t len;
        for (e = s; *e && *e != L'\n'; e++) {}
        len = (size_t)(e - s) < 255 ? (size_t)(e - s) : 255;
        memcpy(line, s, len * sizeof(wchar_t));
        if (len && line[len - 1] == L'\r') len--;
        line[len] = 0;
        if (!wcsncmp(line, L"project=", 8)) wcsncpy_s(r->project, 160, line + 8, _TRUNCATE);
        else if (!wcsncmp(line, L"me=", 3)) wcsncpy_s(r->me, 64, line + 3, _TRUNCATE);
        else if (!wcsncmp(line, L"minutes=", 8)) r->minutes = (int)wcstoul(line + 8, NULL, 10) % 100000;
        else if (!wcsncmp(line, L"reactions=", 10)) r->reactions = (int)wcstoul(line + 10, NULL, 10) % 100000;
        else if (!wcsncmp(line, L"host=", 5)) r->host = line[5] == L'1';
        else if (!wcsncmp(line, L"p=", 2) && r->n < RECAP_PEOPLE) {
            int count = (int)wcstoul(line + 2, &end, 10) % 100000;
            unsigned color;
            if (*end != L'|') continue;
            color = (unsigned)wcstoul(end + 1, &end, 16) & 0xffffff;
            if (*end != L'|' || !end[1]) continue;
            r->p[r->n].count = count;
            r->p[r->n].color = color;
            wcsncpy_s(r->p[r->n].name, 64, end + 1, _TRUNCATE);
            r->n++;
        }
    }
    return r->n > 0;
}
