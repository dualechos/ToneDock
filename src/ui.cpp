// The glass panel. Drawn on the CPU into one bitmap (no GPU driver is loaded into the process),
// blurred glass behind it comes from Windows itself. Everything here is freed when the panel closes.
#include "app.h"
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>

namespace {
using namespace D2D1;
typedef D2D1_RECT_F R;

// ------------------------------------------------------------------ measurements, in 96-dpi units
constexpr float W = 424, PAD = 14, ROW = 46, GAP = 6, TOP = 56, EQH = 186, RAD = 11;
constexpr float SL0 = 222, SL1 = 330;                          // volume slider, left and right
constexpr float EX0 = PAD + 26, EX1 = W - PAD - 26;            // EQ graph, first and last point
constexpr float MENUROW = 28;

const wchar_t *G_VOL0 = L"", *G_VOL1 = L"", *G_VOL2 = L"", *G_VOL3 = L"", *G_MUTE = L"", *G_MIC = L"",
    *G_GEAR = L"", *G_STAR = L"", *G_STARF = L"", *G_HEAD = L"", *G_SPK = L"", *G_TV = L"",
    *G_DOWN = L"", *G_EQ = L"", *G_CHECK = L"", *G_APP = L"", *G_X = L"", *G_BELL = L"", *G_UNDO = L"";

enum Kind { K_NONE, K_OUT, K_IN, K_GEAR, K_DEV, K_DEVMUTE, K_DEVVOL, K_APP, K_STAR, K_APPMUTE, K_APPVOL, K_ROUTE, K_EQOPEN, K_EQON, K_PRESET, K_EQFLAT, K_BAND, K_MENUITEM, K_MENUDEL, K_MENU, K_SET, K_BACK };
struct Hit { R r; Kind k = K_NONE; int i = -1; int b = 0; float mid = 0, half = 0; /* EQ graph, unclipped */ bool same(const Hit& o) const { return k == o.k && i == o.i && b == o.b; } };
struct Item { wstring text; const wchar_t* glyph = nullptr; bool check = false; std::function<void()> fn, del; };
struct Menu { bool open = false; float x = 0, y = 0, w = 0, h = 0, scroll = 0; std::vector<Item> items; };
enum { EDIT_NONE, EDIT_DEV, EDIT_PRESET };

HWND g_w; HINSTANCE g_hi; float g_s = 1; RECT g_anchor{};
ComPtr<ID2D1Factory> g_d2; ComPtr<IDWriteFactory> g_dw; ComPtr<ID2D1DCRenderTarget> g_rt; ComPtr<ID2D1SolidColorBrush> g_br;
std::map<int, ComPtr<IDWriteTextFormat>> g_fmt;
std::map<wstring, ComPtr<ID2D1Bitmap>> g_icons;
HDC g_dc; HBITMAP g_bmp; int g_bw, g_bh;
std::vector<Hit> g_hits; Hit g_hover, g_drag; wstring g_dragId;   // the app or device being dragged, by name: the list can change meanwhile
 Menu g_menu;
bool g_input = false; wstring g_expanded; float g_scroll = 0, g_content = 0, g_viewTop = 0, g_viewH = 0, g_H = 300;
int g_edit = EDIT_NONE; wstring g_editId, g_editText;
bool g_vis = false, g_tracking = false, g_settings = false; ULONGLONG g_hidAt = 0; size_t g_sig = 0;
R g_dirty{};                                                    // part being repainted
struct Row { float y; int level; }; std::vector<Row> g_rows;   // per app: where its row is, meter level last drawn
std::vector<int> g_devRows;                                    // rows on screen -> index in the device list

std::vector<Device>& devs() { return g_input ? audio::ins : audio::outs; }
D2D1_COLOR_F rgb(unsigned c, float a = 1) { return ColorF(c, a); }
D2D1_COLOR_F white(float a) { return ColorF(1, 1, 1, a); }
R rc(float l, float t, float r, float b) { return RectF(l, t, r, b); }
bool in(const R& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
bool hov(Kind k, int i, int b = 0) { return g_hover.k == k && g_hover.i == i && g_hover.b == b; }
struct Accent { const wchar_t* name; unsigned a, b; };
const Accent kAccents[] = { { L"Blue", 0x46C8F5, 0x4F7DFF }, { L"Teal", 0x5CF0C8, 0x1FA8B8 }, { L"Purple", 0xC79BFF, 0x7A5CFF }, { L"Pink", 0xFF9CCB, 0xF0508E }, { L"Orange", 0xFFC46B, 0xF5793A }, { L"Green", 0xA6EE7C, 0x3DB36B } };
unsigned mix(unsigned c, float w) { unsigned r = 0; for (int k = 0; k < 24; k += 8) r |= (unsigned)((c >> k & 255) * (1 - w) + 255 * w) << k; return r; }
#define ACC1 (kAccents[g_cfg.set.color].a)
#define ACC2 (kAccents[g_cfg.set.color].b)
#define ACCL (mix(ACC1, .42f))                                 // light version, for text and ticks

// ------------------------------------------------------------------ drawing helpers
ID2D1SolidColorBrush* br(D2D1_COLOR_F c) { g_br->SetColor(c); return g_br.Get(); }
ComPtr<ID2D1LinearGradientBrush> grad(D2D1_COLOR_F a, D2D1_COLOR_F b, float x0, float y0, float x1, float y1) {
    D2D1_GRADIENT_STOP s[] = { { 0, a }, { 1, b } }; ComPtr<ID2D1GradientStopCollection> c; ComPtr<ID2D1LinearGradientBrush> g;
    g_rt->CreateGradientStopCollection(s, 2, &c); g_rt->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(x0, y0), Point2F(x1, y1)), c.Get(), &g); return g;
}
void fill(R r, float rad, D2D1_COLOR_F c) { g_rt->FillRoundedRectangle(RoundedRect(r, rad, rad), br(c)); }
void glass(R r, float rad, float body, float rim) {             // a pane: faint body, light catching the top edge
    g_rt->FillRoundedRectangle(RoundedRect(r, rad, rad), grad(white(body * 1.35f), white(body * 0.75f), r.left, r.top, r.left, r.bottom).Get());
    R e = rc(r.left + .5f, r.top + .5f, r.right - .5f, r.bottom - .5f);
    g_rt->DrawRoundedRectangle(RoundedRect(e, rad - .5f, rad - .5f), grad(white(rim), white(rim * 0.22f), r.left, r.top, r.left + (r.right - r.left) * .12f, r.bottom).Get(), 1);
}
enum { LEFT, CENTER, RIGHT };
void text(const wstring& s, R r, float size, D2D1_COLOR_F c, int al = LEFT, bool bold = false, bool icon = false) {
    int key = (int)(size * 10) * 100 + al * 10 + (bold ? 2 : 0) + (icon ? 1 : 0);
    auto& f = g_fmt[key];
    if (!f) {
        g_dw->CreateTextFormat(icon ? L"Segoe Fluent Icons" : L"Segoe UI Variable Text", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        if (!f) return;
        f->SetTextAlignment(al == LEFT ? DWRITE_TEXT_ALIGNMENT_LEADING : al == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!icon) { DWRITE_TRIMMING t{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 }; ComPtr<IDWriteInlineObject> e; g_dw->CreateEllipsisTrimmingSign(f.Get(), &e); f->SetTrimming(&t, e.Get()); }
    }
    g_rt->DrawText(s.c_str(), (UINT32)s.size(), f.Get(), r, br(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
void glyph(const wchar_t* g, R r, float size, D2D1_COLOR_F c) { text(g, r, size, c, CENTER, false, true); }
void hit(R r, Kind k, int i = 0, int b = 0) { Hit h; h.r = r; h.k = k; h.i = i; h.b = b; g_hits.push_back(h); }
float textW(const wstring& s, float size, bool bold) {
    ComPtr<IDWriteTextFormat> f; ComPtr<IDWriteTextLayout> l; DWRITE_TEXT_METRICS m{};
    g_dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
    if (f && SUCCEEDED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f.Get(), 2000, 100, &l))) l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}
const wchar_t* devGlyph(int icon) { return icon == ICON_HEADPHONES ? G_HEAD : icon == ICON_TV ? G_TV : icon == ICON_MIC ? G_MIC : G_SPK; }
const wchar_t* volGlyph(float v, bool m) { return m ? G_MUTE : v <= 0.001f ? G_VOL0 : v < .34f ? G_VOL1 : v < .67f ? G_VOL2 : G_VOL3; }

ID2D1Bitmap* appIcon(const wstring& path) {
    auto it = g_icons.find(path); if (it != g_icons.end()) return it->second.Get();
    auto& out = g_icons[path]; if (path.empty()) return nullptr;
    if (!audio::localFile(path)) return nullptr;
    const int px = (int)(28 * g_s + .5f); HICON ic = nullptr; UINT id;
    if (PrivateExtractIconsW(path.c_str(), 0, px, px, &ic, &id, 1, 0) != 1 || !ic) return nullptr;
    ICONINFO ii{}; GetIconInfo(ic, &ii); BITMAP bm{};
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof bm, &bm) && bm.bmWidth > 0 && bm.bmHeight > 0 && bm.bmWidth <= 1024 && bm.bmHeight <= 1024) {
        BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB };
        std::vector<DWORD> b((size_t)bm.bmWidth * bm.bmHeight), mk(b.size()); HDC dc = GetDC(nullptr);
        GetDIBits(dc, ii.hbmColor, 0, bm.bmHeight, b.data(), &bi, DIB_RGB_COLORS);
        bool alpha = std::any_of(b.begin(), b.end(), [](DWORD v) { return v >> 24; });
        if (!alpha) GetDIBits(dc, ii.hbmMask, 0, bm.bmHeight, mk.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        for (size_t i = 0; i < b.size(); i++) {
            DWORD v = b[i], a = alpha ? v >> 24 : (mk[i] & 0xFFFFFF) ? 0 : 255;
            b[i] = a << 24 | ((v >> 16 & 255) * a / 255) << 16 | ((v >> 8 & 255) * a / 255) << 8 | ((v & 255) * a / 255);
        }
        g_rt->CreateBitmap(SizeU(bm.bmWidth, bm.bmHeight), b.data(), bm.bmWidth * 4, BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &out);
    }
    DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask); DestroyIcon(ic);
    return out.Get();
}

