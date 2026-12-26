// Offline test of what the session window reads. build.bat, then t_window.exe: prints OK.
// To look at the windows (nothing real is started):
//   t_window.exe <seconds>              the session window as a host, with a made-up session
//   t_window.exe <seconds> alone|wait|gone   nobody there / FL still starting / connection lost
//   t_window.exe <seconds> start [n] [v] [x] the start screen with n friends (v: VER_* for the version button,
//                                       x: with the experimental switch); prints the pick
//   t_window.exe 0 update <app folder\\>  checks and installs from that packaged copy\'s cloud.js; prints the states
//   t_window.exe 0 settings             the settings window (close it yourself); nothing is saved
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <share.h>
#include "../../launcher/easyhost.h"
#include "../../launcher/session_window.h"

static wchar_t g_status[MAX_PATH], g_cmd[MAX_PATH], g_log[MAX_PATH * 2];
static const wchar_t *g_mode = L"";
static int g_secs;

static void put(const wchar_t *path, const char *s, const wchar_t *mode) {
    FILE *f = _wfsopen(path, mode, _SH_DENYNO);
    if (f) { fputs(s, f); fclose(f); }
}

static int test(void) {
    static SessionStatus s;
    static SessionLine l;
    static wchar_t big[SESSION_TAIL + 1];
    static char raw[SESSION_LINE * 3];
    int ok, i;
    ok = session_status(L"project=a=b|c.flp\r\nbpm=140.500\r\nonline=1\r\nme=rio\r\npeer=nova|Mixer - Insert 5\r\npeer=kai|\r\n"
                        L"peer=|x\r\nreact=12|nova|3\r\njunk\r\n=\r\n", &s)
        && !wcscmp(s.project, L"a=b|c.flp") && s.bpm == 140.5f && s.online && !wcscmp(s.me, L"rio") && s.npeers == 2
        && !wcscmp(s.peer[0].doing, L"Mixer - Insert 5") && !wcscmp(s.peer[1].name, L"kai") && !s.peer[1].doing[0]
        && s.reactSeq == 12 && s.reactKind == 3 && !wcscmp(s.reactName, L"nova");
    ok = ok && !session_status(L"", &s) && !session_status(L"untitled - 140 BPM\r\nWith nova", &s) && !session_status(L"project=x\r\nonline=1", &s);
    ok = ok && session_status(L"online=1\nbpm=nan\nreact=1|a|9\nreact=1|a|\nreact=|\nreact=1\n", &s) && !s.bpm && !s.reactSeq;
    for (i = 0; i < SESSION_TAIL; i++) big[i] = L'\x4e00';                   // one endless name, then too many people
    memcpy(big, L"online=1\npeer=", 14 * sizeof(wchar_t));
    big[SESSION_TAIL - 1] = L'\n';
    ok = ok && session_status(big, &s) && wcslen(s.peer[0].name) == 63;
    for (wcscpy_s(big, SESSION_TAIL, L"online=1\n"), i = 0; i < 40; i++) wcscat_s(big, SESSION_TAIL, L"peer=a|b\n");
    ok = ok && session_status(big, &s) && s.npeers == SESSION_PEERS;
#define LINE(t) session_line(t, (int)strlen(t), &l)
    ok = ok && LINE("00:07:06  rio: edited notes in pattern 3\r") && !wcscmp(l.time, L"00:07") && !wcscmp(l.who, L"rio")
        && !wcscmp(l.text, L"edited notes in pattern 3") && l.change;
    ok = ok && LINE("00:07:06  rio: nova joined") && !l.change && LINE("00:07:06  a: added Serum: 2 on channel 1") && l.change && !wcscmp(l.who, L"a");
    ok = ok && !LINE("") && !LINE("00:07:06") && !LINE("00:07:06  nobody") && !LINE("00:07:06  : x") && !LINE("\xff\xfe\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff");
    memset(raw, 'x', sizeof(raw));
    memcpy(raw, "00:07:06  ", 10);
    memcpy(raw + 300, ": ", 2);
    ok = ok && session_line(raw, sizeof(raw), &l) && wcslen(l.who) == 63 && wcslen(l.text) < 400;
    {   // the card after a session
        static SessionRecap r;
        ok = ok && recap_parse(L"project=a.flp\r\nme=rio\r\nminutes=12\r\nreactions=3\r\nhost=1\r\np=40|b04dff|rio\r\np=9|4fd8ff|nova|x\r\np=|zz\r\np=1|ff0000|\r\n", &r)
            && r.n == 2 && !wcscmp(r.me, L"rio") && r.host && r.minutes == 12 && recap_total(&r) == 49 && !wcscmp(r.p[1].name, L"nova|x") && r.p[1].color == 0x4fd8ff && recap_worth(&r);
        ok = ok && !recap_parse(L"", &r) && !recap_worth(&r);
        ok = ok && recap_parse(L"minutes=30\np=50|1|solo\n", &r) && !recap_worth(&r);          // alone: no card
    }
    ok = ok && upd_age(100, 100) == VER_CURRENT && upd_age(200, 100) == VER_CURRENT && upd_age(100, 101) == VER_OLD
        && upd_age(100, 100 + 7 * 86400 - 1) == VER_OLD && upd_age(100, 100 + 7 * 86400) == VER_VERY_OLD;
    return ok;
}

