// flim.exe launcher: start FL suspended, inject flim_engine.dll via classic
// LoadLibraryW remote-thread injection, then resume. On-disk FL is untouched.
// First run (or FL not found, or `flim.exe --setup`): a setup dialog asks for the
// FL Studio 2025 folder and a user name; both are saved in %APPDATA%\flim\flim.ini.

#include <winsock2.h>          // before windows.h
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include "../common/flim_config.h"
#include "../common/flim_res.h"
#include "../common/bimba_skin.h"
#include "flfind.h"
#include "easyhost.h"
#include "report.h"
#pragma comment(lib, "version.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

static void fail_box(HWND owner, const wchar_t *fmt, ...) {
    wchar_t msg[1024];
    va_list ap; va_start(ap, fmt); vswprintf_s(msg, 1024, fmt, ap); va_end(ap);
    skin_box(owner, msg, L"Bimba-Multiplayer", MB_OK | MB_ICONERROR);
}

// Accepts the install folder or the FL64.exe path itself; normalizes `dir` to the folder.
// Returns 1 if it holds FL Studio 2024, 2025 or 2026 (FL64.exe + FLEngine_x64.dll); 2026 is handed to fl26\.
static int check_fl_dir(wchar_t *dir, wchar_t *why, int whycap, wchar_t *ver, int vercap) {
    wchar_t f[MAX_PATH * 2];
    WORD v[4];
    size_t n;
    while ((n = wcslen(dir)) > 0 && (dir[n - 1] == L' ' || dir[n - 1] == L'"')) dir[n - 1] = 0;
    while (dir[0] == L' ' || dir[0] == L'"') memmove(dir, dir + 1, wcslen(dir) * sizeof(wchar_t));
    n = wcslen(dir);
    if (n > 4 && _wcsicmp(dir + n - 4, L".exe") == 0) { wchar_t *s = wcsrchr(dir, L'\\'); if (s) *s = 0; }
    while ((n = wcslen(dir)) > 3 && dir[n - 1] == L'\\') dir[n - 1] = 0;
    ver[0] = 0;
    if (!dir[0]) { swprintf_s(why, whycap, L"Pick the FL Studio 2025 folder."); return 0; }
    {
        DWORD a = GetFileAttributesW(dir);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            swprintf_s(why, whycap, L"That folder doesn't exist."); return 0;
        }
    }
    swprintf_s(f, MAX_PATH * 2, L"%s\\FL64.exe", dir);
    if (GetFileAttributesW(f) == INVALID_FILE_ATTRIBUTES) { swprintf_s(why, whycap, L"No FL64.exe in that folder."); return 0; }
    if (!file_version(f, v)) { swprintf_s(why, whycap, L"FL64.exe has no version info - not FL Studio?"); return 0; }
    swprintf_s(ver, vercap, L"%u.%u.%u.%u", v[0], v[1], v[2], v[3]);
    if (!FLIM_FL_ENGINE_YEAR(v[0]) && v[0] != 26) {
        wchar_t here[MAX_PATH], me[128], *slash;
        swprintf_s(why, whycap, L"FL %s isn't supported. FL updates are free: get 2024.2, 2025 or 2026.", ver);
        GetModuleFileNameW(NULL, here, MAX_PATH);
        if ((slash = wcsrchr(here, L'\\')) != NULL) slash[1] = 0;
        fl_other(dir);
        flimcfg_get(L"name", me, 128);
        if (g_flOtherDir[0]) report_engine_bg(here, g_flOtherDir, g_flOtherVer, me);
        return 0;
    }
    swprintf_s(f, MAX_PATH * 2, L"%s\\FLEngine_x64.dll", dir);
    if (GetFileAttributesW(f) == INVALID_FILE_ATTRIBUTES) { swprintf_s(why, whycap, L"No FLEngine_x64.dll in that folder."); return 0; }
    if (file_version(f, v)) swprintf_s(ver, vercap, L"%u.%u.%u.%u", v[0], v[1], v[2], v[3]);
    why[0] = 0;
    return 1;
}

