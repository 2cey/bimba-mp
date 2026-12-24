// bimba_skin.h - message boxes and dialogs in the app's colours. Header-only C, for the launcher, the engine
// inside FL and the installer. They stay real Windows dialogs, so keys and screen readers work as before.
//   skin_box     takes the arguments of MessageBoxW
//   skin_dialog  dresses a dialog from a template: call it last in WM_INITDIALOG
//   skin_tip     colours a tooltip
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <dwmapi.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "msimg32.lib")

#define SKIN_BG     RGB(0x0c, 0x07, 0x14)
#define SKIN_FIELD  RGB(0x1c, 0x12, 0x30)
#define SKIN_EDGE   RGB(0x47, 0x32, 0x6a)
#define SKIN_PURPLE RGB(0xa2, 0x4b, 0xff)
#define SKIN_PINK   RGB(0xff, 0x4f, 0xb8)
#define SKIN_TEXT   RGB(0xf6, 0xf0, 0xff)

EXTERN_C IMAGE_DOS_HEADER __ImageBase;
#define SKIN_HERE ((HINSTANCE)&__ImageBase)

static int skin_px(HWND w, int v) { return MulDiv(v, (int)GetDpiForWindow(w), 96); }

static HBRUSH skin_brush(int field) {
    static HBRUSH b[2];                                          // kept for the life of the process
    if (!b[field]) b[field] = CreateSolidBrush(field ? SKIN_FIELD : SKIN_BG);
    return b[field];
}

static void skin_gradient(HDC dc, RECT r, COLORREF a, COLORREF b) {
    TRIVERTEX v[2] = { { r.left, r.top, (COLOR16)(GetRValue(a) << 8), (COLOR16)(GetGValue(a) << 8), (COLOR16)(GetBValue(a) << 8), 0 },
                       { r.right, r.bottom, (COLOR16)(GetRValue(b) << 8), (COLOR16)(GetGValue(b) << 8), (COLOR16)(GetBValue(b) << 8), 0 } };
    GRADIENT_RECT g = { 0, 1 };
    GradientFill(dc, v, 2, &g, 1, GRADIENT_FILL_RECT_H);
}

static void skin_round(HDC dc, RECT r, int rad, COLORREF fill, COLORREF edge, int width) {
    HPEN pen = CreatePen(PS_INSIDEFRAME, width, edge);
    HBRUSH br = fill == CLR_NONE ? (HBRUSH)GetStockObject(NULL_BRUSH) : CreateSolidBrush(fill);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, op); SelectObject(dc, ob);
    DeleteObject(pen);
    if (fill != CLR_NONE) DeleteObject(br);
}

static LRESULT CALLBACK skin_button_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    WNDPROC was = (WNDPROC)GetPropW(h, L"bimbaProc");
    if (m == WM_MOUSEMOVE && !GetPropW(h, L"bimbaHover")) {
        TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
        TrackMouseEvent(&t);
        SetPropW(h, L"bimbaHover", (HANDLE)1);
        InvalidateRect(h, NULL, FALSE);
    } else if (m == WM_MOUSELEAVE) {
        RemovePropW(h, L"bimbaHover");
        InvalidateRect(h, NULL, FALSE);
    } else if (m == WM_SETCURSOR) {
        SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(32649))  /* the hand */);
        return TRUE;
    } else if (m == WM_LBUTTONDBLCLK) {
        m = WM_LBUTTONDOWN;                                      // owner-drawn buttons swallow the second click
    } else if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)was);
        RemovePropW(h, L"bimbaProc"); RemovePropW(h, L"bimbaHover"); RemovePropW(h, L"bimbaMain");
    }
    return CallWindowProcW(was, h, m, wp, lp);
}

