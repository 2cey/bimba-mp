// Bimba-Multiplayer-Setup.exe: this program with the app's zip appended (package.py). Unpacks into
// %LOCALAPPDATA%\Programs\Bimba-Multiplayer (no admin) with Windows' own tar.exe, adds a desktop shortcut
// and opens the app.   Setup.exe [folder]: only unpack, into that folder (for testing)
#define UNICODE
#define _UNICODE
#include <windows.h>
#include "../common/bimba_skin.h"
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "user32.lib")

static int run(const wchar_t *exe, wchar_t *cmd, const wchar_t *dir, int wait) {
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, wait ? CREATE_NO_WINDOW : 0, NULL, dir, &si, &pi)) return 0;
    if (wait) { WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); }
    else code = 0;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return code == 0;
}

static void shortcut(const wchar_t *target, const wchar_t *dir) {
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    PWSTR desktop = NULL;
    wchar_t path[MAX_PATH * 2];
    if (FAILED(CoInitialize(NULL))) return;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desktop))
        && SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link))) {
        link->lpVtbl->SetPath(link, target);
        link->lpVtbl->SetWorkingDirectory(link, dir);
        if (SUCCEEDED(link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&file))) {
            swprintf_s(path, MAX_PATH * 2, L"%s\\Bimba-Multiplayer.lnk", desktop);
            file->lpVtbl->Save(file, path, TRUE);
            file->lpVtbl->Release(file);
        }
        link->lpVtbl->Release(link);
    }
    CoTaskMemFree(desktop);
    CoUninitialize();
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR args, int show) {
    wchar_t self[MAX_PATH], tar[MAX_PATH], dir[MAX_PATH * 2], exe[MAX_PATH * 2], cmd[MAX_PATH * 3];
    wchar_t **argv;
    int argc = 0, test;
    PWSTR local = NULL;
    (void)inst; (void)prev; (void)args; (void)show;
    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    test = argc == 2;
    if (test) wcscpy_s(dir, MAX_PATH * 2, argv[1]);
    else {
        if (FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &local))) return 1;
        swprintf_s(dir, MAX_PATH * 2, L"%s\\Programs\\Bimba-Multiplayer", local);
        CoTaskMemFree(local);
    }
    SHCreateDirectoryExW(NULL, dir, NULL);
    GetModuleFileNameW(NULL, self, MAX_PATH);
    GetSystemDirectoryW(tar, MAX_PATH);
    wcscat_s(tar, MAX_PATH, L"\\tar.exe");                      // the one in System32, never one found on PATH
    swprintf_s(cmd, MAX_PATH * 3, L"tar.exe -xf \"%s\"", self);
    if (!run(tar, cmd, dir, 1)) {
        if (!test) skin_box(NULL, L"Couldn't install. Close Bimba-Multiplayer and FL Studio, then run Setup again.",
                               L"Bimba-Multiplayer Setup", MB_OK | MB_ICONWARNING);
        return 1;
    }
    if (test) return 0;
    swprintf_s(exe, MAX_PATH * 2, L"%s\\bimba-multiplayer.exe", dir);
    shortcut(exe, dir);
    swprintf_s(cmd, MAX_PATH * 3, L"\"%s\"", exe);
    if (!run(exe, cmd, dir, 0))
        skin_box(NULL, L"Installed. Open Bimba-Multiplayer from your desktop.", L"Bimba-Multiplayer Setup", MB_OK);
    return 0;
}