static int setup_browse(HWND owner, wchar_t *dir, int cap) {
    IFileOpenDialog *fd = NULL;
    IShellItem *it = NULL;
    wchar_t *path = NULL;
    int got = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&fd)))
        return 0;
    fd->lpVtbl->SetOptions(fd, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    fd->lpVtbl->SetTitle(fd, L"Select the FL Studio 2025 folder (contains FL64.exe)");
    if (SUCCEEDED(fd->lpVtbl->Show(fd, owner)) && SUCCEEDED(fd->lpVtbl->GetResult(fd, &it))) {
        if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &path))) {
            got = wcsncpy_s(dir, cap, path, _TRUNCATE) == 0;
            CoTaskMemFree(path);
        }
        it->lpVtbl->Release(it);
    }
    fd->lpVtbl->Release(fd);
    return got;
}

static int setup_check(wchar_t *dir, wchar_t *line, int cap) {
    wchar_t why[256], ver[64];
    int ok = check_fl_dir(dir, why, 256, ver, 64);
    if (ok) swprintf_s(line, cap, L"FL Studio %s found.", ver);
    else wcscpy_s(line, cap, why);
    return ok;
}

static int setup_clean(const wchar_t *raw, wchar_t *name, int cap) {
    return flim_sanitize_name(raw, name, cap < FLIM_NAME_MAX + 1 ? cap : FLIM_NAME_MAX + 1);
}

static void setup_forget(int i) {
    Friend f[FRIEND_MAX];
    int n = friends_load(f);
    if (i < 0 || i >= n) return;
    memmove(f + i, f + i + 1, (size_t)(n - i - 1) * sizeof(Friend));
    friends_save(f, n - 1);
}

static void setup_new_invite(void) {
    flimcfg_set(L"invite_secret", NULL);
    flimcfg_set(L"invite_pw", NULL);
}

static int experimental_on(void) {
    wchar_t v[8];
    flimcfg_get(L"experimental", v, 8);
    return v[0] == L'1';
}

static void setup_save(const wchar_t *dir, const wchar_t *name, int discord, int autojoin, int experimental) {
    if (experimental && !experimental_on()) ShellExecuteW(NULL, L"open", EXPERIMENTAL_GUIDE, NULL, NULL, SW_SHOWNORMAL);
    flimcfg_set(L"experimental", experimental ? L"1" : NULL);
    g_updExperimental = experimental;
    flimcfg_set(L"name", name);            // (friends know us by this PC, so a new name follows)
    flimcfg_set(L"claimed", L"1");
    flimcfg_set(L"discord", discord ? NULL : L"0");
    flimcfg_set(L"open_door", autojoin ? L"1" : NULL);
    flimcfg_set(L"fl_dir", dir);
}

// 1: saved, 0: closed, -1: it can't be drawn.
static int show_setup(void) {
    static UiSetup s;
    Friend f[FRIEND_MAX];
    wchar_t off[8];
    int i, n = friends_load(f);
    flimcfg_get(L"fl_dir", s.dir, 520);
    if (!s.dir[0]) wcscpy_s(s.dir, 520, L"C:\\Program Files\\Image-Line\\FL Studio 2025");
    flimcfg_get(L"name", s.name, 128);
    flimcfg_get(L"discord", off, 8);
    s.discord = off[0] != L'0';
    flimcfg_get(L"open_door", off, 8);
    s.autojoin = off[0] == L'1';
    s.experimental = experimental_on();
    s.nfriends = n < 4 ? n : 4;
    for (i = 0; i < s.nfriends; i++) wcsncpy_s(s.friends[i], 64, f[i].name, _TRUNCATE);
    s.check = setup_check; s.browse = setup_browse; s.clean = setup_clean;
    s.forget = setup_forget; s.new_invite = setup_new_invite; s.save = setup_save;
    return ui_setup(&s);
}