static void skin_draw_button(const DRAWITEMSTRUCT *d) {
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    int hov = GetPropW(d->hwndItem, L"bimbaHover") != NULL, main_ = GetPropW(d->hwndItem, L"bimbaMain") != NULL;
    int down = (d->itemState & ODS_SELECTED) != 0, ring = (d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT);
    int rad = skin_px(d->hwndItem, 14);
    wchar_t text[128];
    FillRect(dc, &r, skin_brush(0));
    if (main_) {
        HRGN clip = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad, rad);
        SelectClipRgn(dc, clip);
        skin_gradient(dc, r, down ? RGB(0x66, 0x1c, 0xc4) : hov ? RGB(0x8f, 0x36, 0xf5) : RGB(0x7a, 0x22, 0xe6),
                             down ? RGB(0xa8, 0x2f, 0x86) : hov ? RGB(0xe8, 0x45, 0x9f) : RGB(0xc0, 0x36, 0x9f));
        SelectClipRgn(dc, NULL);
        DeleteObject(clip);
        if (ring) skin_round(dc, r, rad, CLR_NONE, SKIN_TEXT, skin_px(d->hwndItem, 2));
    } else {
        skin_round(dc, r, rad, down ? SKIN_BG : hov ? RGB(0x35, 0x1d, 0x57) : SKIN_FIELD,
                   ring ? SKIN_TEXT : hov ? SKIN_PURPLE : SKIN_EDGE, skin_px(d->hwndItem, ring ? 2 : 1));
    }
    GetWindowTextW(d->hwndItem, text, 128);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, d->itemState & ODS_DISABLED ? RGB(0x8c, 0x7c, 0xa6) : RGB(0xff, 0xff, 0xff));
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
}

// the padding between a text box and the frame drawn round it, as MAKELONG(x, y)
static BOOL CALLBACK skin_frames(HWND c, LPARAM dc) {
    DWORD pad = (DWORD)(DWORD_PTR)GetPropW(c, L"bimbaPad");
    HWND dlg = GetParent(c);
    RECT r;
    if (!pad || !(GetWindowLongPtrW(c, GWL_STYLE) & WS_VISIBLE)) return TRUE;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, dlg, (POINT *)&r, 2);
    InflateRect(&r, LOWORD(pad), HIWORD(pad));
    skin_round((HDC)dc, r, skin_px(dlg, 10), SKIN_FIELD, GetFocus() == c ? SKIN_PURPLE : SKIN_EDGE, skin_px(dlg, 1));
    return TRUE;
}

static LRESULT CALLBACK skin_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    WNDPROC was = (WNDPROC)GetPropW(h, L"bimbaProc");
    switch (m) {
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)wp, &r, skin_brush(0));
        r.bottom = skin_px(h, 3);
        skin_gradient((HDC)wp, r, SKIN_PURPLE, SKIN_PINK);
        EnumChildWindows(h, skin_frames, (LPARAM)wp);
        return 1;
    }
    case WM_CTLCOLORDLG:
        return (LRESULT)skin_brush(0);
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: {
        wchar_t cls[16] = L"";
        int field;
        GetClassNameW((HWND)lp, cls, 16);
        field = m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX || !_wcsicmp(cls, L"Edit");    // a read-only box asks as a label
        SetTextColor((HDC)wp, SKIN_TEXT);
        SetBkColor((HDC)wp, field ? SKIN_FIELD : SKIN_BG);
        return (LRESULT)skin_brush(field);
    }
    case WM_DRAWITEM:
        if (((DRAWITEMSTRUCT *)lp)->CtlType == ODT_BUTTON) { skin_draw_button((DRAWITEMSTRUCT *)lp); return TRUE; }
        break;
    case WM_COMMAND:
        if (lp) {
            wchar_t cls[16] = L"";
            GetClassNameW((HWND)lp, cls, 16);
            // Enter runs the button that has the focus, else the dialog's own default
            if (!_wcsicmp(cls, L"Button") && (HIWORD(wp) == BN_SETFOCUS || HIWORD(wp) == BN_KILLFOCUS)) {
                SendMessageW(h, DM_SETDEFID, HIWORD(wp) == BN_SETFOCUS ? LOWORD(wp) : (WPARAM)GetPropW(h, L"bimbaDefault"), 0);
                return 0;                                        // the dialog's own code never asked for these
            }
            if (!_wcsicmp(cls, L"Edit") && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) InvalidateRect(h, NULL, TRUE);
        }
        break;
    case WM_NCDESTROY:
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)was);
        RemovePropW(h, L"bimbaProc"); RemovePropW(h, L"bimbaDefault");
        break;
    }
    return CallWindowProcW(was, h, m, wp, lp);
}