wstring pct(float v) { return std::to_wstring((int)(v * 100 + .5f)) + L"%"; }

void slider(float y, float v, float maxv, float peak, bool mute, bool hot, bool live = true) {
    const float h = hot ? 6.f : 5.f, w = SL1 - SL0, x = SL0 + w * std::clamp(v / maxv, 0.f, 1.f); R tr = rc(SL0, y - h / 2, SL1, y + h / 2);
    fill(tr, h / 2, white(.13f));
    if (x > SL0 + 1) {
        const float al = mute || !live ? .28f : 1.f; R f = rc(SL0, tr.top, std::max(x, SL0 + h), tr.bottom);
        auto g = grad(rgb(ACC1, al * (peak >= 0 ? .55f : .95f)), rgb(ACC2, al * (peak >= 0 ? .55f : .95f)), SL0, 0, SL1, 0);
        g_rt->FillRoundedRectangle(RoundedRect(f, h / 2, h / 2), g.Get());
        if (peak > .001f && !mute) {                             // how loud it is right now, inside the bar
            float lv = std::clamp(1 + log10f(peak) / 2.4f, 0.f, 1.f), xe = SL0 + (x - SL0) * lv;
            if (xe > SL0 + h) g_rt->FillRoundedRectangle(RoundedRect(rc(SL0, tr.top, xe, tr.bottom), h / 2, h / 2), grad(rgb(ACCL), rgb(mix(ACC2, .28f)), SL0, 0, SL1, 0).Get());
        }
    }
    if (maxv > 1) fill(rc((SL0 + SL1) / 2 - .5f, y - 6, (SL0 + SL1) / 2 + .5f, y - 4), .5f, white(.4f));   // 100 % mark
    float k = hot ? 6.5f : 5.f;
    g_rt->FillEllipse(Ellipse(Point2F(x, y + .7f), k + .8f, k + .8f), br(rgb(0, .25f)));
    g_rt->FillEllipse(Ellipse(Point2F(x, y), k, k), br(rgb(mute || !live ? 0xA9AEB6 : 0xFFFFFF)));
}
void toggleSw(R r, bool on, bool hot) {
    float h = r.bottom - r.top;
    if (on) g_rt->FillRoundedRectangle(RoundedRect(r, h / 2, h / 2), grad(rgb(ACC1), rgb(ACC2), r.left, 0, r.right, 0).Get()); else fill(r, h / 2, white(hot ? .24f : .17f));
    float cx = on ? r.right - h / 2 : r.left + h / 2; g_rt->FillEllipse(Ellipse(Point2F(cx, (r.top + r.bottom) / 2), h / 2 - 2.5f, h / 2 - 2.5f), br(white(.98f)));
}

