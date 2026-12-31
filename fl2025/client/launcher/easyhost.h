// easyhost.h - Host / Join without typing anything. Hosting runs the relay server (server\*.js, with Node.js)
// beside FL and copies an invite to the clipboard. dumbpipe.exe (n0, no account) carries the connection between
// the two PCs, encrypted: direct where it can, through n0's relays where it can't. No public web address needed.
// The children sit in a job object, so they end when this launcher does (when FL closes).
// The engine is told what to do through its FLIM_* environment variables.
#pragma once
#include <bcrypt.h>
#include <time.h>
#include "flfind.h"
#include "update.h"
#include "ui.h"
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")

#define INVITE_TAG L"Bimba-Multiplayer invite"
#define TICKET_MAX 512
#define CODE_TAG   L"bimba:"                               // what the join page opens
#define LINK_TAG   L"https://2cey.github.io/bimba-join/#"    // what you send (join-page/index.html)
#define KEY_LEN    52

// The one-line invite, <tag><host PC's key>:<password>:<name>. Points at the key; NULL if there is no code.
static const wchar_t *code_key(const wchar_t *text) {
    const wchar_t *p = text ? wcsstr(text, LINK_TAG) : NULL;
    int n = 0;
    if (p) p += wcslen(LINK_TAG);
    else if (text && (p = wcsstr(text, CODE_TAG)) != NULL) p += wcslen(CODE_TAG);
    else return NULL;
    while ((p[n] >= L'a' && p[n] <= L'z') || (p[n] >= L'2' && p[n] <= L'7')) n++;
    return n == KEY_LEN && p[n] == L':' ? p : NULL;
}

// The invite comes from the clipboard and its ticket goes on a command line, so only our own shape passes:
// a code, or the older INVITE_TAG <ticket: lower-case letters and digits> password: <letters and digits>
static int parse_invite(const wchar_t *text, wchar_t *ticket, int tcap, wchar_t *pw, int pcap) {
    const wchar_t *p, *q;
    size_t n = 0;
    if ((p = code_key(text)) != NULL) {
        // dumbpipe's ticket for that key with no address hints: n0's discovery finds the PC
        if (tcap < 64) return 0;
        swprintf_s(ticket, tcap, L"endpointa%.52saa", p);
        q = p + KEY_LEN + 1;
    } else {
        if (!text || (p = wcsstr(text, INVITE_TAG)) == NULL) return 0;
        p += wcslen(INVITE_TAG);
        while (*p == L' ' || *p == L'\r' || *p == L'\n' || *p == L'\t') p++;
        while ((p[n] >= L'a' && p[n] <= L'z') || (p[n] >= L'0' && p[n] <= L'9')) n++;
        if (n < 40 || n >= (size_t)tcap || (p[n] != L' ' && p[n] != L'\r' && p[n] != L'\n')) return 0;
        wcsncpy_s(ticket, tcap, p, n);
        if ((q = wcsstr(p + n, L"password: ")) == NULL) return 0;
        q += 10;
    }
    for (n = 0; iswascii(q[n]) && iswalnum(q[n]) && n < (size_t)pcap - 1; n++) pw[n] = q[n];
    pw[n] = 0;
    return n > 0;
}

#include "friends.h"

// The link to send. A space would end it in a chat window, so names travel with %20.
static void invite_link(wchar_t *out, int cap, const wchar_t *key, const wchar_t *pw, const wchar_t *name) {
    int o = swprintf_s(out, cap, LINK_TAG L"%.52s:%s:", key, pw);
    for (; o > 0 && *name && o < cap - 4; name++)
        if (*name == L' ') { wcscpy_s(out + o, cap - o, L"%20"); o += 3; }
        else { out[o++] = *name; out[o] = 0; }
}

static int clipboard_invite(wchar_t *ticket, int tcap, wchar_t *pw, int pcap, wchar_t *from) {
    from[0] = 0;
    int ok = 0;
    HANDLE h;
    if (!OpenClipboard(NULL)) return 0;
    if ((h = GetClipboardData(CF_UNICODETEXT)) != NULL) {
        const wchar_t *t = (const wchar_t *)GlobalLock(h);
        if (t) { ok = parse_invite(t, ticket, tcap, pw, pcap); if (ok) invite_from(t, from); GlobalUnlock(h); }
    }
    CloseClipboard();
    return ok;
}

