// ui.cpp - the start screen and the session window, drawn with Direct2D. The outside is C (ui.h).
// Everything is laid out in 96-dpi units; `Win::scale` turns them into this monitor's pixels.
// Frames are drawn only while some of the window can be seen: 60 a second in front, 25 beside another window.
#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>
#include "../common/flim_res.h"
#include "ui.h"
#include "session_window.h"
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;
typedef D2D1_RECT_F R;
typedef D2D1_POINT_2F P;
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const UINT BG = 0x0c0714, TEXT = 0xf6f0ff, DIM = 0xb3a3ca, FAINT = 0x8c7ca6, PURPLE = 0xa24bff, PINK = 0xff4fb8,
                  LILAC = 0xd3a8ff, GREEN = 0x3ddc97, AMBER = 0xffb347, RED = 0xff5a6e;
// a person's colour, in the order they first turn up
static const UINT PEOPLE[] = { 0xb679ff, 0x34d8c4, 0xff6fb5, 0xffb347, 0x62a8ff, 0x9be15d, 0xff8060, 0xe6d35a };
static const wchar_t *const HEAD = L"Bahnschrift", *const BODY = L"Segoe UI", *const ICON = L"Segoe MDL2 Assets";
enum { LEFT, CENTER, RIGHT };
enum { E_FIRE, E_100, E_BACK, E_DEAD, E_SPARK, E_N };
static const wchar_t *const EMOJI[E_N] = { L"\xD83D\xDD25", L"\xD83D\xDCAF", NULL, L"\xD83D\xDC80", L"\x2728" };
static const wchar_t *const REACT[4] = { L"Fire", L"100", L"Run it back", L"Dead" };
static const UINT REACT_COLOR[E_N] = { 0xff7a2f, 0xff3b5c, 0xb04dff, 0xc9d3e6, 0xffd76a };

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float lerp(float a, float b, float t) { return a + (b - a) * t; }
static float out_cubic(float t) { t = 1 - clamp01(t); return 1 - t * t * t; }
static float out_back(float t) { t = clamp01(t) - 1; return 1 + 2.7f * t * t * t + 1.7f * t * t; }
static float rnd(float a, float b) { return a + (b - a) * (float)rand() / RAND_MAX; }
static UINT mix(UINT a, UINT b, float t) {
    UINT o = 0;
    for (int s = 0; s < 24; s += 8) o |= (UINT)lerp((float)((a >> s) & 255), (float)((b >> s) & 255), clamp01(t)) << s;
    return o;
}
static D2D1_COLOR_F rgb(UINT c, float a = 1) { return D2D1::ColorF(c, a); }
static R box(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }
static R inset(R r, float d) { return D2D1::RectF(r.left + d, r.top + d, r.right - d, r.bottom - d); }
static bool inside(R r, P p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }
static bool same_text(const std::wstring &a, const wchar_t *b) { return a == b; }

// The beat: free-running at the project's tempo, with a little 16-step pattern on top.
struct Beat {
    static const int ROWS = 4;
    double at = 0;                          // in beats
    float pulse = 0, e[ROWS] = {};          // 1 on the hit, falling to 0
    static bool hit(int row, int step) {
        static const unsigned short pat[ROWS] = { 0x0489 /* kick */, 0x1010 /* clap */, 0xf555 /* hats */, 0x4908 /* 808 */ };
        return (pat[row] >> (step & 15)) & 1;
    }
    void tick(float dt, float bpm, bool motion) {
        if (!motion || bpm <= 0) { pulse *= .9f; for (float &x : e) x *= .9f; return; }
        at += dt * bpm / 60;
        if (at > 1e6) at -= 1e6;
        pulse = std::exp(-4.f * (float)(at - std::floor(at)));
        double s = at * 4;
        int step = (int)std::floor(s);
        for (int r = 0; r < ROWS; r++)
            for (int k = 0; k < 16; k++)
                if (hit(r, step - k + 16)) { e[r] = std::exp(-.55f * (float)(s - step + k)); break; }
    }
    int step() const { return (int)std::floor(at * 4) & 15; }
};

struct Btn { int id; R r; bool on, shown; float hov, press; };
struct Bit { float x, y, vx, vy, rot, vr, size, age, life, g; int kind; };      // a flying emoji

class Win {
public:
    HWND h = NULL;
    float scale = 1, W = 0, H = 0, minW = 0, minH = 0;
    double now = 0;                         // seconds
    bool motion = true, done = false;
    std::list<Btn> btn;                     // in Tab order
    int hot = 0, down = 0, focus = 0;
    bool keys = false;                      // show the focus ring
    P mouse = { -1000, -1000 };

    virtual ~Win() {}
    virtual void layout() = 0;
    virtual void paint(float dt) = 0;
    virtual void act(int id) = 0;
    virtual void close() = 0;
    virtual void poll() {}
    virtual bool key(WPARAM) { return false; }
    virtual void wheel(float) {}
    virtual void device_lost() {}
    virtual void focused() {}                                       // Tab or an arrow moved the focus
    virtual bool message(UINT, WPARAM, LPARAM, LRESULT &) { return false; }

    bool open(HINSTANCE inst, const wchar_t *title, float w, float ht, DWORD style, bool activate) {
        BOOL anim = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
        motion = anim != FALSE;             // "Animation effects" is off in Windows: keep still
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))
            || FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)dw.GetAddressOf()))) return false;
        WNDCLASSEXW c = { sizeof(c) };
        c.lpfnWndProc = proc;
        c.hInstance = inst;
        c.hCursor = LoadCursorW(NULL, IDC_ARROW);
        c.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
        c.hbrBackground = bgBrush = CreateSolidBrush(RGB(BG >> 16, (BG >> 8) & 255, BG & 255));
        c.lpszClassName = L"BimbaWindow";
        RegisterClassExW(&c);
        W0 = w; H0 = ht;
        POINT at = {};
        GetCursorPos(&at);
        HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(mon, &mi);
        // made on the right monitor first, so GetDpiForWindow answers for it
        h = CreateWindowExW(WS_EX_APPWINDOW, c.lpszClassName, title, style, mi.rcWork.left + 10, mi.rcWork.top + 10, 100, 100, NULL, NULL, inst, this);
        if (!h) return false;
        fit(mi.rcWork, GetDpiForWindow(h));
        int pw = (int)(w * scale), ph = (int)(ht * scale);
        SetWindowPos(h, NULL, (mi.rcWork.left + mi.rcWork.right - pw) / 2, (mi.rcWork.top + mi.rcWork.bottom - ph) / 2, pw, ph,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        BOOL dark = TRUE;
        DWORD corner = 2, border = RGB(0x4a, 0x2a, 0x70);     // Windows 11: rounded, purple edge (ignored before)
        MARGINS m = { 0, 0, 1, 0 };                           // keeps the shadow
        DwmSetWindowAttribute(h, 20, &dark, sizeof(dark));
        DwmSetWindowAttribute(h, 33, &corner, sizeof(corner));
        DwmSetWindowAttribute(h, 34, &border, sizeof(border));
        DwmExtendFrameIntoClientArea(h, &m);
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        last = t0;
        poll();
        if (!device()) { DestroyWindow(h); return false; }
        ShowWindow(h, activate ? SW_SHOW : SW_SHOWNOACTIVATE);
        if (activate) SetForegroundWindow(h);
        return true;
    }

    // Until `done`, or until `until` (may be NULL) is signalled.
    void run(HANDLE until) {
        HANDLE t = CreateWaitableTimerExW(NULL, NULL, 2 /* high resolution */, TIMER_ALL_ACCESS), wait[2];
        if (!t) t = CreateWaitableTimerW(NULL, FALSE, NULL);
        while (!done) {
            MSG m;
            DWORD n = 0;
            LARGE_INTEGER due;
            int ms = !seen ? (IsIconic(h) ? 1000 : 250) : !motion ? 100 : GetForegroundWindow() == h ? 16 : 40;
            due.QuadPart = -10000LL * ms;
            SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE);
            wait[n++] = t;
            if (until) wait[n++] = until;
            for (;;) {
                DWORD r = MsgWaitForMultipleObjectsEx(n, wait, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (until && WaitForSingleObject(until, 0) == WAIT_OBJECT_0) done = true;
                if (r != WAIT_OBJECT_0 + n) break;
                while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
                if (done || shown_again) break;
            }
            shown_again = false;
            if (!done) tick();
        }
        CloseHandle(t);
        if (h) DestroyWindow(h);
        drop();
        UnregisterClassW(L"BimbaWindow", GetModuleHandleW(NULL));
        DeleteObject(bgBrush);
    }

