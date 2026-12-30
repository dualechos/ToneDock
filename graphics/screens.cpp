// Draws the README pictures with the app's real drawing code and made-up devices and apps. No sound is touched.
//   build.cmd screens   ->   build\screens.exe <folder>
#include "../src/ui.cpp"
#include <wincodec.h>
#include <cstdio>

namespace audio {                                   // stand-in for audio.cpp
std::vector<Device> outs, ins; std::vector<App> apps; bool panelOpen = true;
bool localFile(const wstring&) { return false; } void refresh(bool) {} void poll() {} void trim() {}
AppCfg& cfgOf(App& a) { return g_cfg.apps[a.key]; } void pushEq(const wstring&) {} void setDefault(const wstring&) {} void setDevVol(Device&, float) {} void setDevMute(Device&, bool) {}
void setAppVol(App&, float) {} void setAppMute(App&, bool) {} void setAppRoute(App&, const wstring&) {} void resetApp(const wstring&) {}
const Device* defOut() { for (auto& d : outs) if (d.def) return &d; return nullptr; } const Device* defIn() { return ins.empty() ? nullptr : &ins[0]; }
}
void trayUpdate() {} bool autostartGet() { return true; } void autostartSet(bool) {} bool hotkeyApply() { return true; }

static ComPtr<IWICImagingFactory> g_wic; static wstring g_dir; static FILE* g_log;
static void device(const wchar_t* n, int icon, float v, bool def) { Device d; d.id = d.name = n; d.icon = icon; d.vol = v; d.def = def; audio::outs.push_back(d); }
static void app(const wchar_t* n, const wchar_t* route, float v, float pk, bool star = false, bool sys = false) { App a; a.key = a.path = a.name = n; a.route = route; a.vol = v; a.peak = pk; a.star = star; a.sys = sys; a.s.resize(1); audio::apps.push_back(a); if (!sys) { g_cfg.apps[n].name = n; g_cfg.apps[n].vol = v; } }

static void canvas() {                             // like layout(), without a window or a screen height
    layout(); g_H = floorf(g_content + TOP + 4); g_scroll = 0; int w = (int)(W * g_s + .5f), h = (int)(g_H * g_s + .5f); if (w == g_bw && h == g_bh) return;
    freeBitmap(); BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB }; void* bits; g_dc = CreateCompatibleDC(nullptr); g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); SelectObject(g_dc, g_bmp); g_bw = w; g_bh = h;
}
static std::vector<DWORD> pixels() { GdiFlush(); BITMAP b; GetObjectW(g_bmp, sizeof b, &b); std::vector<DWORD> v((size_t)b.bmWidth * b.bmHeight); memcpy(v.data(), b.bmBits, v.size() * 4); return v; }
static void appIcons() {                           // neutral icons for the made-up apps
    struct { const wchar_t *n, *g; unsigned a, b; } k[] = { { L"Music", L"", 0x5CE0A0, 0x159A66 }, { L"Browser", L"", 0x6CC4FF, 0x2C6BEF }, { L"Voice Chat", L"", 0xA99BFF, 0x6246E0 }, { L"Game", L"", 0xFFB26B, 0xE8543F } };
    const int px = (int)(28 * g_s + .5f);
    for (auto& i : k) {
        RECT all{ 0, 0, g_bw, g_bh }; g_rt->BindDC(g_dc, &all); g_rt->SetDpi(96 * g_s, 96 * g_s); g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE); g_rt->BeginDraw(); g_rt->Clear(rgb(0, 0));
        g_rt->FillRoundedRectangle(RoundedRect(rc(1, 1, 27, 27), 7, 7), grad(rgb(i.a), rgb(i.b), 0, 0, 28, 28).Get()); glyph(i.g, rc(0, 0, 28, 28), 14, white(1)); g_rt->EndDraw();
        auto p = pixels(); std::vector<DWORD> o((size_t)px * px); for (int y = 0; y < px; y++) for (int x = 0; x < px; x++) o[y * px + x] = p[y * g_bw + x];
        ComPtr<ID2D1Bitmap> bm; g_rt->CreateBitmap(SizeU(px, px), o.data(), px * 4, BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bm); g_icons[i.n] = bm;
    }
}
static void shot(const wchar_t* name) {
    audio::outs[3].parking = g_cfg.apps[L"Music"].eq;      // the output the EQ borrows, as in the real app
    canvas(); draw(rc(-1, -1, W + 1, g_H + 1)); auto p = pixels(); ComPtr<IWICBitmap> b; ComPtr<IWICFormatConverter> c; ComPtr<IWICStream> s; ComPtr<IWICBitmapEncoder> e; ComPtr<IWICBitmapFrameEncode> f; WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    g_wic->CreateBitmapFromMemory(g_bw, g_bh, GUID_WICPixelFormat32bppPBGRA, g_bw * 4, (UINT)p.size() * 4, (BYTE*)p.data(), &b); g_wic->CreateFormatConverter(&c); c->Initialize(b.Get(), pf, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    g_wic->CreateStream(&s); if (FAILED(s->InitializeFromFilename((g_dir + L"\\" + name + L".png").c_str(), GENERIC_WRITE))) return; g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e); e->Initialize(s.Get(), WICBitmapEncoderNoCache);
    e->CreateNewFrame(&f, nullptr); f->Initialize(nullptr); f->SetSize(g_bw, g_bh); f->SetPixelFormat(&pf); f->WriteSource(c.Get(), nullptr); f->Commit(); e->Commit();
}
static void preset(const wchar_t* a, const wchar_t* n, bool on) { auto& c = g_cfg.apps[a]; for (auto& p : kPresets) if (p.name == n) std::copy(p.db, p.db + BANDS, c.db); c.preset = n; c.eq = on; }
static void mainDev(int i) { for (int k = 0; k < (int)audio::outs.size(); k++) audio::outs[k].def = k == i; }
static float ease(float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3 - 2 * t); }

