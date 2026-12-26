// Loads one VST2 / VST3 plugin without FL and checks what syncing depends on: does its saved state stay put,
// and does a second copy loaded from it come out the same. Run by vst_scan.py; nothing shows on screen (the
// plugin runs on a desktop of its own, so its popups are reported instead of appearing).
//   vst_probe.exe <2|3> <plugin file> [name, for a VST3 file that holds several]
// shortcut: the plugin's own state, not FL's .fst wrapper around it, and no editor window; VST3 knobs are not moved.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

typedef std::vector<unsigned char> Bytes;

static void stage(const char *s) { printf("stage %s\n", s); fflush(stdout); }
static void pump(int ms) {
    DWORD until = GetTickCount() + ms;
    MSG m;
    do {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    } while (GetTickCount() < until);
}

// ---------------- VST2 ----------------
struct AEffect;
typedef intptr_t (__cdecl *Master)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
struct AEffect {
    int32_t magic;
    intptr_t (__cdecl *dispatcher)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
    void (__cdecl *process)(AEffect *, float **, float **, int32_t);
    void (__cdecl *setParameter)(AEffect *, int32_t, float);
    float (__cdecl *getParameter)(AEffect *, int32_t);
    int32_t numPrograms, numParams, numInputs, numOutputs, flags;
    intptr_t resvd1, resvd2;
    int32_t initialDelay, realQualities, offQualities;
    float ioRatio;
    void *object, *user;
    int32_t uniqueID, version;
    void (__cdecl *processReplacing)(AEffect *, float **, float **, int32_t);
    void *processDouble;
    char future[56];
};
struct TimeInfo { double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStart, cycleEnd; int32_t num, den, smpteOffset, smpteRate, clock, flags; };

static intptr_t __cdecl master(AEffect *, int32_t op, int32_t, intptr_t, void *ptr, float) {
    static TimeInfo t = { 0, 44100, 0, 0, 120, 0, 0, 0, 4, 4, 0, 0, 0, 1 << 10 };
    switch (op) {
    case 1: return 2400;
    case 6: return 1;
    case 7: return (intptr_t)&t;
    case 16: return 44100;
    case 17: return 512;
    case 23: return 1;
    case 32: if (ptr) strcpy((char *)ptr, "Bimba"); return 1;
    case 33: if (ptr) strcpy((char *)ptr, "Bimba probe"); return 1;
    case 34: return 1;
    }
    return 0;
}

static intptr_t disp(AEffect *e, int op, int idx = 0, intptr_t val = 0, void *ptr = NULL, float opt = 0) { return e->dispatcher(e, op, idx, val, ptr, opt); }

static void run_blocks(AEffect *e, int n) {
    static float buf[64][512];
    float *in[32], *out[32];
    if (!e->processReplacing || e->numInputs > 32 || e->numOutputs > 32) return;
    for (int i = 0; i < 32; i++) { in[i] = buf[i]; out[i] = buf[32 + i]; }
    for (int i = 0; i < n; i++) { memset(buf, 0, sizeof(float) * 32 * 512); e->processReplacing(e, in, out, 512); }
}

static AEffect *open2(void *entry) {
    AEffect *e = ((AEffect *(__cdecl *)(Master))entry)(master);
    if (!e || e->magic != 0x56737450) return NULL;
    disp(e, 0);                                 // open
    disp(e, 10, 0, 0, NULL, 44100.f);
    disp(e, 11, 0, 512);
    disp(e, 12, 0, 1);                          // on
    pump(1500);                                 // sample libraries and presets load in the background
    run_blocks(e, 10);
    return e;
}
static Bytes chunk(AEffect *e) {
    void *p = NULL;
    intptr_t n = disp(e, 23, 0, 0, &p);
    if (n <= 0 || n > (64 << 20) || !p) return Bytes();
    return Bytes((unsigned char *)p, (unsigned char *)p + n);
}