protected:
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1HwndRenderTarget> rt;
    enum { SHEET_W = 8, SHEET_H = 6 };
    ComPtr<ID2D1Bitmap> face, sheet /* the dancer, if the exe has it */, big[E_N], small_[E_N];
    std::vector<Bit> bits;

    // ---- drawing ----
    ID2D1SolidColorBrush *col(UINT c, float a = 1) { solid->SetColor(rgb(c, a * fade)); return solid.Get(); }
    float fade = 1;                         // applied to everything drawn with the helpers below

    void fill(R r, float rad, UINT c, float a = 1) { rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), col(c, a)); }
    void edge(R r, float rad, UINT c, float a = 1, float w = 1) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(inset(r, w / 2), rad, rad), col(c, a), w);
    }
    void disc(float x, float y, float r, UINT c, float a = 1) { rt->FillEllipse(D2D1::Ellipse({ x, y }, r, r), col(c, a)); }
    void ring(float x, float y, float r, UINT c, float a, float w) { rt->DrawEllipse(D2D1::Ellipse({ x, y }, r, r), col(c, a), w); }
    void line(float x0, float y0, float x1, float y1, UINT c, float a, float w) {
        rt->DrawLine({ x0, y0 }, { x1, y1 }, col(c, a), w, round.Get());
    }

    // Two colours across a box, left to right and slightly down.
    void sweep(R r, float rad, UINT c0, UINT c1, float a = 1) {
        ID2D1LinearGradientBrush *g = NULL;
        for (auto &x : grads) if (x.a == c0 && x.b == c1) g = x.g.Get();
        if (!g) {
            D2D1_GRADIENT_STOP s[2] = { { 0, rgb(c0) }, { 1, rgb(c1) } };
            ComPtr<ID2D1GradientStopCollection> sc;
            Grad n = { c0, c1 };
            if (FAILED(rt->CreateGradientStopCollection(s, 2, &sc))
                || FAILED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ 0, 0 }, { 1, 1 }), sc.Get(), &n.g))) return;
            grads.push_back(n);
            g = n.g.Get();
        }
        g->SetStartPoint({ r.left, r.top });
        g->SetEndPoint({ r.right, r.bottom });
        g->SetOpacity(a * fade);
        rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g);
    }

    ID2D1RadialGradientBrush *haze(UINT c) {
        for (auto &o : glows) if (o.c == c) return o.g.Get();
        D2D1_GRADIENT_STOP s[3] = { { 0, rgb(c, 1) }, { .45f, rgb(c, .3f) }, { 1, rgb(c, 0) } };
        ComPtr<ID2D1GradientStopCollection> sc;
        Glow n = { c };
        if (FAILED(rt->CreateGradientStopCollection(s, 3, &sc))
            || FAILED(rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({ 0, 0 }, { 0, 0 }, 1, 1), sc.Get(), &n.g))) return NULL;
        glows.push_back(n);
        return n.g.Get();
    }
    void glow(float x, float y, float r, UINT c, float a) {
        ID2D1RadialGradientBrush *g = haze(c);
        if (!g) return;
        g->SetCenter({ x, y });
        g->SetRadiusX(r);
        g->SetRadiusY(r);
        g->SetOpacity(clamp01(a) * fade);
        rt->FillEllipse(D2D1::Ellipse({ x, y }, r, r), g);
    }

    IDWriteTextFormat *fmt(const wchar_t *font, float size, int weight, int align, bool wrap = false) {
        for (auto &f : fmts) if (f.font == font && f.size == size && f.weight == weight && f.align == align && f.wrap == wrap) return f.f.Get();
        Fmt n = { font, size, weight, align, wrap };
        DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        ComPtr<IDWriteInlineObject> dots;
        dw->CreateTextFormat(font, NULL, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &n.f);
        n.f->SetTextAlignment(align == LEFT ? DWRITE_TEXT_ALIGNMENT_LEADING : align == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
        n.f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        n.f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        dw->CreateEllipsisTrimmingSign(n.f.Get(), &dots);
        n.f->SetTrimming(&trim, dots.Get());
        fmts.push_back(n);
        return fmts.back().f.Get();
    }

    // Laid-out text is kept: working it out again for every frame was most of the CPU time.
    IDWriteTextLayout *laid(const std::wstring &s, IDWriteTextFormat *f, float w, float ht) {
        std::wstring key = s;
        key.append((const wchar_t *)&f, sizeof(f) / sizeof(wchar_t)).append((const wchar_t *)&w, 2).append((const wchar_t *)&ht, 2);
        Laid &l = texts[key];
        l.used = frames;
        if (!l.t) dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, w, ht, &l.t);
        return l.t.Get();
    }
    // Looking for colour emoji costs time in every frame, so only where there can be one.
    static D2D1_DRAW_TEXT_OPTIONS options(const std::wstring &s) {
        for (wchar_t c : s) if (c >= 0x2000) return (D2D1_DRAW_TEXT_OPTIONS)(D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        return D2D1_DRAW_TEXT_OPTIONS_CLIP;
    }
    void text(const std::wstring &s, IDWriteTextFormat *f, R r, UINT c, float a = 1) {
        if (r.right <= r.left || a <= 0 || s.empty()) return;
        // rounded, so a box that moves by fractions keeps its layout
        if (IDWriteTextLayout *t = laid(s, f, std::round(r.right - r.left), std::round(r.bottom - r.top)))
            rt->DrawTextLayout({ r.left, r.top }, t, col(c, a), options(s));
    }
    float width(const std::wstring &s, IDWriteTextFormat *f) {
        DWRITE_TEXT_METRICS m = {};
        if (IDWriteTextLayout *t = laid(s, f, 4000, 200)) t->GetMetrics(&m);
        return std::ceil(m.width);
    }
    void icon(wchar_t c, float x, float y, float size, UINT color, float a = 1) {
        text(std::wstring(1, c), fmt(ICON, size, 400, CENTER), box(x - size, y - size, size * 2, size * 2), color, a);
    }

    void turn(float x, float y, float deg, float sx, float sy) {
        rt->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy, { x, y }) * D2D1::Matrix3x2F::Rotation(deg, { x, y }) * base);
    }
    void unturn() { rt->SetTransform(base); }
    void emoji(int kind, float x, float y, float size, float deg = 0, float a = 1) {
        ID2D1Bitmap *b = (size > 56 ? big : small_)[kind].Get();
        if (!b || a <= 0) return;
        if (deg) turn(x, y, deg, 1, 1);
        rt->DrawBitmap(b, box(x - size * .7f, y - size * .7f, size * 1.4f, size * 1.4f), a * fade);
        if (deg) unturn();
    }

    // Sun rays that fade towards their ends.
    void rays(float x, float y, float r, float deg, UINT c, float a) {
        const int n = 14;
        if (!sun) {
            ComPtr<ID2D1GeometrySink> k;
            if (FAILED(d2d->CreatePathGeometry(&sun)) || FAILED(sun->Open(&k))) return;
            for (int i = 0; i < n; i++) {
                float g = i * 6.28319f / n, w = 6.28319f / n / 4;
                k->BeginFigure({ 0, 0 }, D2D1_FIGURE_BEGIN_FILLED);
                k->AddLine({ 1000 * cosf(g - w), 1000 * sinf(g - w) });
                k->AddLine({ 1000 * cosf(g + w), 1000 * sinf(g + w) });
                k->EndFigure(D2D1_FIGURE_END_CLOSED);
            }
            k->Close();
        }
        ID2D1RadialGradientBrush *g = haze(c);
        if (!g || r < 1) return;
        g->SetCenter({ 0, 0 });
        g->SetRadiusX(1000);
        g->SetRadiusY(1000);
        g->SetOpacity(a);
        rt->SetTransform(D2D1::Matrix3x2F::Scale(r / 1000, r / 1000) * D2D1::Matrix3x2F::Rotation(deg) * D2D1::Matrix3x2F::Translation(x, y) * base);
        rt->FillGeometry(sun.Get(), g);
        unturn();
    }

    // Purple haze that drifts, and breathes with the beat.
    void backdrop(float energy) {
        rt->Clear(rgb(BG));
        float t = (float)(motion ? now : 0);
        glow(W * (.16f + .05f * sinf(t * .21f)), H * (.18f + .05f * cosf(t * .17f)), W * .55f, 0x6a1fd0, .34f + .10f * energy);
        glow(W * (.92f + .05f * cosf(t * .15f)), H * (.95f + .06f * sinf(t * .19f)), W * .50f, 0x8c1f8a, .24f + .05f * energy);
        if (grain) rt->FillRectangle(box(0, 0, W, H), grain.Get());
    }

    // The mascot in a ring of bars. `size` is the diameter of the ring.
    void mascot(float x, float y, float size, const Beat &b, float life) {
        float rad = size / 2, t = (float)now, k = b.pulse * life;
        glow(x, y, rad * (1.9f + .25f * k), PURPLE, (.30f + .30f * k) * (.4f + .6f * life));
        const int bars = 72;
        for (int i = 0; i < bars; i++) {
            int m = std::min(i, bars - i);                         // mirrored: 0 at the bottom, 36 at the top
            float u = m / 36.f, ang = 1.5708f + i * 6.28319f / bars;
            float low = std::max(0.f, 1 - u * 2.2f), high = clamp01((u - .45f) * 2.2f), mid = std::max(0.f, 1 - std::fabs(u - .45f) * 4);
            float n = .5f + .5f * sinf(m * 1.9f + t * 2.3f) * cosf(m * .73f - t * 1.7f);
            float v = .08f + life * (.24f * n + (.35f + .65f * n) * (low * std::max(b.pulse, b.e[3] * .7f) + mid * b.e[1] * .8f + high * b.e[2] * .6f));
            float r0 = rad * 1.07f, r1 = r0 + rad * .50f * std::min(v, 1.f);
            line(x + cosf(ang) * r0, y + sinf(ang) * r0, x + cosf(ang) * r1, y + sinf(ang) * r1, mix(PURPLE, PINK, u + .2f * k), .5f + .5f * life, rad * .042f);
        }
        disc(x, y, rad, 0x1b0d2e);
        glow(x, y + rad * .3f, rad, 0x7a2bdc, .55f + .3f * k);
        ring(x, y, rad, mix(PURPLE, 0xffffff, .35f * k), .9f, 2 + 2 * k);
        if (!face) return;
        // the art is 512 wide and its circle has radius 240 around (256,270)
        float u = size / 480, s = 1 + .045f * k, by = y - 270 * u - k * rad * .03f;
        R r = box(x - 256 * u, by, 512 * u, 512 * u);
        turn(x, y + rad * .6f, motion ? 1.6f * life * sinf((float)b.at * 3.14159f) : 0, s, s);
        rt->DrawBitmap(face.Get(), r, (.45f + .55f * life) * fade);
        for (float ex : { 172.f, 358.f })
            glow(r.left + ex * u, r.top + (ex < 200 ? 293 : 308) * u, 62 * u * (1 + .5f * b.e[1]), 0xffc8ff, life * (.25f + .75f * std::max(b.e[1], k * .6f)));
        unturn();
    }

    // The dancing Bimba: a sheet of 48 frames, one loop in 4 beats. (x, y): the middle of its lower edge.
    void dance(float x, float y, float size, const Beat &b, float a = 1) {
        if (!sheet) return;
        const int n = SHEET_W * SHEET_H, i = (int)std::floor(std::fmod(b.at / 4, 1.) * n) % n;
        D2D1_SIZE_F s = sheet->GetSize();
        float w = s.width / SHEET_W, ht = s.height / SHEET_H;
        rt->DrawBitmap(sheet.Get(), box(x - size / 2, y - size, size, size), a * fade, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                       inset(box(i % SHEET_W * w, i / SHEET_W * ht, w, ht), .5f));       // not the neighbour's edge
    }

    // ---- flying emoji ----
    void spray(int kind, float x, float y, int n, float power, float spread) {
        if (!motion) return;
        for (int i = 0; i < n && bits.size() < 220; i++) {
            float a = -1.5708f + rnd(-spread, spread), v = rnd(.35f, 1) * power;
            bits.push_back({ x, y, cosf(a) * v, sinf(a) * v, rnd(-40, 40), rnd(-260, 260), rnd(16, 46), 0, rnd(1.1f, 2.1f), kind == E_FIRE ? 260.f : 900.f, kind });
        }
    }
    void fly(float dt) {
        for (auto &b : bits) {
            b.age += dt; b.x += b.vx * dt; b.y += b.vy * dt; b.vy += b.g * dt; b.rot += b.vr * dt;
            b.vx *= 1 - .8f * dt;
            float t = b.age / b.life;
            emoji(b.kind, b.x, b.y, b.size * out_back(b.age * 5), b.rot, 1 - clamp01((t - .65f) / .35f));
        }
        bits.erase(std::remove_if(bits.begin(), bits.end(), [](const Bit &b) { return b.age >= b.life; }), bits.end());
    }

    // ---- buttons ----
    Btn &b(int id) {
        for (auto &x : btn) if (x.id == id) return x;
        btn.push_back({ id, {}, true, true, 0, 0 });
        return btn.back();
    }
    void place(int id, R r, bool on = true) { Btn &x = b(id); x.r = r; x.on = on; x.shown = true; }
    Btn *under(P p) { for (auto &x : btn) if (x.shown && x.on && inside(x.r, p)) return &x; return NULL; }
    void focus_ring(const Btn &x, float rad) { if (keys && focus == x.id && x.on) edge(inset(x.r, -3), rad + 3, 0xffffff, .95f, 2); }
    void toggle(int id, bool on) {
        Btn &d = b(id);
        float mid = (d.r.top + d.r.bottom) / 2;
        fill(d.r, 15, on ? mix(PURPLE, 0xffffff, .1f * d.hov) : mix(0x2a1c46, PURPLE, .25f * d.hov));
        edge(d.r, 15, mix(0x47326a, PURPLE, on ? 1.f : d.hov));
        fill(box(on ? d.r.right - 27 : d.r.left + 3, mid - 12, 24, 24), 12, 0xffffff);
        focus_ring(d, 15);
    }

    enum { B_MIN = 9001, B_CLOSE };
    void title_bar(const wchar_t *what) {
        text(what, fmt(HEAD, 12, 600, LEFT), box(20, 0, 400, 44), DIM);
        for (int id : { (int)B_MIN, (int)B_CLOSE }) {
            Btn &x = b(id);
            fill(x.r, 8, id == B_CLOSE ? RED : 0xffffff, x.hov * (id == B_CLOSE ? .85f : .12f));
            icon(id == B_CLOSE ? 0xE8BB : 0xE921, (x.r.left + x.r.right) / 2, (x.r.top + x.r.bottom) / 2, 10, TEXT, .75f + .25f * x.hov);
            focus_ring(x, 8);
        }
    }

private:
    struct Fmt { const wchar_t *font; float size; int weight, align; bool wrap; ComPtr<IDWriteTextFormat> f; };
    struct Grad { UINT a, b; ComPtr<ID2D1LinearGradientBrush> g; };
    struct Glow { UINT c; ComPtr<ID2D1RadialGradientBrush> g; };
    struct Laid { ComPtr<IDWriteTextLayout> t; unsigned used = 0; };
    std::vector<Fmt> fmts;
    std::unordered_map<std::wstring, Laid> texts;
    unsigned frames = 0;
    std::vector<Grad> grads;
    std::vector<Glow> glows;
    ComPtr<ID2D1SolidColorBrush> solid;
    ComPtr<ID2D1StrokeStyle> round;
    ComPtr<ID2D1PathGeometry> sun;
    ComPtr<ID2D1BitmapBrush> grain;
    HBRUSH bgBrush = NULL;
    LARGE_INTEGER freq, t0, last;
    float W0, H0;
    double lastPoll = 0, lastSeen = -1;
    bool seen = true, shown_again = false;

protected:
    // what everything is drawn through; `rest` is what it goes back to
    D2D1::Matrix3x2F base = D2D1::Matrix3x2F::Identity(), rest = base;

