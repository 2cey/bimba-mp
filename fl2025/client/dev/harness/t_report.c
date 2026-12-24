// The app's side of report.js: the arguments arrive whole and the exit code says whether it was sent.
// build.bat, then t_report.exe: prints OK.
#include <windows.h>
#include <stdio.h>
#include "../../common/flim_config.h"
#include "../../common/bimba_skin.h"

static int tool_path(const wchar_t *here, const wchar_t *name, wchar_t *out) {     // as in easyhost.h
    swprintf_s(out, MAX_PATH, L"%s%s", here, name);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}
#include "../../launcher/report.h"

int wmain(void) {
    // a stand-in report.js that writes down what it was given; only "logs" succeeds
    static const char js[] = "require('fs').writeFileSync(__dirname + '/got.txt', process.argv.slice(2).join('|'));"
                             "process.exit(process.argv[2] === 'logs' ? 0 : 1);";
    wchar_t dir[MAX_PATH], path[MAX_PATH], word[40];
    char got[200] = "";
    FILE *f = NULL;
    int ok;
    GetTempPathW(MAX_PATH - 40, dir);
    wcscat_s(dir, MAX_PATH, L"bimba t report\\");
    CreateDirectoryW(dir, NULL);
    report_word(L"a\"b\\c d", word, 40);
    ok = !wcscmp(word, L"abc d") && !report_ready(dir);
    swprintf_s(path, MAX_PATH, L"%sreport.js", dir);
    if (_wfopen_s(&f, path, L"wb") || !f) return 1;
    fputs(js, f);
    fclose(f);
    ok = ok && !report_ready(dir);                              // no webhook file: the feature stays off
    ok = ok && report_run(dir, L"logs \"25.2.3.5171\" \"the kai\"") == 1;
    swprintf_s(path, MAX_PATH, L"%sgot.txt", dir);
    if (!_wfopen_s(&f, path, L"rb") && f) { fread(got, 1, sizeof(got) - 1, f); fclose(f); }
    ok = ok && !strcmp(got, "logs|25.2.3.5171|the kai") && report_run(dir, L"engine x") == 0;
    DeleteFileW(path);
    swprintf_s(path, MAX_PATH, L"%sreport.js", dir);
    DeleteFileW(path);
    RemoveDirectoryW(dir);
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