static int vst2(HMODULE m) {
    void *entry = (void *)GetProcAddress(m, "VSTPluginMain");
    if (!entry) entry = (void *)GetProcAddress(m, "main");
    if (!entry) { printf("error not a VST2 plugin\n"); return 1; }
    stage("open");
    AEffect *a = open2(entry);
    if (!a) { printf("error would not start\n"); return 1; }
    int np = a->numParams, chunks = (a->flags & 32) != 0;
    stage("save");
    Bytes s1 = chunks ? chunk(a) : Bytes();
    run_blocks(a, 80); pump(700);
    Bytes s2 = chunks ? chunk(a) : Bytes();
    stage("turn knobs");
    std::vector<int> turned;
    std::vector<float> was;
    for (int k = 0; k < 8 && np > 0; k++) {
        int i = (int)((long long)k * np / 8);
        if (!turned.empty() && turned.back() == i) continue;
        float v = a->getParameter(a, i), want = v > 0.5f ? 0.25f : 0.75f;
        a->setParameter(a, i, want);
        turned.push_back(i); was.push_back(v);
    }
    run_blocks(a, 20); pump(300);
    Bytes s3 = chunks ? chunk(a) : Bytes();
    std::vector<float> pa(np > 0 ? np : 0);
    for (int i = 0; i < np; i++) pa[i] = a->getParameter(a, i);
    stage("second copy");
    AEffect *b = open2(entry);
    if (!b) { printf("error a second copy would not start\n"); return 1; }
    stage("load");
    DWORD t0 = GetTickCount();
    if (chunks) disp(b, 24, 0, (intptr_t)s3.size(), s3.empty() ? NULL : &s3[0]);
    else for (int i = 0; i < np; i++) b->setParameter(b, i, pa[i]);      // FL carries the knob values then
    DWORD ms = GetTickCount() - t0;
    run_blocks(b, 20); pump(700);
    Bytes s4 = chunks ? chunk(b) : Bytes();
    int moved = 0, carried = 0, differ = 0;
    for (size_t k = 0; k < turned.size(); k++) {
        int i = turned[k];
        if (fabsf(pa[i] - was[k]) < 0.01f) continue;          // a knob that would not move
        moved++;
        if (fabsf(b->getParameter(b, i) - pa[i]) < 0.02f) carried++;
        else { char name[256] = ""; disp(a, 8, i, 0, name); name[64] = 0; printf("lost #%d %s\n", i, name); }
    }
    for (int i = 0; i < np; i++) if (fabsf(b->getParameter(b, i) - pa[i]) >= 0.02f) differ++;
    stage("load again");
    if (chunks && !s4.empty()) disp(b, 24, 0, (intptr_t)s4.size(), &s4[0]);
    run_blocks(b, 20); pump(300);
    Bytes s5 = chunks ? chunk(b) : Bytes();
    printf("result chunks=%d bytes=%u idle_stable=%d knobs=%d/%d params_differ=%d/%d same_state=%d reload_stable=%d load_ms=%lu\n",
           chunks, (unsigned)s3.size(), s1 == s2, carried, moved, differ, np, s3 == s4, s4 == s5, ms);
    return 0;
}

// ---------------- VST3 (just the parts of the interfaces used here) ----------------
typedef int32_t i32;
typedef char TUID[16];
struct IUnknownV { virtual i32 __stdcall queryInterface(const TUID, void **) = 0; virtual uint32_t __stdcall addRef() = 0; virtual uint32_t __stdcall release() = 0; };
struct IBStream : IUnknownV {
    virtual i32 __stdcall read(void *, i32, i32 *) = 0;
    virtual i32 __stdcall write(void *, i32, i32 *) = 0;
    virtual i32 __stdcall seek(int64_t, i32, int64_t *) = 0;
    virtual i32 __stdcall tell(int64_t *) = 0;
};
struct IHostApplication : IUnknownV { virtual i32 __stdcall getName(wchar_t *) = 0; virtual i32 __stdcall createInstance(const TUID, const TUID, void **) = 0; };
struct ClassInfo { TUID cid; i32 cardinality; char category[32]; char name[64]; };
struct IPluginFactory : IUnknownV {
    virtual i32 __stdcall getFactoryInfo(void *) = 0;
    virtual i32 __stdcall countClasses() = 0;
    virtual i32 __stdcall getClassInfo(i32, ClassInfo *) = 0;
    virtual i32 __stdcall createInstance(const char *, const char *, void **) = 0;
};
struct IComponent : IUnknownV {
    virtual i32 __stdcall initialize(IUnknownV *) = 0;
    virtual i32 __stdcall terminate() = 0;
    virtual i32 __stdcall getControllerClassId(TUID) = 0;
    virtual i32 __stdcall setIoMode(i32) = 0;
    virtual i32 __stdcall getBusCount(i32, i32) = 0;
    virtual i32 __stdcall getBusInfo(i32, i32, i32, void *) = 0;
    virtual i32 __stdcall getRoutingInfo(void *, void *) = 0;
    virtual i32 __stdcall activateBus(i32, i32, i32, unsigned char) = 0;
    virtual i32 __stdcall setActive(unsigned char) = 0;
    virtual i32 __stdcall setState(IBStream *) = 0;
    virtual i32 __stdcall getState(IBStream *) = 0;
};
static const unsigned char IID_COMPONENT[16] = { 0x31,0xFF,0x31,0xE8, 0xD5,0xF2, 0x01,0x43, 0x92,0x8E,0xBB,0xEE,0x25,0x69,0x78,0x02 };

