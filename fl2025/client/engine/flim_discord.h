// flim_discord.h - the Discord status: project, tempo and who is in the session, over Discord's local pipe.
// Included by flim_engine.c. Off until DISCORD_APP_ID is set. No join button on purpose: a status is
// public, and a join link carries the session password.
#pragma once
#include <time.h>

#define DISCORD_APP_ID "1585424609476481127"      // the application's id from discord.com/developers (public, not a secret)

// JSON-safe, at most 100 bytes, never half a letter.
static void discord_text(char *out, const char *in) {
    int o = 0;
    for (; *in && o < 100; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') out[o++] = '\\';
        if (c >= 32) out[o++] = (char)c;
    }
    if ((*in & 0xC0) == 0x80) {
        while (o && (out[o - 1] & 0xC0) == 0x80) o--;
        if (o) o--;
    }
    out[o] = 0;
}

// The project's file name as people know it: no .flp, no stamp of our session copy.
static void project_title(const char *file, char *out, int cap) {
    char *cut;
    strncpy_s(out, cap, file, _TRUNCATE);
    if ((cut = strrchr(out, '.')) != NULL && !_stricmp(cut, ".flp")) *cut = 0;
    if ((cut = strstr(out, "_bimba_")) != NULL && strlen(cut) == 16) *cut = 0;
    if (!out[0] || !_stricmp(out, "untitled")) strcpy_s(out, cap, "Untitled project");
}

// "<project> - 140 BPM" and "With ...". file: the project's file name ('' = untitled); bpm in thousandths.
static void session_lines(char *line, int cap, char *with, int wcap, const char *file, unsigned bpm, char names[][96],
                          int n, const char *me) {
    char project[256];
    int i;
    project_title(file, project, sizeof(project));
    if (bpm % 1000) sprintf_s(line, cap, "%s - %u.%u BPM", project, bpm / 1000, bpm % 1000 / 100);
    else sprintf_s(line, cap, "%s - %u BPM", project, bpm / 1000);
    with[0] = 0;
    for (i = 0; i < n && i < 9; i++) {
        if (!_stricmp(names[i], me)) continue;
        strcat_s(with, wcap, with[0] ? ", " : "With ");
        strcat_s(with, wcap, names[i]);
    }
    if (!with[0]) strcpy_s(with, wcap, "Working solo");
}

// The SET_ACTIVITY message.
static void discord_activity(char *out, int cap, unsigned pid, const char *file, unsigned bpm, char names[][96], int n,
                             const char *me, long long start) {
    char line[320], with[1024], details[220], state[220];
    session_lines(line, sizeof(line), with, sizeof(with), file, bpm, names, n, me);
    discord_text(details, line);
    discord_text(state, with);
    sprintf_s(out, cap, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"1\",\"args\":{\"pid\":%u,\"activity\":{\"details\":\"%s\","
              "\"state\":\"%s\",\"timestamps\":{\"start\":%lld}}}}", pid, details, state, start);
}

static int discord_send(HANDLE h, int op, const char *json) {
    char frame[1600];
    int len = (int)strlen(json);
    DWORD put = 0;
    if (len > (int)sizeof(frame) - 8) return 0;
    memcpy(frame, &op, 4);
    memcpy(frame + 4, &len, 4);
    memcpy(frame + 8, json, len);
    return WriteFile(h, frame, len + 8, &put, NULL) && put == (DWORD)(len + 8);
}

// A name or caption that can't break the status file's lines.
static void status_field(char *out, int cap, const char *in) {
    int o = 0;
    for (; *in && o < cap - 1; in++)
        if ((unsigned char)*in >= 32 && *in != '|') out[o++] = *in;
    out[o] = 0;
}

// What the app's session window reads. peers: ready-made "peer=name|where" lines.
static void status_text(char *out, int cap, const char *file, unsigned bpm, int online, const char *me,
                        const char *peers, long seq, const char *who, int kind) {
    char project[256], a[256], b[96], c[96];
    int o;
    project_title(file, project, sizeof(project));
    status_field(a, sizeof(a), project);
    status_field(b, sizeof(b), me);
    status_field(c, sizeof(c), who);
    o = sprintf_s(out, cap, "project=%s\r\nbpm=%u.%03u\r\nonline=%d\r\nme=%s\r\n%s", a, bpm / 1000, bpm % 1000,
                  online, b, peers);
    if (seq) sprintf_s(out + o, cap - o, "react=%ld|%s|%d\r\n", seq, c, kind);
}

// One "peer=name|where they are" line per other person in the session.
static void status_peers(char *out, int cap) {
    const char *p = g_peersJson;
    int o = 0, i;
    out[0] = 0;
    EnterCriticalSection(&g_netTextLock);
    while ((p = strstr(p, "\"id\":\"")) != NULL) {
        char id[64] = "", raw[96] = "", name[96], where[200] = "";
        const char *q;
        p += 6;
        q = strchr(p, '"');
        if (!q || q - p >= (int)sizeof(id) || strncmp(q, "\",\"name\":\"", 10)) continue;
        memcpy(id, p, q - p);
        p = q + 10;
        q = strchr(p, '"');
        if (!q || q - p >= (int)sizeof(raw) || !strcmp(id, g_myId)) continue;
        memcpy(raw, p, q - p);
        for (i = 0; i < g_nfocus; i++)
            if (!strcmp(g_focus[i].id, id)) status_field(where, sizeof(where), g_focus[i].where);
        status_field(name, sizeof(name), raw);
        if (o + (int)(strlen(name) + strlen(where)) + 16 < cap) o += sprintf_s(out + o, cap - o, "peer=%s|%s\r\n", name, where);
    }
    LeaveCriticalSection(&g_netTextLock);
}