static BOOL CALLBACK skin_child(HWND c, LPARAM dlgp) {
    HWND dlg = (HWND)dlgp;
    wchar_t cls[16] = L"";
    LONG_PTR style = GetWindowLongPtrW(c, GWL_STYLE);
    if (GetParent(c) != dlg) return TRUE;                        // a combo box's own parts
    GetClassNameW(c, cls, 16);
    if (!_wcsicmp(cls, L"Button")) {
        LONG_PTR kind = style & BS_TYPEMASK;
        if (kind != BS_PUSHBUTTON && kind != BS_DEFPUSHBUTTON) { SetWindowTheme(c, L"", L""); return TRUE; }   // check boxes
        if (kind == BS_DEFPUSHBUTTON) {
            SetPropW(c, L"bimbaMain", (HANDLE)1);
            SetPropW(dlg, L"bimbaDefault", (HANDLE)(INT_PTR)GetDlgCtrlID(c));
        }
        SetWindowLongPtrW(c, GWL_STYLE, (style & ~(LONG_PTR)BS_TYPEMASK) | BS_OWNERDRAW | BS_NOTIFY);
        SetPropW(c, L"bimbaProc", (HANDLE)GetWindowLongPtrW(c, GWLP_WNDPROC));
        SetWindowLongPtrW(c, GWLP_WNDPROC, (LONG_PTR)skin_button_proc);
    } else if (!_wcsicmp(cls, L"Edit")) {
        RECT r;
        int px = skin_px(dlg, 8), py = skin_px(dlg, 8);
        SetWindowLongPtrW(c, GWL_EXSTYLE, GetWindowLongPtrW(c, GWL_EXSTYLE) & ~(LONG_PTR)WS_EX_CLIENTEDGE);
        SetWindowLongPtrW(c, GWL_STYLE, style & ~(LONG_PTR)WS_BORDER);
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, dlg, (POINT *)&r, 2);
        if (!(style & ES_MULTILINE)) {                           // one line sits in the middle of its frame
            TEXTMETRICW tm;
            HDC dc = GetDC(c);
            HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(c, WM_GETFONT, 0, 0));
            GetTextMetricsW(dc, &tm);
            SelectObject(dc, old);
            ReleaseDC(c, dc);
            py = (r.bottom - r.top - tm.tmHeight) / 2;
            if (py < 1) py = 1;
        }
        SetPropW(c, L"bimbaPad", (HANDLE)(DWORD_PTR)MAKELONG(px, py));
        SetWindowPos(c, NULL, r.left + px, r.top + py, r.right - r.left - 2 * px, r.bottom - r.top - 2 * py, SWP_NOZORDER | SWP_FRAMECHANGED);
    } else if (!_wcsicmp(cls, L"ComboBox")) {
        SetWindowTheme(c, L"DarkMode_CFD", NULL);
    }
    return TRUE;
}

