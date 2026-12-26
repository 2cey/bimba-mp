// Headless crash test of the code that handles what a friend sends: the engine is built into this program with
// a fake FL (rack, patterns, note arrays) under AddressSanitizer. No windows, no network.
//   t_fuzz.exe [seed] [rounds]   prints OK, or what broke and the seed to repeat it. A step stuck for 10 s is a hang.
// shortcut: FL's own functions are stand-ins, so a crash or freeze inside FL itself can't show up here.
#include "../../engine/flim_engine.c"

#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s (seed %u, step %d, line %d)\n", what, g_seed0, g_step, __LINE__); exit(1); } } while (0)

static unsigned g_seed0, g_seed;
static int g_step;
static volatile LONG g_alive;
static const char *g_doing = "start", *g_doingMsg = "";

static unsigned rnd(unsigned n) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return n ? g_seed % n : 0; }

static DWORD WINAPI watchdog(LPVOID p) {
    LONG last = -1;
    (void)p;
    for (;;) {
        Sleep(10000);
        if (g_alive == last) { printf("FAIL hang in %s (seed %u, step %d): %.400s\n", g_doing, g_seed0, g_step, g_doingMsg); fflush(stdout); ExitProcess(2); }
        last = g_alive;
    }
}

// ---- the fake FL ----
typedef struct { void **vmt; unsigned char *data; unsigned esize, count, cap; } FakeArr;   // data +8, count +0x14
typedef struct { char pad[8]; void **items; int count; } FakeList;
static struct { char *pats; CRITICAL_SECTION *lock; FakeList **chans, **shown; } g_root;
static CRITICAL_SECTION g_fakeLock;
static FakeList g_list, *g_listAt = &g_list;          // FL keeps a global pointing at the list's pointer

static void fake_add(void *p, const void *rec) {
    FakeArr *a = (FakeArr *)p;
    if (a->count == a->cap) { a->cap = a->cap ? a->cap * 2 : 8; a->data = (unsigned char *)realloc(a->data, (size_t)a->cap * NOTE_SIZE); }
    memcpy(a->data + (size_t)a->count++ * NOTE_SIZE, rec, NOTE_SIZE);
}
static void *g_vmt[2] = { NULL, (void *)fake_add };
static FakeArr *fake_slot(int p) { return *(FakeArr **)(g_root.pats + (size_t)p * PAT_STRIDE + PAT_NOTES); }
static void *fake_arr(int p, char create) {
    CHECK(p >= 0 && p < MAX_PAT, "pattern number out of range reached FL");
    FakeArr *a = fake_slot(p);
    if (!a && create) {
        a = (FakeArr *)calloc(1, sizeof(FakeArr)); a->vmt = g_vmt; a->esize = NOTE_SIZE;
        *(FakeArr **)(g_root.pats + (size_t)p * PAT_STRIDE + PAT_NOTES) = a;
    }
    return a;
}
static void fake_del(void *p, int k, char flag) {
    FakeArr *a = (FakeArr *)p;
    (void)flag;
    CHECK(k >= 0 && (unsigned)k < a->count, "delete of a note that isn't there");
    memmove(a->data + (size_t)k * NOTE_SIZE, a->data + (size_t)(k + 1) * NOTE_SIZE, (size_t)(a->count - k - 1) * NOTE_SIZE);
    a->count--;
}