static void status_write(const char *file, unsigned bpm) {
    static char peers[2048], text[3072];
    char who[96];
    wchar_t tmp[MAX_PATH], path[MAX_PATH + 48];
    int kind;
    long seq;
    FILE *f;
    if (!GetTempPathW(MAX_PATH, tmp)) return;
    swprintf_s(path, MAX_PATH + 48, L"%sbimba_status_%lu.txt", tmp, GetCurrentProcessId());
    peers[0] = 0;
    if (g_ws) status_peers(peers, sizeof(peers));
    EnterCriticalSection(&g_netTextLock);
    strcpy_s(who, sizeof(who), g_reactName);
    kind = g_reactKind;
    seq = g_reactSeq;
    LeaveCriticalSection(&g_netTextLock);
    status_text(text, sizeof(text), file, bpm, g_ws != NULL, g_myName, peers, seq, who, kind);
    if ((f = _wfsopen(path, L"wb", _SH_DENYNO)) == NULL) return;
    fputs(text, f);
    fclose(f);
}

// The window's buttons: one "react <0-3>" or "moment" per line, taken as a whole file.
static void status_commands(void) {
    wchar_t tmp[MAX_PATH], path[MAX_PATH + 48], taken[MAX_PATH + 56];
    char buf[256], *line, *next = NULL;
    size_t n;
    FILE *f;
    if (!GetTempPathW(MAX_PATH, tmp)) return;
    swprintf_s(path, MAX_PATH + 48, L"%sbimba_cmd_%lu.txt", tmp, GetCurrentProcessId());
    swprintf_s(taken, MAX_PATH + 56, L"%s.taken", path);
    if (!MoveFileExW(path, taken, MOVEFILE_REPLACE_EXISTING) || (f = _wfsopen(taken, L"rb", _SH_DENYNO)) == NULL) return;
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    DeleteFileW(taken);
    buf[n] = 0;
    for (line = strtok_s(buf, "\r\n", &next); line; line = strtok_s(NULL, "\r\n", &next)) {
        if (!strncmp(line, "react ", 6) && line[6] >= '0' && line[6] <= '3') {
            char m[64];
            sprintf_s(m, sizeof(m), "{\"t\":\"op\",\"op\":{\"kind\":\"react\",\"k\":%c}}", line[6]);
            logmsg("REACT sending %c%s", line[6], g_ws ? "" : " (not connected)");
            if (g_ws) ws_send(m);
        } else if (!strcmp(line, "moment")) {
            enqueue_unit(T_MOMENT, 0, 1, 0, 0, NULL);
            if (g_ws) ws_send("{\"t\":\"op\",\"op\":{\"kind\":\"moment\"}}");
        }
    }
}

// Throws away Discord's replies. 0 when the pipe is gone.
static int discord_drain(HANDLE h) {
    char buf[512];
    DWORD avail = 0, got;
    for (;;) {
        if (!PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL)) return 0;
        if (!avail) return 1;
        if (!ReadFile(h, buf, min(avail, sizeof(buf)), &got, NULL)) return 0;
    }
}

static DWORD WINAPI discordThread(LPVOID unused) {
    HANDLE h = INVALID_HANDLE_VALUE;
    char last[1536] = "", msg[1536], hello[96], names[9][96], file[MAX_PATH * 3];
    wchar_t cur[MAX_PATH];
    long long start = (long long)time(NULL);
    unsigned tick;
    (void)unused;
    sprintf_s(hello, sizeof(hello), "{\"v\":1,\"client_id\":\"%s\"}", DISCORD_APP_ID);
    for (tick = 0;; tick++) {
        unsigned bpm;
        int i;
        Sleep(250);
        if (!fl_ready()) continue;
        status_commands();
        if (tick % 2) continue;
        fl_ustr(PROJNAME_VA, cur, MAX_PATH);
        file_part(cur, file, sizeof(file));
        bpm = read_value(REC_GLOBAL_FIRST + 5);
        status_write(file, bpm);
        if (!DISCORD_APP_ID[0] || tick % 20) continue;      // Discord allows five updates in 20 s
        {   // Settings > Discord status; closing the pipe takes the status down
            wchar_t off[8];
            flimcfg_get(L"discord", off, 8);
            if (off[0] == L'0') {
                if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); h = INVALID_HANDLE_VALUE; }
                continue;
            }
        }
        if (h == INVALID_HANDLE_VALUE) {
            for (i = 0; i < 10 && h == INVALID_HANDLE_VALUE; i++) {
                char pipe[64];
                sprintf_s(pipe, sizeof(pipe), "\\\\.\\pipe\\discord-ipc-%d", i);
                // identification only: whoever owns the pipe can't act as this user
                h = CreateFileA(pipe, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
            }
            last[0] = 0;
            if (h != INVALID_HANDLE_VALUE && !discord_send(h, 0, hello)) { CloseHandle(h); h = INVALID_HANDLE_VALUE; }
            continue;      // the hello is answered by the next round
        }
        discord_activity(msg, sizeof(msg), GetCurrentProcessId(), file, bpm, names,
                         g_ws ? peer_names(g_peersJson, names, 9) : 0, g_myName, start);
        if (discord_drain(h) && (!strcmp(msg, last) || discord_send(h, 1, msg))) strcpy_s(last, sizeof(last), msg);
        else { CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    }
}