static void status(const char *extra) {
    char s[800];
    sprintf_s(s, sizeof(s), "project=midnight run v3.flp\r\nbpm=%s\r\nonline=%d\r\nme=rio\r\n%s", g_mode[0] ? "92.500" : "140.000",
              wcscmp(g_mode, L"gone") != 0, extra);
    put(g_status, s, L"wb");
}

// Plays the engine: people come and go, change things and react; the command file is read and deleted.
static DWORD WINAPI engine(LPVOID p) {
    static const char *const say[] = { "nova: edited notes in pattern 3", "rio: changed Serum 2 on channel 4", "kai: added Pro-Q 4 on mixer track 7 slot 2",
        "nova: moved 3 channels in the rack", "nova: edited the playlist", "kai: missing plugin on this PC: Omnisphere", "rio: removed channel 9",
        "kai: got sample really long sample name from a pack somebody bought last year (dark ambient texture loop) 140 bpm F# minor.wav" };
    char peers[300] = "", line[200];
    DWORD t0 = GetTickCount(), t;
    int n = 0, live = !g_mode[0];
    (void)p;
    while ((t = GetTickCount() - t0) < (DWORD)g_secs * 1000) {
        if (wcscmp(g_mode, L"wait") && t > 1500) {
            if (live) sprintf_s(peers, sizeof(peers), "%s%s%s", t > 3000 ? "peer=nova|Mixer - Insert 5\r\n" : "", t > 4000 ? "peer=kai|Piano roll - 808\r\n" : "",
                                t > 14000 ? "react=2|kai|2\r\n" : t > 9000 ? "react=1|nova|0\r\n" : "");
            status(peers);
        }
        if (live && t > 4000 + (DWORD)n * 700 && n < 200) {
            SYSTEMTIME st;
            GetLocalTime(&st);
            sprintf_s(line, sizeof(line), "%02d:%02d:%02d  %s\n", st.wHour, st.wMinute, st.wSecond, n == 0 ? "rio: nova joined" : n == 1 ? "rio: kai joined" : say[(n * 5) % 8]);
            put(g_log, line, L"ab");
            n++;
        }
        if (GetFileAttributesW(g_cmd) != INVALID_FILE_ATTRIBUTES) {
            FILE *f = _wfopen(g_cmd, L"rb");
            Sleep(400);
            if (f) { while (fgets(line, sizeof(line), f)) printf("command: %s", line); fclose(f); fflush(stdout); }
            DeleteFileW(g_cmd);
        }
        Sleep(100);
    }
    return 0;
}

static int fake_check(wchar_t *d, wchar_t *line, int cap) { (void)d; wcscpy_s(line, cap, L"FL Studio 25.2.4.5242"); return 1; }
static int fake_clean(const wchar_t *raw, wchar_t *name, int cap) { wcsncpy_s(name, cap, raw, _TRUNCATE); return name[0] != 0; }
static void fake_save(const wchar_t *d, const wchar_t *name, int discord, int autojoin, int experimental) { printf("save %ls|%ls|%d|%d|%d\n", d, name, discord, autojoin, experimental); }

static void fake_update(void) {}
static void fake_channel(int on) { printf("experimental %d\n", on); }

static DWORD WINAPI stop_later(LPVOID e) { Sleep((DWORD)g_secs * 1000); SetEvent((HANDLE)e); return 0; }

