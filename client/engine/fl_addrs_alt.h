// Second patterns, tried when fl_addrs.h's fails (same fields: name, rel32 offset or -1, next instruction, bytes).
// Each was found through the same call / reference sites as a build that resolves.
// FL 26.2.0.5858: the mixer track record is 0x1574 there (0x1578 from 26.2.1).
FLB(MIXARR, 3, 7, "48 8b 1d ?? ?? ?? ?? 48 63 c6 48 8b c8 48 69 c9 ?? ?? 00 00 48 8b 8c ??")
FLB(MIXFOCUS, 3, 7, "48 63 0d ?? ?? ?? ?? 48 39 48 18 0f 94 c0 88 45 5f 80 bd e7 01 00 00 00")
// FL 26.2.3.5893: its channel object grew (fl_layout chx). REC has a bigger stack frame, so its local offsets are
// wildcards; CHSELECT reads the selected byte at its new place.
FLB(REC, -1, 0, "55 56 53 48 81 ec ?? 05 00 00 48 8b ec 48 c7 45 ?? 00 00 00 00 48 c7 45 ?? 00 00 00 00 48 c7 45 ?? 00 00 00 00 48 c7 45 ?? 00 00 00 00 48 c7 45 ?? 00 00 00 00 48 c7 45")
FLB(CHSELECT, -1, 0, "41 55 57 56 53 48 83 ec 28 48 89 cb 40 89 d6 4c 0f b6 ab 3c 03 00 00 40")