static void fake_init(void) {
    static void *items[MAX_CH];
    int i;
    InitializeCriticalSection(&g_sendLock); InitializeCriticalSection(&g_slotLock); InitializeCriticalSection(&g_qLock);
    InitializeCriticalSection(&g_heldLock); InitializeCriticalSection(&g_ulockLock); InitializeCriticalSection(&g_fncLock);
    InitializeCriticalSection(&g_netTextLock); InitializeCriticalSection(&g_sampleLock); InitializeCriticalSection(&g_outLock);
    InitializeCriticalSection(&g_inLock); InitializeCriticalSection(&g_fakeLock);
    PAT_STRIDE = 0xC0; CH_GRID = 0x100;                    // these names are fields of g_fl
    PATARR_VA = IMG_BASE; NOTELOCK_VA = IMG_BASE + 8; CHANLIST_VA = IMG_BASE + 16; CHANFILT_VA = IMG_BASE + 24;
    g_flBase = (char *)&g_root;
    g_root.pats = (char *)calloc(MAX_PAT, 0xC0);
    g_root.lock = &g_fakeLock;
    for (i = 0; i < MAX_CH; i++) items[i] = calloc(1, 0x200);
    g_list.items = items;
    g_root.chans = g_root.shown = &g_listAt;
    g_noteArr = fake_arr; g_noteDel = fake_del;
}

// run what the receive side queued; only note tasks run, the rest need far more of FL and are just freed
static void drain(void) {
    while (g_qh != g_qt) {
        QItem it = g_q[g_qh];
        g_qh = (g_qh + 1) % QCAP;
        g_alive++;
        if (it.type == T_NOTES) { g_doing = "do_notes"; do_notes(&it); free(it.order); }
        else if (it.type == T_NOTESYNC) { g_doing = "do_notesync"; do_notesync(&it); free(it.order); }
        else if (it.type == T_CLIPS || it.type == T_ORDER || it.type == T_FXSYNC) free(it.order);
        else if (it.type == T_LOAD || it.type == T_ADDCH) { if (it.path) { DeleteFileA(it.path); free(it.path); } }
        else if (it.type == T_META || it.type == T_PATOP || it.type == T_SENDBACK || it.type == T_HINT) free(it.path);
    }
}

static void feed(const char *m) {
    size_t n = strlen(m) + 1;
    char *exact = (char *)malloc(n);        // exact size, so a read past the end is caught
    memcpy(exact, m, n);
    g_doing = "handle_msg"; g_doingMsg = exact; g_alive++;
    handle_msg(exact);
    drain();
    g_doingMsg = "";
    free(exact);
}

// ---- notes ----
static void rand_note(unsigned char *r, unsigned grp) {
    memset(r, 0, NOTE_SIZE);
    *(int *)r = (int)rnd(8) * 96;
    *(unsigned short *)(r + NOTE_GRP_OFS) = (unsigned short)grp;
    *(int *)(r + 8) = 24 + (int)rnd(3) * 24;
    *(unsigned short *)(r + 12) = (unsigned short)(48 + rnd(12));
    r[NOTE_SEL_OFS] = (unsigned char)(rnd(4) ? 0 : NOTE_SEL_BIT);
}
static int by_bytes(const void *a, const void *b) { return memcmp(a, b, NOTE_SIZE); }
// the notes of group g (inside) or of all others, selection ignored, sorted
static unsigned pick(const unsigned char *d, unsigned n, unsigned g, int inside, unsigned char *out) {
    unsigned i, k = 0;
    for (i = 0; i < n; i++) {
        const unsigned char *r = d + (size_t)i * NOTE_SIZE;
        if ((*(const unsigned short *)(r + NOTE_GRP_OFS) == g) != inside) continue;
        memcpy(out + (size_t)k * NOTE_SIZE, r, NOTE_SIZE);
        out[(size_t)k * NOTE_SIZE + NOTE_SEL_OFS] &= (unsigned char)~NOTE_SEL_BIT;
        k++;
    }
    qsort(out, k, NOTE_SIZE, by_bytes);
    return k;
}
static unsigned char *snapshot(int p, unsigned *n) {
    FakeArr *a = fake_slot(p);
    *n = a ? a->count : 0;
    unsigned char *c = (unsigned char *)malloc((size_t)*n * NOTE_SIZE + 1);
    if (*n) memcpy(c, a->data, (size_t)*n * NOTE_SIZE);
    return c;
}
static void local_edit(int p) {
    FakeArr *a = (FakeArr *)fake_arr(p, 1);
    unsigned char r[NOTE_SIZE];
    if (a->count && !rnd(3)) fake_del(a, (int)rnd(a->count), 0);
    else if (a->count < 200 && g_list.count) { rand_note(r, rnd((unsigned)g_list.count)); fake_add(a, r); }
}
// the friend's (or this) rack changes: FL drops the notes of channels that are gone
static void rack(int n) {
    int p;
    unsigned i;
    g_list.count = n;
    for (p = 1; p <= 4; p++) {
        FakeArr *a = fake_slot(p);
        if (!a) continue;
        for (i = a->count; i-- > 0; ) if (*(unsigned short *)(a->data + (size_t)i * NOTE_SIZE + NOTE_GRP_OFS) >= n) fake_del(a, (int)i, 0);
    }
}
static void msg_data(char *m, size_t cap, const char *head, const unsigned char *d, int bytes) {
    int o = sprintf_s(m, cap, "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{%s,\"data\":\"", head);
    b64enc(d, bytes, m + o);
    strcat_s(m, cap, "\"}}");
}