static int clipboard_set(const wchar_t *s) {
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
    int ok;
    if (!g) return 0;
    memcpy(GlobalLock(g), s, n);
    GlobalUnlock(g);
    if (!OpenClipboard(NULL)) { GlobalFree(g); return 0; }
    EmptyClipboard();
    ok = SetClipboardData(CF_UNICODETEXT, g) != NULL;
    CloseClipboard();
    if (!ok) GlobalFree(g);
    return ok;
}

static void random_key(wchar_t *out, int n) {
    static const wchar_t abc[] = L"abcdefghjkmnpqrstuvwxyz23456789";   // 31: no 0/o, 1/l/i
    unsigned char r[32];
    int i;
    if (BCryptGenRandom(NULL, r, sizeof(r), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) ExitProcess(1);
    for (i = 0; i < n && i < 32; i++) out[i] = abc[r[i] % 31];
    out[i] = 0;
}

static SOCKET loopback_socket(struct sockaddr_in *a, int port) {
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_port = htons((u_short)port);
    a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
}

static int free_port(void) {
    struct sockaddr_in a;
    int n = sizeof(a), port = 0;
    SOCKET s = loopback_socket(&a, 0);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) == 0 && getsockname(s, (struct sockaddr *)&a, &n) == 0) port = ntohs(a.sin_port);
    closesocket(s);
    return port;
}

static int wait_port(int port, DWORD ms) {
    DWORD t0 = GetTickCount();
    do {
        struct sockaddr_in a;
        SOCKET s = loopback_socket(&a, port);
        int ok = connect(s, (struct sockaddr *)&a, sizeof(a)) == 0;
        closesocket(s);
        if (ok) return 1;
        Sleep(200);
    } while (GetTickCount() - t0 < ms);
    return 0;
}

// The handle is left open on purpose: Windows closes it, and so ends the children, when the launcher exits.
static HANDLE child_job(void) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
    HANDLE job = CreateJobObjectW(NULL, NULL);
    ZeroMemory(&lim, sizeof(lim));
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    return job;
}

// Starts cmd with no window. With `err`, the child's messages come back through a pipe, and it gets NUL to
// read from: dumbpipe quits right away without a usable input.
static int run_hidden(HANDLE job, wchar_t *cmd, const wchar_t *dir, HANDLE *err) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE rd = NULL, wr = NULL, nul = INVALID_HANDLE_VALUE;
    int ok;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    if (err) {
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
        if (!CreatePipe(&rd, &wr, &sa, 0)) return 0;
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = wr;
        nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
        si.hStdInput = nul;
    }
    ok = CreateProcessW(NULL, cmd, NULL, NULL, err != NULL, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, dir, &si, &pi);
    if (wr) CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (ok && !AssignProcessToJobObject(job, pi.hProcess)) { TerminateProcess(pi.hProcess, 1); ok = 0; }
    if (ok) { ResumeThread(pi.hThread); CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    if (err) { if (ok) *err = rd; else CloseHandle(rd); }
    return ok;
}

// The child stops if nobody reads its messages. They are kept in %TEMP%\bimba_dumbpipe.log for bug reports
// (the start, with the key and the ticket, has been read already).
static DWORD WINAPI drain_pipe(LPVOID pipe) {
    wchar_t path[MAX_PATH];
    char b[512];
    DWORD n, w, code;
    HANDLE f;
    GetTempPathW(MAX_PATH - 24, path);
    wcscat_s(path, MAX_PATH, L"bimba_dumbpipe.log");
    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    while (ReadFile((HANDLE)pipe, b, sizeof(b), &n, NULL)) WriteFile(f, b, n, &w, NULL);
    code = GetLastError();
    n = (DWORD)sprintf_s(b, sizeof(b), "-- pipe closed (%lu)\r\n", code);
    WriteFile(f, b, n, &w, NULL);
    CloseHandle(f);
    return 0;
}