private:
    // On a screen too small for the window, everything is drawn smaller.
    void fit(const RECT &work, UINT dpi) {
        scale = dpi / 96.f;
        float zoom = std::min((work.right - work.left) / (W0 * scale), (work.bottom - work.top) / (H0 * scale));
        if (zoom < 1) scale *= zoom;
    }

    void drop() {
        device_lost();
        grads.clear(); glows.clear();
        solid.Reset(); grain.Reset(); face.Reset(); sheet.Reset(); rt.Reset();
        for (int i = 0; i < E_N; i++) { big[i].Reset(); small_[i].Reset(); }
    }

    bool device() {
        RECT c;
        GetClientRect(h, &c);
        W = c.right / scale; H = c.bottom / scale;
        if (rt) return true;
        if (FAILED(d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96 * scale, 96 * scale),
                                               D2D1::HwndRenderTargetProperties(h, D2D1::SizeU(c.right, c.bottom)), &rt))) return false;
        rt->CreateSolidColorBrush(rgb(0), &solid);
        if (!solid) return false;
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (!round) d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), NULL, 0, &round);
        load_art();
        // fine noise over the background: without it the dark gradients show steps
        std::vector<UINT> px(128 * 128);
        for (UINT &q : px) { UINT a = rand() % 7; q = a << 24 | (rand() & 1 ? a * 0x10101 : 0); }
        ComPtr<ID2D1Bitmap> n;
        rt->CreateBitmap(D2D1::SizeU(128, 128), px.data(), 128 * 4,
                         D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * scale, 96 * scale), &n);
        if (n) rt->CreateBitmapBrush(n.Get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR), &grain);
        for (int i = 0; i < E_N; i++) { make_emoji(i, 200, big[i]); make_emoji(i, 40, small_[i]); }
        return true;
    }

    // Emoji are drawn once into bitmaps: text this big is slow to draw every frame.
    void make_emoji(int kind, float size, ComPtr<ID2D1Bitmap> &out) {
        ComPtr<ID2D1BitmapRenderTarget> o;
        float full = size * 1.4f, c = full / 2, r = size * .52f;
        if (FAILED(rt->CreateCompatibleRenderTarget(D2D1::SizeF(full, full), &o))) return;
        o->BeginDraw();
        o->Clear(D2D1::ColorF(0, 0, 0, 0));
        ComPtr<ID2D1SolidColorBrush> s;
        o->CreateSolidColorBrush(rgb(0xffffff), &s);
        if (EMOJI[kind]) {
            IDWriteTextFormat *f = fmt(L"Segoe UI Emoji", size * .8f, 400, CENTER);
            o->DrawText(EMOJI[kind], (UINT32)wcslen(EMOJI[kind]), f, D2D1::RectF(0, 0, full, full), s.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        } else {                            // "run it back": a rewind button
            s->SetColor(rgb(0x5a1fb0));
            o->FillEllipse(D2D1::Ellipse({ c, c + size * .03f }, r, r), s.Get());
            s->SetColor(rgb(REACT_COLOR[kind]));
            o->FillEllipse(D2D1::Ellipse({ c, c }, r, r), s.Get());
            s->SetColor(rgb(0xffffff, .22f));
            o->FillEllipse(D2D1::Ellipse({ c, c - r * .42f }, r * .72f, r * .42f), s.Get());
            s->SetColor(rgb(0xffffff));
            for (float x : { c - r * .68f, c - r * .02f }) {
                ComPtr<ID2D1PathGeometry> g;
                ComPtr<ID2D1GeometrySink> k;
                if (FAILED(d2d->CreatePathGeometry(&g)) || FAILED(g->Open(&k))) break;
                k->BeginFigure({ x, c }, D2D1_FIGURE_BEGIN_FILLED);
                k->AddLine({ x + r * .58f, c - r * .42f });
                k->AddLine({ x + r * .58f, c + r * .42f });
                k->EndFigure(D2D1_FIGURE_END_CLOSED);
                k->Close();
                o->FillGeometry(g.Get(), s.Get());
                o->DrawGeometry(g.Get(), s.Get(), r * .08f, round.Get());
            }
        }
        if (SUCCEEDED(o->EndDraw())) o->GetBitmap(&out);
    }

    // A picture from the exe, `px` wide (0: as it is), premultiplied BGRA. Shrunk here because Direct2D alone makes
    // small pictures jagged.
    static bool picture(int id, UINT px, std::vector<BYTE> &d, UINT &w, UINT &ht) {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> st;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> fr;
        ComPtr<IWICFormatConverter> cv;
        ComPtr<IWICBitmapScaler> sc;
        HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
        HGLOBAL g = res ? LoadResource(NULL, res) : NULL;
        if (!g || FAILED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
            || FAILED(wic->CreateStream(&st)) || FAILED(st->InitializeFromMemory((BYTE *)LockResource(g), SizeofResource(NULL, res)))
            || FAILED(wic->CreateDecoderFromStream(st.Get(), NULL, WICDecodeMetadataCacheOnLoad, &dec)) || FAILED(dec->GetFrame(0, &fr))
            || FAILED(fr->GetSize(&w, &ht)) || !w || !ht
            || FAILED(wic->CreateFormatConverter(&cv))
            || FAILED(cv->Initialize(fr.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))) return false;
        if (px) { ht = std::max(1u, (UINT)((float)ht * px / w + .5f)); w = px; }
        if (FAILED(wic->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(cv.Get(), w, ht, WICBitmapInterpolationModeFant))) return false;
        d.resize((size_t)w * ht * 4);
        return SUCCEEDED(sc->CopyPixels(NULL, w * 4, (UINT)d.size(), d.data()));
    }
    void upload(const std::vector<BYTE> &d, UINT w, UINT ht, ComPtr<ID2D1Bitmap> &out) {
        rt->CreateBitmap(D2D1::SizeU(w, ht), d.data(), w * 4,
                         D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &out);
    }
    // Where he runs out of his frame he would end in a straight cut: he fades out there instead, into the
    // floor's glow at the bottom. A frame that already ends clear (feet above the edge) keeps its bottom.
    static void soften(std::vector<BYTE> &d, UINT w, UINT ht) {
        UINT cw = w / SHEET_W, ch = ht / SHEET_H;
        for (UINT cy = 0; cy < SHEET_H; cy++)
            for (UINT cx = 0; cx < SHEET_W; cx++) {
                auto at = [&](UINT x, UINT y) { return &d[((size_t)(cy * ch + y) * w + cx * cw + x) * 4]; };
                UINT cut = 0;
                for (UINT x = 0; x < cw; x++) cut += at(x, ch - 1)[3] > 128;
                float deep = cut > cw / 10 ? ch * .16f : 0, side = cw * .05f;
                for (UINT y = 0; y < ch; y++)
                    for (UINT x = 0; x < cw; x++) {
                        float a = std::min(1.f, std::min(x, cw - 1 - x) / side);
                        if (deep > 0) a *= std::min(1.f, (ch - 1 - y) / deep);
                        if (a < 1) for (int k = 0; k < 4; k++) at(x, y)[k] = (BYTE)(at(x, y)[k] * a);
                    }
            }
    }
    void load_art() {
        std::vector<BYTE> d;
        UINT w, ht;
        if (picture(IDR_DANCER, std::min(320u, (UINT)std::ceil(dancer_size() * scale)) * SHEET_W, d, w, ht)) { soften(d, w, ht); upload(d, w, ht, sheet); }
        UINT px = std::min(512u, (UINT)(face_size() * 512 / 480 * scale));
        if (!px || !picture(IDR_FACE, px, d, w, ht) || w != ht) return;
        float u = px / 512.f;                                                // the lower half is cut to the circle
        for (UINT y = (UINT)(270 * u); y < px; y++)
            for (UINT x = 0; x < px; x++) {
                float in = clamp01(238 * u - std::hypot(x + .5f - 256 * u, y + .5f - 270 * u));
                if (in < 1) for (int k = 0; k < 4; k++) d[(y * px + x) * 4 + k] = (BYTE)(d[(y * px + x) * 4 + k] * in);
            }
        upload(d, w, ht, face);
    }
    virtual float face_size() = 0;
    virtual float dancer_size() = 0;

    // Is any of the window on screen? Not when minimized, on another desktop, or under a maximized FL.
    bool visible() {
        if (IsIconic(h) || !IsWindowVisible(h)) return false;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
        if (GetForegroundWindow() == h) return true;
        RECT r;
        GetWindowRect(h, &r);
        for (int i = 0; i < 25; i++) {
            POINT p = { r.left + (r.right - r.left) * (1 + 2 * (i % 5)) / 10, r.top + (r.bottom - r.top) * (1 + 2 * (i / 5)) / 10 };
            if (WindowFromPoint(p) == h) return true;
        }
        return false;
    }

    void tick() {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        float dt = (float)std::min(.1, (double)(q.QuadPart - last.QuadPart) / freq.QuadPart);
        last = q;
        now = (double)(q.QuadPart - t0.QuadPart) / freq.QuadPart;
        if (now - lastSeen >= .2) { lastSeen = now; seen = visible(); }
        if (now - lastPoll >= .4) { lastPoll = now; poll(); }
        if (seen) frame(dt);
    }

protected:
    void frame(float dt) {
        if (!device() || W < 1 || H < 1) return;
        for (auto &x : btn) x.shown = false;
        place(B_MIN, box(W - 84, 8, 34, 28));
        place(B_CLOSE, box(W - 46, 8, 34, 28));
        layout();
        // the window buttons are last in Tab order
        if (btn.front().id == B_MIN) btn.splice(btn.end(), btn, btn.begin(), std::next(btn.begin(), 2));
        float k = 1 - std::exp(-dt * 16);
        for (auto &x : btn) {
            if (!motion) { x.hov = hot == x.id; x.press = down == x.id; continue; }
            x.hov += ((x.on && hot == x.id ? 1.f : 0.f) - x.hov) * k;
            x.press += ((down == x.id ? 1.f : 0.f) - x.press) * k * 1.4f;
        }
        if (++frames % 256 == 0)
            for (auto i = texts.begin(); i != texts.end();) i = frames - i->second.used > 256 ? texts.erase(i) : std::next(i);
        rt->BeginDraw();
        base = rest = D2D1::Matrix3x2F::Identity();
        unturn();
        fade = 1;
        paint(dt);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) drop();
    }

    void step_focus(int dir) {
        std::vector<int> ids;
        for (auto &x : btn) if (x.shown && x.on) ids.push_back(x.id);
        if (ids.empty()) return;
        int n = (int)ids.size(), i = (int)(std::find(ids.begin(), ids.end(), focus) - ids.begin());
        focus = ids[i == n ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n];
        keys = true;
        focused();
    }

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
        Win *w = (Win *)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (m == WM_NCCREATE) {
            w = (Win *)((CREATESTRUCTW *)lp)->lpCreateParams;
            w->h = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)w);
        }
        return w ? w->on(m, wp, lp) : DefWindowProcW(h, m, wp, lp);
    }

    LRESULT on(UINT m, WPARAM wp, LPARAM lp) {
        P p = { GET_X_LPARAM(lp) / scale, GET_Y_LPARAM(lp) / scale };
        LRESULT r = 0;
        if (message(m, wp, lp, r)) return r;
        switch (m) {
        case WM_NCCALCSIZE: if (wp) return 0; break;                          // no Windows frame: all of it is ours
        case WM_NCACTIVATE: return DefWindowProcW(h, m, wp, -1);
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(h, NULL); seen = true; if (rt) frame(0); return 0;
        case WM_NCHITTEST: {
            POINT s = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &s);
            p = { s.x / scale, s.y / scale };
            if (minW) {
                int x = p.x < 6 ? 0 : p.x > W - 6 ? 2 : 1, y = p.y < 6 ? 0 : p.y > H - 6 ? 2 : 1;
                static const int at[9] = { HTTOPLEFT, HTTOP, HTTOPRIGHT, HTLEFT, 0, HTRIGHT, HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT };
                if (at[y * 3 + x]) return at[y * 3 + x];
            }
            return p.y < 44 && !under(p) ? HTCAPTION : HTCLIENT;
        }
        case WM_GETMINMAXINFO:
            if (minW) ((MINMAXINFO *)lp)->ptMinTrackSize = { (LONG)(minW * scale), (LONG)(minH * scale) };
            return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED && rt) { rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp))); shown_again = seen = true; frame(0); }
            else if (wp == SIZE_MINIMIZED) seen = false;
            return 0;
        case WM_DPICHANGED: {
            RECT *r = (RECT *)lp;
            MONITORINFO mi = { sizeof(mi) };
            float w = W, ht = H;
            GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &mi);
            fit(mi.rcWork, LOWORD(wp));
            drop();                                                          // bitmaps are made for one scale
            SetWindowPos(h, NULL, r->left, r->top, (int)(w * scale + .5f), (int)(ht * scale + .5f), SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ENTERSIZEMOVE: case WM_ENTERMENULOOP: SetTimer(h, 1, 16, NULL); return 0;     // Windows runs its own loop meanwhile
        case WM_EXITSIZEMOVE: case WM_EXITMENULOOP: KillTimer(h, 1); return 0;
        case WM_TIMER: tick(); return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && hot) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
            break;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            mouse = p;
            Btn *x = under(p);
            hot = x ? x->id : 0;
            return 0;
        }
        case WM_MOUSELEAVE: hot = 0; mouse = { -1000, -1000 }; return 0;
        case WM_LBUTTONDOWN: {
            Btn *x = under(p);
            keys = false;
            if (x) { down = focus = x->id; SetCapture(h); }
            return 0;
        }
        case WM_LBUTTONUP: {
            Btn *x = under(p);
            int id = down;
            down = 0;
            ReleaseCapture();
            if (x && x->id == id) press(id);
            return 0;
        }
        case WM_CAPTURECHANGED: down = 0; return 0;
        case WM_MOUSEWHEEL: wheel(GET_WHEEL_DELTA_WPARAM(wp) / 120.f); return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { close(); return 0; }
            if (wp == VK_TAB) { step_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0; }
            if (lp & (1 << 30)) { if (wp == VK_RETURN || wp == VK_SPACE || (wp >= '0' && wp <= '9')) return 0; }    // held down
            if (wp == VK_RETURN || wp == VK_SPACE) {
                for (auto &x : btn) if (x.id == focus && x.shown && x.on) { x.press = 1; press(focus); break; }
                return 0;
            }
            if (key(wp)) return 0;
            if (wp == VK_DOWN || wp == VK_RIGHT) step_focus(1);
            if (wp == VK_UP || wp == VK_LEFT) step_focus(-1);
            return 0;
        case WM_CLOSE: close(); return 0;
        case WM_DESTROY: h = NULL; return 0;
        }
        return DefWindowProcW(h, m, wp, lp);
    }

    void press(int id) {
        if (id == B_MIN) ShowWindow(h, SW_MINIMIZE);
        else if (id == B_CLOSE) close();
        else act(id);
    }
};

// ---------------------------------------------------------------- start screen

class Start : public Win {
public:
    enum { B_VER = 150, B_CHANNEL, B_GUIDE, FL_ID = 200, PAD = 24, LEFTW = 316, FOOT = 30, EXPH = 108 };
    UiVersion *ver = NULL;
    std::vector<UiChoice> all;
    std::vector<std::wstring> fl;
    std::wstring name;
    int preset = 0, sel = 0, got = 0;
    double closing = -1;
    Beat beat;

    float face_size() { return 200; }
    float dancer_size() { return 124; }

    // Fills `out` with where each choice goes and returns the bottom.
    float arrange(float w, float grow, std::vector<R> *out) {
        float x = PAD + LEFTW + 20, y = 56, cw = w - PAD - x;
        int side = 0, before = 0;
        for (auto &c : all) {
            bool half = c.id >= PICK_FRIEND || c.id == PICK_OPEN || c.id == PICK_SETUP;
            bool friend_ = c.id >= PICK_FRIEND;
            if (side && (!half || friend_ != (before != 0))) { y += (before ? 62 : 58) * grow + 10; side = 0; }
            if (friend_ && !before) y += 26;                                 // room for the heading
            before = friend_;
            float ht = (c.id == PICK_HOST || c.id == PICK_JOIN ? 78.f : friend_ ? 62.f : 58.f) * grow;
            if (half) { if (out) out->push_back(box(x + side * (cw + 10) / 2, y, (cw - 10) / 2, ht)); }
            else if (out) out->push_back(box(x, y, cw, ht));
            if (half && !side) side = 1; else { side = 0; y += ht + 10; }
        }
        return y + (side ? (before ? 62 : 58) * grow + 10 : 0) - 10;
    }
    float foot() { return ver ? (float)FOOT : 0; }
    float channel_h() { return ver && ver->channel ? (float)EXPH : 0; }     // the experimental switch, under the FL list
    float height(float w) { return std::max(arrange(w, 1, NULL) + PAD + foot(), 56 + 420 + (fl.size() > 1 ? 30.f + 36 * fl.size() : 0.f) + channel_h()); }

    void layout() {
        std::vector<R> r;
        float least = arrange(W, 1, NULL), cards = arrange(W, 2, NULL) - least;
        arrange(W, std::min(1.35f, 1 + std::max(0.f, H - PAD - foot() - least) / cards), &r);     // taller cards when there is room
        // the preset is highlighted and Enter runs it
        for (size_t i = 0; i < all.size(); i++) place(100 + all[i].id, r[i]);
        for (size_t i = 0; i < fl.size() && fl.size() > 1; i++)
            place(FL_ID + (int)i, box(PAD, H - PAD - channel_h() - 36 * (float)(fl.size() - i) + 4, LEFTW, 32));
        if (channel_h()) {
            place(B_CHANNEL, box(PAD + LEFTW - 62, H - PAD - EXPH + 4, 62, 30));
            place(B_GUIDE, box(PAD, H - PAD - 20, 200, 20));
        }
    }

    void act(int id) {
        LONG v = ver ? ver->state : VER_UNKNOWN;
        if (closing >= 0 || v == VER_UPDATING) return;                      // not while files are being replaced
        if (id >= FL_ID) sel = id - FL_ID;
        else if (id == B_CHANNEL) { ver->experimental = !ver->experimental; ver->channel(ver->experimental); }
        else if (id == B_GUIDE) ShellExecuteW(h, L"open", EXPERIMENTAL_GUIDE, NULL, NULL, SW_SHOWNORMAL);
        else if (id == B_VER) {
            if (v != VER_OLD && v != VER_VERY_OLD && v != VER_FAILED) return;
            InterlockedExchange(&ver->state, VER_UPDATING);
            ver->update();
        }
        else { got = id - 100; closing = now; }
    }
    void close() { if (closing < 0) { got = PICK_CANCEL; closing = now; } }
    // a covered window draws nothing, so the fade can't finish it: closed from the taskbar it would stay open
    void poll() {
        if (ver && ver->state == VER_DONE && closing < 0) { got = PICK_UPDATE; closing = now; }
        if (closing >= 0 && now - closing > .3) done = true;
    }

    void version_pill() {
        LONG v = ver->state;
        std::wstring t = ver->label;
        if (v == VER_OLD || v == VER_VERY_OLD) t += L"  \u00b7  Update";
        else if (v == VER_UPDATING || v == VER_DONE) t = L"Updating\u2026";
        else if (v == VER_FAILED) t = L"Update failed  \u00b7  retry";
        UINT c = v == VER_CURRENT ? GREEN : v == VER_OLD || v == VER_UPDATING || v == VER_DONE ? AMBER : v == VER_UNKNOWN ? DIM : RED;
        IDWriteTextFormat *f = fmt(BODY, 12, 700, LEFT);
        float w = width(t, f) + 36;
        place(B_VER, box(W - PAD - w, H - 40, w, 24));
        Btn &x = b(B_VER);
        fill(x.r, 12, c, .12f + .14f * x.hov);
        edge(x.r, 12, c, .45f + .45f * x.hov);
        disc(x.r.left + 14, x.r.top + 12, 4, c, v == VER_UPDATING && motion ? .5f + .5f * sinf((float)now * 6) : 1);
        text(t, f, box(x.r.left + 25, x.r.top, w - 28, 24), 0xffffff);
        focus_ring(x, 12);
    }