// a friend's notes for one channel replace that channel's notes here and nothing else
static void notes_test(int rounds) {
    static unsigned char send[64 * NOTE_SIZE], x[1024 * NOTE_SIZE], y[1024 * NOTE_SIZE];
    static char m[64 * 1024];
    char head[96];
    InterlockedExchange(&g_notesMerge, 0);
    rack(3);
    for (g_step = 0; g_step < rounds; g_step++) {
        int p = 1 + (int)rnd(4);
        unsigned g, i, n, nb, na, a, b;
        if (!rnd(20)) rack((int)rnd(30));
        for (i = rnd(4); i > 0; i--) local_edit(p);
        g = rnd((unsigned)g_list.count + 2);                    // sometimes a channel we don't have (yet)
        n = rnd(8);
        for (i = 0; i < n; i++) rand_note(send + (size_t)i * NOTE_SIZE, g);
        unsigned char *before = snapshot(p, &nb);
        sprintf_s(head, sizeof(head), "\"kind\":\"notes.part\",\"pat\":%d,\"grp\":%u", p, g);
        msg_data(m, sizeof(m), head, send, (int)(n * NOTE_SIZE));
        feed(m);
        unsigned char *after = snapshot(p, &na);
        CHECK(nb < 1024 && na < 1024, "notes piling up");
        if (g >= (unsigned)g_list.count) CHECK(na == nb && (!na || !memcmp(before, after, (size_t)na * NOTE_SIZE)), "notes changed for a channel that isn't here");
        else {
            a = pick(after, na, g, 1, x); b = pick(send, n, g, 1, y);
            CHECK(a == b && !memcmp(x, y, (size_t)a * NOTE_SIZE), "that channel's notes differ from what was sent");
            a = pick(after, na, g, 0, x); b = pick(before, nb, g, 0, y);
            CHECK(a == b && !memcmp(x, y, (size_t)a * NOTE_SIZE), "another channel's notes changed");
        }
        free(before); free(after);
    }
}