// The ticket out of "dumbpipe connect-tcp <ticket>\n"; 0 until the whole line is there.
static int find_ticket(const char *text, wchar_t *out, int cap) {
    const char *p = strstr(text, "connect-tcp ");
    size_t n;
    if (!p) return 0;
    p += 12;
    n = strspn(p, "abcdefghijklmnopqrstuvwxyz0123456789");
    if (n < 40 || n >= (size_t)cap || (p[n] != '\r' && p[n] != '\n')) return 0;
    swprintf_s(out, cap, L"%.*S", (int)n, p);
    return 1;
}

static int read_ticket(HANDLE pipe, wchar_t *out, int cap, DWORD ms) {
    char buf[4096];
    DWORD t0 = GetTickCount(), used = 0, avail, got;
    do {
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL)) return 0;        // the child is gone
        if (avail) {
            if (!ReadFile(pipe, buf + used, sizeof(buf) - 1 - used, &got, NULL)) return 0;
            used += got;
            buf[used] = 0;
            if (find_ticket(buf, out, cap)) return 1;
            if (used >= sizeof(buf) - 1) return 0;
        } else Sleep(100);
    } while (GetTickCount() - t0 < ms);
    return 0;
}

static int tool_path(const wchar_t *here, const wchar_t *name, wchar_t *out) {
    swprintf_s(out, MAX_PATH, L"%s%s", here, name);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

// ---- host takeover ----
// A spare is "<secret: 64 hex>:<key: 52>:<password>", made new for each session and sent to the friends. If the
// host is gone, one friend serves under that secret; the others, and the host once back, find them at <key>.
static int spare_ok(const wchar_t *s) {
    int i, n;
    for (i = 0; i < 64; i++) if (!((s[i] >= L'0' && s[i] <= L'9') || (s[i] >= L'a' && s[i] <= L'f'))) return 0;
    if (s[64] != L':') return 0;
    for (i = 65; i < 65 + KEY_LEN; i++) if (!((s[i] >= L'a' && s[i] <= L'z') || (s[i] >= L'2' && s[i] <= L'7'))) return 0;
    if (s[i++] != L':') return 0;
    for (n = 0; s[i + n] && n <= 32; n++) if (!(iswascii(s[i + n]) && iswalnum(s[i + n]))) return 0;
    return n >= 8 && n <= 32;
}

// The key that belongs to a new secret: dumbpipe prints it when it starts listening.
static int make_spare(const wchar_t *here, const wchar_t *dp, wchar_t *spare, int cap) {
    wchar_t secret[65], pw[25], cmd[1024], ticket[TICKET_MAX];
    unsigned char r[32];
    HANDLE job, err = NULL;
    int i, ok = 0;
    if (BCryptGenRandom(NULL, r, sizeof(r), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return 0;
    for (i = 0; i < 32; i++) swprintf_s(secret + 2 * i, 3, L"%02x", r[i]);
    random_key(pw, 24);
    job = child_job();
    swprintf_s(cmd, 1024, L"\"%s\" listen-tcp --host 127.0.0.1:%d", dp, free_port());
    SetEnvironmentVariableW(L"IROH_SECRET", secret);
    if (run_hidden(job, cmd, here, &err)) {
        ok = read_ticket(err, ticket, TICKET_MAX, 45000) && wcslen(ticket) >= 9 + KEY_LEN;
        CloseHandle(err);
    }
    SetEnvironmentVariableW(L"IROH_SECRET", NULL);
    CloseHandle(job);                                        // ends that listener
    if (ok) swprintf_s(spare, cap, L"%s:%.52s:%s", secret, ticket + 9, pw);
    return ok && spare_ok(spare);
}

static int join_start_easy(const wchar_t *here, const wchar_t *ticket, const wchar_t *pw, int update, const wchar_t *friendName,
                           wchar_t *why, int whycap);
static int g_rejoined = 0;             // Host was pressed, but a friend has the session now: we joined them

// The host comes back: the engine saved "<key>:<password>:<when>" once a friend had the spare.
static int rejoin(const wchar_t *here) {
    wchar_t saved[128], ticket[TICKET_MAX], why[256], *pw, *when;
    flimcfg_get(L"rejoin", saved, 128);
    if (wcslen(saved) < KEY_LEN + 2 || saved[KEY_LEN] != L':') return 0;
    saved[KEY_LEN] = 0;
    pw = saved + KEY_LEN + 1;
    if (!(when = wcschr(pw, L':'))) return 0;
    *when++ = 0;
    if (wcsspn(saved, L"abcdefghijklmnopqrstuvwxyz234567") != KEY_LEN) return 0;
    unsigned long long age = (unsigned long long)time(NULL) - _wcstoui64(when, NULL, 10);
    if (age > 12 * 3600) return 0;
    swprintf_s(ticket, TICKET_MAX, L"endpointa%saa", saved);
    if (join_start_easy(here, ticket, pw, 0, L"The new host", why, 256) == 1) {
        // Older relays only report liveness. Never let a stale takeover redirect every Host click.
        flimcfg_set(L"rejoin", NULL);
        return 1;
    }
    if (age > 600) flimcfg_set(L"rejoin", NULL);             // nobody took over (young: they may still be starting)
    return 0;
}

// Starts server + dumbpipe and sets the engine's environment. `invite` stays empty if dumbpipe didn't come up.
static wchar_t g_askDir[MAX_PATH];     // where the server asks who to let in ("" = everyone with the invite)

static int host_start_easy(const wchar_t *here, wchar_t *invite, int cap, wchar_t *why, int whycap) {
    wchar_t node[MAX_PATH], dp[MAX_PATH], js[MAX_PATH * 2], ticket[TICKET_MAX];
    wchar_t cmd[2048], owner[33], pw[33], num[16], addr[32], secret[65], me[128];
    HANDLE job, err = NULL;
    WSADATA wd;
    int port;
    wchar_t spare[200] = L"", use[200] = L"";
    invite[0] = 0;
    GetEnvironmentVariableW(L"FLIM_SPARE_USE", use, 200);     // taking over from a host who is gone
    SetEnvironmentVariableW(L"FLIM_SPARE_USE", NULL);
    SetEnvironmentVariableW(L"FLIM_SPARE", NULL);
    if (use[0] && !spare_ok(use)) { swprintf_s(why, whycap, L"Couldn't take over the session."); return 0; }
    g_rejoined = 0;
    if (!use[0] && rejoin(here)) {
        SetEnvironmentVariableW(L"FLIM_OWNER_KEY", NULL);
        g_rejoined = 1;
        return 1;
    }
    if (!tool_path(here, L"node.exe", node) && !SearchPathW(NULL, L"node.exe", NULL, MAX_PATH, node, NULL)) {
        swprintf_s(why, whycap, L"Hosting needs Node.js (node.exe) on this PC. Get it from nodejs.org."); return 0;
    }
    swprintf_s(js, MAX_PATH * 2, L"%sserver\\server.js", here);
    if (GetFileAttributesW(js) == INVALID_FILE_ATTRIBUTES) { swprintf_s(why, whycap, L"server\\server.js is not next to the app."); return 0; }
    WSAStartup(MAKEWORD(2, 2), &wd);
    port = free_port();
    random_key(owner, 24);
    host_identity(secret, pw);
    if (use[0]) {                                              // serve under the spare the friends know
        wcsncpy_s(secret, 65, use, 64);
        wcscpy_s(pw, 33, use + 65 + KEY_LEN + 1);
    }
    if (GetEnvironmentVariableW(L"FLIM_NAME", me, 128) == 0) flimcfg_get(L"name", me, 128);
    SetEnvironmentVariableW(L"FLIM_LOG_NAME", NULL);
    job = child_job();

    swprintf_s(num, 16, L"%d", port);
    SetEnvironmentVariableW(L"PORT", num);
    SetEnvironmentVariableW(L"FLIM_BIND", L"127.0.0.1");        // only dumbpipe reaches it: no firewall prompt
    SetEnvironmentVariableW(L"FLIM_PASSWORD", owner);           // the server's: only our FL may open the session
    SetEnvironmentVariableW(L"FLIM_PUBLIC", NULL);
    SetEnvironmentVariableW(L"FLIM_OWNER_KEY", NULL);
    SetEnvironmentVariableW(L"FLIM_UPDATE_DIR", here);           // joiners with an older build get ours
    {   // Settings > let friends in without asking
        wchar_t open[8], tmp[MAX_PATH];
        flimcfg_get(L"open_door", open, 8);
        GetTempPathW(MAX_PATH, tmp);
        if (open[0] != L'1' && !use[0]) {                     // taking over: only friends already in have the password
            swprintf_s(g_askDir, MAX_PATH, L"%sbimba-ask-%lu", tmp, GetCurrentProcessId());
            CreateDirectoryW(g_askDir, NULL);
            SetEnvironmentVariableW(L"FLIM_ASK_DIR", g_askDir);
        }
    }
    swprintf_s(cmd, 2048, L"\"%s\" \"%s\"", node, js);
    if (!run_hidden(job, cmd, here, NULL) || !wait_port(port, 15000)) { swprintf_s(why, whycap, L"The server didn't start."); return 0; }
    SetEnvironmentVariableW(L"PORT", NULL);
    SetEnvironmentVariableW(L"FLIM_BIND", NULL);
    SetEnvironmentVariableW(L"FLIM_UPDATE_DIR", NULL);
    SetEnvironmentVariableW(L"FLIM_ASK_DIR", NULL);

    if (tool_path(here, L"dumbpipe.exe", dp)) {
        swprintf_s(cmd, 2048, L"\"%s\" listen-tcp --host 127.0.0.1:%d", dp, port);
        SetEnvironmentVariableW(L"IROH_SECRET", secret);       // same identity every time: the invite stays good
        int up = run_hidden(job, cmd, here, &err);
        SetEnvironmentVariableW(L"IROH_SECRET", NULL);         // FL must not inherit it
        if (up) {
            if (read_ticket(err, ticket, TICKET_MAX, 45000))
                invite_link(invite, cap, ticket + 9, pw, me),     // past "endpoint" "a": the key
                SetEnvironmentVariableW(L"FLIM_INVITE", invite);   // for the engine's popup
            CloseHandle(CreateThread(NULL, 0, drain_pipe, err, 0, NULL));
        }
        if (make_spare(here, dp, spare, 200)) SetEnvironmentVariableW(L"FLIM_SPARE", spare);
    }
    if (use[0] && !invite[0]) { swprintf_s(why, whycap, L"Couldn't take over: no internet connection."); return 0; }

    swprintf_s(addr, 32, L"127.0.0.1:%d", port);
    SetEnvironmentVariableW(L"FLIM_AUTOCONNECT", addr);
    SetEnvironmentVariableW(L"FLIM_HOST", L"1");
    SetEnvironmentVariableW(L"FLIM_OWNER_KEY", owner);
    SetEnvironmentVariableW(L"FLIM_PASSWORD", pw);
    return 1;
}

// Is a Bimba-Multiplayer server at the other end of the local door?
static int server_probe(int port, int needSession) {
    wchar_t state[16] = L"";
    DWORD bytes = sizeof(state);
    HINTERNET s, c = NULL, r = NULL;
    DWORD status = 0, size = sizeof(status);
    if ((s = WinHttpOpen(L"Bimba-Multiplayer", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0)) == NULL) return 0;
    WinHttpSetTimeouts(s, 10000, 10000, 20000, 20000);
    if ((c = WinHttpConnect(s, L"127.0.0.1", (INTERNET_PORT)port, 0)) != NULL
        && (r = WinHttpOpenRequest(c, L"GET", L"/health", NULL, NULL, NULL, 0)) != NULL
        && WinHttpSendRequest(r, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(r, NULL)) {
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
        if (needSession && status == 200) {
            if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, L"X-Bimba-Session", state, &bytes, NULL)) {
                if (wcscmp(state, L"live")) status = 0;
            } else if (GetLastError() != ERROR_WINHTTP_HEADER_NOT_FOUND) status = 0;
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return status == 200;
}

static int server_answers(int port) { return server_probe(port, 0); }

// Opens a local door to the friend's PC and points the engine at it.
// 1: ready, 2: installed the host's newer build first (restart the app), 0: failed.
static int g_joinPort;          // the local end of the connection to the host, once joining

// `friendName` (a saved friend, else NULL): check that they are hosting before FL opens.
static int join_start_easy(const wchar_t *here, const wchar_t *ticket, const wchar_t *pw, int update, const wchar_t *friendName,
                           wchar_t *why, int whycap) {
    wchar_t dp[MAX_PATH], cmd[2048], addr[48];
    HANDLE err = NULL;
    WSADATA wd;
    int port;
    if (!tool_path(here, L"dumbpipe.exe", dp)) { swprintf_s(why, whycap, L"dumbpipe.exe is not next to the app."); return 0; }
    WSAStartup(MAKEWORD(2, 2), &wd);
    port = free_port();
    swprintf_s(cmd, 2048, L"\"%s\" connect-tcp --addr 127.0.0.1:%d %s", dp, port, ticket);
    if (!run_hidden(child_job(), cmd, here, &err)) { swprintf_s(why, whycap, L"dumbpipe didn't start."); return 0; }
    CloseHandle(CreateThread(NULL, 0, drain_pipe, err, 0, NULL));
    if (!wait_port(port, 20000)) { swprintf_s(why, whycap, L"Couldn't use that invite. Ask your friend for a new one."); return 0; }
    g_joinPort = port;
    if (friendName && !server_probe(port, 1)) {
        swprintf_s(why, whycap, L"%s isn't hosting right now (or changed their invite).", friendName);
        return 0;
    }
    if (update) {
        int u = update_from(port, here, why, whycap);
        if (u > 0) return 2;
        if (u < 0) skin_box(NULL, why, L"Bimba-Multiplayer", MB_OK | MB_ICONWARNING | MB_TOPMOST);
    }
    swprintf_s(addr, 48, L"127.0.0.1:%d/01", port);
    SetEnvironmentVariableW(L"FLIM_AUTOCONNECT", addr);
    SetEnvironmentVariableW(L"FLIM_PASSWORD", pw);
    SetEnvironmentVariableW(L"FLIM_HOST", NULL);
    return 1;
}

// The signed update from the encrypted copy on GitHub. cloud.js serves it on a local port, so update.h checks
// it like a host's. Returns the port (0: can't); closing *job ends it.
static int cloud_serve(const wchar_t *here, HANDLE *job) {
    wchar_t node[MAX_PATH], js[MAX_PATH * 2], cmd[2048];
    WSADATA wd;
    int port;
    *job = NULL;
    swprintf_s(js, MAX_PATH * 2, L"%scloud.js", here);
    if (GetFileAttributesW(js) == INVALID_FILE_ATTRIBUTES) return 0;
    if (!tool_path(here, L"node.exe", node) && !SearchPathW(NULL, L"node.exe", NULL, MAX_PATH, node, NULL)) return 0;
    WSAStartup(MAKEWORD(2, 2), &wd);
    port = free_port();
    *job = child_job();
    swprintf_s(cmd, 2048, L"\"%s\" \"%s\" serve %d%s", node, js, port, g_updExperimental ? L" experimental" : L"");
    return run_hidden(*job, cmd, here, NULL) && wait_port(port, 5000) ? port : 0;
}

static UiVersion g_ver;
static wchar_t g_verHere[MAX_PATH];

static int g_verExp;                   // this copy is an experimental build

// This copy's version from its update.manifest: 0 when it isn't a packaged copy.
static unsigned long long version_mine(void) {
    wchar_t path[UPD_PATH];
    size_t len;
    char *m;
    unsigned long long v;
    upd_path(g_verHere, "update.manifest", L"", path);
    if ((m = upd_read(path, UPD_MAX_MANIFEST, &len)) == NULL) return 0;
    v = upd_version(m);
    g_verExp = upd_experimental(m);
    free(m);
    return v;
}

// Looks only: nothing is downloaded but the list of files, until the button is pressed.
static DWORD WINAPI version_check(LPVOID p) {
    HANDLE job;
    size_t len;
    int was = g_updExperimental;
    int port = cloud_serve(g_verHere, &job);
    char *m = port ? upd_get(port, "update.manifest", UPD_MAX_MANIFEST, &len) : NULL;
    (void)p;
    if (m && upd_version(m) && was == g_updExperimental) InterlockedCompareExchange(&g_ver.state, upd_age(version_mine(), upd_version(m)), VER_UNKNOWN);
    free(m);
    if (job) CloseHandle(job);
    return 0;
}

static DWORD WINAPI version_install(LPVOID p) {
    wchar_t why[256];
    HANDLE job;
    int port = cloud_serve(g_verHere, &job);
    int ok = port && update_from(port, g_verHere, why, 256) > 0;
    (void)p;
    if (job) CloseHandle(job);
    InterlockedExchange(&g_ver.state, ok ? VER_DONE : VER_FAILED);
    return 0;
}

static void version_thread(LPTHREAD_START_ROUTINE f) {
    HANDLE t = CreateThread(NULL, 0, f, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_ver.state, VER_FAILED);
}
static void version_click(void) { version_thread(version_install); }

// The start screen's experimental switch: remember it, and look again at the other channel.
static void version_channel(int experimental) {
    flimcfg_set(L"experimental", experimental ? L"1" : NULL);
    g_updExperimental = experimental;
    InterlockedExchange(&g_ver.state, VER_UNKNOWN);
    version_thread(version_check);
}

// Sets up the version button and checks in the background. A dev build (no manifest) has no button.
static void version_start(const wchar_t *here) {
    unsigned long long mine;
    time_t when;
    struct tm t;
    wcscpy_s(g_verHere, MAX_PATH, here);
    if (!(mine = version_mine())) return;
    when = (time_t)mine;
    if (localtime_s(&t, &when)) return;
    wcsftime(g_ver.label, 32, L"v%y.%m.%d", &t);
    if (g_verExp) wcscat_s(g_ver.label, 32, L" exp");
    g_ver.update = version_click;
    if (g_updExperimental) { g_ver.channel = version_channel; g_ver.experimental = 1; }
    version_thread(version_check);
}

// *sel gets the index of the FL Studio chosen on the start screen (ui.cpp).
static int pick_dialog(const wchar_t *invited /* who the copied invite is from; NULL: none copied */, const FlInstall *fl, int nfl, const wchar_t *name, int *sel,
                       const Friend *friends, int nfriends, int reports) {
    static wchar_t label[FL_MAX_FOUND][128], fr[FRIEND_MAX][120], rec[MAX_PATH + 80], add[120];
    const wchar_t *labels[FL_MAX_FOUND];
    UiChoice c[FRIEND_MAX + 6];
    wchar_t last[MAX_PATH];
    FILETIME when, local;
    SYSTEMTIME st;
    int i, n = 0, got;
#define CHOICE(i, t, s) (c[n].id = (i), c[n].title = (t), c[n++].sub = (s))
    CHOICE(PICK_HOST, L"Host a session", L"Copies your invite: send it to a friend once");
    if (invited) {
        swprintf_s(add, 120, L"Add %s and join", invited[0] ? invited : L"this friend");
        CHOICE(PICK_JOIN, add, L"Invite copied. They see a log of what you do");
    } else CHOICE(PICK_JOIN, L"Add a friend", L"Copy the invite they sent you, then click here");
    for (i = 0; i < nfriends; i++) {
        swprintf_s(fr[i], 120, L"Join %s", friends[i].name);
        CHOICE(PICK_FRIEND + i, fr[i], L"They see a log of what you do");
    }
    if (newest_backup(last, &when) && FileTimeToLocalFileTime(&when, &local) && FileTimeToSystemTime(&local, &st)) {
        swprintf_s(rec, MAX_PATH + 80, L"Hosts and opens %s (%02d/%02d %02d:%02d)",
                   wcsrchr(last, L'\\') + 1, st.wMonth, st.wDay, st.wHour, st.wMinute);
        CHOICE(PICK_RECOVER, L"Recover after a crash", rec);
    }
    CHOICE(PICK_OPEN, L"Just open FL", L"Use the buttons in its toolbar");
    CHOICE(PICK_SETUP, L"Settings", L"Name, Discord, FL folder");
    if (reports) CHOICE(PICK_REPORT, L"Send a problem report", L"Sends the logs now, or turns automatic logs on or off");
#undef CHOICE
    for (i = 0; i < nfl; i++) {
        swprintf_s(label[i], 128, L"FL Studio %u  (%s)%s", 2000 + fl[i].v[0], fl[i].ver,
                   fl[i].support == FL_UNSUPPORTED ? L"  - not supported yet"
                   : fl[i].support == FL_UNTESTED ? L"  - newer than tested" : L"");
        labels[i] = label[i];
    }
    got = ui_start(c, n, invited ? PICK_JOIN : PICK_HOST, labels, nfl, sel, name, g_ver.label[0] ? &g_ver : NULL);
    return got < 0 ? PICK_OPEN : got;
}