// The curve shown is the real response of the filters the engine runs, not a drawing through the dots.
float response(const float* db, double f) {
    double sum = 0;
    for (int i = 0; i < BANDS; i++) {
        if (db[i] == 0) continue;
        double A = pow(10.0, db[i] / 40), w0 = 6.283185307179586 * kFreq[i] / 48000, al = sin(w0) / 2.82, c0 = cos(w0), w = 6.283185307179586 * f / 48000;
        double b0 = 1 + al * A, b1 = -2 * c0, b2 = 1 - al * A, a0 = 1 + al / A, a2 = 1 - al / A, c = cos(w), c2 = cos(2 * w), s = sin(w), s2 = sin(2 * w);
        double nr = b0 + b1 * c + b2 * c2, ni = b1 * s + b2 * s2, dr = a0 + b1 * c + a2 * c2, di = b1 * s + a2 * s2;
        sum += 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    return (float)sum;
}
float bandX(int b) { return EX0 + (EX1 - EX0) * b / (BANDS - 1); }

void drawEq(App& a, int i, float y) {
    AppCfg none; auto it = g_cfg.apps.find(a.key); const AppCfg& c = it == g_cfg.apps.end() ? none : it->second;
    const float al = c.eq ? 1.f : .38f;
    g_rt->DrawLine(Point2F(PAD + 12, y), Point2F(W - PAD - 12, y), br(white(.08f)), 1);
    R sw = rc(PAD + 12, y + 12, PAD + 46, y + 31); toggleSw(sw, c.eq, hov(K_EQON, i)); hit(sw, K_EQON, i);
    text(L"Equalizer", rc(PAD + 55, y + 11, PAD + 150, y + 32), 12.5f, white(.9f), LEFT, true);
    if (!a.note.empty()) text(a.note, rc(PAD + 12, y + 47, W - PAD - 12, y + 65), 11, rgb(0xFFC46B), CENTER);
    R fl = rc(W - PAD - 38, y + 9, W - PAD - 12, y + 34); if (hov(K_EQFLAT, i)) fill(fl, 8, white(.12f)); glyph(G_UNDO, fl, 12, white(.7f)); hit(fl, K_EQFLAT, i);
    R pr = rc(W - PAD - 172, y + 9, W - PAD - 44, y + 34); glass(pr, 8, hov(K_PRESET, i) ? .15f : .09f, .2f); hit(pr, K_PRESET, i);
    if (g_edit == EDIT_PRESET && g_editId == a.key) text(g_editText + L"|", rc(pr.left + 10, pr.top, pr.right - 6, pr.bottom), 12, white(1));
    else { text(c.preset, rc(pr.left + 10, pr.top, pr.right - 24, pr.bottom), 12, white(.92f)); glyph(G_DOWN, rc(pr.right - 24, pr.top, pr.right - 4, pr.bottom), 8, white(.6f)); }

    const float gt = y + 46, gb = y + 150, mid = (gt + gb) / 2, half = (gb - gt) / 2 - 7;
    R box = rc(PAD + 10, gt, W - PAD - 10, gb); fill(box, 9, rgb(0, .22f));
    for (int k = -1; k <= 1; k++) g_rt->DrawLine(Point2F(box.left + 8, mid + k * half * .5f), Point2F(box.right - 8, mid + k * half * .5f), br(white(k ? .05f : .13f)), 1);
    ComPtr<ID2D1PathGeometry> line, area; ComPtr<ID2D1GeometrySink> s1, s2;
    if (FAILED(g_d2->CreatePathGeometry(&line)) || FAILED(g_d2->CreatePathGeometry(&area)) || FAILED(line->Open(&s1)) || FAILED(area->Open(&s2))) return;
    const int N = 96; float x0 = EX0 - 14, x1 = EX1 + 14;
    for (int k = 0; k <= N; k++) {
        float x = x0 + (x1 - x0) * k / N; double f = 32 * pow(2.0, (double)(x - EX0) / (EX1 - EX0) * 9);
        float yy = mid - std::clamp(response(c.db, std::min(f, 23000.0)) / (MAX_DB * 1.25f), -1.f, 1.f) * (half + 5); D2D1_POINT_2F p = Point2F(x, yy);
        if (!k) { s1->BeginFigure(p, D2D1_FIGURE_BEGIN_HOLLOW); s2->BeginFigure(Point2F(x, mid), D2D1_FIGURE_BEGIN_FILLED); }
        else s1->AddLine(p);
        s2->AddLine(p);
    }
    s2->AddLine(Point2F(x1, mid)); s1->EndFigure(D2D1_FIGURE_END_OPEN); s2->EndFigure(D2D1_FIGURE_END_CLOSED); s1->Close(); s2->Close();
    g_rt->FillGeometry(area.Get(), grad(rgb(ACC1, .34f * al), rgb(ACC2, .34f * al), x0, 0, x1, 0).Get());
    g_rt->DrawGeometry(line.Get(), grad(rgb(ACC1, al), rgb(ACC2, al), x0, 0, x1, 0).Get(), 2);
    static const wchar_t* lab[] = { L"32", L"64", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k" };
    for (int b = 0; b < BANDS; b++) {
        float x = bandX(b), yy = mid - c.db[b] / (MAX_DB * 1.25f) * (half + 5); bool h = hov(K_BAND, i, b) || (g_drag.k == K_BAND && g_drag.b == b);
        if (h) g_rt->DrawLine(Point2F(x, gt + 6), Point2F(x, gb - 6), br(white(.14f)), 1);
        g_rt->FillEllipse(Ellipse(Point2F(x, yy), h ? 6.5f : 4.5f, h ? 6.5f : 4.5f), br(rgb(c.eq ? 0xFFFFFF : 0x9AA0A8)));
        if (h) { wchar_t t[16]; swprintf(t, 16, L"%+.1f", c.db[b]); text(t, rc(x - 25, gb + 5, x + 25, gb + 23), 11, white(1), CENTER, true); }
        else text(lab[b], rc(x - 20, gb + 5, x + 20, gb + 23), 10.5f, white(.5f), CENTER);
        float hw = (EX1 - EX0) / (BANDS - 1) / 2; hit(rc(x - hw, gt, x + hw, gb + 22), K_BAND, i, b); g_hits.back().mid = mid; g_hits.back().half = half + 5;
    }
}

void drawDevice(Device& d, int i, float y) {
    R r = rc(PAD, y, W - PAD, y + ROW); const float cy = y + ROW / 2; bool h = g_hover.i == i && (g_hover.k == K_DEV || g_hover.k == K_DEVVOL || g_hover.k == K_DEVMUTE);
    glass(r, RAD, d.def ? .15f : h ? .10f : .055f, d.def ? .42f : .16f); hit(r, K_DEV, i);
    const float al = d.hidden ? .45f : 1; D2D1_ELLIPSE e = Ellipse(Point2F(PAD + 25, cy), 15, 15);
    if (d.def) g_rt->FillEllipse(e, grad(rgb(ACC1), rgb(ACC2), PAD + 10, cy - 15, PAD + 40, cy + 15).Get()); else g_rt->FillEllipse(e, br(white(.10f)));
    glyph(devGlyph(d.icon), rc(PAD + 10, cy - 15, PAD + 40, cy + 15), 14, white(d.def ? 1 : .8f * al));
    bool ed = g_edit == EDIT_DEV && g_editId == d.id;
    if (ed) fill(rc(PAD + 46, cy - 13, 194, cy + 13), 6, rgb(0, .3f));
    text(ed ? g_editText + L"|" : d.name, rc(PAD + 50, y, 192, y + ROW), 13, white((d.def ? 1 : .86f) * al), LEFT, d.def);
    R m = rc(194, cy - 13, 218, cy + 13); if (hov(K_DEVMUTE, i)) fill(m, 7, white(.12f)); if (!d.parking) glyph(volGlyph(d.vol, d.mute), m, 13, white(d.mute ? .5f : .8f)); hit(m, K_DEVMUTE, i);
    bool hot = hov(K_DEVVOL, i) || (g_drag.k == K_DEVVOL && g_drag.i == i);
    if (d.parking) { text(L"In use by the EQ", rc(200, y, W - PAD - 12, y + ROW), 11.5f, white(.5f), RIGHT); g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](Hit& q) { return q.k == K_DEVMUTE && q.i == i; }), g_hits.end()); return; }
    slider(cy, d.vol, 1, -1, d.mute, hot); hit(rc(SL0 - 4, y + 6, SL1 + 8, y + ROW - 6), K_DEVVOL, i);
    text(pct(d.vol), rc(SL1 + 8, y, SL1 + 48, y + ROW), 12, white(.72f), RIGHT);
    if (d.def) glyph(G_CHECK, rc(W - PAD - 28, y, W - PAD - 6, y + ROW), 12, rgb(ACCL));
}