// simultaneous editing: a friend's changes (and damaged ones) merged with ours
static void merge_test(int rounds) {
    static char m[1024 * 1024];
    char head[96];
    FncState peer[5];
    int i;
    memset(peer, 0, sizeof(peer));
    InterlockedExchange(&g_notesMerge, 1);
    rack(3);
    for (g_step = 0; g_step < rounds; g_step++) {
        int p = 1 + (int)rnd(4), full = !rnd(10);
        unsigned n = rnd(10), changed = 0, bytes = 0, k;
        static unsigned char notes[16 * NOTE_SIZE];
        FncEntry *delta = NULL;
        unsigned char *wire;
        if (!rnd(30)) rack((int)rnd(30));
        for (k = rnd(3); k > 0; k--) local_edit(p);
        if (!peer[p].known || !rnd(40)) { unsigned char scope[16]; fnc_scope_of(NULL, 0, scope); fnc_free(&peer[p]); fnc_seed(&peer[p], NULL, 0, scope); }
        for (k = 0; k < n; k++) rand_note(notes + (size_t)k * NOTE_SIZE, rnd(32));
        qsort(notes, n, NOTE_SIZE, fnc_notecmp);
        fnc_capture(&peer[p], notes, n, fnc_new_id, &delta, &changed, 100000);
        wire = full ? fnc_pack(&peer[p], peer[p].entries, peer[p].count, &bytes) : fnc_pack(&peer[p], delta, changed, &bytes);
        if (wire && bytes) {
            if (!rnd(5)) for (k = 1 + rnd(6); k > 0; k--) wire[rnd(bytes)] = (unsigned char)rnd(256);
            if (!rnd(10)) bytes = rnd(bytes);
            sprintf_s(head, sizeof(head), "\"kind\":\"%s\",\"pat\":%d", full ? "notes.mergefull" : "notes.merge", p);
            if (bytes < 500000) { msg_data(m, sizeof(m), head, wire, (int)bytes); feed(m); }
        }
        free(wire); free(delta);
        for (i = 1; i <= 4; i++) { FakeArr *a = fake_slot(i); CHECK(!a || a->count < 100000, "notes piling up"); }
    }
    for (i = 0; i < 5; i++) fnc_free(&peer[i]);
}