static void skin_dialog(HWND dlg) {
    BOOL dark = TRUE;
    COLORREF caption = SKIN_BG, edge = RGB(0x4a, 0x2a, 0x70), text = SKIN_TEXT;
    DwmSetWindowAttribute(dlg, 20, &dark, sizeof(dark));
    DwmSetWindowAttribute(dlg, 34, &edge, sizeof(edge));         // Windows 11 takes these three; 10 ignores them
    DwmSetWindowAttribute(dlg, 35, &caption, sizeof(caption));
    DwmSetWindowAttribute(dlg, 36, &text, sizeof(text));
    SetWindowLongPtrW(dlg, GWL_STYLE, GetWindowLongPtrW(dlg, GWL_STYLE) | WS_CLIPCHILDREN);
    EnumChildWindows(dlg, skin_child, (LPARAM)dlg);
    SetPropW(dlg, L"bimbaProc", (HANDLE)GetWindowLongPtrW(dlg, GWLP_WNDPROC));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, (LONG_PTR)skin_proc);
    if (GetPropW(dlg, L"bimbaDefault")) SendMessageW(dlg, DM_SETDEFID, (WPARAM)GetPropW(dlg, L"bimbaDefault"), 0);
    InvalidateRect(dlg, NULL, TRUE);
}

static void skin_tip(HWND tip) {
    SetWindowTheme(tip, L"", L"");
    SendMessageW(tip, TTM_SETTIPBKCOLOR, SKIN_FIELD, 0);
    SendMessageW(tip, TTM_SETTIPTEXTCOLOR, SKIN_TEXT, 0);
}

// ---- message box ----
typedef struct { const wchar_t *text, *title; UINT flags; HFONT font; } SkinBox;

static INT_PTR CALLBACK skin_box_proc(HWND dlg, UINT m, WPARAM wp, LPARAM lp) {
    SkinBox *b = (SkinBox *)GetWindowLongPtrW(dlg, DWLP_USER);
    if (m == WM_INITDIALOG) {
        int pad, bw, bh, tw, th, n = 0, w, h, i, ids[3];
        HWND owner = GetWindow(dlg, GW_OWNER), label = GetDlgItem(dlg, 0xFFFF);
        HICON icon = LoadIconW(SKIN_HERE, MAKEINTRESOURCEW(302));              // the engine's bean, else the app's
        HMONITOR mon;
        MONITORINFO mi = { sizeof(mi) };
        RECT calc = { 0, 0, 0, 0 }, win, over;
        HDC dc;
        HGDIOBJ old;
        b = (SkinBox *)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)b);
        SetWindowTextW(dlg, b->title);
        if (!icon) icon = LoadIconW(SKIN_HERE, MAKEINTRESOURCEW(1));
        if (icon) { SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon); SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon); }
        pad = skin_px(dlg, 22); bw = skin_px(dlg, 104); bh = skin_px(dlg, 34);
        b->font = CreateFontW(-skin_px(dlg, 14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        for (i = 0; i < 4; i++) {
            static const int all[4] = { IDOK, IDYES, IDNO, IDCANCEL };
            if (GetDlgItem(dlg, all[i])) ids[n++] = all[i];
        }
        dc = GetDC(dlg);
        old = SelectObject(dc, b->font);
        calc.right = skin_px(dlg, 420);
        DrawTextW(dc, b->text, -1, &calc, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX | DT_EXPANDTABS);
        SelectObject(dc, old);
        ReleaseDC(dlg, dc);
        tw = calc.right < skin_px(dlg, 320) ? skin_px(dlg, 320) : calc.right;
        th = calc.bottom;
        w = tw + 2 * pad;
        h = pad + th + pad + bh + pad * 3 / 4;
        SendMessageW(label, WM_SETFONT, (WPARAM)b->font, FALSE);
        SetWindowTextW(label, b->text);
        MoveWindow(label, pad, pad, tw, th, FALSE);
        for (i = 0; i < n; i++) {
            HWND k = GetDlgItem(dlg, ids[i]);
            SendMessageW(k, WM_SETFONT, (WPARAM)b->font, FALSE);
            SetWindowTextW(k, ids[i] == IDOK ? L"OK" : ids[i] == IDYES ? L"Yes" : ids[i] == IDNO ? L"No" : L"Cancel");
            MoveWindow(k, w - pad - (n - i) * bw - (n - i - 1) * skin_px(dlg, 10), pad + th + pad, bw, bh, FALSE);
        }
        win.left = win.top = 0; win.right = w; win.bottom = h;
        AdjustWindowRectExForDpi(&win, (DWORD)GetWindowLongPtrW(dlg, GWL_STYLE), FALSE, (DWORD)GetWindowLongPtrW(dlg, GWL_EXSTYLE), GetDpiForWindow(dlg));
        w = win.right - win.left; h = win.bottom - win.top;
        mon = MonitorFromWindow(owner ? owner : dlg, MONITOR_DEFAULTTOPRIMARY);
        GetMonitorInfoW(mon, &mi);
        if (!owner || !IsWindowVisible(owner) || IsIconic(owner) || !GetWindowRect(owner, &over)) over = mi.rcWork;
        SetWindowPos(dlg, b->flags & MB_TOPMOST ? HWND_TOPMOST : HWND_TOP, (over.left + over.right - w) / 2,
                     (over.top + over.bottom - h) / 2, w, h, 0);
        skin_dialog(dlg);
        if (b->flags & MB_SETFOREGROUND) SetForegroundWindow(dlg);
        SetFocus(GetDlgItem(dlg, ids[(b->flags & MB_DEFMASK) == MB_DEFBUTTON2 && n > 1 ? 1 : 0]));
        MessageBeep(b->flags & MB_ICONMASK);
        return FALSE;
    }
    if (m == WM_COMMAND && HIWORD(wp) == BN_CLICKED) {
        int id = LOWORD(wp);
        // Esc and the close button answer the safe way: "No" to a yes-or-no question
        if (id == IDCANCEL && !GetDlgItem(dlg, IDCANCEL)) id = GetDlgItem(dlg, IDNO) ? IDNO : IDOK;
        EndDialog(dlg, id);
        return TRUE;
    }
    return FALSE;
}

