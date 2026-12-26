// ui.h - the app's own windows, drawn by ui.cpp (Direct2D). C on the outside, so flim.c can call it.
#pragma once
#include <windows.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { PICK_CANCEL, PICK_HOST, PICK_JOIN, PICK_OPEN, PICK_SETUP, PICK_RECOVER, PICK_REPORT, PICK_UPDATE /* installed: restart */, PICK_FRIEND /* + its index */ };

typedef struct { int id; const wchar_t *title, *sub; } UiChoice;      // id: PICK_*

#define EXPERIMENTAL_GUIDE L"https://github.com/2cey/bimba-mp/blob/main/EXPERIMENTAL.md"

// The version button, bottom right of the start screen. `state` is written by the launcher's threads.
enum { VER_UNKNOWN, VER_CURRENT, VER_OLD, VER_VERY_OLD, VER_UPDATING, VER_DONE, VER_FAILED };
typedef struct {
    wchar_t label[32];
    volatile LONG state;
    void (*update)(void);                    // returns at once; ends in VER_DONE or VER_FAILED
    void (*channel)(int experimental);       // NULL: no experimental switch on the start screen
    int experimental;                        // where that switch stands
} UiVersion;

// The start screen. Returns the chosen id, PICK_CANCEL when it was closed, -1 when it can't be drawn.
// *sel: the FL Studio chosen (an index into `fl`).
int ui_start(const UiChoice *choice, int n, int preset, const wchar_t *const *fl, int nfl, int *sel, const wchar_t *name, UiVersion *ver /* or NULL */);

typedef struct {
    wchar_t dir[520], name[128];
    int discord;                             // show a Discord status while in a session
    int autojoin;                            // hosting: let friends in without the popup
    int experimental;                        // take builds antivirus may flag
    wchar_t friends[4][64];
    int nfriends;
    // is FL in this folder? tidies `dir`; `line` gets the version found, or what is wrong
    int (*check)(wchar_t *dir, wchar_t *line, int cap);
    int (*browse)(HWND owner, wchar_t *dir, int cap);
    int (*clean)(const wchar_t *raw, wchar_t *name, int cap);    // 0: no usable name in it
    void (*forget)(int i);
    void (*new_invite)(void);
    void (*save)(const wchar_t *dir, const wchar_t *name, int discord, int autojoin, int experimental);
} UiSetup;

// The settings window. 1: saved, 0: closed, -1: it can't be drawn.
int ui_setup(UiSetup *s);

typedef struct {
    DWORD pid;                               // FL's: the engine's files carry it
    wchar_t head[160];
    const wchar_t *invite;                   // the host's link; NULL for a friend
    int (*copy)(const wchar_t *text);        // puts text on the clipboard
} SessionView;

// Shows the session window until `until` (FL, or the thread watching it) is signalled.
void session_window(HINSTANCE inst, SessionView *v, HANDLE until);

// The "Session Wrapped" card written to `path`, until it is closed (or `until`, which may be NULL).
void ui_recap(HINSTANCE inst, const wchar_t *path, HANDLE until);

#ifdef __cplusplus
}
#endif