void drawApp(App& a, int i, float y) {
    const bool open = g_expanded == a.key; auto it = g_cfg.apps.find(a.key); const bool eq = it != g_cfg.apps.end() && it->second.eq;
    R r = rc(PAD, y, W - PAD, y + ROW + (open ? EQH : 0)); const float cy = y + ROW / 2; const bool h = g_hover.k >= K_APP && g_hover.k <= K_EQOPEN && g_hover.i == i;
    glass(r, RAD, open ? .085f : h ? .10f : .055f, open ? .3f : .16f); hit(rc(PAD, y, W - PAD, y + ROW), K_APP, i);
    const float al = a.live() ? 1.f : .5f; R ir = rc(PAD + 11, cy - 14, PAD + 39, cy + 14);
    if (a.sys) glyph(G_BELL, ir, 17, white(.8f * al));
    else if (auto* b = appIcon(a.path)) g_rt->DrawBitmap(b, ir, al, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR); else glyph(G_APP, ir, 17, white(.8f * al));
    bool starHot = hov(K_STAR, i); float nameR = a.star || h ? 172.f : 192.f;
    if (a.sys) text(a.name, rc(PAD + 50, y, nameR, y + ROW), 13, white(.92f * al));
    else {
        text(a.name, rc(PAD + 50, y + 6, nameR, y + 25), 13, white(.95f * al), LEFT, true);
        wstring rn = L"System audio"; if (!a.route.empty()) { rn = L"Unplugged device"; for (auto& d : audio::outs) if (d.id == a.route) rn = d.name; }
        float w = std::min(textW(rn, 11, false) + 1, 192.f - PAD - 50 - 14); R rr = rc(PAD + 50, y + 24, PAD + 50 + w, y + 40); bool rh = hov(K_ROUTE, i);
        text(rn, rr, 11, !a.route.empty() ? rgb(ACCL, al) : white((rh ? .9f : .55f) * al)); glyph(G_DOWN, rc(rr.right + 1, rr.top + 1, rr.right + 13, rr.bottom), 7, white((rh ? .9f : .5f) * al));
        hit(rc(PAD + 48, y + 24, rr.right + 15, y + ROW), K_ROUTE, i);
    }
    if (a.star || h) { R s = rc(173, y + 5, 193, y + 25); glyph(a.star ? G_STARF : G_STAR, s, 11, a.star ? rgb(0xFFD166, starHot ? 1 : .85f) : white(starHot ? .95f : .45f)); hit(s, K_STAR, i); }
    if (a.live()) { R m = rc(194, cy - 13, 218, cy + 13); if (hov(K_APPMUTE, i)) fill(m, 7, white(.12f)); glyph(volGlyph(a.vol, a.mute), m, 13, white(a.mute ? .5f : .8f)); hit(m, K_APPMUTE, i); }
    bool hot = hov(K_APPVOL, i) || (g_drag.k == K_APPVOL && g_drag.i == i); slider(cy, a.vol, a.sys ? 1 : MAX_VOL, a.live() ? a.peak : 0, a.mute, hot, a.live());
    hit(rc(SL0 - 4, y + 6, SL1 + 8, y + ROW - 6), K_APPVOL, i);
    text(pct(a.vol), rc(SL1 + 8, y, SL1 + 48, y + ROW), 12, a.vol > 1.004f ? rgb(0xFFC46B, al) : white(.72f * al), RIGHT);
    if (!a.sys) {
        R q = rc(W - PAD - 30, cy - 13, W - PAD - 5, cy + 13); if (open || hov(K_EQOPEN, i)) fill(q, 8, white(open ? .16f : .12f));
        glyph(G_EQ, q, 14, eq ? rgb(ACCL) : white(.65f)); hit(q, K_EQOPEN, i);
    }
    if (open && g_dirty.bottom > y + ROW) drawEq(a, i, y + ROW);
}

void drawMenu() {
    Menu& m = g_menu; R r = rc(m.x, m.y, m.x + m.w, m.y + m.h);
    hit(rc(-9999, -9999, 9999, 9999), K_NONE); hit(r, K_MENU);
    for (int k = 3; k > 0; k--) fill(rc(r.left - k * 2.f, r.top - k * 1.f, r.right + k * 2.f, r.bottom + k * 3.f), 10 + k * 2.f, rgb(0, .10f));
    fill(r, 10, rgb(0x2B3038, .985f)); glass(r, 10, .03f, .34f);
    g_rt->PushAxisAlignedClip(rc(r.left, r.top + 5, r.right, r.bottom - 5), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < (int)m.items.size(); i++) {
        Item& t = m.items[i]; float y = m.y + 5 + i * MENUROW - m.scroll; if (y + MENUROW < m.y || y > m.y + m.h) continue;
        R q = rc(m.x + 5, y, m.x + m.w - 5, y + MENUROW); bool h = g_hover.i == i && (g_hover.k == K_MENUITEM || g_hover.k == K_MENUDEL);
        if (h) fill(q, 6, white(.11f));
        R v = rc(q.left, std::max(q.top, r.top + 5), q.right, std::min(q.bottom, r.bottom - 5)); if (v.bottom > v.top) hit(v, K_MENUITEM, i);
        if (t.glyph) glyph(t.glyph, rc(q.left + 4, y, q.left + 28, y + MENUROW), 13, white(.8f));
        text(t.text, rc(q.left + (t.glyph ? 34 : 11), y, q.right - 26, y + MENUROW), 12.5f, white(.95f), LEFT, t.check);
        if (t.del && h) { R x = rc(q.right - 25, y + 2, q.right - 3, y + MENUROW - 2); glyph(G_X, x, 9, white(hov(K_MENUDEL, i) ? 1 : .6f)); hit(x, K_MENUDEL, i); }
        else if (t.check) glyph(G_CHECK, rc(q.right - 25, y, q.right - 5, y + MENUROW), 11, rgb(ACCL));
    }
    g_rt->PopAxisAlignedClip();
}

// ------------------------------------------------------------------ settings page
enum { S_HEAD, S_TOGGLE, S_CHOICE, S_BUTTON };
struct SetRow { int type; wstring title, info, value; bool on = false; std::function<void(R)> fn; };
constexpr float SROW = 44, SGAP = 5, SHEAD = 30;
std::vector<SetRow> settingsRows();
float setH(const SetRow& r) { return r.type == S_HEAD ? SHEAD : SROW + SGAP; }

size_t drawSettings() {                                        // returns where the scrolling hits start
    R bk = rc(PAD, 13, PAD + 30, 43); if (hov(K_BACK, 0)) fill(bk, 15, white(.12f)); glyph(L"\uE72B", bk, 13, white(.9f)); hit(bk, K_BACK);
    text(L"Settings", rc(PAD + 40, 13, 260, 43), 15, white(1), LEFT, true); text(L"ToneDock 1.0", rc(260, 13, W - PAD - 4, 43), 11.5f, white(.5f), RIGHT);
    g_viewTop = TOP - 4; g_viewH = g_H - g_viewTop - 8; size_t first = g_hits.size(); g_rt->PushAxisAlignedClip(rc(0, g_viewTop, W, g_viewTop + g_viewH), D2D1_ANTIALIAS_MODE_ALIASED);
    auto rows = settingsRows(); float y = TOP - g_scroll;
    for (int i = 0; i < (int)rows.size(); i++) {
        SetRow& t = rows[i]; const float h = setH(t), top = y; y += h; if (top + h < g_viewTop || top > g_viewTop + g_viewH) continue;
        if (t.type == S_HEAD) { text(t.title, rc(PAD + 4, top + 5, W - PAD, top + 27), 12, white(.6f), LEFT, true); continue; }
        R r = rc(PAD, top, W - PAD, top + SROW); const bool hv = hov(K_SET, i); const float cy = top + SROW / 2; glass(r, RAD, hv ? .10f : .06f, .16f); hit(r, K_SET, i);
        const float right = t.type == S_TOGGLE ? W - PAD - 56 : W - PAD - 146;
        text(t.title, rc(PAD + 13, top + 5, right, top + 24), 13, white(.95f), LEFT, true); text(t.info, rc(PAD + 13, top + 22, right, top + 39), 11, white(.55f));
        if (t.type == S_TOGGLE) toggleSw(rc(W - PAD - 46, cy - 9.5f, W - PAD - 12, cy + 9.5f), t.on, hv);
        else { R b = rc(W - PAD - 138, cy - 13, W - PAD - 10, cy + 13); glass(b, 8, hv ? .16f : .10f, .22f); const bool ch = t.type == S_CHOICE; text(t.value, rc(b.left + 10, b.top, b.right - (ch ? 24 : 10), b.bottom), 12, white(.95f), ch ? LEFT : CENTER); if (ch) glyph(G_DOWN, rc(b.right - 24, b.top, b.right - 4, b.bottom), 8, white(.6f)); }
    }
    return first;
}

int level(const App& a) { return a.peak > .001f && !a.mute ? (int)(std::clamp(1 + log10f(a.peak) / 2.4f, 0.f, 1.f) * 54) : 0; }