// proc, when asked for, receives FL's process handle.
static int launch(const wchar_t *flDir, const wchar_t *project, HANDLE *proc) {
    wchar_t fl[MAX_PATH * 2], dll[MAX_PATH], why[256], ver[64], dirCopy[MAX_PATH * 2];

    wcscpy_s(dirCopy, MAX_PATH * 2, flDir);
    check_fl_dir(dirCopy, why, 256, ver, 64);
    {
        int i, known = 0;
        for (i = 0; i < (int)(sizeof(FLIM_FL_BUILDS) / sizeof(FLIM_FL_BUILDS[0])); i++)
            if (wcscmp(ver, FLIM_FL_BUILDS[i]) == 0) known = 1;
        if (!known) {
            wchar_t msg[768];
            swprintf_s(msg, 768,
                L"This FL Studio is version %s. Bimba-Multiplayer supports these builds: %s.\n\n"
                L"Bimba-Multiplayer needs to know where things are inside each FL build, so with this one it stays "
                L"off and FL runs as usual.\n\nStart FL Studio anyway?",
                ver, FLIM_FL_BUILDS_TEXT);
            if (skin_box(NULL, msg, L"Bimba-Multiplayer", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return 1;
        }
    }
    swprintf_s(fl, MAX_PATH * 2, L"%s\\FL64.exe", flDir);

    // engine DLL sits next to flim.exe
    GetModuleFileNameW(NULL, dll, MAX_PATH);
    wchar_t *slash = wcsrchr(dll, L'\\');
    if (slash) wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - dll), L"bimba_engine.dll");
    if (GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES) {
        fail_box(NULL, L"bimba_engine.dll was not found next to bimba-multiplayer.exe:\n%s", dll);
        return 1;
    }

    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    // FL's working directory = its install folder, as when started from its own shortcut
    wchar_t line[MAX_PATH * 3];
    if (project) swprintf_s(line, MAX_PATH * 3, L"\"%s\" \"%s\"", fl, project);
    if (!CreateProcessW(fl, project ? line : NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, flDir, &si, &pi)) {
        fail_box(NULL, L"Could not start FL Studio (error %lu):\n%s", GetLastError(), fl);
        return 1;
    }

    SIZE_T nbytes = (wcslen(dll) + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(pi.hProcess, NULL, nbytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote || !WriteProcessMemory(pi.hProcess, remote, dll, nbytes, NULL)) {
        fail_box(NULL, L"Could not load the Bimba-Multiplayer engine into FL (alloc/write error %lu).", GetLastError());
        TerminateProcess(pi.hProcess, 1); return 1;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadlib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
    HANDLE th = CreateRemoteThread(pi.hProcess, NULL, 0, loadlib, remote, 0, NULL);
    if (!th) {
        fail_box(NULL, L"Could not load the Bimba-Multiplayer engine into FL (CreateRemoteThread error %lu).", GetLastError());
        TerminateProcess(pi.hProcess, 1); return 1;
    }
    WaitForSingleObject(th, 15000);

    ResumeThread(pi.hThread);

    VirtualFreeEx(pi.hProcess, remote, 0, MEM_RELEASE);
    CloseHandle(th); CloseHandle(pi.hThread);
    if (proc) *proc = pi.hProcess; else CloseHandle(pi.hProcess);
    return 0;
}

// FL Studio 2026 has its own build of Bimba-Multiplayer (from Pulp) in fl26\\ next to this exe.
// It is given the chosen folder and the name, so it doesn't ask for them again.
static void fl26_config(const wchar_t *flDir, const wchar_t *name) {
    wchar_t ini[MAX_PATH], have[128];
    HANDLE h;
    DWORD w;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, ini))) return;
    wcscat_s(ini, MAX_PATH, L"\\Bimba-Multiplayer");
    CreateDirectoryW(ini, NULL);
    wcscat_s(ini, MAX_PATH, L"\\pulp.ini");
    h = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, "\xff\xfe", 2, &w, NULL); CloseHandle(h); }   // UTF-16
    WritePrivateProfileStringW(L"Bimba-Multiplayer", L"fl_dir", flDir, ini);
    GetPrivateProfileStringW(L"Bimba-Multiplayer", L"name", L"", have, 128, ini);
    if (!have[0]) WritePrivateProfileStringW(L"Bimba-Multiplayer", L"name", name, ini);
    flimcfg_get(L"open_door", have, 128);
    WritePrivateProfileStringW(L"Bimba-Multiplayer", L"ask_join", have[0] == L'1' ? L"0" : NULL, ini);
}

