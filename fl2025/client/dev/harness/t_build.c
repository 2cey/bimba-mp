// Offline test of which project builds an FL may load. build.bat, then t_build.exe: prints OK.
#include "../../engine/flim_engine.c"

int main(int argc, char **argv) {
    if (argc == 3) {     // t_build in.fst out.fst: what a FL 2024 host would load
        size_t n; unsigned char *d = read_file(argv[1], &n); FILE *f;
        n = preset_for_2024(d, n, "24.2.2.4597");
        if (fopen_s(&f, argv[2], "wb")) return 1;
        fwrite(d, 1, n, f); fclose(f); return 0;
    }
    int ok = build_can_load("25.2.3.5171", "25.2.4.5242")     // older host, newer member
          && build_can_load("25.2.4.5242", "25.2.4.5242")
          && !build_can_load("25.2.4.5242", "25.2.3.5171")    // newer project into older FL: never
          && build_can_load("25.1.4.4951", "25.2.4.5242")     // 25.1 hosting a 25.2 friend
          && !build_can_load("25.2.4.5242", "25.1.4.4951")    // never the other way
          && !build_can_load("26.2.3.5893", "25.2.4.5242")
          && !build_can_load("?", "25.2.4.5242")
          && build_can_load("24.2.2.4597", "25.2.3.5171")     // FL 2024 hosting a 2025 friend
          && !build_can_load("25.2.3.5171", "24.2.2.4597");   // never the other way
    {   // Insert 9, slot 2 changed plugins before parameter 1 went from 1 to 500.
        Slot knob = {0};
        Unit fx = {0};
        int unit, track, slot;
        knob.id = 0x72428001u;
        knob.last = 500;
        knob.sendPending = 1;
        fx.inst = &fx;
        ok = ok && plug_param_unit(knob.id, &unit, &track, &slot) && unit == U_FX && track == 9 && slot == 2;
        ok = ok && fx_param_stale(&knob, &fx, &knob) && !knob.sendPending;
        fx.identAt = 123;
        ok = ok && fx_param_stale(&knob, &fx, &fx);
        fx.identAt = 0;
        ok = ok && !fx_param_stale(&knob, &fx, &fx) && fx_param_stale(&knob, &fx, NULL);
        ok = ok && !plug_param_unit(0x72421f01u, &unit, &track, &slot);
    }
    // a newer preset gets our stamp; an older one and another release keep theirs
    {
        static const unsigned char head[] = "FLhd\6\0\0\0\0\0\0\0\0\0FLdt\x13\0\0\0\xC7\x0C";
        unsigned char f[64], g[64];
        uint32_t build = 5242, got;
        size_t at = sizeof(head) - 1;
        memcpy(f, head, at);
        memcpy(f + at, "25.2.4.5242", 12); at += 12;
        f[at++] = 159; memcpy(f + at, &build, 4); at += 4;
        memcpy(g, f, at);
        restamp_preset(g, at, "25.2.5.6000"); ok = ok && !memcmp(f, g, at);
        restamp_preset(g, at, "26.2.3.5893"); ok = ok && !memcmp(f, g, at);
        restamp_preset(g, at, "24.2.2.4597"); ok = ok && !memcmp(f, g, at);    // 2024: preset_for_2024's job
        restamp_preset(g, at, "25.1.4.4951");                                  // a 25.1 host, a 25.2 friend
        ok = ok && !strcmp((char *)g + sizeof(head) - 1, "25.1.4.4951");
        memcpy(g, f, at);
        restamp_preset(g, at, "25.2.3.5171");
        memcpy(&got, g + at - 4, 4);
        ok = ok && !strcmp((char *)g + sizeof(head) - 1, "25.2.3.5171") && got == 5171;
    }
    // the host's project: a newer patch is relabelled and loads; a newer release never does
    {
        static const unsigned char head[] = "FLhd\6\0\0\0\0\0\0\0\0\0FLdt\x13\0\0\0\xC7\x0C";
        unsigned char f[64];
        char theirs[32], mine[32];
        uint32_t build = 5319;
        size_t at = sizeof(head) - 1;
        g_fl.build = L"25.2.3.5171";
        memcpy(f, head, at);
        memcpy(f + at, "25.2.5.5319", 12); at += 12;
        f[at++] = 159; memcpy(f + at, &build, 4); at += 4;
        ok = ok && project_fit(f, at, theirs, mine) && !strcmp((char *)f + sizeof(head) - 1, "25.2.3.5171");
        memcpy(f + sizeof(head) - 1, "26.2.3.5893", 12);
        ok = ok && !project_fit(f, at, theirs, mine) && !strcmp((char *)f + sizeof(head) - 1, "26.2.3.5893");
        g_fl.build = L"25.1.4.4951";
        memcpy(f + sizeof(head) - 1, "25.2.4.5242", 12);
        ok = ok && !project_fit(f, at, theirs, mine) && !strcmp((char *)f + sizeof(head) - 1, "25.2.4.5242");
        g_fl.build = L"25.2.4.5242";
        memcpy(f + sizeof(head) - 1, "25.1.4.4951", 12);
        ok = ok && project_fit(f, at, theirs, mine) && !strcmp((char *)f + sizeof(head) - 1, "25.1.4.4951");
    }
    // a 2025 preset for a FL 2024 host: events 54 and 172 go, the stamp and chunk length follow
    {
        unsigned char f[] = "FLhd\6\0\0\0\0\0\0\0\0\0FLdt\x25\0\0\0" "\xC7\x0C" "25.2.3.5171\0" "\x9F\x33\x14\0\0"
                            "\xAC\1\1\0\xC0" "\x36" "F\0L\0\0\0" "\x25\1" "\xC9\2" "x";
        unsigned char w[] = "FLhd\6\0\0\0\0\0\0\0\0\0FLdt\x19\0\0\0" "\xC7\x0C" "24.2.2.4597\0" "\x9F\xF5\x11\0\0"
                            "\x25\1" "\xC9\2" "x";
        size_t n = sizeof(f);                 // the literal's final 0 is the string event's second byte
        ok = ok && preset_for_2024(f, n, "25.2.3.5171") == n;
        ok = ok && preset_for_2024(f, n, "24.2.2.4597") == sizeof(w) && !memcmp(f, w, sizeof(w));
    }
    // exports are recognised by FL's render window; a friend's arrow glides and arrives
    ok = ok && is_render_caption(L"Rendering to beat.mp3") && is_render_caption(L"\xE001 Rendering to beat.wav")
            && !is_render_caption(L"Mixer - Master") && !is_render_caption(L"Render settings");
    {
        float at = 0;
        int i;
        at = cur_ease(at, 1000, 15);
        ok = ok && at > 0 && at < 1000;
        for (i = 0; i < 60; i++) at = cur_ease(at, 1000, 15);
        ok = ok && at == 1000;
    }
    // the playlist's drawn-clip list is found from the loop that walks it, and only if found exactly once
    {
        static const unsigned char loop[] =
            "\x48\x8b\x85\xf0\0\0\0\x48\x8b\x80\x18\x06\0\0\x83\x78\x10\0\x0f\x8e\x5e\x03\0\0"
            "\x48\x8b\x85\xf0\0\0\0\x48\x8b\x98\x18\x06\0\0\x33\xc0";
        unsigned char code[128] = { 0x90 };
        memcpy(code + 1, loop, 40);
        ok = ok && pl_drawn_ofs(code, sizeof(code)) == 0x618 && pl_drawn_ofs(code, 40) == 0;
        code[1 + 34] = 0x20;                            // the two loads disagree: not the loop
        ok = ok && pl_drawn_ofs(code, sizeof(code)) == 0;
        memcpy(code + 1, loop, 40); memcpy(code + 60, loop, 40);
        ok = ok && pl_drawn_ofs(code, sizeof(code)) == 0;      // two matches: don't guess
    }
    // a value FL only showed for a moment is sent again after a pause that changed nothing
    ok = ok && proj_stale(10000, 9990, 12800, 2561) && proj_stale(10000, 10005, 12800, 2561)
            && !proj_stale(10000, 0, 12800, 2561) && !proj_stale(10000, 1000, 12800, 2561)
            && !proj_stale(10000, 9990, 2561, 2561) && !proj_stale(10000, 9990, 12800, REC_NONE);
    // backups: time spent doesn't count as a change; pruning keeps the newest and anything saved over since
    {
        static const unsigned char a[] = "FLhd\6\0\0\0\0\0\0\0\0\0FLdt\7\0\0\0\xED\x01\x05\xC7\x02hi";
        unsigned char b[sizeof(a)];
        wchar_t dir[MAX_PATH], path[MAX_PATH * 2];
        const wchar_t *names[3] = { L"backup_20200101_000000 old.flp", L"backup_20200102_000000 edited.flp", L"backup_20200103_000000 new.flp" };
        SYSTEMTIME then = { 2020, 1, 0, 1, 0, 0, 0, 0 }, utc;
        FILETIME ft;
        int i;
        memcpy(b, a, sizeof(a));
        b[sizeof(a) - 1 - 5] = 6;                       // only the time-spent event differs
        ok = ok && backup_hash(a, sizeof(a) - 1) == backup_hash(b, sizeof(a) - 1);
        b[sizeof(a) - 2] = 'o';
        ok = ok && backup_hash(a, sizeof(a) - 1) != backup_hash(b, sizeof(a) - 1);
        GetTempPathW(MAX_PATH - 30, dir);
        wcscat_s(dir, MAX_PATH, L"bimba_t_backups");
        CreateDirectoryW(dir, NULL);
        TzSpecificLocalTimeToSystemTime(NULL, &then, &utc);
        SystemTimeToFileTime(&utc, &ft);                // midnight 2020-01-01, local
        for (i = 0; i < 3; i++) {
            swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, names[i]);
            write_file_w(path, a, 4);
            if (i == 0) {                              // untouched: its time matches its name
                HANDLE f = CreateFileW(path, FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING, 0, NULL);
                SetFileTime(f, NULL, NULL, &ft);
                CloseHandle(f);
            }
        }
        backup_prune(dir, 1);
        for (i = 0; i < 3; i++) {
            swprintf_s(path, MAX_PATH * 2, L"%s\\%s", dir, names[i]);
            ok = ok && (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) == (i != 0);
            DeleteFileW(path);
        }
        RemoveDirectoryW(dir);
    }
    // master volume stays on each PC; everything else still syncs
    ok = ok && local_only(0x40000000u) && local_only(0x70001fc0u)
            && !local_only(0x40000005u) && !local_only(0x70001fc0u + (1u << 22)) && !local_only(0x70001fc1u)
            && !route_inbound(0x40000000u, 1, 0, 0) && !route_inbound(0x70001fc0u, 1, 0, 0);
    // queued plugin loads: the newest replaces an older one, except across a "clear this slot"
    {
        QItem load = { 0 }, clear = { 0 };
        InitializeCriticalSection(&g_qLock);
        load.type = T_LOAD; load.unit = U_FX; load.b = 9;
        clear = load; clear.type = T_FXCLEAR;
        load.path = _strdup("old"); enqueue(&load);
        load.path = _strdup("newer"); enqueue(&load);
        ok = ok && (g_qt - g_qh + QCAP) % QCAP == 1 && !strcmp(g_q[g_qh].path, "newer");
        enqueue(&clear);
        load.path = _strdup("after the clear"); enqueue(&load);
        ok = ok && (g_qt - g_qh + QCAP) % QCAP == 3 && g_q[(g_qh + 1) % QCAP].type == T_FXCLEAR
                && !strcmp(g_q[(g_qh + 2) % QCAP].path, "after the clear");
    }
    // the plugin inside a saved state, and whether this PC has it
    {
        static unsigned char f[512];
        size_t o = 22, i;
        const char *vst = "NoSuchSynth_zz9", *file = "C:\\nowhere\\NoSuchSynth_zz9.dll";
        const wchar_t *wrap = L"Fruity Wrapper", *shown = L"bass \"1\"";
        unsigned char data[200];
        size_t m = 4;
        PlugInfo pi;
        memcpy(f, "FLhd\6\0\0\0\0\0\0\0\x60\0FLdt\0\0\0\0", 22);
        f[o++] = 201; f[o++] = (unsigned char)(wcslen(wrap) * 2 + 2);
        memcpy(f + o, wrap, wcslen(wrap) * 2 + 2); o += wcslen(wrap) * 2 + 2;
        f[o++] = 203; f[o++] = (unsigned char)(wcslen(shown) * 2 + 2);
        memcpy(f + o, shown, wcslen(shown) * 2 + 2); o += wcslen(shown) * 2 + 2;
        memset(data, 0, sizeof(data));
        for (i = 0; i < 2; i++) {
            uint32_t id = i ? 55 : 54;
            uint64_t len = strlen(i ? file : vst);
            memcpy(data + m, &id, 4); memcpy(data + m + 4, &len, 8); m += 12;
            memcpy(data + m, i ? file : vst, (size_t)len); m += (size_t)len;
        }
        f[o++] = 213; f[o++] = (unsigned char)m; memcpy(f + o, data, m); o += m;
        ok = ok && !is_zenology(f, o);
        memcpy(f + o - m + 16, "ZENOLOGY", 9);
        ok = ok && is_zenology(f, o);
        memcpy(f + o - m + 16, vst, strlen(vst));
        plug_info(f, o, &pi);
        ok = ok && !strcmp(pi.vst, vst) && !strcmp(pi.path, file) && !strcmp(pi.shown, "bass  1 ");
        printf("plugin database says %s is %s\n", pi.vst, vst_missing(&pi) ? "missing" : "there (or there is no database)");
        ok = ok && vst_missing(&pi) == 1;
        strcpy_s(pi.vst, sizeof(pi.vst), "CamelCrusher"); pi.path[0] = 0;       // installed on this PC
        ok = ok && vst_missing(&pi) == 0;
        strcpy_s(pi.vst, sizeof(pi.vst), "SomeOtherName"); memcpy(pi.id, "rCaC", 4);   // same plugin, other name
        ok = ok && vst_missing(&pi) == 0;
    }
    {
        Unit u = {0};
        u.zenBefore = 17;
        ok = ok && zen_retry(&u, 17, 0) && !zen_retry(&u, 17, 0);
        u.zenBefore = 17;
        ok = ok && !zen_retry(&u, 18, 0) && !u.zenBefore;
        u.zenBefore = 17;
        ok = ok && !zen_retry(&u, 17, 1) && !u.zenBefore;
        g_clipArr = 0;
        g_clipHash = 0;
        timeline_changed(-1);
        timeline_changed(1);
        ok = ok && !timeline_take(0);
        timeline_changed(0);
        g_clipHash = 1;
        timeline_changed(-1);
        timeline_changed(-1);
        ok = ok && timeline_take(0) && !timeline_take(0);
        timeline_changed(0);
        ok = ok && !timeline_take(1) && !timeline_take(0);
        g_clipArr = -1; g_clipHash = 0;
    }
    // a mixer track count only passing through is not an added track
    ok = ok && !mix_settled(18, 100000) && mix_settled(18, 102000) && !mix_settled(127, 102100)
            && !mix_settled(18, 102200) && !mix_settled(127, 200000) && mix_settled(127, 201500);
    // an open editor window is not a change to a slot; anything else is
    {   // a window is one person's: opening or moving it is not a change, and a friend's state leaves ours alone
        unsigned char x[2][22 + 54 + 2], *rx, *ry;
        size_t n = sizeof(x[0]);
        for (int i = 0; i < 2; i++) {
            memset(x[i], 0, n); memcpy(x[i], "FLhd\6\0\0\0\x30\0\0\0\x60\0FLdt", 18);
            *(uint32_t *)(x[i] + 18) = (uint32_t)(n - 22);
            x[i][22] = 212; x[i][23] = 52; x[i][24 + 16] = 0x40; x[i][n - 2] = 7;
        }
        rx = x[0] + 24; ry = x[1] + 24;
        ry[16] = 0x41; ry[17] = 1; ry[36] = 9; ry[44] = 5;              // open (first time), moved, resized
        ok = ok && state_hash(x[0], n) == state_hash(x[1], n);
        winbytes_keep(x[1], n, x[0], n); ok = ok && ry[16] == 0x40 && !ry[36] && !ry[44];
        ry[16] = 0x41; winbytes_keep(x[1], n, NULL, 0); ok = ok && ry[16] == 0x40;   // new here: stays shut
        rx[16] = 0x41; winbytes_keep(x[1], n, x[0], n); ok = ok && ry[16] == 0x41;   // ours open: stays open
        x[1][n - 1] = 8;  ok = ok && state_hash(x[0], n) != state_hash(x[1], n);      // a real setting is a change
    }
    // the host's name, which decides where a friend's kept copy may go
    {
        wchar_t h[64];
        ok = ok && leader_name("{\"t\":\"welcome\",\"you\":{\"name\":\"me\"},\"peers\":[{\"id\":\"a\",\"name\":\"kai\",\"role\":\"member\"},"
                               "{\"id\":\"b\",\"name\":\"1cey\",\"role\":\"leader\"}]}", h, 64) && !wcscmp(h, L"1cey")
                && !leader_name("{\"peers\":[{\"name\":\"kai\",\"role\":\"member\"}]}", h, 64) && !h[0];
    }
    // the Discord status: our stamp and .flp dropped, ourselves not listed, quotes safe
    {
        char m[1536], who[2][96] = { "1cey", "nova" }, cut[220], longName[160];
        discord_activity(m, sizeof(m), 7, "my \"song\"_bimba_1224_0012.flp", 140000, who, 2, "1cey", 5);
        ok = ok && strstr(m, "\"details\":\"my \\\"song\\\" - 140 BPM\"") && strstr(m, "\"state\":\"With nova\"");
        discord_activity(m, sizeof(m), 7, "", 92500, who, 1, "1cey", 5);
        ok = ok && strstr(m, "Untitled project - 92.5 BPM") && strstr(m, "Working solo");
        memset(longName, 'a', 99); strcpy_s(longName + 99, 60, "\xc3\xa9z");
        discord_text(cut, longName);
        ok = ok && strlen(cut) == 99;      // the two-byte letter didn't fit, so none of it
    }
    // the window's status file: titles cleaned, names unable to add lines
    {
        char s[1024];
        status_text(s, sizeof(s), "beat_bimba_1224_0012.flp", 92500, 1, "1c|ey\n", "peer=nova|Mixer\r\n", 3, "kai", 2);
        ok = ok && !strcmp(s, "project=beat\r\nbpm=92.500\r\nonline=1\r\nme=1cey\r\npeer=nova|Mixer\r\nreact=3|kai|2\r\n");
    }
    // FL 2024's mixer numbering: converted only for it, and never past its last track
    ok = ok && rec_id_for(MIX_ID(1, 0x1fc0), 0) == MIX_ID(1, 0x1fc0)
            && rec_id_for(MIX_ID(1, 0x1fc0), 127) == 0x20401fc0u
            && rec_id_for(FX_ID(126, 9, 3), 127) == 0x20000000u + (((126u << 6) | 9) << 16) + 0x8003u
            && rec_id_for(MIX_ID(127, 0x1fc0), 127) == REC_NONE
            && rec_id_for(0x40000005u, 127) == 0x40000005u && rec_id_for(3u << 16, 127) == 3u << 16;
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