int wmain(int argc, wchar_t **argv) {
    wchar_t tmp[MAX_PATH], dir[MAX_PATH], found[MAX_PATH], text[SESSION_TAIL + 1];
    static char big[SESSION_TAIL * 2];
    DWORD pid = GetCurrentProcessId();
    int i, ok;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GetTempPathW(MAX_PATH, tmp);
    swprintf_s(dir, MAX_PATH, L"%st_window_%lu", tmp, pid);
    CreateDirectoryW(dir, NULL);
    swprintf_s(g_log, MAX_PATH, L"%s\\session 2026-12-24 01.00.00 %lu.log", dir, pid);
    for (i = 0; i < SESSION_TAIL + 200; i += 10) memcpy(big + i, "line line\n", 10);
    strcpy_s(big + i, sizeof(big) - i, "the last one\n");
    put(g_log, big, L"wb");
    session_log_path(dir, pid, found, MAX_PATH);
    session_read(found, text, SESSION_TAIL + 1);
    ok = !wcscmp(found, g_log) && !wcsncmp(text, L"line line\n", 10) && wcsstr(text, L"the last one");
    session_log_path(dir, pid + 1, found, MAX_PATH);
    session_read(found, text, SESSION_TAIL + 1);
    ok = ok && !found[0] && !text[0];
    DeleteFileW(g_log);
    RemoveDirectoryW(dir);
    ok = ok && test();
    printf(ok ? "OK\n" : "FAIL\n");
    fflush(stdout);
    if (argc > 1) g_secs = _wtoi(argv[1]);
    if (argc > 2) g_mode = argv[2];
    if (argc > 2 && !wcscmp(g_mode, L"start")) {
        static Friend f[FRIEND_MAX] = { { L"nova" }, { L"kai" }, { L"a name of 24 characters" }, { L"zed" } };
        static FlInstall fl[2] = { { L"", L"25.2.4.5242", { 25, 2, 4, 5242 }, FL_WORKS }, { L"", L"26.2.2.5885", { 26, 2, 2, 5885 }, FL_WORKS } };
        int sel = 0, n = argc > 3 ? min(_wtoi(argv[3]), FRIEND_MAX) : 2;
        if (argc > 4) { wcscpy_s(g_ver.label, 32, L"v26.12.24"); g_ver.state = _wtoi(argv[4]); g_ver.update = fake_update; }
        if (argc > 5) { g_ver.channel = fake_channel; g_ver.experimental = 1; }
        int got = pick_dialog(n > 2 ? L"nova" : NULL, fl, n ? 2 : 1, L"rio", &sel, f, n, 1);
        printf("picked %d, FL %d\n", got, sel);
    } else if (argc > 3 && !wcscmp(g_mode, L"update")) {
        wcscpy_s(g_verHere, MAX_PATH, argv[3]);
        printf("mine %llu\n", version_mine());
        version_check(NULL);
        printf("check %ld\n", g_ver.state);
        version_install(NULL);
        printf("install %ld\n", g_ver.state);
    } else if (argc > 2 && !wcscmp(g_mode, L"settings")) {
        static UiSetup u = { L"C:\\Program Files\\Image-Line\\FL Studio 2025", L"rio", 1, 0, 0, { L"nova", L"kai" }, 2 };
        u.check = fake_check; u.clean = fake_clean; u.save = fake_save;
        printf("settings %d\n", ui_setup(&u));
    } else if (argc > 2 && !wcscmp(g_mode, L"recap")) {      // the card after a session, with made-up numbers
        wchar_t card[MAX_PATH];
        HANDLE stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        swprintf_s(card, MAX_PATH, L"%sbimba_recap_%lu.txt", tmp, pid);
        put(card, "project=midnight run v3.flp\nminutes=47\nreactions=12\nhost=1\np=128|b04dff|rio\np=96|4fd8ff|nova\np=41|ff4fb8|kai\n", L"wb");
        CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)stop_later, stop, 0, NULL);
        ui_recap(GetModuleHandleW(NULL), card, stop);
        DeleteFileW(card);
    } else if (argc > 1) {
        static SessionView v;
        HANDLE t;
        v.pid = pid;
        v.copy = clipboard_set;
        wcscpy_s(v.head, 160, L"Hosting. Your invite link is copied: a new friend clicks it once.");
        v.invite = L"sample";
        swprintf_s(g_status, MAX_PATH, L"%sbimba_status_%lu.txt", tmp, pid);
        swprintf_s(g_cmd, MAX_PATH, L"%sbimba_cmd_%lu.txt", tmp, pid);
        session_folder(dir, MAX_PATH);
        swprintf_s(g_log, MAX_PATH * 2, L"%s\\logs\\session 2000-01-01 00.00.00 %lu.log", dir, pid);
        t = CreateThread(NULL, 0, engine, NULL, 0, NULL);
        session_window(GetModuleHandleW(NULL), &v, t);
        DeleteFileW(g_log);
        DeleteFileW(g_status);
        DeleteFileW(g_cmd);
    }
    return !ok;
}