static int start_fl26(const wchar_t *here, int wait) {
    wchar_t exe[MAX_PATH], dir[MAX_PATH];
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    swprintf_s(dir, MAX_PATH, L"%sfl26", here);
    swprintf_s(exe, MAX_PATH, L"%s\\bimba-multiplayer.exe", dir);
    if (!CreateProcessW(exe, NULL, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        fail_box(NULL, L"The FL Studio 2026 version is missing:\n%s", exe);
        return 1;
    }
    if (wait) WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return 0;
}

// FL 2026 joins a friend's FL 2025 / 2024 session with its own engine; the host's server translates
// (server/src/bridge.ts). pulp.exe stays until that FL closes, and this app with it: the connection to the
// host runs here.
static int join_fl26(const wchar_t *here, const wchar_t *pw) {
    wchar_t url[48];
    swprintf_s(url, 48, L"ws://127.0.0.1:%d", g_joinPort);
    SetEnvironmentVariableW(L"PULP_AUTOCONNECT", url);
    SetEnvironmentVariableW(L"PULP_PASSWORD", pw);
    SetEnvironmentVariableW(L"PULP_WAIT", L"1");
    return start_fl26(here, 1);
}

// First run: the Windows user name, so there is nothing to type. It is shown on the start screen.
static void ensure_name(wchar_t *name, int cap) {
    wchar_t user[256];
    DWORD n = 256;
    flimcfg_get(L"name", name, cap);
    if (name[0]) return;
    if (!GetUserNameW(user, &n) || !flim_sanitize_name(user, name, FLIM_NAME_MAX + 1)) wcscpy_s(name, cap, L"Bimba");
    flimcfg_set(L"name", name);
}

// A copy of the newest automatic save, so the save itself stays as it is.
static int recover_copy(wchar_t *out) {
    wchar_t from[MAX_PATH], dir[MAX_PATH], user[MAX_PATH];
    FILETIME when;
    SYSTEMTIME t;
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH);
    if (!newest_backup(from, &when) || !k || k >= MAX_PATH - 60) return 0;
    swprintf_s(dir, MAX_PATH, L"%s\\Documents\\bimba", user);
    CreateDirectoryW(dir, NULL);
    GetLocalTime(&t);
    swprintf_s(out, MAX_PATH, L"%s\\recovered %04d-%02d-%02d %02d.%02d.%02d.flp", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return CopyFileW(from, out, TRUE) != 0;
}

// The invite's "from:" name becomes a friend with a one-click Join button.
static void remember_friend(const wchar_t *from, const wchar_t *ticket, const wchar_t *pw) {
    Friend f[FRIEND_MAX];
    int n = friends_load(f);
    wchar_t ask[300];
    if (!from[0]) return;
    if (!friend_put(f, &n, from, ticket, pw, 0)) {
        swprintf_s(ask, 300, L"\"%s\" is already saved with a different invite. Either they made a new one, or this is someone "
                   L"else using the name.\n\nReplace the saved one?", from);
        if (skin_box(NULL, ask, L"Bimba-Multiplayer", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST) != IDYES) return;
        friend_put(f, &n, from, ticket, pw, 1);
    }
    friends_save(f, n);
}

// A new process of this app, after an update.
static void restart_app(const wchar_t *here, const wchar_t *args) {
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    wchar_t self[MAX_PATH], line[MAX_PATH + 40];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf_s(line, MAX_PATH + 40, L"\"%s\" %s", self, args);
    if (CreateProcessW(self, line, NULL, NULL, FALSE, 0, NULL, here, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    else fail_box(NULL, L"Updated. Open Bimba-Multiplayer again.");
}

static void update_arrived(void) {
    skin_box(NULL, L"A Bimba-Multiplayer update came from your host and is installed.\n\nKeep working. It applies "
                L"after you close FL.", L"Bimba-Multiplayer", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
}

// bimba: links open this app (current user only), so the join page's button works.
static void register_links(void) {
    wchar_t self[MAX_PATH], line[MAX_PATH + 24];
    const wchar_t *root = L"Software\\Classes\\bimba";
    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf_s(line, MAX_PATH + 24, L"\"%s\" --url \"%%1\"", self);
    RegSetKeyValueW(HKEY_CURRENT_USER, root, NULL, REG_SZ, L"URL:Bimba-Multiplayer", sizeof(L"URL:Bimba-Multiplayer"));
    RegSetKeyValueW(HKEY_CURRENT_USER, root, L"URL Protocol", REG_SZ, L"", sizeof(L""));
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Classes\\bimba\\shell\\open\\command", NULL, REG_SZ, line,
                    (DWORD)((wcslen(line) + 1) * sizeof(wchar_t)));
}

// A clicked link. Any web page can open one, so nothing joins without a yes; then it is the same as a copied invite.
static int link_opened(const wchar_t *url) {
    wchar_t ticket[TICKET_MAX], pw[64], from[FLIM_NAME_MAX + 1], ask[300];
    if (!parse_invite(url, ticket, TICKET_MAX, pw, 64)) return 0;
    invite_from(url, from);
    swprintf_s(ask, 300, L"Join %s's session?\n\nOnly join someone you know: their project opens in your FL Studio.",
               from[0] ? from : L"this person");
    return skin_box(NULL, ask, L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND) == IDYES
        && clipboard_set(url);
}

// The server's question, as a popup on the host: a friend is at the door.
static DWORD WINAPI ask_thread(LPVOID p) {
    (void)p;
    for (;;) {
        wchar_t path[MAX_PATH * 2], answer[MAX_PATH * 2], name[64] = L"", msg[240];
        WIN32_FIND_DATAW f;
        HANDLE h;
        char raw[128];
        DWORD n = 0;
        Sleep(500);
        swprintf_s(path, MAX_PATH * 2, L"%s\\*.ask", g_askDir);
        if ((h = FindFirstFileW(path, &f)) == INVALID_HANDLE_VALUE) continue;
        FindClose(h);
        swprintf_s(path, MAX_PATH * 2, L"%s\\%s", g_askDir, f.cFileName);
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        if (!ReadFile(h, raw, sizeof(raw) - 1, &n, NULL)) n = 0;
        CloseHandle(h);
        raw[n] = 0;
        MultiByteToWideChar(CP_UTF8, 0, raw, -1, name, 63);
        swprintf_s(msg, 240, L"%s wants to join your session.\n\nLet them in?", name[0] ? name : L"Someone");
        n = skin_box(NULL, msg, L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) == IDYES;
        wcscpy_s(answer, MAX_PATH * 2, path);
        wcscpy_s(wcsrchr(answer, L'.'), 5, n ? L".yes" : L".no");
        CloseHandle(CreateFileW(answer, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
        while (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) Sleep(200);      // the server takes it away
    }
}

static void ask_watch(void) {
    HANDLE t = g_askDir[0] ? CreateThread(NULL, 0, ask_thread, NULL, 0, NULL) : NULL;
    if (t) CloseHandle(t);
}

// Watches for updates from the host while FL runs, beside the session window. Returns 1 if one arrived.
typedef struct { HANDLE fl; const wchar_t *here; } Watch;
static DWORD WINAPI watch_thread(LPVOID p) {
    const Watch *w = (const Watch *)p;
    return (DWORD)update_watch(w->fl, g_joinPort, w->here, 60000, update_arrived);
}

// --takeover / --follow: the host is gone. This PC serves the session now, or joins the friend who does.
static int follow_start(const wchar_t *here, wchar_t *why, int whycap) {
    wchar_t use[200] = L"", ticket[TICKET_MAX];
    DWORD t0;
    GetEnvironmentVariableW(L"FLIM_SPARE_USE", use, 200);
    SetEnvironmentVariableW(L"FLIM_SPARE_USE", NULL);
    if (!spare_ok(use)) { swprintf_s(why, whycap, L"Couldn't follow the session."); return 0; }
    swprintf_s(ticket, TICKET_MAX, L"endpointa%.52saa", use + 65);
    if (join_start_easy(here, ticket, use + 65 + KEY_LEN + 1, 0, NULL, why, whycap) != 1) return 0;
    for (t0 = GetTickCount(); !server_answers(g_joinPort); Sleep(2000))
        if (GetTickCount() - t0 > 90000) { swprintf_s(why, whycap, L"Nobody took over the session."); return 0; }
    SetEnvironmentVariableW(L"FLIM_OWNER_KEY", NULL);
    return 1;
}

// Only our own connection dropped, and the host still answers: go back to them instead of taking over.
static int still_there(void) {
    wchar_t old[96] = L"", pw[64] = L"", *colon;
    WSADATA wd;
    GetEnvironmentVariableW(L"FLIM_OLD", old, 96);
    GetEnvironmentVariableW(L"FLIM_OLD_PW", pw, 64);
    SetEnvironmentVariableW(L"FLIM_OLD", NULL);
    SetEnvironmentVariableW(L"FLIM_OLD_PW", NULL);
    if (wcsncmp(old, L"127.0.0.1:", 10) || !(colon = wcschr(old, L':'))) return 0;
    WSAStartup(MAKEWORD(2, 2), &wd);
    if (!server_answers(_wtoi(colon + 1))) return 0;
    SetEnvironmentVariableW(L"FLIM_AUTOCONNECT", old);
    SetEnvironmentVariableW(L"FLIM_PASSWORD", pw);
    SetEnvironmentVariableW(L"FLIM_OWNER_KEY", NULL);
    return 1;
}

// --attach <FL's pid> --host | --join | --takeover | --follow: the toolbar inside FL asks for a session. Set up what a launch would, tell
// the engine on stdout where to connect, then stay with the session window until that FL closes.
static int attach(HINSTANCE inst, const wchar_t *here, DWORD pid, int host, int follow) {
    static SessionView view;
    static wchar_t link[TICKET_MAX], invite[1024];
    wchar_t pw[64], from[FLIM_NAME_MAX + 1] = L"", why[256] = L"", var[1100];
    static const wchar_t *const tell[] = { L"FLIM_AUTOCONNECT", L"FLIM_PASSWORD", L"FLIM_OWNER_KEY" };
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE), fl = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    char answer[4096];
    int i, n = 0;
    DWORD wrote;
    int back;
    if (!fl) return 1;
    SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);          // not for the server or dumbpipe
    if ((back = still_there()) != 0) host = 0;
    else if (follow) {
        if (!follow_start(here, why, 256)) { fail_box(NULL, L"%s", why); return 1; }
    } else if (host) {
        if (!host_start_easy(here, invite, 1024, why, 256)) { fail_box(NULL, L"%s", why); return 1; }
        if (g_rejoined) host = 0; else ask_watch();
    } else {
        if (!clipboard_invite(link, TICKET_MAX, pw, 64, from)) {
            fail_box(NULL, L"Copy your friend's whole invite link first, then press Join in FL again.");
            return 1;
        }
        remember_friend(from, link, pw);
        // no update from here: it would have to restart FL
        if (join_start_easy(here, link, pw, 0, from[0] ? from : L"Your friend", why, 256) != 1) { fail_box(NULL, L"%s", why); return 1; }
    }
    for (i = 0; i < 4; i++) {
        var[0] = 0;
        if (i == 3) wcscpy_s(var, 1100, invite);
        else if (i < 2 || host) GetEnvironmentVariableW(tell[i], var, 1100);
        n += WideCharToMultiByte(CP_UTF8, 0, var, -1, answer + n, (int)sizeof(answer) - n, NULL, NULL);
        answer[n - 1] = '\n';
    }
    var[0] = 0;
    if (host) GetEnvironmentVariableW(L"FLIM_SPARE", var, 1100);
    n += WideCharToMultiByte(CP_UTF8, 0, var, -1, answer + n, (int)sizeof(answer) - n, NULL, NULL);
    answer[n - 1] = '\n';
    memcpy(answer + n, "end\n", 4);
    if (!WriteFile(out, answer, n + 4, &wrote, NULL)) return 1;
    CloseHandle(out);
    SecureZeroMemory(answer, sizeof(answer));
    view.pid = pid;
    view.copy = clipboard_set;
    if (back) wcscpy_s(view.head, 160, L"Reconnected to the host.");
    else if (follow || g_rejoined) wcscpy_s(view.head, 160, L"The host left: joined the friend who has the session now.");
    else if (!host) swprintf_s(view.head, 160, L"Joined %s.", from[0] ? from : L"a session");
    else if (invite[0] && clipboard_set(invite)) {
        view.invite = invite;
        wcscpy_s(view.head, 160, L"Hosting. Your invite link is copied: a new friend clicks it once.");
    } else
        wcscpy_s(view.head, 160, L"Hosting on this PC only.");
    session_window(inst, &view, fl);
    flimcfg_get(L"name", from, FLIM_NAME_MAX + 1);
    report_after(here, fl, L"?", from);
    CloseHandle(fl);
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    int argc = 0, i, setup = 0, pick = -1, updated = 0, got, clicked = 0;
    wchar_t link[TICKET_MAX] = L"", pw[64] = L"", here[MAX_PATH], invite[1024], why[256];
    wchar_t *slash;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t dir[MAX_PATH * 2], flDir[MAX_PATH * 2] = L"", saved[MAX_PATH * 2], name[128];
    static FlInstall found[FL_MAX_FOUND];
    int nfound, sel = 0, nfriends = 0;
    static Friend friends[FRIEND_MAX];
    wchar_t from[FLIM_NAME_MAX + 1] = L"", recovered[MAX_PATH] = L"", claimed[8];
    const wchar_t *friendName = NULL;
    (void)prev; (void)cmd; (void)show;
    g_updExperimental = experimental_on();
    // A link arrives as --url "<link>" and nothing else: more arguments were smuggled in by the link, so none count.
    if (argc > 1 && !wcscmp(argv[1], L"--url")) {
        if (argc != 3 || !link_opened(argv[2])) return 0;
        pick = PICK_JOIN; clicked = 1; argc = 1;
    }
    if (argc == 3 && !wcscmp(argv[1], L"--recap")) {             // the card after a session (ui.cpp)
        if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
        ui_recap(inst, argv[2], NULL);
        DeleteFileW(argv[2]);
        return 0;
    }
    if (argc == 4 && !wcscmp(argv[1], L"--attach")) {
        if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        GetModuleFileNameW(NULL, here, MAX_PATH);
        if ((slash = wcsrchr(here, L'\\')) != NULL) slash[1] = 0;
        return attach(inst, here, wcstoul(argv[2], NULL, 10), !wcscmp(argv[3], L"--host") || !wcscmp(argv[3], L"--takeover"),
                      !wcscmp(argv[3], L"--follow"));
    }
    for (i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--setup") == 0 || _wcsicmp(argv[i], L"/setup") == 0) setup = 1;
        else if (_wcsicmp(argv[i], L"--host") == 0) pick = PICK_HOST;      // the start screen's buttons
        else if (_wcsicmp(argv[i], L"--join") == 0) pick = PICK_JOIN;
        else if (_wcsicmp(argv[i], L"--open") == 0) pick = PICK_OPEN;
        else if (_wcsicmp(argv[i], L"--updated") == 0) updated = 1;        // restarted by an update: don't check again
        // dev / tests: start the FL in another folder this once (flim.ini keeps its own)
        else if (_wcsicmp(argv[i], L"--fl-dir") == 0 && i + 1 < argc) wcscpy_s(flDir, MAX_PATH * 2, argv[++i]);
    }
    LocalFree(argv);

    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GetModuleFileNameW(NULL, here, MAX_PATH);
    if ((slash = wcsrchr(here, L'\\')) != NULL) slash[1] = 0;
    update_cleanup(here);
    register_links();
    version_start(here);
    for (;;) {
        ensure_name(name, 128);
        flimcfg_get(L"fl_dir", saved, MAX_PATH * 2);
        nfound = fl_find(found, flDir[0] ? flDir : saved);
        flimcfg_get(L"claimed", claimed, 8);
        // first run: pick the username (FLIM_NAME: dev / tests, two FLs on one PC)
        if (!claimed[0] && (pick < 0 || clicked) && !GetEnvironmentVariableW(L"FLIM_NAME", NULL, 0)) { setup = 1; clicked = 0; }
        // once, before anything else, and never in front of a test
        if (report_ready(here) && report_setting() < 0 && !GetEnvironmentVariableW(L"FLIM_NAME", NULL, 0)
                && !GetEnvironmentVariableW(L"FLIM_AUTOCONNECT", NULL, 0)) report_consent();
        if (!nfound && g_flOtherDir[0]) report_engine_bg(here, g_flOtherDir, g_flOtherVer, name);
        if (!nfound || setup) {                 // nothing found (or asked for): browse
            setup = 0;
            got = show_setup();
            if (got < 0) fail_box(NULL, L"Windows could not draw the settings window.");
            // closed without saving: back to the start screen, unless there is nothing to start with yet
            if (got != 1 && (got < 0 || !claimed[0] || !nfound)) return 1;
            continue;
        }
        if (!clipboard_invite(link, TICKET_MAX, pw, 64, from)) link[0] = 0;
        nfriends = friends_load(friends);
        sel = 0;
        if (pick < 0) pick = GetEnvironmentVariableW(L"FLIM_AUTOCONNECT", NULL, 0) ? PICK_OPEN
                                                  : pick_dialog(link[0] ? from : NULL, found, nfound, name, &sel, friends, nfriends, report_ready(here));
        if (pick == PICK_UPDATE) { restart_app(here, L""); return 0; }
        if (pick == PICK_REPORT) {
            report_logs(here, found[sel].ver, name, L"Something went wrong?");
            report_consent();
            pick = -1;
            continue;
        }
        // read again: the invite may have been copied while the start screen was open
        if (pick == PICK_JOIN && !clipboard_invite(link, TICKET_MAX, pw, 64, from)) {
            fail_box(NULL, L"Copy your friend's whole invite first, then click Add a friend.");
            pick = -1;
            continue;
        }
        if (pick >= PICK_FRIEND && pick - PICK_FRIEND < nfriends) {
            const Friend *f = &friends[pick - PICK_FRIEND];
            wcscpy_s(link, TICKET_MAX, f->ticket);
            wcscpy_s(pw, 64, f->pw);
            friendName = f->name;
            pick = PICK_JOIN;
        }
        if (pick != PICK_SETUP) break;
        setup = 1; pick = -1;
    }
    CoUninitialize();
    if (pick == PICK_CANCEL) return 0;
    wcscpy_s(dir, MAX_PATH * 2, found[sel].dir);
    if (!flDir[0]) flimcfg_set(L"fl_dir", dir);
    if (found[sel].support == FL_UNSUPPORTED) report_engine_bg(here, dir, found[sel].ver, name);
    if (found[sel].v[0] == 26 && pick != PICK_JOIN) { fl26_config(dir, name); return start_fl26(here, 0); }
    if (pick == PICK_RECOVER) {
        if (!recover_copy(recovered)) { fail_box(NULL, L"There is no automatic save from the last week."); return 1; }
        pick = PICK_HOST;
    }
    if (pick == PICK_HOST || pick == PICK_JOIN) {
        HANDLE fl = NULL;
        if (pick == PICK_JOIN) {
            if (!friendName) remember_friend(from, link, pw);
            // the invite as text, for the rejoin after an update
            swprintf_s(invite, 1024, INVITE_TAG L"\r\n%s\r\npassword: %s", link, pw);
        }
        got = pick == PICK_HOST ? host_start_easy(here, invite, 1024, why, 256)
                                : join_start_easy(here, link, pw, !updated, friendName, why, 256);
        if (got == 2) { clipboard_set(invite); restart_app(here, L"--join --updated"); return 0; }     // updated: the new build joins with it
        if (!got) {
            fail_box(NULL, L"%s", why);
            return 1;
        }
        if (found[sel].v[0] == 26) { fl26_config(dir, name); return join_fl26(here, pw); }    // (only a join gets here)
        if (pick == PICK_HOST && g_rejoined) pick = PICK_JOIN;    // a friend has the session now: we are a friend
        if (pick == PICK_HOST) ask_watch();
        if (launch(dir, recovered[0] ? recovered : NULL, &fl) != 0 || !fl) return 1;
        static SessionView view;
        view.pid = GetProcessId(fl);
        view.copy = clipboard_set;
        if (pick == PICK_HOST) {
            if (invite[0] && clipboard_set(invite)) {
                view.invite = invite;
                wcscpy_s(view.head, 160, L"Hosting. Your invite link is copied: a new friend clicks it once.");
            } else
                fail_box(NULL, L"FL is open, but there is no invite: the connection tool didn't start "
                               L"(dumbpipe.exe has to be next to this app, and you need internet). Only this PC can join.");
        }
        // the server and dumbpipe end with this process
        DWORD updatedNow = 0;
        if (pick == PICK_HOST) {
            if (!view.invite) wcscpy_s(view.head, 160, L"Hosting on this PC only.");
            session_window(inst, &view, fl);
        } else {
            Watch watch = { fl, here };
            HANDLE th = CreateThread(NULL, 0, watch_thread, &watch, 0, NULL);
            swprintf_s(view.head, 160, L"Joined %s.", friendName ? friendName : from[0] ? from : L"a session");
            session_window(inst, &view, th ? th : fl);
            if (th) { GetExitCodeThread(th, &updatedNow); CloseHandle(th); }
        }
        if (updatedNow
                 && skin_box(NULL, L"Rejoin now with the new version?", L"Bimba-Multiplayer",
                                MB_YESNO | MB_ICONQUESTION | MB_TOPMOST) == IDYES) {
            swprintf_s(invite, 1024, INVITE_TAG L"\r\n%s\r\npassword: %s", link, pw);
            clipboard_set(invite);
            restart_app(here, L"--join --updated");
        }
        report_after(here, fl, found[sel].ver, name);
        CloseHandle(fl);
        return 0;
    }
    return launch(dir, NULL, NULL);
}