void draw(R dirty) {
    if (!g_rt || !g_bmp) return;
    g_dirty = dirty; const bool full = dirty.left <= 0 && dirty.top <= 0 && dirty.right >= W && dirty.bottom >= g_H; std::vector<Hit> keep; if (!full) keep = g_hits;
    RECT all{ 0, 0, g_bw, g_bh }; g_rt->BindDC(g_dc, &all); g_rt->SetDpi(96 * g_s, 96 * g_s); g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_hits.clear(); g_rt->BeginDraw(); g_rt->PushAxisAlignedClip(dirty, D2D1_ANTIALIAS_MODE_ALIASED); const float tint[] = { .05f, .22f, .95f }; g_rt->Clear(rgb(0x141A24, tint[g_cfg.set.glass]));
    // Light falling on the pane from the top left, and a bright rim.
    g_rt->FillRectangle(rc(0, 0, W, g_H), grad(white(.10f), white(0), 0, 0, W * .45f, std::min(g_H, 420.f)).Get());

    size_t firstHit = 0;
    if (g_settings) firstHit = drawSettings(); else {
    // header
    if (dirty.top < TOP) {
    R seg = rc(PAD, 13, PAD + 158, 43); fill(seg, 15, rgb(0, .22f)); float mx = PAD + 79;
    glass(g_input ? rc(mx, 15, seg.right - 2, 41) : rc(seg.left + 2, 15, mx, 41), 13, .17f, .35f);
    text(L"Output", rc(seg.left, 13, mx, 43), 12.5f, white(g_input ? .6f : 1), CENTER, !g_input); text(L"Input", rc(mx, 13, seg.right, 43), 12.5f, white(g_input ? 1 : .6f), CENTER, g_input);
    hit(rc(seg.left, 13, mx, 43), K_OUT); hit(rc(mx, 13, seg.right, 43), K_IN);
    const Device* other = g_input ? audio::defOut() : audio::defIn();
    if (other) {                                                 // the side you are not looking at, at a glance
        text(other->name, rc(seg.right + 30, 13, W - PAD - 40, 43), 11.5f, white(.55f), RIGHT);
        float w = std::min(textW(other->name, 11.5f, false), W - PAD - 40 - seg.right - 30); float x = W - PAD - 40 - w - 20; glyph(devGlyph(other->icon), rc(x, 13, x + 16, 43), 11.5f, white(.55f));
    }
    R gr = rc(W - PAD - 30, 13, W - PAD, 43); if (hov(K_GEAR, 0)) fill(gr, 15, white(.12f)); glyph(G_GEAR, gr, 15, white(.8f)); hit(gr, K_GEAR);
    }

    // list (scrolls when it does not fit)
    g_viewTop = TOP - 4; g_viewH = g_H - g_viewTop - 8;
    firstHit = g_hits.size();
    g_rt->PushAxisAlignedClip(rc(0, g_viewTop, W, g_viewTop + g_viewH), D2D1_ANTIALIAS_MODE_ALIASED);
    float y = TOP - g_scroll; auto vis = [&](float h) { return y + h > std::max(g_viewTop, g_dirty.top) && y < std::min(g_viewTop + g_viewH, g_dirty.bottom); };
    g_rows.assign(audio::apps.size(), {});
    for (int i : g_devRows) { if (vis(ROW) && i < (int)devs().size()) drawDevice(devs()[i], i, y); y += ROW + GAP; }
    if (!g_devRows.size()) { text(g_input ? L"No microphone connected" : L"No sound device connected", rc(PAD, y, W - PAD, y + ROW), 12.5f, white(.6f), CENTER); y += ROW + GAP; }
    text(L"Apps", rc(PAD + 4, y + 4, 200, y + 26), 12, white(.6f), LEFT, true); y += 30;
    if (audio::apps.empty()) { text(L"Nothing is using sound right now", rc(PAD, y, W - PAD, y + ROW), 12.5f, white(.5f), CENTER); y += ROW + GAP; }
    for (int i = 0; i < (int)audio::apps.size(); i++) { float h = ROW + (g_expanded == audio::apps[i].key ? EQH : 0); g_rows[i] = { y, level(audio::apps[i]) }; if (vis(h)) drawApp(audio::apps[i], i, y); y += h + GAP; }
    }
    g_rt->PopAxisAlignedClip();
    for (size_t k = firstHit; k < g_hits.size(); k++) { auto& r = g_hits[k].r; r.top = std::max(r.top, g_viewTop); r.bottom = std::min(r.bottom, g_viewTop + g_viewH); }
    if (g_content > g_viewH) { float th = std::max(24.f, g_viewH * g_viewH / g_content), ty = g_viewTop + (g_viewH - th) * g_scroll / (g_content - g_viewH); fill(rc(W - 7, ty, W - 4, ty + th), 1.5f, white(.28f)); }
    if (g_menu.open) drawMenu();
    g_rt->DrawRoundedRectangle(RoundedRect(rc(.5f, .5f, W - .5f, g_H - .5f), 8, 8), grad(white(.40f), white(.08f), 0, 0, W * .35f, g_H).Get(), 1);
    g_rt->PopAxisAlignedClip(); if (!full) g_hits = std::move(keep);
    if (g_rt->EndDraw() == D2DERR_RECREATE_TARGET) { g_icons.clear(); g_br.Reset(); g_rt.Reset(); }
}

// ------------------------------------------------------------------ window size and resources
void freeBitmap() { if (g_dc) { DeleteDC(g_dc); g_dc = nullptr; } if (g_bmp) { DeleteObject(g_bmp); g_bmp = nullptr; } g_bw = g_bh = 0; }
bool makeTarget() {
    if (!g_d2) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&g_d2));
    if (!g_dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory), (IUnknown**)g_dw.GetAddressOf());
    if (!g_rt && g_d2) {
        auto p = RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        g_d2->CreateDCRenderTarget(&p, &g_rt); if (g_rt) g_rt->CreateSolidColorBrush(white(1), &g_br);
    }
    return g_rt && g_br && g_dw;
}
void layout() {
    HMONITOR mon = MonitorFromRect(&g_anchor, MONITOR_DEFAULTTONEAREST); MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(mon, &mi);
    g_devRows.clear(); auto& v = devs(); for (int i = 0; i < (int)v.size(); i++) if (!v[i].hidden || v[i].def || g_cfg.set.showHidden) g_devRows.push_back(i);
    float h = std::max<size_t>(1, g_devRows.size()) * (ROW + GAP) + 30 + std::max<size_t>(1, audio::apps.size()) * (ROW + GAP) + 4;
    for (auto& a : audio::apps) if (a.key == g_expanded) h += EQH;
    if (g_settings) { h = 4; for (auto& r : settingsRows()) h += setH(r); }
    g_content = h; const float maxH = (mi.rcWork.bottom - mi.rcWork.top) / g_s * .86f; g_H = std::floor(std::min(maxH, h + TOP - 4 + 8));
    g_scroll = std::clamp(g_scroll, 0.f, std::max(0.f, g_content - (g_H - TOP + 4 - 8)));
    int w = (int)(W * g_s + .5f), hh = (int)(g_H * g_s + .5f), m = (int)(12 * g_s);
    if (w != g_bw || hh != g_bh) {
        freeBitmap(); BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -hh, 1, 32, BI_RGB }; void* bits;
        g_dc = CreateCompatibleDC(nullptr); g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); if (g_bmp) SelectObject(g_dc, g_bmp); g_bw = w; g_bh = hh;
    }
    int cx = (g_anchor.left + g_anchor.right) / 2, x = std::clamp(cx - w / 2, (int)mi.rcWork.left + m, std::max((int)mi.rcWork.left + m, (int)mi.rcWork.right - w - m));
    int y = (g_anchor.top + g_anchor.bottom) / 2 < (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2 ? mi.rcWork.top + m : mi.rcWork.bottom - hh - m;
    SetWindowPos(g_w, HWND_TOPMOST, x, y, w, hh, SWP_NOACTIVATE);
}
std::vector<SetRow> settingsRows();
void rescale() { g_s = GetDpiForWindow(g_w) / 96.f * g_cfg.set.size / 100.f; g_icons.clear(); }
void repaint() { InvalidateRect(g_w, nullptr, FALSE); }
// Re-read the model. Everything that points into the old lists is thrown away with them.
void sync() { audio::refresh(true); g_hits.clear(); g_rows.clear(); layout(); repaint(); }