    static wchar_t glyph(int id) {
        return id == PICK_HOST ? 0xEC05 : id == PICK_JOIN ? 0xE71B : id == PICK_RECOVER ? 0xE81C : id == PICK_OPEN ? 0xE768 : id == PICK_REPORT ? 0xEBE8 : 0xE713;
    }

    void card(const UiChoice &c, int i) {
        Btn &x = b(100 + c.id);
        bool big = c.id == PICK_HOST || c.id == PICK_JOIN, main = c.id == preset, friend_ = c.id >= PICK_FRIEND;
        float in = motion ? out_cubic((float)(now - .05 - i * .045) / .42f) : 1;
        R r = x.r;
        UINT tint = friend_ ? PEOPLE[(c.id - PICK_FRIEND + 1) % N(PEOPLE)] : c.id == PICK_JOIN ? PINK : c.id == PICK_RECOVER ? AMBER : PURPLE;
        fade = in;
        base = D2D1::Matrix3x2F::Scale(1 + .012f * x.hov - .02f * x.press, 1 + .012f * x.hov - .02f * x.press, { (r.left + r.right) / 2, (r.top + r.bottom) / 2 })
             * D2D1::Matrix3x2F::Translation((1 - in) * 46, 0);
        unturn();
        float cy = (r.top + r.bottom) / 2, ix = r.left + (big ? 42 : 32);
        if (main) {
            glow((r.left + r.right) / 2, cy + 14, (r.right - r.left) * .62f, PURPLE, .16f + .10f * beat.pulse + .14f * x.hov);
            sweep(r, 16, mix(0x7a22e6, PURPLE, x.hov * .6f), mix(0xc0369f, 0xe8459f, x.hov * .6f));
            rt->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);          // a light that crosses the card now and then
            float s = (float)std::fmod(now, 4.2) / 1.1f;
            if (motion && s < 1) {
                float sx = lerp(r.left - 60, r.right + 60, s);
                line(sx + 26, r.top - 10, sx - 26, r.bottom + 10, 0xffffff, .10f, 30);
            }
            rt->PopAxisAlignedClip();
            edge(r, 16, 0xffffff, .22f + .3f * x.hov);
        } else {
            fill(r, 14, mix(0x1c1230, tint, .06f + .14f * x.hov), .92f);
            edge(r, 14, mix(0x47326a, tint, .25f + .75f * x.hov), .9f);
        }
        float ir = big ? 23.f : 18.f;
        if (friend_) {
            sweep(box(ix - ir, cy - ir, ir * 2, ir * 2), ir, mix(tint, 0xffffff, .15f), mix(tint, 0, .35f));
            text(std::wstring(c.title + 5, c.title[5] ? 1 : 0), fmt(HEAD, 17, 700, CENTER), box(ix - ir, cy - ir, ir * 2, ir * 2), 0x140a22);
        } else {
            disc(ix, cy, ir, main ? 0xffffff : tint, main ? .20f : .18f + .12f * x.hov);
            icon(glyph(c.id), ix, cy, big ? 20.f : 16.f, main ? 0xffffff : mix(tint, 0xffffff, .45f));
        }
        float tx = ix + ir + 14, right = r.right - (big ? 40 : 12), mid = big ? 25.f : 20.f;
        text(c.title, fmt(HEAD, big ? 20.f : 15.f, 600, LEFT), box(tx, cy - mid, right - tx, big ? 28.f : 21.f), 0xffffff);
        text(c.sub, fmt(BODY, big ? 13.f : 12.f, 400, LEFT), box(tx, cy + (big ? 3.f : 1.f), right - tx, 18), main ? 0xf3e4ff : DIM);
        if (big) icon(0xE76C, r.right - 24 + 4 * x.hov, cy, 13, 0xffffff, .45f + .55f * x.hov);
        focus_ring(x, 16);
        base = rest;
        unturn();
        fade = 1;
    }

    void paint(float dt) {
        beat.tick(dt, 96, motion);
        backdrop(beat.pulse);
        title_bar(L"BIMBA-MULTIPLAYER");
        // left: the mascot leans towards the mouse
        static float lx, ly;
        float tx = mouse.x > -999 ? (mouse.x - 180) / W : 0, ty = mouse.x > -999 ? (mouse.y - 190) / H : 0;
        lx += (tx - lx) * std::min(1.f, dt * 5);
        ly += (ty - ly) * std::min(1.f, dt * 5);
        float cx = PAD + LEFTW / 2.f, in = motion ? out_back((float)now / .6f) : 1;
        mascot(cx + lx * 12, 198 + ly * 10, 200 * in, beat, 1);
        float tw = sheet ? LEFTW - 120.f : LEFTW;                            // the dancer stands beside the words
        text(L"Make music", fmt(HEAD, 34, 700, CENTER), box(PAD, 338, tw, 38), TEXT);
        text(L"together", fmt(HEAD, 34, 700, CENTER), box(PAD, 374, tw, 38), LILAC);
        if (sheet) {
            glow(PAD + LEFTW - 56, 400, 70, PINK, .22f + .2f * beat.pulse);
            dance(PAD + LEFTW - 56, 418, 124, beat, clamp01((float)now * 3));
        }
        IDWriteTextFormat *f = fmt(BODY, 13, 400, LEFT), *fb = fmt(BODY, 13, 700, LEFT);
        std::wstring a = L"You show up as ";
        float wa = width(a, f) + 4, wb = std::min(width(name, fb), LEFTW - wa - 24), x0 = cx - (wa + wb) / 2;
        fill(box(x0 - 14, 424, wa + wb + 28, 28), 14, 0xffffff, .07f);
        text(a, f, box(x0, 424, wa, 28), DIM);
        text(name, fb, box(x0 + wa, 424, wb + 4, 28), 0xffffff);
        if (fl.size() > 1) {
            text(L"OPEN IN", fmt(HEAD, 11, 600, LEFT), box(PAD + 4, b(FL_ID).r.top - 24, 200, 18), FAINT);
            for (size_t i = 0; i < fl.size(); i++) {
                Btn &x = b(FL_ID + (int)i);
                bool on = sel == (int)i;
                float cy = (x.r.top + x.r.bottom) / 2;
                fill(x.r, 10, on ? PURPLE : 0xffffff, on ? .24f : .04f + .05f * x.hov);
                edge(x.r, 10, on ? PURPLE : 0xffffff, on ? .9f : .10f + .15f * x.hov);
                ring(x.r.left + 18, cy, 6.5f, on ? LILAC : DIM, 1, 1.5f);
                if (on) disc(x.r.left + 18, cy, 3.5f, 0xffffff);
                text(fl[i], fmt(BODY, 12, 400, LEFT), box(x.r.left + 34, x.r.top, LEFTW - 40, 32), on ? 0xffffff : DIM);
                focus_ring(x, 10);
            }
        }
        if (channel_h()) {
            float y = H - PAD - EXPH;
            IDWriteTextFormat *tiny = fmt(BODY, 12, 400, LEFT);
            text(L"EXPERIMENTAL BUILDS", fmt(HEAD, 11, 600, LEFT), box(PAD + 4, y + 10, 200, 18), ver->experimental ? AMBER : FAINT);
            toggle(B_CHANNEL, ver->experimental != 0);
            text(L"+  New features and crash fixes first", tiny, box(PAD + 4, y + 36, LEFTW, 18), GREEN);
            text(L"\u2212  Less tested than the normal builds", tiny, box(PAD + 4, y + 53, LEFTW, 18), DIM);
            text(L"\u2212  Defender may delete it: needs an exclusion", tiny, box(PAD + 4, y + 70, LEFTW, 18), DIM);
            Btn &g = b(B_GUIDE);
            text(L"How to set it up, and the risk  \u203a", fmt(BODY, 12, 700, LEFT), box(PAD + 4, g.r.top, 220, 20), mix(LILAC, 0xffffff, g.hov));
            focus_ring(g, 6);
        }
        bool headed = false;
        for (size_t i = 0; i < all.size(); i++) {
            if (all[i].id >= PICK_FRIEND && !headed) {
                R r = b(100 + all[i].id).r;
                headed = true;
                text(L"YOUR FRIENDS", fmt(HEAD, 11, 600, LEFT), box(r.left + 4, r.top - 24, 200, 18), FAINT);
            }
            card(all[i], (int)i);
        }
        if (ver) version_pill();
        if (closing >= 0) {
            float t = motion ? (float)(now - closing) / .16f : 1;
            rt->FillRectangle(box(0, 0, W, H), col(BG, clamp01(t)));
            if (t >= 1) done = true;
        }
    }
};