struct Stream : IBStream {
    Bytes d;
    int64_t at = 0;
    i32 __stdcall queryInterface(const TUID, void **o) override { *o = NULL; return -1; }
    uint32_t __stdcall addRef() override { return 1; }
    uint32_t __stdcall release() override { return 1; }
    i32 __stdcall read(void *p, i32 n, i32 *got) override {
        i32 left = (i32)((int64_t)d.size() - at), k = n < left ? n : left;
        if (k < 0) k = 0;
        if (k) memcpy(p, &d[(size_t)at], k);
        at += k;
        if (got) *got = k;
        return 0;
    }
    i32 __stdcall write(void *p, i32 n, i32 *put) override {
        if (n < 0 || at + n > (64 << 20)) return 1;
        if ((size_t)(at + n) > d.size()) d.resize((size_t)(at + n));
        if (n) memcpy(&d[(size_t)at], p, n);
        at += n;
        if (put) *put = n;
        return 0;
    }
    i32 __stdcall seek(int64_t p, i32 mode, int64_t *res) override {
        int64_t to = mode == 0 ? p : mode == 1 ? at + p : (int64_t)d.size() + p;
        if (to < 0) return 1;
        at = to;
        if (res) *res = at;
        return 0;
    }
    i32 __stdcall tell(int64_t *p) override { *p = at; return 0; }
};
struct Host : IHostApplication {
    // only what this object is: a plugin asking for more and getting this back would call into the wrong functions
    i32 __stdcall queryInterface(const TUID iid, void **o) override {
        static const unsigned char UNKNOWN[16] = { 0,0,0,0, 0,0,0,0, 0xC0,0,0,0, 0,0,0,0x46 };
        static const unsigned char APP[16] = { 0xCC,0x95,0xE5,0x58, 0x2D,0xDB, 0x69,0x49, 0x8B,0x6A,0xAF,0x8C,0x36,0xA6,0x64,0xE5 };
        if (memcmp(iid, UNKNOWN, 16) && memcmp(iid, APP, 16)) { *o = NULL; return -1; }
        *o = this;
        return 0;
    }
    uint32_t __stdcall addRef() override { return 1; }
    uint32_t __stdcall release() override { return 1; }
    i32 __stdcall getName(wchar_t *n) override { wcscpy(n, L"Bimba probe"); return 0; }
    i32 __stdcall createInstance(const TUID, const TUID, void **o) override { *o = NULL; return 1; }
};
static Host g_host;

static IComponent *open3(IPluginFactory *f, const ClassInfo &ci) {
    IComponent *c = NULL;
    if (f->createInstance(ci.cid, (const char *)IID_COMPONENT, (void **)&c) != 0 || !c) return NULL;
    if (c->initialize(&g_host) != 0) return NULL;
    c->setActive(1);
    pump(1500);
    return c;
}
static Bytes state(IComponent *c, int *ok) {
    Stream s;
    int r = c->getState(&s);
    if (ok) *ok = r == 0;
    return s.d;
}
static int load(IComponent *c, const Bytes &b) { Stream s; s.d = b; return c->setState(&s); }

