// report.h - asks the user, then has report.js send an unsupported FL engine file or the logs to the
// developer (relay or Discord webhook). Off unless the app folder has report-url.txt or report-webhook.txt.
// Nothing leaves this PC without a yes.
// Needs easyhost.h (tool_path), bimba_skin.h and flim_config.h first.
#pragma once

static int report_ready(const wchar_t *here) {
    wchar_t p[MAX_PATH];
    return tool_path(here, L"report.js", p) && (tool_path(here, L"report-url.txt", p) || tool_path(here, L"report-webhook.txt", p));
}

// Quotes and backslashes can't be allowed to end a quoted argument early.
static void report_word(const wchar_t *in, wchar_t *out, int cap) {
    int o = 0;
    for (; *in && o < cap - 1; in++) if (*in != L'"' && *in != L'\\') out[o++] = *in;
    out[o] = 0;
}

// Runs "node report.js <args>" hidden and waits for it. 1 = sent.
static int report_run(const wchar_t *here, const wchar_t *args) {
    wchar_t node[MAX_PATH], cmd[1600];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!tool_path(here, L"node.exe", node) && !SearchPathW(NULL, L"node.exe", NULL, MAX_PATH, node, NULL)) return 0;
    swprintf_s(cmd, 1600, L"\"%s\" \"%sreport.js\" %s", node, here, args);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, here, &si, &pi)) return 0;
    if (WaitForSingleObject(pi.hProcess, 5 * 60 * 1000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static void report_done(int sent) {
    skin_box(NULL, sent ? L"Sent. Thank you!" : L"Couldn't send it. Check your internet and try again later.",
             L"Bimba-Multiplayer", MB_OK | (sent ? MB_ICONINFORMATION : MB_ICONWARNING) | MB_TOPMOST);
}

// Asked once, at the first start: the answer covers everything, with no more popups. The report button asks
// again, so it can be changed.
static void report_consent(void) {
    int yes = skin_box(NULL, L"Send logs to the developer automatically?\n\nProblems then get fixed without you "
                       L"doing anything. After every session Bimba sends what it did in FL, project and sample names, "
                       L"the names of people in the session and Windows' record of a crash. Your Windows account name, "
                       L"invites, passwords and internet addresses are blanked out. If your FL version isn't supported "
                       L"yet, FL's engine file is sent too.\n\n\"Send a problem report\" changes this later.",
                       L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) == IDYES;
    flimcfg_set(L"auto_logs", yes ? L"1" : L"0");
}

static int report_setting(void) {                 // -1 not asked yet, 0 no, 1 yes
    wchar_t v[4] = L"";
    flimcfg_get(L"auto_logs", v, 4);
    return !v[0] ? -1 : v[0] == L'1';
}

static void report_logs(const wchar_t *here, const wchar_t *ver, const wchar_t *name, const wchar_t *why) {
    wchar_t ask[700], args[200], v[40], n[80];
    swprintf_s(ask, 700, L"%s\n\nSend the logs to the developer of Bimba-Multiplayer? They hold what Bimba did in FL, "
               L"project and sample names, the names of people in the session and Windows' record of the crash. "
               L"Your Windows account name, invites, passwords and internet addresses are blanked out.", why);
    if (skin_box(NULL, ask, L"Bimba-Multiplayer", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) != IDYES) return;
    report_word(ver, v, 40);
    report_word(name, n, 80);
    swprintf_s(args, 200, L"logs \"%s\" \"%s\"", v, n);
    report_done(report_run(here, args));
}

// For an FL build Bimba can't work with: its engine file, once per build, if they agreed.
static void report_engine(const wchar_t *here, const wchar_t *flDir, const wchar_t *ver, const wchar_t *name) {
    wchar_t sent[200] = L"", args[800], v[40], n[80];
    if (!report_ready(here) || report_setting() != 1) return;
    flimcfg_get(L"sent_engine", sent, 200);                 // every build sent so far: "a;b;"
    if (wcsstr(sent, ver)) return;
    report_word(ver, v, 40);
    report_word(name, n, 80);
    swprintf_s(args, 800, L"engine \"%s\\FLEngine_x64.dll\" \"%s\" \"%s\"", flDir, v, n);
    if (!report_run(here, args)) return;
    if (wcslen(sent) + wcslen(ver) + 2 > 200) sent[0] = 0;
    wcscat_s(sent, 200, ver);
    wcscat_s(sent, 200, L";");
    flimcfg_set(L"sent_engine", sent);
}

// Sent in the background so no window waits for it; the app stays, unseen, until it is out. One per run.
typedef struct { wchar_t here[MAX_PATH], dir[MAX_PATH], ver[40], name[80]; } EngineJob;
static HANDLE g_engineSend;
static void report_wait(void) { WaitForSingleObject(g_engineSend, 6 * 60 * 1000); }
static DWORD WINAPI engine_thread(LPVOID p) {
    EngineJob *j = (EngineJob *)p;
    report_engine(j->here, j->dir, j->ver, j->name);
    free(j);
    return 0;
}
static void report_engine_bg(const wchar_t *here, const wchar_t *flDir, const wchar_t *ver, const wchar_t *name) {
    EngineJob *j;
    if (g_engineSend || !report_ready(here) || report_setting() != 1 || (j = (EngineJob *)calloc(1, sizeof(*j))) == NULL) return;
    wcsncpy_s(j->here, MAX_PATH, here, _TRUNCATE);
    wcsncpy_s(j->dir, MAX_PATH, flDir, _TRUNCATE);
    wcsncpy_s(j->ver, 40, ver, _TRUNCATE);
    wcsncpy_s(j->name, 80, name, _TRUNCATE);
    if ((g_engineSend = CreateThread(NULL, 0, engine_thread, j, 0, NULL)) != NULL) atexit(report_wait);
    else free(j);
}

// After a session, if they agreed. A crash is FL ending with an error code of Windows' (access violation
// and the like).
static void report_after(const wchar_t *here, HANDLE fl, const wchar_t *ver, const wchar_t *name) {
    wchar_t args[200], v[40], n[80];
    DWORD code = 0;
    if (!report_ready(here) || report_setting() != 1 || !GetExitCodeProcess(fl, &code) || code == STILL_ACTIVE) return;
    report_word(ver, v, 40);
    report_word(name, n, 80);
    swprintf_s(args, 200, L"logs \"%s\" \"%s\"%s", v, n, code >= 0x80000000u ? L" crashed" : L"");
    report_run(here, args);
}