// ------------------------------------------------------------------ actions
void openMenu(std::vector<Item> items, float x, float below, float above, float w) {
    g_menu = Menu{}; g_menu.items = std::move(items); g_menu.w = w; g_menu.h = std::min(g_menu.items.size() * MENUROW + 10, g_H - 16);
    g_menu.x = std::clamp(x, 8.f, W - w - 8);
    g_menu.y = below + g_menu.h <= g_H - 8 ? below : above - g_menu.h >= 8 ? above - g_menu.h : std::max(8.f, g_H - 8 - g_menu.h);
    g_menu.open = true; repaint();
}
void commitEdit() {
    wstring t = g_editText; while (!t.empty() && t.back() == L' ') t.pop_back();
    int e = g_edit; wstring id = g_editId; g_edit = EDIT_NONE; g_editText.clear();
    if (e == EDIT_DEV) { g_cfg.devs[id].alias = t; g_cfg.save(); sync(); trayUpdate(); }
    if (e == EDIT_PRESET && !t.empty()) {
        auto a = g_cfg.apps.find(id); if (a == g_cfg.apps.end()) return;
        for (auto& p : kPresets) if (p.name == t) t += L" 2";
        Preset p; p.name = t; std::copy(a->second.db, a->second.db + BANDS, p.db);
        auto& v = g_cfg.presets; auto same = std::find_if(v.begin(), v.end(), [&](Preset& q) { return q.name == t; }); if (same != v.end()) *same = p; else v.push_back(p);
        a->second.preset = t; g_cfg.save();
    }
    repaint();
}
App* appAt(int i) { return i >= 0 && i < (int)audio::apps.size() ? &audio::apps[i] : nullptr; }
Device* devAt(int i) { return i >= 0 && i < (int)devs().size() ? &devs()[i] : nullptr; }
App* appKey(const wstring& k) { for (auto& a : audio::apps) if (a.key == k) return &a; return nullptr; }

void applyPreset(const wstring& key, const Preset& p) {
    App* a = appKey(key); if (!a) return; AppCfg& c = audio::cfgOf(*a); std::copy(p.db, p.db + BANDS, c.db); c.preset = p.name; c.eq = true;
    g_cfg.save(); sync(); audio::pushEq(key);
}
void menuPreset(App& a, R r) {
    std::vector<Item> v; wstring key = a.key, cur = audio::cfgOf(a).preset;
    v.push_back({ L"Save as new preset…", nullptr, false, [key] { g_edit = EDIT_PRESET; g_editId = key; g_editText.clear(); } });
    for (auto& p : g_cfg.presets) v.push_back({ p.name, nullptr, p.name == cur, [key, p] { applyPreset(key, p); },
        [n = p.name] { auto& q = g_cfg.presets; q.erase(std::remove_if(q.begin(), q.end(), [&](Preset& x) { return x.name == n; }), q.end()); g_cfg.save(); } });
    for (auto& p : kPresets) v.push_back({ p.name, nullptr, p.name == cur, [key, &p] { applyPreset(key, p); } });
    openMenu(v, r.right - 184, r.bottom + 4, r.top - 4, 184);
}
void menuRoute(App& a, R r) {
    std::vector<Item> v; wstring key = a.key;
    auto go = [key](wstring id) { return [key, id] { if (App* x = appKey(key)) audio::setAppRoute(*x, id); }; };
    v.push_back({ L"System audio (follow the main device)", G_VOL3, a.route.empty(), go(L"") });
    for (auto& d : audio::outs) if (!d.hidden || d.id == a.route || g_cfg.set.showHidden) v.push_back({ d.name, devGlyph(d.icon), d.id == a.route, go(d.id) });
    openMenu(v, r.left, r.bottom + 2, r.top - 2, 290);
}
void menuDevice(Device& d, float x, float y) {
    std::vector<Item> v; wstring id = d.id, name = d.name; int ic = g_cfg.devs.count(id) ? g_cfg.devs[id].icon : 0;
    v.push_back({ L"Rename", nullptr, false, [id, name] { g_edit = EDIT_DEV; g_editId = id; g_editText = name; } });
    if (!g_input) for (auto& t : { std::make_pair(ICON_HEADPHONES, L"Show as headphones"), std::make_pair(ICON_SPEAKER, L"Show as speakers"), std::make_pair(ICON_TV, L"Show as TV") })
        v.push_back({ t.second, devGlyph(t.first), ic == t.first, [id, k = t.first] { g_cfg.devs[id].icon = k; g_cfg.save(); sync(); trayUpdate(); } });
    v.push_back({ d.hidden ? L"Stop hiding" : L"Hide from this list", nullptr, false, [id, h = !d.hidden] { g_cfg.devs[id].hidden = h; g_cfg.save(); sync(); } });
    openMenu(v, x, y, y, 200);
}
void toggleStar(const wstring& key) { if (App* a = appKey(key)) { AppCfg& c = audio::cfgOf(*a); c.star = !c.star; g_cfg.save(); sync(); } }
void menuApp(App& a, float x, float y) {
    std::vector<Item> v; wstring key = a.key;
    v.push_back({ a.star ? L"Remove star" : L"Star (always listed, on top)", a.star ? G_STARF : G_STAR, false, [key] { toggleStar(key); } });
    if (!a.sys) v.push_back({ L"Reset volume, device and EQ", G_UNDO, false, [key] { audio::resetApp(key); sync(); } });
    openMenu(v, x, y, y, 236);
}
std::vector<SetRow> settingsRows() {
    Settings& c = g_cfg.set; std::vector<SetRow> v;
    auto head = [&](const wchar_t* t) { SetRow r; r.type = S_HEAD; r.title = t; v.push_back(r); };
    auto flip = [&](const wchar_t* t, const wchar_t* i, int Settings::*at) { SetRow r; r.type = S_TOGGLE; r.title = t; r.info = i; r.on = c.*at != 0; r.fn = [at](R) { g_cfg.set.*at = !(g_cfg.set.*at); g_cfg.save(); sync(); }; v.push_back(r); };
    // a list of named values; `after` runs when one is picked
    auto pick = [&](const wchar_t* t, const wchar_t* i, int Settings::*at, std::vector<std::pair<int, wstring>> opt, std::function<void()> after = nullptr) {
        SetRow r; r.type = S_CHOICE; r.title = t; r.info = i; for (auto& o : opt) if (o.first == c.*at) r.value = o.second;
        r.fn = [at, opt, after](R q) { std::vector<Item> m; for (auto& o : opt) m.push_back({ o.second, nullptr, o.first == g_cfg.set.*at, [at, n = o.first, after] { g_cfg.set.*at = n; if (after) after(); g_cfg.save(); sync(); } }); openMenu(m, q.right - 200, q.bottom, q.top, 192); };
        v.push_back(r);
    };
    auto button = [&](const wchar_t* t, const wchar_t* i, const wchar_t* val, std::function<void(R)> fn) { SetRow r; r.type = S_BUTTON; r.title = t; r.info = i; r.value = val; r.fn = fn; v.push_back(r); };

    head(L"General");
    { SetRow r; r.type = S_TOGGLE; r.title = L"Start with Windows"; r.info = L"Waits in the corner, ready to click"; r.on = autostartGet(); r.fn = [](R) { autostartSet(!autostartGet()); }; v.push_back(r); }
    flip(L"Middle-click swaps output", L"On the tray icon: back to the last device", &Settings::middle);
    pick(L"Keyboard shortcut", hotkeyApply() ? L"Swaps output from anywhere" : L"Another program uses this one", &Settings::hotkey, { { 0, L"Off" }, { 1, L"Ctrl + Alt + S" }, { 2, L"Ctrl + Alt + H" }, { 3, L"Ctrl + Alt + F10" } });
    pick(L"Calls device", L"Automatic keeps a separate one separate", &Settings::calls, { { 0, L"Automatic" }, { 1, L"Always follow" }, { 2, L"Never change it" } });
    head(L"Look");
    std::vector<std::pair<int, wstring>> cols; for (int i = 0; i < (int)ARRAYSIZE(kAccents); i++) cols.push_back({ i, kAccents[i].name });
    pick(L"Color", L"Sliders, switches and the EQ curve", &Settings::color, cols);
    pick(L"Glass", L"How much shines through", &Settings::glass, { { 0, L"Clear" }, { 1, L"Normal" }, { 2, L"Solid" } });
    pick(L"Panel size", L"Text and buttons too", &Settings::size, { { 90, L"Small" }, { 100, L"Normal" }, { 115, L"Large" }, { 130, L"Extra large" } }, [] { rescale(); });
    flip(L"Moving level bars", L"Shows how loud each app is right now", &Settings::meters);
    flip(L"Show System Sounds", L"Windows' own dings, in the app list", &Settings::sysSounds);
    flip(L"Show hidden devices", L"The ones you hid with a right-click", &Settings::showHidden);
    head(L"Equalizer");
    { SetRow r; r.type = S_CHOICE; r.title = L"Spare output"; r.info = L"Borrowed and muted while an EQ is on"; r.value = L"Automatic"; for (auto& d : audio::outs) if (d.id == c.spare) r.value = d.name;
      r.fn = [](R q) { std::vector<Item> m; auto set = [](wstring id) { return [id] { g_cfg.set.spare = id; g_cfg.save(); sync(); }; }; m.push_back({ L"Automatic", nullptr, g_cfg.set.spare.empty(), set(L"") });
        for (auto& d : audio::outs) if (d.icon != ICON_HEADPHONES) m.push_back({ d.name, devGlyph(d.icon), d.id == g_cfg.set.spare, set(d.id) }); openMenu(m, q.right - 240, q.bottom, q.top, 232); }; v.push_back(r); }
    head(L"More");
    button(L"Windows sound settings", L"The normal Windows page", L"Open", [](R) { ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOW); });
    button(L"Settings file", L"Everything is saved in this one file", L"Show file", [](R) { g_cfg.save(); wstring a = L"/select,\"" + Config::file() + L"\""; wchar_t win[MAX_PATH]{}; GetWindowsDirectoryW(win, MAX_PATH); ShellExecuteW(nullptr, L"open", (wstring(win) + L"\\explorer.exe").c_str(), a.c_str(), nullptr, SW_SHOW); });
    button(L"Default settings", L"This page only. Keeps your apps and presets", L"Reset", [](R q) { openMenu({ { L"Yes, reset this page", G_UNDO, false, [] { g_cfg.set = Settings{}; hotkeyApply(); g_cfg.save(); rescale(); sync(); } } }, q.right - 208, q.bottom, q.top, 200); });
    button(L"Quit ToneDock", L"Apps go back to normal Windows sound", L"Quit", [](R) { PostMessageW(ui::hwnd(), WM_CLOSE, 0, 0); });
    return v;
}
void openSettings(bool on) { g_settings = on; g_scroll = 0; g_hover = {}; g_menu = Menu{}; g_hits.clear(); layout(); repaint(); }

