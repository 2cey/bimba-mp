// Shared by both engines; include after logmsg.
//
// FL draws (and hit-tests) over the playlist from a list of the clips it painted, each entry holding a
// pointer to one of FL's clip records, and follows it to a rack channel without a null check. Once the
// engine deletes a channel or rewrites the clips those entries are stale and FL dies on the next repaint
// (FLEngine+0x992800 in 25.2.4). Emptying the list is safe: FL fills it again as it paints.

// The list's place in the grid panel, read from the code that walks it (it moves between builds).
// 0 = not found exactly once: leave FL alone.
static unsigned pl_drawn_ofs(const unsigned char *c, size_t n) {
    size_t i;
    unsigned found = 0, hits = 0, d, e;
    for (i = 0; i + 40 <= n; i++) {
        const unsigned char *p = c + i;
        // mov rax,[rbp+a]; mov rax,[rax+LIST]; cmp dword[rax+10h],0; jle; mov rax,[rbp+a]; mov rbx,[rax+LIST]; xor eax,eax
        if (p[0] != 0x48 || p[1] != 0x8b || p[2] != 0x85 || p[7] != 0x48 || p[8] != 0x8b || p[9] != 0x80) continue;
        if (memcmp(p + 14, "\x83\x78\x10\x00\x0f\x8e", 6) || memcmp(p + 24, "\x48\x8b\x85", 3) ||
            memcmp(p + 31, "\x48\x8b\x98", 3) || (p[38] != 0x31 && p[38] != 0x33) || p[39] != 0xc0) continue;
        memcpy(&d, p + 10, 4); memcpy(&e, p + 34, 4);
        if (d == e && d && d < 0x4000) { found = d; hits++; }
    }
    return hits == 1 ? found : 0;
}

// formvar: FL's global that points at the variable holding the playlist form; gridofs: the clip grid panel
// in that form. Main thread.
static void pl_forget_drawn(char *flbase, const char *formvar, unsigned gridofs) {
    static unsigned ofs;
    static int looked;
    __try {
        char *form, *grid, *list;
        if (!looked) {
            IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(flbase + ((IMAGE_DOS_HEADER *)flbase)->e_lfanew);
            IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
            int i;
            looked = 1;
            for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
                if (!memcmp(s[i].Name, ".text", 6))
                    ofs = pl_drawn_ofs((unsigned char *)flbase + s[i].VirtualAddress, s[i].Misc.VirtualSize);
            logmsg("CLIPS drawn list: %s", ofs ? "found" : "not found in this FL");
        }
        if (!ofs) return;
        form = **(char ***)formvar;
        grid = form ? *(char **)(form + gridofs) : NULL;
        list = grid ? *(char **)(grid + ofs) : NULL;
        if (list) *(int *)(list + 0x10) = 0;          // TList count
    } __except (EXCEPTION_EXECUTE_HANDLER) { logmsg("CLIPS drawn list faulted"); }
}