extern "C" int ui_start(const UiChoice *choice, int n, int preset, const wchar_t *const *fl, int nfl, int *sel, const wchar_t *name, UiVersion *ver) {
    int got = -1;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    {
        Start s;
        s.all.assign(choice, choice + n);
        for (int i = 0; i < nfl; i++) s.fl.push_back(fl[i]);
        s.name = name;
        s.ver = ver;
        s.preset = preset;
        s.focus = 100 + preset;
        s.keys = true;
        if (s.open(GetModuleHandleW(NULL), L"Bimba-Multiplayer", 880, s.height(880), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, true)) {
            s.run(NULL);
            got = s.got;
            if (nfl) *sel = s.sel;
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return got;
}

// ---------------------------------------------------------------- settings

// Text is typed into real EDIT controls set into the drawn fields, so selection, paste, IME and screen readers work.
class Setup : public Win {
public:
    enum { F_DIR = 301, F_NAME, B_BROWSE, B_INVITE, B_CANCEL, B_SAVE, B_DISCORD, B_OPEN, B_EXP, F_FRIEND /* + its index */, PAD = 28, WIDE = 620, TALL = 690 };
    UiSetup *s = NULL;
    HWND dir = NULL, nm = NULL;
    HFONT font = NULL;
    HBRUSH back = CreateSolidBrush(RGB(0x1c, 0x12, 0x30));
    float fontScale = 0;
    bool found = false, saved = false, armed = false /* new invite */, expArmed = false /* experimental builds */;
    wchar_t info[320] = L"";
    std::wstring note;                      // the line above the buttons
    UINT noteColor = DIM;
    Beat beat;

    ~Setup() { DeleteObject(back); if (font) DeleteObject(font); }
    float face_size() { return 0; }
    float dancer_size() { return 104; }

    static std::wstring typed(HWND e) {
        wchar_t t[520] = L"";
        GetWindowTextW(e, t, 520);
        return t;
    }
    void check() {
        wchar_t d[520];
        wcsncpy_s(d, 520, typed(dir).c_str(), _TRUNCATE);
        found = s->check(d, info, 320) != 0;
    }
    void say(const std::wstring &t, UINT c) { note = t; noteColor = c; }
    void disarm() { armed = expArmed = false; note.clear(); }

    static LRESULT CALLBACK edit_proc(HWND e, UINT m, WPARAM wp, LPARAM lp) {
        Setup *w = (Setup *)GetWindowLongPtrW(GetParent(e), GWLP_USERDATA);
        WNDPROC was = (WNDPROC)GetWindowLongPtrW(e, GWLP_USERDATA);
        if (m == WM_KEYDOWN && wp == VK_TAB) { w->focus = e == w->dir ? F_DIR : F_NAME; w->step_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0; }
        if (m == WM_KEYDOWN && wp == VK_RETURN) { if (!(lp & (1 << 30))) w->act(B_SAVE); return 0; }
        if (m == WM_KEYDOWN && wp == VK_ESCAPE) { w->close(); return 0; }
        if (m == WM_CHAR && (wp == VK_TAB || wp == VK_RETURN || wp == VK_ESCAPE)) return 0;      // or it beeps
        return CallWindowProcW(was, e, m, wp, lp);
    }
    HWND field(int id, const wchar_t *value, int limit) {
        HWND e = CreateWindowExW(0, L"EDIT", value, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, h, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
        if (!e) return NULL;
        SendMessageW(e, EM_LIMITTEXT, limit, 0);
        SetWindowLongPtrW(e, GWLP_USERDATA, SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)edit_proc));
        return e;
    }
    void create() {
        dir = field(F_DIR, s->dir, 519);
        nm = field(F_NAME, s->name, 64);
        check();
        frame(0);
        focus = !found ? F_DIR : nm ? F_NAME : B_SAVE;
        focused();
    }
    void focused() {
        HWND to = focus == F_DIR ? dir : focus == F_NAME ? nm : h;
        if (to && GetFocus() != to) SetFocus(to);
    }

    bool message(UINT m, WPARAM wp, LPARAM lp, LRESULT &r) {
        if (m == WM_CTLCOLOREDIT) {
            SetTextColor((HDC)wp, RGB(0xf6, 0xf0, 0xff));
            SetBkColor((HDC)wp, RGB(0x1c, 0x12, 0x30));
            r = (LRESULT)back;
            return true;
        }
        if (m == WM_COMMAND && lp) {
            if (HIWORD(wp) == EN_CHANGE) { disarm(); if ((HWND)lp == dir) check(); }
            if (HIWORD(wp) == EN_SETFOCUS) focus = LOWORD(wp);
            return true;
        }
        if (m == WM_SETCURSOR && (HWND)wp == h && (hot == F_DIR || hot == F_NAME)) {
            SetCursor(LoadCursorW(NULL, IDC_IBEAM));
            r = TRUE;
            return true;
        }
        return false;
    }

    // the edit sits inside the drawn field
    void seat(HWND e, R r) {
        if (!e) return;
        RECT want = { (LONG)((r.left + 14) * scale), (LONG)((r.top + 10) * scale), (LONG)((r.right - 12) * scale), (LONG)((r.top + 31) * scale) }, is;
        GetWindowRect(e, &is);
        MapWindowPoints(NULL, h, (POINT *)&is, 2);
        if (fontScale != scale) {
            if (font) DeleteObject(font);
            font = CreateFontW(-(int)(15 * scale + .5f), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        }
        if ((HFONT)SendMessageW(e, WM_GETFONT, 0, 0) != font) SendMessageW(e, WM_SETFONT, (WPARAM)font, TRUE);
        if (!EqualRect(&want, &is)) MoveWindow(e, want.left, want.top, want.right - want.left, want.bottom - want.top, TRUE);
    }

    void layout() {
        R d = box(PAD, 136, W - PAD * 2 - 122, 42), n = box(PAD, 242, 300, 42);
        place(F_DIR, d);
        place(B_BROWSE, box(W - PAD - 112, 136, 112, 42));
        place(F_NAME, n);
        for (int i = 0; i < s->nfriends; i++) {
            float w = (W - PAD * 2 - 10) / 2, x = PAD + (i % 2) * (w + 10), y = 348.f + (i / 2) * 50;
            place(F_FRIEND + i, box(x + w - 36, y + 6, 30, 30));
        }
        place(B_DISCORD, box(W - PAD - 62, 450, 62, 30));
        place(B_OPEN, box(W - PAD - 62, 496, 62, 30));
        place(B_EXP, box(W - PAD - 62, 542, 62, 30));
        place(B_INVITE, box(PAD, H - PAD - 44, 138, 44));
        place(B_CANCEL, box(W - PAD - 262, H - PAD - 44, 110, 44));
        place(B_SAVE, box(W - PAD - 142, H - PAD - 44, 142, 44));
        seat(dir, d);
        seat(nm, n);
        fontScale = scale;
    }

    void act(int id) {
        if (id == F_DIR || id == F_NAME) { focus = id; focused(); return; }
        if (id != B_INVITE) armed = false;
        if (id != B_EXP && expArmed) { expArmed = false; note.clear(); }
        if (id == B_CANCEL) close();
        else if (id == B_DISCORD) { s->discord = !s->discord; note.clear(); }
        else if (id == B_OPEN) { s->autojoin = !s->autojoin; note.clear(); }
        else if (id == B_EXP) {
            if (s->experimental) { s->experimental = 0; note.clear(); }
            else if (!expArmed) { expArmed = true; say(L"Antivirus may flag these builds, and you would have to add a Defender exclusion. Press again to turn on; Save opens the guide.", AMBER); }
            else { expArmed = false; s->experimental = 1; note.clear(); }
        }
        else if (id == B_BROWSE) {
            wchar_t d[520];
            if (s->browse(h, d, 520)) SetWindowTextW(dir, d);
        } else if (id == B_INVITE) {
            if (!armed) { armed = true; say(L"The old invite stops working: anyone who has it can't join you any more. Press again to do it.", AMBER); }
            else { armed = false; s->new_invite(); say(L"New invite made. Share it next time you host.", GREEN); }
        } else if (id >= F_FRIEND && id - F_FRIEND < s->nfriends) {
            int i = id - F_FRIEND;
            s->forget(i);
            say(std::wstring(s->friends[i]) + L" is off your friends list.", DIM);
            for (; i + 1 < s->nfriends; i++) wcscpy_s(s->friends[i], s->friends[i + 1]);
            s->nfriends--;
        } else if (id == B_SAVE) {
            wchar_t d[520], name[128] = L"";
            wcsncpy_s(d, 520, typed(dir).c_str(), _TRUNCATE);
            if (!s->check(d, info, 320)) { say(info, RED); focus = F_DIR; focused(); return; }
            if (!s->clean(typed(nm).c_str(), name, 128)) { say(L"Enter a username with at least one letter or digit.", RED); focus = F_NAME; focused(); return; }
            s->save(d, name, s->discord, s->autojoin, s->experimental);
            saved = done = true;
        }
    }
    void close() { done = true; }

    void pill(int id, const std::wstring &label, bool main) {
        Btn &x = b(id);
        R r = x.r;
        if (main) {
            glow((r.left + r.right) / 2, r.bottom - 8, (r.right - r.left) * .7f, PURPLE, .18f + .2f * x.hov);
            sweep(r, 13, mix(0x7a22e6, PURPLE, x.hov * .6f), mix(0xc0369f, 0xe8459f, x.hov * .6f));
        } else {
            fill(r, 13, mix(0x1c1230, PURPLE, .08f + .18f * x.hov));
            edge(r, 13, mix(0x47326a, PURPLE, .25f + .75f * x.hov));
        }
        text(label, fmt(HEAD, 15, 600, CENTER), r, 0xffffff);
        focus_ring(x, 13);
    }
    void box_field(int id, R r, HWND e) {
        bool on = e && GetFocus() == e;
        if (on) glow((r.left + r.right) / 2, r.bottom, (r.right - r.left) * .45f, PURPLE, .2f);
        fill(r, 11, 0x1c1230);
        edge(r, 11, on ? PURPLE : mix(0x47326a, PURPLE, e ? b(id).hov : 0), on ? 1.f : .9f, on ? 1.6f : 1);
    }

    void paint(float dt) {
        beat.tick(dt, 96, motion);
        backdrop(beat.pulse);
        title_bar(L"BIMBA-MULTIPLAYER");
        text(L"Settings", fmt(HEAD, 32, 700, LEFT), box(PAD, 50, 300, 42), TEXT);
        if (sheet) {
            glow(W - PAD - 52, 108, 66, PINK, .18f + .18f * beat.pulse);
            dance(W - PAD - 52, 128, 104, beat);
        }
        IDWriteTextFormat *label = fmt(HEAD, 11, 600, LEFT), *tiny = fmt(BODY, 12, 400, LEFT);

        text(L"FL STUDIO FOLDER  (the one with FL64.exe)", label, box(PAD + 4, 112, 420, 18), FAINT);
        box_field(F_DIR, box(PAD, 136, W - PAD * 2 - 122, 42), dir);
        pill(B_BROWSE, L"Browse", false);
        icon(found ? 0xE73E : 0xE783, PAD + 12, 196, 12, found ? GREEN : RED);
        text(info, tiny, box(PAD + 26, 187, W - PAD * 2 - 26, 18), found ? GREEN : RED);

        text(L"USERNAME  (what others see)", label, box(PAD + 4, 218, 300, 18), FAINT);
        R n = box(PAD, 242, 300, 42);
        box_field(F_NAME, n, nm);
        text(L"Letters, digits, spaces, - _ .", tiny, box(n.right + 16, 244, W - n.right - 40, 18), DIM);
        text(L"Change it any time.", tiny, box(n.right + 16, 264, W - n.right - 40, 18), DIM);

        text(L"FRIENDS", label, box(PAD + 4, 322, 200, 18), FAINT);
        if (!s->nfriends) text(L"No friends yet. Join someone once and they show up here.", fmt(BODY, 13, 400, LEFT), box(PAD + 4, 348, W - PAD * 2, 42), DIM);
        for (int i = 0; i < s->nfriends; i++) {
            float w = (W - PAD * 2 - 10) / 2, x = PAD + (i % 2) * (w + 10), y = 348.f + (i / 2) * 50;
            UINT tint = PEOPLE[(i + 1) % N(PEOPLE)];
            fill(box(x, y, w, 42), 12, mix(0x1c1230, tint, .08f), .92f);
            edge(box(x, y, w, 42), 12, mix(0x47326a, tint, .3f), .9f);
            sweep(box(x + 8, y + 7, 28, 28), 14, mix(tint, 0xffffff, .15f), mix(tint, 0, .35f));
            text(std::wstring(s->friends[i], s->friends[i][0] ? 1 : 0), fmt(HEAD, 14, 700, CENTER), box(x + 8, y + 7, 28, 28), 0x140a22);
            text(s->friends[i], fmt(HEAD, 15, 600, LEFT), box(x + 46, y, w - 88, 42), 0xffffff);
            Btn &r = b(F_FRIEND + i);
            fill(r.r, 8, RED, .8f * r.hov);
            icon(0xE8BB, (r.r.left + r.r.right) / 2, (r.r.top + r.r.bottom) / 2, 9, TEXT, .6f + .4f * r.hov);
            focus_ring(r, 8);
        }

        text(L"DISCORD STATUS", label, box(PAD + 4, 448, 300, 18), FAINT);
        text(L"Shows your project, tempo and who you're with.", tiny, box(PAD + 4, 466, 420, 18), DIM);
        toggle(B_DISCORD, s->discord != 0);
        text(L"LET FRIENDS IN WITHOUT ASKING", label, box(PAD + 4, 494, 300, 18), FAINT);
        text(s->autojoin ? L"Anyone with your invite joins straight away." : L"You get a popup when someone wants to join.",
             tiny, box(PAD + 4, 512, 420, 18), DIM);
        toggle(B_OPEN, s->autojoin != 0);
        text(L"EXPERIMENTAL BUILDS", label, box(PAD + 4, 540, 300, 18), FAINT);
        text(L"Newest changes first. Antivirus may flag them.", tiny, box(PAD + 4, 558, 420, 18), DIM);
        toggle(B_EXP, s->experimental != 0);

        text(note, fmt(BODY, 13, 400, LEFT, true), box(PAD + 4, H - PAD - 90, W - PAD * 2 - 8, 40), noteColor);
        pill(B_INVITE, armed ? L"Yes, replace it" : L"New invite", false);
        pill(B_CANCEL, L"Cancel", false);
        pill(B_SAVE, L"Save", true);
    }
};

extern "C" int ui_setup(UiSetup *u) {
    int got = -1;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    {
        Setup w;
        w.s = u;
        if (w.open(GetModuleHandleW(NULL), L"Bimba-Multiplayer settings", Setup::WIDE, Setup::TALL,
                   WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, true)) {
            w.create();
            w.run(NULL);
            got = w.saved;
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return got;
}

// ---------------------------------------------------------------- session window

class Session : public Win {
public:
    enum { B_REACT = 1 /* to 4 */, B_MOMENT = 5, B_COPY, B_FOLDER, PAD = 24, LEFTW = 304, HERO = 268, FEED_MAX = 300 };
    // everyone seen in the log or the status: their colour and their changes
    struct Who { std::wstring name, last; UINT color; int count; float heat; double bump; bool here = false; };   // here: was really in the session
    struct Card { std::wstring name, doing; bool me; double in, out; int missed; float y; };
    struct Row { SessionLine l; std::wstring who, what; UINT color; double in; float h; ComPtr<IDWriteTextLayout> t; };
    struct Burst { int kind; std::wstring name; double at; bool mine; };

    SessionView *v = NULL;
    SessionStatus st = {};
    bool started = false;                   // the engine has written its status
    Beat beat;
    float life = 0;                         // 0 waiting or offline, 1 live
    std::list<Who> who;
    std::list<Card> cards;
    std::list<Row> feed;                    // newest first
    float scroll = 0, want = 0, feedW = 0, feedH = 0;
    std::wstring logPath;
    ULONGLONG logAt = 0;
    std::string logPart;
    bool logRead = false;                   // the first read is history: it doesn't slide in
    int reactSeq = -1, reactions = 0;
    double startAt = -1;                    // when FL first answered: how long the session ran
    Burst burst = { 0, L"", -100, false };
    enum { IDLE, SENDING, SAVED, LATE } moment = IDLE;
    double momentAt = 0, copiedAt = -100;
    bool copyOk = false;

    float face_size() { return 160; }
    float dancer_size() { return 256; }

    // ---- what the engine wrote ----
    Who &person(const std::wstring &name) {
        for (auto &w : who) if (w.name == name) return w;
        if (who.size() >= 64) who.pop_back();
        who.push_back({ name, L"", PEOPLE[who.size() % N(PEOPLE)], 0, 0, -100 });
        return who.back();
    }

    void poll() {
        wchar_t tmp[MAX_PATH], path[MAX_PATH * 2], buf[SESSION_TAIL + 1];
        SessionStatus s;
        DWORD k = GetTempPathW(MAX_PATH, tmp);
        if (k && k < MAX_PATH) {
            swprintf_s(path, MAX_PATH * 2, L"%sbimba_status_%lu.txt", tmp, v->pid);
            session_read(path, buf, SESSION_TAIL + 1);
            if (session_status(buf, &s)) {
                if (!st.me[0] && s.me[0]) person(s.me);                      // before the others, so "me" gets the bimba purple
                if (reactSeq >= 0 && s.reactSeq != reactSeq && s.reactName[0]) react(s.reactKind, s.reactName, false);
                reactSeq = s.reactSeq;
                st = s;
                if (!started) startAt = now;
                started = true;
                people();
            }
        }
        if (moment == SENDING) {
            if (cmd_path(path) && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) saved();
            else if (now - momentAt > 4) { moment = LATE; momentAt = now; }
        }
        read_log();
    }

    void people() {
        std::vector<SessionPeer> all(1);
        wcscpy_s(all[0].name, st.me[0] ? st.me : L"You");
        if (st.online) all.insert(all.end(), st.peer, st.peer + st.npeers);
        for (auto &c : cards) c.missed++;
        for (size_t i = 0; i < all.size(); i++) {
            Card *at = NULL;
            // `missed` tells two people with the same name apart
            for (auto &c : cards) if (!at && c.out < 0 && c.missed && c.me == !i && (c.me || same_text(c.name, all[i].name))) at = &c;
            if (!at) {
                cards.push_back({ all[i].name, L"", !i, now, -1, 0, -1 });
                at = &cards.back();
                if (i && logRead) spray(E_SPARK, 170, 340, 12, 420, 1.2f);
            }
            at->missed = 0;
            at->name = all[i].name;
            at->doing = all[i].doing;
            person(at->name).here = true;
        }
        for (auto &c : cards) if (c.missed > 1 && c.out < 0) c.out = now;   // one missed read is not leaving
        cards.remove_if([&](const Card &c) { return c.out >= 0 && now - c.out > .4; });
    }

    void read_log() {
        wchar_t dir[MAX_PATH * 2], path[MAX_PATH * 2];
        session_folder(dir, MAX_PATH);
        if (!dir[0]) return;
        wcscat_s(dir, L"\\logs");
        session_log_path(dir, v->pid, path, MAX_PATH * 2);
        if (!path[0]) return;
        if (logPath != path) {              // the first time, or a newer log for a reused process id
            logPath = path; logAt = 0; logPart.clear(); feed.clear();
            for (auto &w : who) w.count = 0;
        }
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER at;
        at.QuadPart = (LONGLONG)logAt;
        SetFilePointerEx(f, at, NULL, FILE_BEGIN);
        static char raw[65536];
        DWORD got;
        for (int i = 0; i < 16 && ReadFile(f, raw, sizeof(raw), &got, NULL) && got; i++) {
            logAt += got;
            logPart.append(raw, got);
            size_t a = 0, e;
            for (; (e = logPart.find('\n', a)) != std::string::npos; a = e + 1) {
                SessionLine l;
                if (session_line(logPart.data() + a, (int)std::min<size_t>(e - a, 4096), &l)) logged(l);
            }
            logPart.erase(0, a);
            if (logPart.size() > 4096) logPart.clear();                      // not a log line
        }
        CloseHandle(f);
        logRead = true;
    }

    void logged(const SessionLine &l) {
        Row r = { l, l.who, l.text, 0, logRead ? now : -100, 0 };
        // "host: nova joined" is about nova
        for (const wchar_t *end : { L" joined", L" left" }) {
            size_t n = r.what.size(), k = wcslen(end);
            if (n > k && !r.what.compare(n - k, k, end)) { r.who = r.what.substr(0, n - k); r.what = end + 1; break; }
        }
        bool bad = wcsstr(l.text, L"problem") == l.text || wcsstr(l.text, L"connection problem") || wcsstr(l.text, L"missing plugin");
        Who &w = person(r.who);
        r.color = bad ? AMBER : w.color;
        if (l.change) {
            w.count++;
            w.last = l.text;
            if (logRead) { w.heat = std::min(w.heat + 1, 6.f); w.bump = now; }
        }
        feed.push_front(r);
        if (logRead && scroll > 1) want += 30;                               // reading further down: stay there
        if (feed.size() > FEED_MAX) feed.pop_back();
    }

    // ---- what we tell the engine ----
    bool cmd_path(wchar_t *path) {
        wchar_t tmp[MAX_PATH];
        DWORD k = GetTempPathW(MAX_PATH, tmp);
        if (!k || k >= MAX_PATH) return false;
        swprintf_s(path, MAX_PATH * 2, L"%sbimba_cmd_%lu.txt", tmp, v->pid);
        return true;
    }
    bool send(const char *line) {
        wchar_t path[MAX_PATH * 2];
        if (!cmd_path(path)) return false;
        for (int i = 0; i < 10; i++) {      // the engine may be reading it right now
            HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD w = 0, n = (DWORD)strlen(line);
                BOOL ok = WriteFile(f, line, n, &w, NULL);
                CloseHandle(f);
                return ok && w == n;
            }
            Sleep(3);
        }
        return false;
    }

    void react(int kind, const wchar_t *name, bool mine) {
        burst = { kind, name, now, mine };
        reactions++;
        if (mine) { R r = b(B_REACT + kind).r; spray(kind, (r.left + r.right) / 2, r.top, 16, 900, .5f); }
        else for (float x : { W * .12f, W * .5f, W * .88f }) spray(kind, x, H + 20, 18, 1150, .45f);
    }
    void saved() {
        R r = b(B_MOMENT).r;
        moment = SAVED;
        momentAt = now;
        spray(E_SPARK, (r.left + r.right) / 2, r.top, 26, 760, 1.1f);
    }

    bool live() { return started && st.online; }

    // The numbers for the card shown after the session. 0: not worth a card (or it can't be written).
    bool recap(const wchar_t *path) {
        SessionRecap r = {};
        std::vector<const Who *> most;
        std::wstring me = st.me[0] ? st.me : L"You", s;
        if (startAt < 0) return false;
        wcsncpy_s(r.project, st.project[0] ? st.project : L"Untitled project", _TRUNCATE);
        r.minutes = (int)((now - startAt) / 60);
        for (auto &w : who) if (w.here && !w.name.empty()) most.push_back(&w);        // not "the host" of "the host left"
        std::stable_sort(most.begin(), most.end(), [](const Who *a, const Who *b) { return a->count > b->count; });
        for (auto *w : most) {
            if (r.n == RECAP_PEOPLE) break;
            wcsncpy_s(r.p[r.n].name, w->name.c_str(), _TRUNCATE);
            r.p[r.n].count = w->count;
            r.n++;
        }
        if (!recap_worth(&r)) return false;
        s = L"project=" + std::wstring(r.project) + L"\nme=" + me + L"\nminutes=" + std::to_wstring(r.minutes) + L"\nreactions=" + std::to_wstring(reactions)
            + L"\nhost=" + (v->head[0] == L'H' ? L"1" : L"0") + L"\n";
        for (int i = 0; i < r.n; i++) {
            wchar_t col[16];
            swprintf_s(col, L"%06x", most[i]->color);
            s += L"p=" + std::to_wstring(r.p[i].count) + L"|" + col + L"|" + most[i]->name + L"\n";
        }
        char utf8[4096];
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), utf8, sizeof(utf8), NULL, NULL);
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        DWORD wrote = 0;
        if (f == INVALID_HANDLE_VALUE) return false;
        WriteFile(f, utf8, (DWORD)n, &wrote, NULL);
        CloseHandle(f);
        return n > 0 && wrote == (DWORD)n;
    }

    void act(int id) {
        if (id >= B_REACT && id < B_REACT + 4) {
            char line[16];
            sprintf_s(line, "react %d\r\n", id - B_REACT);
            if (live() && send(line)) react(id - B_REACT, st.me[0] ? st.me : L"You", true);
        } else if (id == B_MOMENT && started && moment != SENDING) {
            moment = send("moment\r\n") ? SENDING : LATE;
            momentAt = now;
        } else if (id == B_COPY && v->invite) {
            copyOk = v->copy && v->copy(v->invite);
            copiedAt = now;
        } else if (id == B_FOLDER) {
            wchar_t dir[MAX_PATH * 2];
            session_folder(dir, MAX_PATH);
            if (dir[0]) ShellExecuteW(h, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
        }
    }
    void close() { ShowWindow(h, SW_MINIMIZE); }       // the connection runs from this process: it stays until FL closes

    bool key(WPARAM k) {
        if (k >= '1' && k <= '4') { Btn &x = b(B_REACT + (int)(k - '1')); if (x.on) { x.press = 1; act(x.id); } return true; }
        float page = feedBox().bottom - feedBox().top - 30;
        if (k == VK_NEXT) want += page;
        else if (k == VK_PRIOR) want -= page;
        else if (k == VK_HOME) want = 0;
        else if (k == VK_END) want = 1e6f;
        else return false;
        return true;
    }
    void wheel(float n) { want -= n * 72; }
    void device_lost() { for (auto &r : feed) r.t.Reset(); }     // they hold colours made for the old device

    // ---- layout ----
    float top() { return 44 + HERO + 18.f; }
    R feedBox() { return D2D1::RectF(PAD + LEFTW + 20.f, top() + 30, W - PAD, H - 104); }

    void layout() {
        float w = (W - 2 * PAD - 262 - 40) / 4, y = H - 84;
        for (int i = 0; i < 4; i++) place(B_REACT + i, box(PAD + i * (w + 10), y, w, 58), live());
        place(B_MOMENT, box(W - PAD - 262, y, 262, 58), started && moment != SENDING);
        float hw = v->invite ? (LEFTW - 10) / 2.f : LEFTW;
        if (v->invite) place(B_COPY, box(PAD, H - 160, hw, 36));
        place(B_FOLDER, box(PAD + LEFTW - hw, H - 160, hw, 36));
    }

    // ---- painting ----
    void small_button(int id, wchar_t glyph, const wchar_t *label, UINT tint, float lit) {
        Btn &x = b(id);
        float w = width(label, fmt(BODY, 12.5f, 600, LEFT)), cx = (x.r.left + x.r.right) / 2, cy = (x.r.top + x.r.bottom) / 2 + x.press;
        fill(x.r, 10, mix(0x251741, tint, .16f * x.hov + .35f * lit), .95f);
        edge(x.r, 10, mix(0x553c80, tint, std::max(x.hov, lit)), .95f);
        icon(glyph, cx - w / 2 - 6, cy, 13, mix(LILAC, tint, lit));
        text(label, fmt(BODY, 12.5f, 600, LEFT), box(cx - w / 2 + 8, cy - 12, w + 4, 24), TEXT);
        focus_ring(x, 10);
    }

    // The dancer's stage: spotlights, bars that follow the pattern, a lit floor. Without the dancer, the mascot's head.
    void stage() {
        float x = PAD + 150, floor_ = 44 + HERO - 30.f, k = beat.pulse * life;
        if (!sheet) { mascot(x, 44 + HERO / 2.f + 6, 160, beat, life); return; }
        rt->PushAxisAlignedClip(box(PAD + 1, 45, 298, HERO - 2), D2D1_ANTIALIAS_MODE_ALIASED);
        glow(x, floor_ - 110, 148, PURPLE, .22f + .25f * life + .12f * k);
        for (int i = -7; i <= 7; i++) {
            float u = std::fabs((float)i) / 7, n = .5f + .5f * sinf(i * 2.1f + (float)now * 2.6f) * cosf(i * .9f - (float)now * 1.9f);
            float v = .10f + life * (.25f * n + .65f * (u < .35f ? beat.pulse : u < .7f ? beat.e[1] : beat.e[2] * .7f) * (.5f + .5f * n));
            float ht = 190 * std::min(v, 1.f);
            sweep(box(x + i * 18 - 5, floor_ - 6 - ht, 10, ht), 5, PINK, PURPLE, .20f + .25f * life);
        }
        for (int i = -1; i <= 1; i += 2)
            beam(x + i * 105.f, 40, x - i * 26 + (motion ? 34 * sinf((float)beat.at * .7854f + i) : 0), floor_, i < 0 ? PINK : 0x7a5cff, life * (.30f + .22f * k));
        flat(x, floor_, 112, 20, 0x2a1548, 1);
        flat(x, floor_, 96 + 8 * k, 16, PURPLE, .25f + .35f * k);
        flat_ring(x, floor_, 112, 20, mix(PURPLE, 0xffffff, .5f * k), .55f + .45f * life, 1.5f + 1.5f * k);
        rt->PopAxisAlignedClip();
    }
    void beam(float x0, float y0, float x1, float y1, UINT c, float a) {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        ID2D1RadialGradientBrush *h = haze(c);
        if (!h || a <= .01f || FAILED(d2d->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return;
        s->BeginFigure({ x0 - 5, y0 }, D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine({ x0 + 5, y0 });
        s->AddLine({ x1 + 62, y1 });
        s->AddLine({ x1 - 62, y1 });
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        s->Close();
        h->SetCenter({ x0, y0 });
        h->SetRadiusX(y1 - y0 + 60);
        h->SetRadiusY(y1 - y0 + 60);
        h->SetOpacity(a);
        rt->FillGeometry(g.Get(), h);
    }
    void flat(float x, float y, float rx, float ry, UINT c, float a) { rt->FillEllipse(D2D1::Ellipse({ x, y }, rx, ry), col(c, a)); }
    void flat_ring(float x, float y, float rx, float ry, UINT c, float a, float w) { rt->DrawEllipse(D2D1::Ellipse({ x, y }, rx, ry), col(c, a), w); }

    // Hops and swells when anyone reacts.
    void dancer() {
        float x = PAD + 150, y = 44 + HERO - 22.f, t = (float)(now - burst.at), k = motion && t < 1.6f ? std::exp(-2.6f * t) : 0;
        float hop = k * 26 * std::fabs(sinf(t * 7.5f)), grow = 1 + .13f * k, squash = .05f * k * cosf(t * 15);
        turn(x, y, 0, grow * (1 + squash), grow * (1 - squash));
        dance(x, y - hop, 256, beat, .55f + .45f * life);
        unturn();
    }

    void hero() {
        R r = box(PAD, 44, W - 2 * PAD, HERO);
        fill(r, 20, 0x1a0f2c, .78f);
        edge(r, 20, mix(0x4a2f78, PURPLE, .5f * beat.pulse * life), .9f);
        stage();
        dancer();
        float x = PAD + 312.f, right = r.right - 24;
        // live / starting / offline
        const wchar_t *state = !started ? L"STARTING" : st.online ? L"LIVE" : L"OFFLINE";
        UINT sc = !started ? AMBER : st.online ? GREEN : RED;
        float sw = width(state, fmt(HEAD, 12, 600, LEFT)) + 38;
        fill(box(right - sw, 62, sw, 26), 13, sc, .16f);
        glow(right - sw + 16, 75, 12, sc, .5f + .5f * beat.pulse);
        disc(right - sw + 16, 75, 4, sc);
        text(state, fmt(HEAD, 12, 600, LEFT), box(right - sw + 27, 62, sw, 27), mix(sc, 0xffffff, .5f));

        std::wstring p = !started ? L"Starting FL Studio..." : st.project[0] ? st.project : L"Untitled project";
        text(p, fmt(HEAD, 30, 700, LEFT), box(x, 60, right - sw - 16 - x, 40), 0xffffff);
        const wchar_t *head = started && !st.online ? L"The connection is gone. You can keep working in FL." : v->head;
        text(head, fmt(BODY, 13, 400, LEFT, true), box(x, 104, right - x, 38), started && !st.online ? 0xffb3bd : DIM);

        // tempo
        wchar_t bpm[16] = L"--";
        if (started && st.bpm > 0) {
            swprintf_s(bpm, L"%.3f", st.bpm);
            for (wchar_t *e = bpm + wcslen(bpm) - 1; *e == L'0' || *e == L'.'; e--) { bool dot = *e == L'.'; *e = 0; if (dot) break; }
        }
        IDWriteTextFormat *f = fmt(HEAD, wcslen(bpm) > 5 ? 44.f : 62.f, 700, LEFT);
        float bw = width(bpm, f);
        if (life > .05f) glow(x + bw / 2, 236, 100, PINK, .22f * beat.pulse * life);
        text(bpm, f, box(x, 200, bw + 6, 76), mix(TEXT, 0xffc4ec, beat.pulse * life), started ? 1.f : .25f);
        text(L"BPM", fmt(HEAD, 13, 600, LEFT), box(x + bw + 8, 244, 40, 20), FAINT);
        int now4 = (int)std::floor(beat.at) & 3;
        for (int i = 0; i < 4; i++) {
            bool on = now4 == i && life > .5f;
            disc(x + bw + 13 + i * 13, 234, on ? 4 + 1.5f * beat.pulse : 3.5f, on ? (i ? LILAC : PINK) : 0x4a3670);
        }

        // step sequencer, right-aligned
        static const UINT rowc[Beat::ROWS] = { 0xb04dff, 0xff4fb8, 0x4fd8ff, 0xffa640 };
        float gx = 4, ch = 22, cw = std::min(20.f, std::floor((right - x - bw - 90 - 18) / 16 - gx)), x0 = right - 16 * (cw + gx) - 3 * 6 + gx;
        int step = beat.step();
        for (int s = 0; s < 16 && cw >= 8; s++)
            for (int row = 0; row < Beat::ROWS; row++) {
                float cx = x0 + s * (cw + gx) + s / 4 * 6, cy = 176 + row * (ch + 5.f);
                bool on = Beat::hit(row, s), cur = s == step && life > .3f;
                int ago = (step - s + 16) & 15;
                float lit = on && life > .3f ? (cur ? 1 : std::max(0.f, .55f - ago * .16f)) * life : 0;
                R c = box(cx, cy, cw, ch);
                if (lit > .2f) glow(cx + cw / 2, cy + ch / 2, 22, rowc[row], .55f * lit);
                fill(c, 4, on ? mix(mix(0x2d1d4b, rowc[row], .45f + .2f * life), 0xffffff, lit * .6f) : (s / 4) & 1 ? 0x33244f : 0x291b42, on ? 1 : .9f);
                if (cur) edge(c, 4, 0xffffff, .55f);
            }
        if (!started && motion) {           // waiting for FL: a light runs along the bottom
            float s = (float)std::fmod(now * .6, 1), w = r.right - r.left - 60;
            fill(box(r.left + 30, r.bottom - 8, w, 3), 1.5f, 0xffffff, .08f);
            float a = clamp01(s * 1.4f - .4f), z = clamp01(s * 1.4f);
            sweep(box(r.left + 30 + w * a, r.bottom - 8, w * (z - a), 3), 1.5f, PURPLE, PINK);
        }
    }

    void crew(float dt) {
        float y0 = top() + 30, bottom = H - 172, x = PAD;
        int n = (int)cards.size(), top_count = 1, fits;
        for (auto &c : cards) top_count = std::max(top_count, person(c.name).count);
        text(L"IN THE SESSION", fmt(HEAD, 12, 600, LEFT), box(x + 2, top(), 200, 20), FAINT);
        text(L"CHANGES", fmt(HEAD, 12, 600, RIGHT), box(x + LEFTW - 102, top(), 100, 20), FAINT);
        bool ghost = n < 2 && (!started || st.online);
        float gap = 8, ht = std::min(64.f, (bottom - y0 + gap) / std::max(1, n) - gap);
        if (ht < 44) { ht = 44; gap = 6; }
        fits = std::max(1, (int)((bottom - y0 + gap) / (ht + gap)));
        if (n > fits) fits = std::max(1, (int)((bottom - 18 - y0 + gap) / (ht + gap)));      // room for "+2 more"
        int i = 0;
        for (auto &c : cards) {
            float ty = y0 + i * (ht + gap);
            if (++i > fits) break;
            c.y = c.y < 0 || !motion ? ty : c.y + (ty - c.y) * std::min(1.f, dt * 12);
            Who &w = person(c.name);
            float in = motion ? out_back((float)(now - c.in) / .5f) : 1, gone = c.out >= 0 ? clamp01((float)(now - c.out) / .35f) : 0;
            float fresh = clamp01(1 - (float)(now - c.in) / 1.6f), hot = clamp01(w.heat / 3);
            fade = clamp01((float)(now - c.in) / .25f) * (1 - gone);
            base = D2D1::Matrix3x2F::Translation((in - 1) * 120 - gone * 80, 0) * rest;
            unturn();
            R r = box(x, c.y, LEFTW, ht);
            if (fresh > 0 && motion) glow(x + LEFTW / 2.f, c.y + ht / 2, 210, w.color, .4f * fresh);
            fill(r, 14, mix(0x1c1230, w.color, .05f + .10f * hot + .15f * fresh), .94f);
            edge(r, 14, mix(0x47326a, w.color, .15f + .85f * std::max(hot, fresh)), .95f);
            float ar = ht > 56 ? 20.f : 15.f, ax = x + 14 + ar, ay = c.y + ht / 2;
            if (hot > .05f) ring(ax, ay, ar + 3 + 2 * beat.pulse, w.color, .7f * hot, 2);
            sweep(box(ax - ar, ay - ar, ar * 2, ar * 2), ar, mix(w.color, 0xffffff, .2f), mix(w.color, 0, .35f));
            UINT32 one = c.name.size() > 1 && IS_HIGH_SURROGATE(c.name[0]) ? 2 : 1;
            text(c.name.substr(0, one), fmt(HEAD, ar * .95f, 700, CENTER), box(ax - ar, ay - ar, ar * 2, ar * 2), 0x140a22);
            float tx = ax + ar + 12, count = 62, tr = x + LEFTW - count - 8;
            float nw = std::min(width(c.name, fmt(BODY, 14, 700, LEFT)), tr - tx - (c.me ? 34 : 0));
            text(c.name, fmt(BODY, 14, 700, LEFT), box(tx, ay - 19, nw + 2, 20), 0xffffff);
            if (c.me) {
                fill(box(tx + nw + 7, ay - 16, 28, 15), 7, w.color, .25f);
                text(L"you", fmt(BODY, 10, 600, CENTER), box(tx + nw + 7, ay - 17, 28, 15), 0xffffff);
            }
            std::wstring d = !c.doing.empty() ? c.doing : !w.last.empty() && (c.me || hot > .05f) ? w.last : c.me ? L"Making moves" : L"In the project";
            text(d, fmt(BODY, 12, 400, LEFT), box(tx, ay, tr - tx, 18), DIM);
            // heat
            float kick = motion ? std::exp(-5 * (float)(now - w.bump)) : 0, cx = x + LEFTW - 14;
            std::wstring num = std::to_wstring(std::min(w.count, 99999));
            IDWriteTextFormat *nf = fmt(HEAD, 18, 700, RIGHT);
            float w1 = width(num, nf);
            text(num, nf, box(cx - count, ay - 13, count, 26), w.count ? mix(TEXT, w.color, kick) : FAINT);
            if (w.count) emoji(E_FIRE, cx - w1 - 13, ay - 1, 15 + 5 * hot + 7 * kick, motion && hot > .05f ? 5 * sinf((float)now * 9) : 0, .55f + .45f * hot);
            if (w.count) {
                float bw = (LEFTW - 28.f) * w.count / top_count;
                sweep(box(x + 14, c.y + ht - 4, std::max(bw, 4.f), 2), 1, w.color, mix(w.color, PINK, .7f), .45f + .5f * hot);
            }
            base = rest;
            unturn();
            fade = 1;
        }
        if (n > fits) text(L"+" + std::to_wstring(n - fits) + L" more", fmt(BODY, 12, 600, LEFT), box(x + 4, bottom - 14, 200, 18), DIM);
        if (ghost) {
            R r = box(x, y0 + n * (ht + gap), LEFTW, 64);
            edge(r, 14, 0x6a4c9c, .5f + .3f * beat.pulse);
            text(started ? L"Waiting for your friends" : L"Getting the studio ready", fmt(BODY, 13, 600, CENTER), box(x, r.top + 12, LEFTW, 20), DIM);
            text(v->invite && started ? L"Send them the invite link" : L"Everyone shows up here", fmt(BODY, 12, 400, CENTER), box(x, r.top + 32, LEFTW, 18), FAINT);
        }
        for (auto &w : who) w.heat *= std::exp(-dt / 5);
        if (v->invite) {
            bool c = now - copiedAt < 2;
            small_button(B_COPY, c && copyOk ? 0xE73E : 0xE8C8, !c ? L"Copy invite link" : copyOk ? L"Copied" : L"Try again", copyOk ? GREEN : RED, c ? 1.f : 0.f);
        }
        small_button(B_FOLDER, 0xE8B7, L"Open bimba folder", PURPLE, 0);
        text(L"Closing this only minimizes it. It ends with FL.", fmt(BODY, 11.5f, 400, LEFT), box(x + 2, H - 119, LEFTW + 10, 18), FAINT);
    }

    void activity(float dt) {
        R f = feedBox();
        float w = f.right - f.left, inner = w - 24 - 46;
        text(L"ACTIVITY", fmt(HEAD, 12, 600, LEFT), box(f.left + 2, top(), 200, 20), FAINT);
        fill(f, 16, 0x150b25, .72f);
        edge(f, 16, 0x3b2760, .9f);
        if (feed.empty()) {
            icon(0xEC4F, (f.left + f.right) / 2, (f.top + f.bottom) / 2 - 22, 26, PURPLE, .5f + .5f * beat.pulse);
            text(L"What everyone changes shows up here", fmt(BODY, 13, 400, CENTER), box(f.left, (f.top + f.bottom) / 2 + 6, w, 22), DIM);
            return;
        }
        if (feedW != inner) { feedW = inner; device_lost(); }
        feedH = 20;
        for (auto &r : feed) {
            if (!r.t) {
                std::wstring s = r.who + L"  " + r.what;
                DWRITE_TEXT_METRICS m = {};
                DWRITE_TEXT_RANGE name = { 0, (UINT32)r.who.size() };
                ComPtr<ID2D1SolidColorBrush> c;
                if (FAILED(dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt(BODY, 13, 400, LEFT, true), inner, 60, &r.t))) continue;
                rt->CreateSolidColorBrush(rgb(mix(r.color, 0xffffff, .25f)), &c);
                r.t->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, name);
                r.t->SetDrawingEffect(c.Get(), name);
                r.t->GetMetrics(&m);
                r.h = std::min(m.height, 60.f) + 11;
            }
            feedH += r.h * (motion ? out_cubic((float)(now - r.in) / .3f) : 1);
        }
        float most = std::max(0.f, feedH - (f.bottom - f.top));
        want = std::min(std::max(want, 0.f), most);
        scroll = motion ? scroll + (want - scroll) * std::min(1.f, dt * 14) : want;
        rt->PushAxisAlignedClip(inset(f, 1), D2D1_ANTIALIAS_MODE_ALIASED);
        float y = f.top + 10 - scroll;
        for (auto &r : feed) {
            float in = motion ? out_cubic((float)(now - r.in) / .3f) : 1, fresh = clamp01(1 - (float)(now - r.in) / 2.5f), top = y;
            y += r.h * in;
            if (!r.t || y < f.top || top > f.bottom) continue;
            float x = f.left + 12 + (1 - in) * 40;
            if (in < 1) rt->PushAxisAlignedClip(D2D1::RectF(f.left, top, f.right, y), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);     // it opens up
            if (fresh > 0) fill(D2D1::RectF(f.left + 6, top, f.right - 6, top + r.h - 2), 9, r.color, .20f * fresh);
            fill(box(x, top + 5, 3, r.h - 13), 1.5f, r.color, .55f + .45f * fresh);
            rt->DrawTextLayout({ x + 12, top + 4 }, r.t.Get(), col(0xddd0ef), options(r.who + r.what));
            text(r.l.time, fmt(BODY, 11.5f, 400, RIGHT), box(f.right - 60, top + 3, 46, 18), FAINT);
            if (in < 1) rt->PopAxisAlignedClip();
        }
        rt->PopAxisAlignedClip();
        if (most > 0) {
            float view = f.bottom - f.top - 20, bar = std::max(24.f, view * view / feedH);
            fill(box(f.right - 7, f.top + 10 + (view - bar) * scroll / most, 3, bar), 1.5f, LILAC, .4f);
        }
    }

    void bottom_bar() {
        for (int i = 0; i < 4; i++) {
            Btn &x = b(B_REACT + i);
            UINT c = REACT_COLOR[i];
            float cy = (x.r.top + x.r.bottom) / 2, a = x.on ? 1.f : .4f, hop = x.hov * (motion ? std::fabs(sinf((float)now * 7)) : 0) * 4;
            float w = width(REACT[i], fmt(BODY, 13, 700, LEFT)), x0 = (x.r.left + x.r.right - w - 40) / 2;
            if (x.hov > .02f) glow((x.r.left + x.r.right) / 2, x.r.bottom, 90, c, .4f * x.hov);
            fill(inset(x.r, x.press * 2), 15, mix(0x231640, c, .08f + .20f * x.hov), .95f * a);
            edge(inset(x.r, x.press * 2), 15, mix(0x4d3676, c, .2f + .8f * x.hov), a);
            emoji(i, x0 + 15, cy - hop, 25 + 6 * x.hov - 4 * x.press, motion ? 9 * x.hov * sinf((float)now * 8) : 0, a);
            text(REACT[i], fmt(BODY, 13, 700, LEFT), box(x0 + 38, cy - 12, w + 4, 24), TEXT, a);
            text(std::to_wstring(i + 1), fmt(HEAD, 10, 600, RIGHT), box(x.r.right - 26, x.r.top + 5, 16, 14), DIM, a * .9f);
            focus_ring(x, 15);
        }
        Btn &x = b(B_MOMENT);
        float since = (float)(now - momentAt), cx = (x.r.left + x.r.right) / 2, cy = (x.r.top + x.r.bottom) / 2;
        if ((moment == SAVED && since > 2.6f) || (moment == LATE && since > 4)) moment = IDLE;
        float a = started ? 1.f : .4f, done_ = moment == SAVED ? out_cubic(since / .45f) * (1 - clamp01((since - 2.3f) / .3f)) : 0;
        float pop = moment == SAVED && motion ? 1 + .09f * std::exp(-5 * since) * cosf(since * 16) : 1 - .02f * x.press + .012f * x.hov;
        base = D2D1::Matrix3x2F::Scale(pop, pop, { cx, cy }) * rest;
        unturn();
        glow(cx, cy + 12, 170, done_ > .5f ? GREEN : PINK, a * (.12f + .20f * x.hov + .35f * done_));
        sweep(x.r, 15, mix(0x7a22e6, PURPLE, x.hov * .6f), mix(0xc0369f, 0xe8459f, x.hov * .6f), a);
        if (done_ > 0) {                    // green spreads from the middle
            rt->PushAxisAlignedClip(D2D1::RectF(lerp(cx, x.r.left, done_), x.r.top, lerp(cx, x.r.right, done_), x.r.bottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            sweep(x.r, 15, 0x0f8f63, 0x1fb583);
            rt->PopAxisAlignedClip();
        }
        if (moment == SENDING) {
            float s = (float)std::fmod(since * 1.2f, 1.f);
            rt->PushAxisAlignedClip(inset(x.r, 1), D2D1_ANTIALIAS_MODE_ALIASED);
            line(lerp(x.r.left - 40, x.r.right + 40, s) + 20, x.r.top - 8, lerp(x.r.left - 40, x.r.right + 40, s) - 20, x.r.bottom + 8, 0xffffff, .22f, 26);
            rt->PopAxisAlignedClip();
        }
        edge(x.r, 15, 0xffffff, a * (.22f + .3f * x.hov));
        const wchar_t *label = moment == SAVED ? L"Moment saved" : moment == SENDING ? L"Saving..." : moment == LATE ? L"FL is busy, still trying" : L"Save this moment";
        float w = width(label, fmt(HEAD, 17, 600, LEFT)), ix = cx - w / 2 - 4;
        if (moment == SAVED) {              // the tick draws itself
            float t = motion ? clamp01((since - .1f) / .3f) : 1, t1 = clamp01(t * 2.6f), t2 = clamp01((t - .385f) / .615f);
            P p0 = { ix - 10, cy + 1 }, p1 = { ix - 3, cy + 8 }, p2 = { ix + 10, cy - 8 };
            line(p0.x, p0.y, lerp(p0.x, p1.x, t1), lerp(p0.y, p1.y, t1), 0xffffff, 1, 3.5f);
            if (t2 > 0) line(p1.x, p1.y, lerp(p1.x, p2.x, t2), lerp(p1.y, p2.y, t2), 0xffffff, 1, 3.5f);
        } else icon(0xE722, ix, cy, 19, 0xffffff, a);
        text(label, fmt(HEAD, 17, 600, LEFT), box(cx - w / 2 + 18, cy - 14, w + 4, 28), 0xffffff, a);
        focus_ring(x, 15);
        base = rest;
        unturn();
        if (moment == SAVED && motion && since < .7f)
            for (int i = 0; i < 2; i++) {
                float t = clamp01(since / .7f - i * .15f), g = out_cubic(t) * 46;
                R r = D2D1::RectF(x.r.left - g, x.r.top - g, x.r.right + g, x.r.bottom + g);
                edge(r, 15 + g, GREEN, .7f * (1 - t), 3 * (1 - t) + .5f);
            }
    }

    // Somebody reacted: the emoji slams in with their name, then everything falls away.
    void reaction(float dt, float t, float len) {
        UINT c = REACT_COLOR[burst.kind];
        float cx = W / 2, cy = H * .40f, gone = clamp01((t - len + .35f) / .35f), in = motion ? out_back(t / .32f) : 1, a = 1 - gone;
        float full = burst.mine ? .55f : 1;
        rt->FillRectangle(box(0, 0, W, H), col(0x07030e, (burst.mine ? .45f : .74f) * clamp01(t / .12f) * a));
        glow(cx, cy, 430 * full, c, .65f * a);
        if (motion)
            rays(cx, cy, 760 * full * out_cubic(t / .5f), (burst.kind == E_BACK ? -70 : 26) * t, c, .5f * a);
        for (int i = 0; i < 3 && motion; i++) {
            float u = clamp01((t - i * .11f) / .8f);
            if (u > 0 && u < 1) ring(cx, cy, 60 + out_cubic(u) * 420 * full, mix(c, 0xffffff, .4f), .8f * (1 - u), 9 * (1 - u) + 1);
        }
        fade = a * clamp01(t / .15f);       // he stays in the light
        dancer();
        fade = 1;
        fly(dt);                            // behind the name, so it stays readable
        float wob = motion ? 12 * std::exp(-3 * t) * sinf(t * 22) : 0, bob = motion ? 6 * sinf(t * 5) : 0;
        emoji(burst.kind, cx, cy - 40 * full + bob - gone * 60, 210 * full * in * (1 + .06f * beat.pulse), wob - (burst.kind == E_BACK && motion ? 360 * (1 - out_cubic(t / .7f)) : 0), a);
        std::wstring name = burst.mine ? L"You" : burst.name;
        float size = 84 * full, w = width(name, fmt(HEAD, size, 700, CENTER));
        if (w > W - 120) { size = std::max(24.f, std::floor(size * (W - 120) / w)); }
        float slam = motion ? 1 + 1.6f * (1 - out_cubic((t - .08f) / .25f)) : 1, na = clamp01((t - .08f) / .12f) * a, ny = cy + 118 * full;
        fade = na;
        base = D2D1::Matrix3x2F::Scale(slam, slam, { cx, ny }) * D2D1::Matrix3x2F::Rotation(-4, { cx, ny });
        unturn();
        IDWriteTextFormat *f = fmt(HEAD, size, 700, CENTER);
        text(name, f, box(40 + 5 * full, ny - 60 + 6 * full, W - 80, 120), mix(c, 0, .45f));
        text(name, f, box(40, ny - 60, W - 80, 120), 0xffffff);
        std::wstring say = burst.kind == E_FIRE ? L"says it's fire" : burst.kind == E_100 ? L"keeps it 100" : burst.kind == E_BACK ? L"says run it back" : L"is dead";
        if (burst.mine) say = burst.kind == E_FIRE ? L"say it's fire" : burst.kind == E_100 ? L"keep it 100" : burst.kind == E_BACK ? L"say run it back" : L"are dead";
        float ps = std::max(15.f, 24 * full), pw = width(say, fmt(HEAD, ps, 600, CENTER)) + 40;
        R pill = box(cx - pw / 2, ny + 46 * full + (burst.mine ? 6 : 8), pw, ps * 1.8f);
        fill(pill, ps * .9f, c);
        text(say, fmt(HEAD, ps, 600, CENTER), pill, 0x14081f);
        base = rest;
        unturn();
        fade = 1;
    }

    void paint(float dt) {
        float t = (float)(now - burst.at), len = burst.mine ? 1.1f : 2.6f;
        life += ((live() ? 1.f : 0.f) - life) * (motion ? std::min(1.f, dt * 3) : 1);
        beat.tick(dt, !started ? 84 : st.online ? (st.bpm > 0 ? st.bpm : 120) : 0, motion);    // he warms up while FL starts
        backdrop(beat.pulse * life);
        if (motion && !burst.mine && t < .45f) {                            // the hit shakes the window's content
            float k = 11 * (1 - t / .45f);
            base = rest = D2D1::Matrix3x2F::Translation(k * sinf(t * 71), k * cosf(t * 59));
            unturn();
        }
        hero();
        crew(dt);
        activity(dt);
        bottom_bar();
        title_bar(L"BIMBA-MULTIPLAYER");
        if (t < len) reaction(dt, t, len);
        else fly(dt);
    }
};

// ---------------------------------------------------------------- after the session: "Session Wrapped"

class Recap : public Win {
public:
    enum { B_PICTURE = 1, B_DONE };
    SessionRecap r = {};
    std::wstring mine;                      // my name on the card
    Beat beat;
    double born = -1, copiedAt = -100;
    bool boomed = false, copyOk = false;

    float face_size() { return 120; }
    float dancer_size() { return 208; }
    int rows() { return r.host ? r.n : 1; }

    void layout() {
        float y = H - 72;
        place(B_PICTURE, box(28, y, W - 56 - 150, 48));
        place(B_DONE, box(W - 28 - 140, y, 140, 48));
    }
    void act(int id) {
        if (id == B_DONE) done = true;
        else { copyOk = copy_picture(); copiedAt = now; }
    }
    void close() { done = true; }

    // The card as a picture on the clipboard, ready to paste into a chat.
    bool copy_picture() {
        RECT rc;
        GetClientRect(h, &rc);
        HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        bool ok = PrintWindow(h, mem, 1 /* client */ | 2 /* full content */) != 0;
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(NULL, screen);
        if (ok && OpenClipboard(h)) {
            EmptyClipboard();
            ok = SetClipboardData(CF_BITMAP, bmp) != NULL;
            CloseClipboard();
            if (ok) return true;            // the clipboard owns it now
        }
        DeleteObject(bmp);
        return false;
    }

    void paint(float dt) {
        if (born < 0) born = now;
        float t = motion ? (float)(now - born) : 100;
        beat.tick(dt, 128, motion);
        backdrop(.35f + .65f * beat.pulse);
        glow(W - 110, 150, 150, PURPLE, .30f + .15f * beat.pulse);
        dance(W - 105, 238, 208, beat, 1);

        text(L"SESSION WRAPPED", fmt(HEAD, 15, 700, LEFT), box(30, 56, 300, 22), PINK, clamp01(t / .3f));
        int total = recap_total(&r);
        if (!r.host) total = r.n ? r.p[my_row()].count : 0;
        float count = out_cubic((t - .15f) / 1.3f), pop = motion && t > 1.45f ? 1 + .12f * std::exp(-6 * (t - 1.45f)) * cosf((t - 1.45f) * 18) : 1;
        std::wstring big_ = std::to_wstring((int)(total * count + .5f));
        base = D2D1::Matrix3x2F::Scale(pop, pop, { 90, 130 }) * rest;
        unturn();
        glow(90, 130, 120, PINK, .25f * count);
        text(big_, fmt(HEAD, 92, 700, LEFT), box(28, 78, W - 240, 108), 0xffffff);
        base = rest;
        unturn();
        text(r.host ? L"changes cooked together" : L"changes you cooked", fmt(HEAD, 17, 600, LEFT), box(30, 184, 320, 24), LILAC, clamp01((t - .4f) / .4f));
        std::wstring sub = std::wstring(r.project) + L"  \x00B7  " + std::to_wstring(r.minutes) + L" min";
        if (r.reactions) sub += L"  \x00B7  " + std::to_wstring(r.reactions) + (r.reactions == 1 ? L" reaction" : L" reactions");
        text(sub, fmt(BODY, 13, 400, LEFT), box(30, 212, W - 60, 20), DIM, clamp01((t - .6f) / .4f));
        if (!r.host) {                      // who it was with
            std::wstring with;
            for (int i = 0; i < r.n; i++) if (r.p[i].name != mine) with += (with.empty() ? L"with " : L", ") + std::wstring(r.p[i].name);
            text(with, fmt(BODY, 14, 600, LEFT), box(30, 326, W - 60, 22), TEXT, clamp01((t - .9f) / .4f));
        }

        int best = 1;
        for (int i = 0; i < r.n; i++) best = std::max(best, r.p[i].count);
        float y = 248;
        for (int k = 0; k < rows(); k++, y += 62) {
            int i = r.host ? k : my_row();
            float in = out_back((t - .5f - k * .14f) / .5f), grow = out_cubic((t - .7f - k * .14f) / .9f), a = clamp01((t - .5f - k * .14f) / .25f);
            if (a <= 0) continue;
            UINT c = r.p[i].color;
            bool top_ = r.host && k == 0 && r.p[i].count > 0;
            R row = box(28 - (1 - in) * 90, y, W - 56, 54);
            fade = a;
            fill(row, 15, mix(0x1c1230, c, top_ ? .18f : .07f), .94f);
            edge(row, 15, mix(0x47326a, c, top_ ? .85f : .25f), 1);
            float ax = row.left + 30, ay = y + 27;
            if (top_) ring(ax, ay, 22 + 2 * beat.pulse, c, .8f, 2);
            sweep(box(ax - 18, ay - 18, 36, 36), 18, mix(c, 0xffffff, .2f), mix(c, 0, .35f));
            std::wstring name = r.p[i].name;
            text(name.substr(0, name.size() > 1 && IS_HIGH_SURROGATE(name[0]) ? 2 : 1), fmt(HEAD, 17, 700, CENTER), box(ax - 18, ay - 18, 36, 36), 0x140a22);
            float tx = ax + 32, tr = row.right - 74;
            text(name, fmt(BODY, 14, 700, LEFT), box(tx, y + 8, tr - tx - 50, 20), 0xffffff);
            if (top_) {
                float nw = std::min(width(name, fmt(BODY, 14, 700, LEFT)), tr - tx - 50);
                fill(box(tx + nw + 8, y + 11, 36, 16), 8, c, .9f * clamp01((t - 1.6f) / .2f));
                text(L"MVP", fmt(HEAD, 10, 700, CENTER), box(tx + nw + 8, y + 10, 36, 16), 0x14081f, clamp01((t - 1.6f) / .2f));
            }
            fill(box(tx, y + 35, tr - tx, 7), 3.5f, 0xffffff, .08f);
            float bw = (tr - tx) * r.p[i].count / best * grow;
            if (bw > 1) sweep(box(tx, y + 35, bw, 7), 3.5f, c, mix(c, PINK, .7f));
            text(std::to_wstring((int)(r.p[i].count * grow + .5f)), fmt(HEAD, 22, 700, RIGHT), box(row.right - 70, y + 13, 56, 30), top_ ? 0xffffff : TEXT);
            if (top_) emoji(E_FIRE, row.right - 16, y + 6, 24 + 3 * beat.pulse, motion ? 8 * sinf((float)now * 7) : 0, clamp01((t - 1.6f) / .2f));
            fade = 1;
        }

        for (int id : { (int)B_PICTURE, (int)B_DONE }) {
            Btn &x = b(id);
            float cx = (x.r.left + x.r.right) / 2, cy = (x.r.top + x.r.bottom) / 2 + x.press;
            if (id == B_PICTURE) {
                glow(cx, cy + 10, 130, PINK, .15f + .25f * x.hov);
                sweep(x.r, 14, mix(0x7a22e6, PURPLE, x.hov * .6f), mix(0xc0369f, 0xe8459f, x.hov * .6f));
                bool just = now - copiedAt < 2.5;
                text(!just ? L"Copy picture" : copyOk ? L"Copied, paste it in the chat" : L"Couldn't copy, try again", fmt(HEAD, 16, 600, CENTER), box(x.r.left, cy - 13, x.r.right - x.r.left, 26), 0xffffff);
            } else {
                fill(x.r, 14, mix(0x251741, PURPLE, .2f * x.hov), .95f);
                edge(x.r, 14, mix(0x553c80, PURPLE, x.hov), .95f);
                text(L"Done", fmt(HEAD, 16, 600, CENTER), box(x.r.left, cy - 13, x.r.right - x.r.left, 26), TEXT);
            }
            focus_ring(x, 14);
        }
        if (!boomed && motion && t > 1.45f) {
            boomed = true;
            for (float x : { W * .15f, W * .5f, W * .85f }) spray(E_SPARK, x, 130, 22, 620, 3.1f);
            spray(E_FIRE, W * .5f, H + 20, 14, 1050, .5f);
        }
        title_bar(L"BIMBA-MULTIPLAYER");
        fly(dt);
    }
    int my_row() {
        for (int i = 0; i < r.n; i++) if (r.p[i].name == mine) return i;
        return 0;
    }
};

// Shows the card written to `path` until it is closed (or `until`, which may be NULL, is signalled).
extern "C" void ui_recap(HINSTANCE inst, const wchar_t *path, HANDLE until) {
    static wchar_t text_[SESSION_TAIL + 1];
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    {
        Recap c;
        session_read(path, text_, SESSION_TAIL + 1);
        if (recap_parse(text_, &c.r)) {
            c.mine = c.r.me;
            c.focus = Recap::B_PICTURE;
            float ht = 248 + 62.f * (c.r.host ? c.r.n : 2) + 90;
            if (c.open(inst, L"Bimba-Multiplayer: session wrapped", 520, std::max(ht, 440.f), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, true))
                c.run(until);
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The card runs as its own process: this one (with the server) ends as usual.
static void recap_start(const wchar_t *path) {
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    wchar_t self[MAX_PATH], cmd[MAX_PATH * 2 + 32];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf_s(cmd, L"\"%s\" --recap \"%s\"", self, path);
    if (CreateProcessW(self, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}

extern "C" void session_window(HINSTANCE inst, SessionView *v, HANDLE until) {
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    {
        Session s;
        s.v = v;
        s.minW = 900; s.minH = 690;
        s.focus = Session::B_FOLDER;
        if (s.open(inst, L"Bimba-Multiplayer", 980, 776, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME, false)) {
            s.run(until);
            wchar_t tmp[MAX_PATH], path[MAX_PATH * 2];
            DWORD code = 0, k = GetTempPathW(MAX_PATH, tmp);
            bool crashed = GetProcessId(until) && GetExitCodeProcess(until, &code) && code >= 0x80000000u && code != STILL_ACTIVE;   // as report.h
            if (k && k < MAX_PATH && !crashed) {
                swprintf_s(path, MAX_PATH * 2, L"%sbimba_recap_%lu.txt", tmp, v->pid);
                if (s.recap(path)) recap_start(path);
            }
        }
        else WaitForSingleObject(until, INFINITE);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}