float fromX(float x) { return std::clamp((x - SL0) / (SL1 - SL0), 0.f, 1.f); }
void dragTo(float x, float y) {                                // looked up by name every time: the list can change during a drag
    if (g_drag.k == K_DEVVOL) {
        for (int i = 0; i < (int)devs().size(); i++) if (devs()[i].id == g_dragId) { g_drag.i = i; audio::setDevVol(devs()[i], fromX(x)); repaint(); return; }
        g_drag = {}; return;
    }
    App* a = nullptr; for (int i = 0; i < (int)audio::apps.size(); i++) if (audio::apps[i].key == g_dragId) { a = &audio::apps[i]; g_drag.i = i; }
    if (!a) { g_drag = {}; return; }
    if (g_drag.k == K_APPVOL) { float m = a->sys ? 1 : MAX_VOL, v = fromX(x) * m; if (m > 1 && fabsf(v - 1) < .035f) v = 1; audio::setAppVol(*a, v); }
    else if (g_drag.k == K_BAND && g_drag.half > 1) {
        AppCfg& c = audio::cfgOf(*a); float db = std::clamp((g_drag.mid - y) / g_drag.half * MAX_DB * 1.25f, -MAX_DB, MAX_DB); if (fabsf(db) < .35f) db = 0;
        c.db[g_drag.b] = roundf(db * 10) / 10; c.preset = L"Custom"; bool start = !c.eq; c.eq = true; audio::pushEq(g_dragId); if (start) sync();
    }
    repaint();
}
Hit hitAt(float x, float y) { for (size_t i = g_hits.size(); i--;) if (in(g_hits[i].r, x, y)) return g_hits[i]; return {}; }

void click(Hit h, float x, float y) {
    if (g_edit) { commitEdit(); }
    if (g_menu.open) {
        if (h.k == K_MENUITEM || h.k == K_MENUDEL) { Item it = g_menu.items[h.i]; g_menu.open = false; if (h.k == K_MENUDEL) it.del(); else if (it.fn) it.fn(); ui::changed(); }
        else if (h.k != K_MENU) { g_menu.open = false; repaint(); }
        return;
    }
    App* a = h.k >= K_APP && h.k <= K_BAND ? appAt(h.i) : nullptr;
    switch (h.k) {
    case K_OUT: case K_IN: g_input = h.k == K_IN; g_scroll = 0; layout(); break;
    case K_GEAR: openSettings(true); break;
    case K_BACK: openSettings(false); break;
    case K_SET: { auto rows = settingsRows(); if (h.i < (int)rows.size() && rows[h.i].fn) rows[h.i].fn(h.r); } break;
    case K_DEV: if (Device* d = devAt(h.i)) { audio::setDefault(wstring(d->id)); for (auto& o : devs()) o.def = &o == d; trayUpdate(); } break;
    case K_DEVMUTE: if (Device* d = devAt(h.i)) audio::setDevMute(*d, !d->mute); break;
    case K_DEVVOL: if (Device* d = devAt(h.i)) { g_dragId = d->id; SetCapture(g_w); g_drag = h; dragTo(x, y); } break;
    case K_APPVOL: case K_BAND: if (a) { g_dragId = a->key; SetCapture(g_w); g_drag = h; dragTo(x, y); } break;
    case K_STAR: if (a) toggleStar(wstring(a->key)); layout(); break;
    case K_APPMUTE: if (a) audio::setAppMute(*a, !a->mute); break;
    case K_ROUTE: if (a) menuRoute(*a, h.r); break;
    case K_EQOPEN: if (a) { g_expanded = g_expanded == a->key ? L"" : a->key; layout(); } break;
    case K_EQON: if (a) { AppCfg& c = audio::cfgOf(*a); c.eq = !c.eq; g_cfg.save(); wstring k = a->key; sync(); audio::pushEq(k); } break;
    case K_PRESET: if (a) menuPreset(*a, h.r); break;
    case K_EQFLAT: if (a) { AppCfg& c = audio::cfgOf(*a); std::fill(c.db, c.db + BANDS, 0.f); c.preset = L"Flat"; g_cfg.save(); audio::pushEq(a->key); } break;
    default: break;
    }
    repaint();
}

size_t signature() {
    size_t s = 0; auto add = [&](float v) { s = s * 1000003 + (size_t)(int)(v * 400); };
    for (auto* v : { &audio::outs, &audio::ins }) for (auto& d : *v) { add(d.vol); add(d.mute); }
    for (auto& a : audio::apps) { add(a.vol); add(a.mute); }
    return s;
}