// The moving picture: frames plus a list with the mouse position (in panel units) and whether it is pressed.
static int g_n = 0, g_cap = 0; static float g_mx = 330, g_my = 330;
static void frame(bool down = false) {
    for (size_t i = 0; i < audio::apps.size(); i++) { float t = g_n * .55f + i * 2.1f; audio::apps[i].peak = i < 3 ? .035f + .5f * powf(fabsf(sinf(t) * cosf(t * .37f + i)), 2) : 0; }
    g_hover = hitAt(g_mx, g_my); wchar_t n[32]; swprintf(n, 32, L"f%03d", g_n++); shot(n); fprintf(g_log, "%.1f %.1f %d %d\n", g_mx, g_my, down, g_cap);
}
static void moveTo(float x, float y, int n) { float a = g_mx, b = g_my; for (int i = 1; i <= n; i++) { float e = ease((float)i / n); g_mx = a + (x - a) * e; g_my = b + (y - b) * e; frame(); } }
static void hold(int n, bool down = false) { while (n--) frame(down); }

int wmain(int ac, wchar_t** av) {
    if (ac < 2) { puts("usage: screens <folder>"); return 1; } g_dir = av[1]; CoInitializeEx(nullptr, COINIT_MULTITHREADED); CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&g_wic));
    device(L"Headphones", ICON_HEADPHONES, .72f, true); device(L"Desk Speakers", ICON_SPEAKER, .55f, false); device(L"Living Room TV", ICON_TV, .38f, false); device(L"Optical Out", ICON_SPEAKER, 1, false); { Device m; m.id = m.name = L"Desk Mic"; m.icon = ICON_MIC; m.vol = .8f; m.def = true; audio::ins.push_back(m); }
    app(L"Music", L"Headphones", 1.3f, .4f, true); app(L"Browser", L"", 1.f, .12f); app(L"Voice Chat", L"Headphones", .8f, .05f); app(L"Game", L"", .6f, 0); app(L"System Sounds", L"", .4f, 0, false, true);
    preset(L"Music", L"Electronic", true); g_cfg.set.glass = 1; g_s = 2; makeTarget(); canvas(); appIcons();
    shot(L"main");
    g_expanded = L"Music"; shot(L"eq"); g_expanded.clear();
    g_settings = true; shot(L"settings"); g_settings = false;
    for (int i = 0; i < (int)ARRAYSIZE(kAccents); i++) { g_cfg.set.color = i; shot((L"color" + std::to_wstring(i)).c_str()); } g_cfg.set.color = 0;

    g_s = 1.5f; g_icons.clear(); canvas(); appIcons(); _wfopen_s(&g_log, (g_dir + L"\\mouse.txt").c_str(), L"w"); if (!g_log) return 1;
    preset(L"Music", L"Flat", false); audio::apps[0].vol = 1; auto& mu = g_cfg.apps[L"Music"]; const float d0 = TOP + ROW / 2, a0 = TOP + 4 * (ROW + GAP) + 30, eq = a0 + ROW;
    hold(8); moveTo(110, d0 + 2 * (ROW + GAP), 12); hold(3, true); mainDev(2); hold(12);                         // switch to the TV
    moveTo(110, d0, 11); hold(3, true); mainDev(0); hold(10); g_cap = 1;                                                    // and back
    moveTo(W - PAD - 17, a0 + ROW / 2, 13); hold(3, true); g_expanded = L"Music"; hold(8);                       // open the EQ
    moveTo(PAD + 29, eq + 21, 13); hold(3, true); mu.eq = true; hold(6); mu.preset = L"Custom";
    const float mid = eq + 98, unit = 50 / (MAX_DB * 1.25f); struct { int b; float to; } dr[] = { { 1, 8 }, { 4, -5 }, { 8, 7 } };
    for (auto& k : dr) {
        moveTo(bandX(k.b), mid - mu.db[k.b] * unit, 10); hold(2, true);
        for (int i = 1; i <= 11; i++) { float e = ease(i / 11.f) * k.to; mu.db[k.b] = roundf(e * 10) / 10; if (k.b > 0) mu.db[k.b - 1] = roundf(e * 6) / 10; if (k.b < 9) mu.db[k.b + 1] = roundf(e * 6) / 10; g_my = mid - mu.db[k.b] * unit; g_drag = g_hover; frame(true); } g_drag = {};
    }
    moveTo(330, eq + 175, 9); hold(22); fclose(g_log); printf("%d frames\n", g_n); return 0;
}