static int skin_box(HWND owner, const wchar_t *text, const wchar_t *title, UINT flags) {
    static const WORD yesno[] = { IDYES, IDNO }, yesnocancel[] = { IDYES, IDNO, IDCANCEL }, ok[] = { IDOK };
    UINT kind = flags & MB_TYPEMASK;
    const WORD *ids = kind == MB_YESNO ? yesno : kind == MB_YESNOCANCEL ? yesnocancel : ok;
    int n = kind == MB_YESNO ? 2 : kind == MB_YESNOCANCEL ? 3 : 1, i, def = (flags & MB_DEFMASK) == MB_DEFBUTTON2 && n > 1 ? 1 : 0;
    DWORD mem[128] = { 0 };
    DLGTEMPLATE *t = (DLGTEMPLATE *)mem;
    WORD *p = (WORD *)(t + 1);
    SkinBox b = { text, title, flags, NULL };
    INT_PTR r;
    t->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    t->dwExtendedStyle = owner ? 0 : WS_EX_APPWINDOW;            // on the taskbar when it stands alone
    t->cdit = (WORD)(n + 1);
    t->cx = 200; t->cy = 80;
    p += 3;                                                      // no menu, the usual class, no title yet
    for (i = 0; i <= n; i++) {                                   // the text, then the buttons; WM_INITDIALOG places them
        DLGITEMTEMPLATE *c;
        p = (WORD *)(((DWORD_PTR)p + 3) & ~(DWORD_PTR)3);
        c = (DLGITEMTEMPLATE *)p;
        c->style = WS_CHILD | WS_VISIBLE | (i ? WS_TABSTOP | (i - 1 == def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) : SS_EDITCONTROL | SS_NOPREFIX);
        c->id = i ? ids[i - 1] : 0xFFFF;
        p = (WORD *)(c + 1);
        *p++ = 0xFFFF; *p++ = i ? 0x0080 : 0x0082;               // button, static
        p += 2;                                                  // no text, no extra data
    }
    r = DialogBoxIndirectParamW(SKIN_HERE, t, owner, skin_box_proc, (LPARAM)&b);
    if (b.font) DeleteObject(b.font);
    return r > 0 ? (int)r : MessageBoxW(owner, text, title, flags);
}