void meters() {                                                // only the bars that moved
    for (size_t i = 0; i < g_rows.size() && i < audio::apps.size(); i++) if (level(audio::apps[i]) != g_rows[i].level) {
        float y = g_rows[i].y + ROW / 2; RECT r{ (int)((SL0 - 2) * g_s), (int)((y - 9) * g_s), (int)((SL1 + 8) * g_s), (int)((y + 9) * g_s) }; InvalidateRect(g_w, &r, FALSE);
    }
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    float x = GET_X_LPARAM(lp) / g_s, y = GET_Y_LPARAM(lp) / g_s;
    switch (m) {
    case WM_NCCALCSIZE: return 0;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_NCACTIVATE: return DefWindowProcW(w, m, TRUE, -1);   // keep the live blur; Windows paints inactive windows flat
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT& q = ps.rcPaint; if (makeTarget()) { draw(rc(floorf(q.left / g_s), floorf(q.top / g_s), ceilf(q.right / g_s), ceilf(q.bottom / g_s))); GdiFlush(); BitBlt(dc, q.left, q.top, q.right - q.left, q.bottom - q.top, g_dc, q.left, q.top, SRCCOPY); } EndPaint(w, &ps); return 0; }
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) ui::hide(); return 0;
    case WM_TIMER: if (wp == 1 && g_vis) { if (!g_drag.k) audio::poll(); size_t s = signature(); if (s != g_sig) { g_sig = s; repaint(); } else meters(); } return 0;
    case WM_MOUSEMOVE: {
        if (!g_tracking) { TRACKMOUSEEVENT t{ sizeof t, TME_LEAVE, w }; TrackMouseEvent(&t); g_tracking = true; }
        if (g_drag.k) { dragTo(x, y); return 0; }
        Hit h = hitAt(x, y); if (!h.same(g_hover)) { g_hover = h; repaint(); } return 0;
    }
    case WM_MOUSELEAVE: g_tracking = false; if (g_hover.k) { g_hover = {}; repaint(); } return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        Hit h = hitAt(x, y);
        if (m == WM_LBUTTONDBLCLK && !g_menu.open && h.k == K_APPVOL) { if (App* a = appAt(h.i)) audio::setAppVol(*a, 1); repaint(); return 0; }
        click(h, x, y); return 0;
    }
    case WM_LBUTTONUP: if (g_drag.k) { g_drag = {}; ReleaseCapture(); g_cfg.save(); repaint(); } return 0;
    case WM_CAPTURECHANGED: g_drag = {}; return 0;
    case WM_RBUTTONUP: {
        Hit h = hitAt(x, y); if (g_edit) commitEdit(); if (g_menu.open) { g_menu.open = false; repaint(); return 0; }
        if (h.k == K_BAND) { if (App* a = appAt(h.i)) { AppCfg& c = audio::cfgOf(*a); c.db[h.b] = 0; c.preset = L"Custom"; g_cfg.save(); audio::pushEq(a->key); repaint(); } }
        else if (h.k == K_DEV || h.k == K_DEVVOL || h.k == K_DEVMUTE) { if (Device* d = devAt(h.i)) menuDevice(*d, x, y); }
        else if (h.k >= K_APP && h.k <= K_EQOPEN) { if (App* a = appAt(h.i)) menuApp(*a, x, y); }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; ScreenToClient(w, &p); float d = GET_WHEEL_DELTA_WPARAM(wp) / 120.f; Hit h = hitAt(p.x / g_s, p.y / g_s);
        if (g_menu.open) g_menu.scroll = std::clamp(g_menu.scroll - d * MENUROW * 2, 0.f, std::max(0.f, g_menu.items.size() * MENUROW + 10 - g_menu.h));
        else if (h.k == K_DEVVOL) { if (Device* q = devAt(h.i)) audio::setDevVol(*q, q->vol + d * .02f); }
        else if (h.k == K_APPVOL) { if (App* a = appAt(h.i)) audio::setAppVol(*a, a->vol + d * .02f); }
        else g_scroll = std::clamp(g_scroll - d * 60, 0.f, std::max(0.f, g_content - g_viewH));
        repaint(); return 0;
    }
    case WM_KEYDOWN:
        if (g_edit) { if (wp == VK_RETURN) commitEdit(); else if (wp == VK_ESCAPE) { g_edit = EDIT_NONE; repaint(); } return 0; }
        if (wp == VK_ESCAPE) { if (g_menu.open) { g_menu.open = false; repaint(); } else if (g_settings) openSettings(false); else ui::hide(); }
        else if (wp >= '1' && wp <= '9' && !g_menu.open && !g_settings) { size_t n = wp - '1'; if (n < g_devRows.size()) { Hit h; h.k = K_DEV; h.i = g_devRows[n]; click(h, 0, 0); } }
        return 0;
    case WM_CHAR:
        if (g_edit) { if (wp == 8) { if (!g_editText.empty()) g_editText.pop_back(); } else if (wp >= 32 && g_editText.size() < 32) g_editText += (wchar_t)wp; repaint(); }
        return 0;
    case WM_CLOSE: ui::hide(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
}

namespace ui {
HWND hwnd() { return g_w; }
bool init(HINSTANCE hi) {
    g_hi = hi; WNDCLASSW c{}; c.style = CS_DBLCLKS; c.lpfnWndProc = proc; c.hInstance = hi; c.lpszClassName = L"ToneDockPanel"; c.hCursor = LoadCursorW(nullptr, IDC_ARROW); RegisterClassW(&c);
    g_w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"ToneDockPanel", L"ToneDock", WS_POPUP | WS_THICKFRAME, 0, 0, 10, 10, nullptr, nullptr, hi, nullptr);
    if (!g_w) return false;
    MARGINS mg{ -1, -1, -1, -1 }; DwmExtendFrameIntoClientArea(g_w, &mg);
    BOOL on = TRUE; DwmSetWindowAttribute(g_w, 20 /*dark*/, &on, sizeof on);
    DWORD round = 2, acrylic = 3, none = 0xFFFFFFFE; DwmSetWindowAttribute(g_w, 33 /*corners*/, &round, sizeof round);
    DwmSetWindowAttribute(g_w, 34 /*border*/, &none, sizeof none); DwmSetWindowAttribute(g_w, 38 /*backdrop*/, &acrylic, sizeof acrylic);
    return true;
}
void show(RECT anchor) {
    if (g_vis) { SetForegroundWindow(g_w); return; }
    g_anchor = anchor; MONITORINFO mi{ sizeof mi }; HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST); GetMonitorInfoW(mon, &mi);
    SetWindowPos(g_w, nullptr, mi.rcWork.left, mi.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);     // so the window has that monitor's scale
    rescale(); g_fmt.clear();
    g_input = false; g_settings = false; g_scroll = 0; g_menu = Menu{}; g_edit = EDIT_NONE; g_hover = {}; g_drag = {}; g_hits.clear(); g_rows.clear();
    audio::refresh(true); if (!makeTarget()) return; layout(); g_vis = true;
    ShowWindow(g_w, SW_SHOW); SetForegroundWindow(g_w); SetTimer(g_w, 1, 33, nullptr);
}
void hide() {
    if (!g_vis) return;
    g_vis = false; if (g_edit) g_edit = EDIT_NONE; g_drag = {}; KillTimer(g_w, 1); ShowWindow(g_w, SW_HIDE); g_hidAt = GetTickCount64();
    g_icons.clear(); g_fmt.clear(); g_br.Reset(); g_rt.Reset(); g_dw.Reset(); g_d2.Reset(); freeBitmap(); g_hits.clear(); g_hits.shrink_to_fit(); g_menu = Menu{};
    g_cfg.save(); audio::refresh(false); audio::trim(); SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}
void toggle(RECT anchor) { if (g_vis) hide(); else if (GetTickCount64() - g_hidAt > 250) show(anchor); }   // the click that closed it must not reopen it
void settings(RECT anchor) { show(anchor); if (g_vis) openSettings(true); }
void changed() { if (g_vis) { g_hits.clear(); g_rows.clear(); layout(); repaint(); } }
}