// every kind of message, damaged in random ways
static const char *SEEDS[] = {
    "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"param.set\",\"id\":1879048192,\"v\":12800}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"plug.state\",\"unit\":\"ch\",\"ch\":2,\"data\":\"RkxoZAYAAAAwABQAYABGTGR0DAAAAMQIQwA6AFwAYQAAANVBBAECAwQ=\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"chan.add\",\"unit\":\"ch\",\"ch\":3,\"data\":\"RkxoZAYAAAAwABQAYABGTGR0AgAAAEAB\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"chan.del\",\"ch\":2}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"chan.order\",\"n\":3,\"from\":[2,0,1]}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"plug.full\",\"nch\":2,\"items\":[{\"unit\":\"ch\",\"ch\":0,\"data\":\"RkxoZA==\"},{\"unit\":\"fx\",\"trk\":1,\"slot\":2,\"data\":\"RkxoZA==\"}]}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"notes.set\",\"pat\":2,\"data\":\"AAAAAAAAAAAwAAAAPAAAAAAAAAAAAAAA\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"notes.part\",\"pat\":1,\"grp\":1,\"data\":\"AAAAAAAAAQAwAAAAPAAAAAAAAAAAAAAA\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"notes.full\",\"items\":[{\"pat\":1,\"data\":\"AAAAAAAAAAAwAAAAPAAAAAAAAAAAAAAA\"},{\"pat\":999,\"data\":\"\"}]}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"notes.mergereq\",\"pat\":3}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"clips.part\",\"arr\":0,\"grp\":499,\"data\":\"AAAAAAAAAAAwAAAAPAAAAAAAAAAAAAAA\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"clips.set\",\"arr\":0,\"data\":\"AAAAAAAAAAAwAAAAPAAAAAAAAAAAAAAA\"}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"meta.set\",\"e\":\"ch\",\"i\":1,\"n\":\"kick\",\"c\":255}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"pat.op\",\"s\":1,\"p\":[1,2,3],\"a\":1,\"b\":0}}",
    "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"react\",\"k\":2}}",
    "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"nope\",\"why\":1}}",
    "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"focus\",\"w\":\"Piano roll \\u00b7 fx \\\"one\\\"\"}}",
    "{\"t\":\"op\",\"from\":\"fl-1\",\"op\":{\"kind\":\"cur\",\"w\":\"pr\",\"p\":1,\"x\":100,\"y\":60}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"state.full\",\"vals\":[[1879048192,12800],[1879048193,0]]}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"fx.clear\",\"trk\":1,\"slot\":2}}",
    "{\"t\":\"op\",\"op\":{\"kind\":\"moment\"}}",
    "{\"t\":\"welcome\",\"session\":\"01\",\"role\":\"leader\",\"you\":{\"id\":\"fl-1\",\"name\":\"a\",\"role\":\"leader\"},\"peers\":[{\"id\":\"fl-1\",\"name\":\"a\",\"role\":\"leader\"}],\"notes\":\"merge\",\"ends_in\":5000,\"blob\":\"00\"}",
    "{\"t\":\"presence\",\"peers\":[{\"id\":\"fl-2\",\"name\":\"kube\",\"role\":\"member\"}]}",
    "{\"t\":\"lock\",\"key\":\"pat:1:0\",\"granted\":true,\"owner\":\"fl-2\"}",
    "{\"t\":\"lock_released\",\"key\":\"param:1879048192\"}",
    "{\"t\":\"log\",\"from\":\"kube\",\"m\":\"hello\"}",
    "{\"t\":\"error\",\"code\":\"cooldown\",\"cooldown\":3000}",
    "{\"t\":\"leader_left\"}",
};
static void message_test(int rounds) {
    static const char *ODD[] = { "-1", "0", "999", "1000", "65536", "2147483647", "4294967295", "99999999999999999999", "\"", "\\", "]", "}", ",", "\"data\":\"", "\"pat\":", "==" };
    static char m[8192], t[8192];
    rack(4);
    for (g_step = 0; g_step < rounds; g_step++) {
        int muts = (int)rnd(7);
        strcpy_s(m, sizeof(m), SEEDS[rnd(sizeof(SEEDS) / sizeof(SEEDS[0]))]);
        while (muts-- > 0) {
            size_t len = strlen(m), at = rnd((unsigned)len + 1), run = rnd(12) + 1;
            if (!len) break;
            if (run > len - at) run = len - at;
            switch (rnd(5)) {
            case 0: if (at < len) m[at] = (char)(1 + rnd(255)); break;
            case 1: memmove(m + at, m + at + run, len - at - run + 1); break;                              // cut
            case 2: if (len + run < sizeof(m)) memmove(m + at + run, m + at, len - at + 1); break;           // repeat
            case 3: m[at] = 0; break;
            default: {
                const char *odd = ODD[rnd(sizeof(ODD) / sizeof(ODD[0]))];
                if (len + strlen(odd) < sizeof(m)) { sprintf_s(t, sizeof(t), "%.*s%s%s", (int)at, m, odd, m + at); strcpy_s(m, sizeof(m), t); }
            }
            }
        }
        // a project message would hand FL a whole project to open: not part of this test
        if (strstr(m, "project.")) continue;
        feed(m);
        g_projBusy = 0;
    }
}

int main(int argc, char **argv) {
    char dir[MAX_PATH];
    int rounds = argc > 2 ? atoi(argv[2]) : 20000;
    g_seed0 = g_seed = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 1;
    if (!g_seed) g_seed0 = g_seed = 1;
    setvbuf(stdout, NULL, _IONBF, 0);
    // the engine's log and temp files go to a folder of our own, not into the real log
    GetTempPathA(MAX_PATH, dir);
    strcat_s(dir, MAX_PATH, "bimba_fuzz");
    CreateDirectoryA(dir, NULL);
    SetEnvironmentVariableA("TMP", dir); SetEnvironmentVariableA("TEMP", dir);
    fake_init();
    CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    notes_test(rounds); printf("notes: %d steps fine\n", rounds);
    merge_test(rounds); printf("merge: %d steps fine\n", rounds);
    message_test(rounds * 5); printf("messages: %d damaged messages fine\n", rounds * 5);
    { char log[MAX_PATH + 32]; sprintf_s(log, sizeof(log), "%s\\bimba_engine_fl25.log", dir); if (argc < 4) DeleteFileA(log); }
    printf("OK\n");
    return 0;
}