static int vst3(HMODULE m, const char *name) {
    typedef bool (__cdecl *InitFn)();
    typedef IPluginFactory *(__stdcall *FactoryFn)();
    InitFn init = (InitFn)GetProcAddress(m, "InitDll");
    FactoryFn get = (FactoryFn)GetProcAddress(m, "GetPluginFactory");
    if (!get) { printf("error not a VST3 plugin\n"); return 1; }
    stage("open");
    if (init) init();
    IPluginFactory *f = get();
    if (!f) { printf("error would not start\n"); return 1; }
    ClassInfo ci, c0;
    int found = 0;
    for (i32 i = 0; i < f->countClasses(); i++)          // one file can hold many plugins: the named one, else the first
        if (f->getClassInfo(i, &c0) == 0 && !strncmp(c0.category, "Audio Module Class", 32)) {
            int named = name && !strncmp(c0.name, name, 63);
            if (!found || named) { ci = c0; found = 1; }
            if (named) break;
        }
    if (!found) { printf("error no instrument inside\n"); return 1; }
    IComponent *a = open3(f, ci);
    if (!a) { printf("error would not start\n"); return 1; }
    stage("save");
    int ok = 0;
    Bytes s1 = state(a, &ok);
    pump(700);
    Bytes s2 = state(a, NULL);
    if (!ok) { printf("error would not save its state\n"); return 1; }
    stage("second copy");
    IComponent *b = open3(f, ci);
    if (!b) { printf("error a second copy would not start\n"); return 1; }
    stage("load");
    DWORD t0 = GetTickCount();
    int lr = load(b, s2);
    DWORD ms = GetTickCount() - t0;
    pump(700);
    Bytes s3 = state(b, NULL);
    stage("load again");
    load(b, s3);
    pump(300);
    Bytes s4 = state(b, NULL);
    printf("result chunks=1 bytes=%u idle_stable=%d loaded=%d same_state=%d reload_stable=%d load_ms=%lu\n",
           (unsigned)s2.size(), s1 == s2, lr == 0, s2 == s3, s3 == s4, ms);
    return 0;
}

// ---------------- off screen ----------------
struct Seen { char text[200]; int n; };
static BOOL CALLBACK see(HWND h, LPARAM lp) {
    Seen *s = (Seen *)lp;
    char t[80] = "", c[64] = "";
    RECT r;
    if (!IsWindowVisible(h) || !GetWindowRect(h, &r) || r.right - r.left < 80 || r.bottom - r.top < 40) return TRUE;
    GetWindowTextA(h, t, sizeof(t));
    GetClassNameA(h, c, sizeof(c));
    if (s->n++ < 2) _snprintf(s->text + strlen(s->text), sizeof(s->text) - strlen(s->text) - 1, "[%s|%s]", t, c);
    return TRUE;
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "child")) {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        setvbuf(stdout, NULL, _IONBF, 0);
        OleInitialize(NULL);
        wchar_t path[MAX_PATH], dir[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, argv[3], -1, path, MAX_PATH);
        wcscpy(dir, path);
        if (wchar_t *slash = wcsrchr(dir, L'\\')) *slash = 0;
        stage("load file");
        HMODULE m = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m) { printf("error file would not load (%lu)\n", GetLastError()); return 1; }
        int r = argv[2][0] == '2' ? vst2(m) : vst3(m, argc > 4 ? argv[4] : NULL);
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), r);      // unloading many plugins hangs or crashes; not what is tested
    }
    if (argc != 3 && argc != 4) { printf("error usage\n"); return 1; }

    // parent: the plugin runs in a child on a desktop nobody sees
    HDESK desk = CreateDesktopW(L"bimba_probe", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!desk) { printf("error no hidden desktop (%lu)\n", GetLastError()); return 1; }
    char self[MAX_PATH], cmd[3 * MAX_PATH];
    GetModuleFileNameA(NULL, self, MAX_PATH);
    _snprintf(cmd, sizeof(cmd) - 1, "\"%s\" child %s \"%s\" \"%s\"", self, argv[1], argv[2], argc > 3 ? argv[3] : "");
    cmd[sizeof(cmd) - 1] = 0;
    STARTUPINFOA si = { sizeof(si) };
    si.lpDesktop = (char *)"bimba_probe";
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    SetHandleInformation(si.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { printf("error could not start (%lu)\n", GetLastError()); return 1; }
    Seen seen = { "", 0 };
    DWORD t0 = GetTickCount(), code = 0;
    int hung = 0;
    while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) {
        Seen now = { "", 0 };
        EnumDesktopWindows(desk, see, (LPARAM)&now);
        if (now.n) seen = now;
        if (GetTickCount() - t0 > 60000) { TerminateProcess(pi.hProcess, 99); hung = 1; WaitForSingleObject(pi.hProcess, 5000); break; }
    }
    GetExitCodeProcess(pi.hProcess, &code);
    if (seen.n) printf("window %s\n", seen.text);
    printf("exit %lu hung %d\n", code, hung);
    return 0;
}
