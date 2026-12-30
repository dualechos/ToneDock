// Devices, apps, volumes, routing. Everything here runs on the main thread;
// Windows' notifications arrive on other threads and only post a message.
#include "app.h"
#include <functiondiscoverykeys_devpkey.h>
#include <inspectable.h>
#include <roapi.h>
#include <tlhelp32.h>
#include <winstring.h>
#include <algorithm>
#include <cmath>
#include <set>
using namespace Microsoft::WRL;

// ---- Two Windows interfaces that have no public header. Only the slots we call are named.
MIDL_INTERFACE("f8679f50-850a-41cf-9c72-430f290290c8") IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE u1() = 0; virtual HRESULT STDMETHODCALLTYPE u2() = 0; virtual HRESULT STDMETHODCALLTYPE u3() = 0;
    virtual HRESULT STDMETHODCALLTYPE u4() = 0; virtual HRESULT STDMETHODCALLTYPE u5() = 0; virtual HRESULT STDMETHODCALLTYPE u6() = 0;
    virtual HRESULT STDMETHODCALLTYPE u7() = 0; virtual HRESULT STDMETHODCALLTYPE u8() = 0; virtual HRESULT STDMETHODCALLTYPE u9() = 0;
    virtual HRESULT STDMETHODCALLTYPE u10() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR id, ERole role) = 0;
};
static const CLSID kPolicyConfigClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };

MIDL_INTERFACE("ab3d4648-e242-459f-b02f-541c70306324") IAppRouting : public IInspectable {
#define SLOT(n) virtual HRESULT STDMETHODCALLTYPE r##n() = 0;
    SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7) SLOT(8) SLOT(9) SLOT(10)
    SLOT(11) SLOT(12) SLOT(13) SLOT(14) SLOT(15) SLOT(16) SLOT(17) SLOT(18) SLOT(19)
#undef SLOT
    virtual HRESULT STDMETHODCALLTYPE SetDevice(UINT32 pid, EDataFlow flow, ERole role, HSTRING id) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDevice(UINT32 pid, EDataFlow flow, ERole role, HSTRING* id) = 0;
};

namespace {
const PROPERTYKEY kFormFactor = { { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 0 };
const GUID kCtx = { 0x6d1f6f0a, 0x53c1, 0x4b7e, { 0x9a, 0x21, 0x5e, 0x0c, 0x77, 0x1b, 0x42, 0xe6 } };   // marks our own volume changes
HWND g_wnd;
std::atomic<bool> g_pending{ false };

class Events : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IMMNotificationClient, IAudioSessionNotification, IAudioSessionEvents> {
    HRESULT post() { if (!g_pending.exchange(true) && !PostMessageW(g_wnd, WM_REFRESH, 0, 0)) g_pending = false; return S_OK; }
public:
    STDMETHOD(OnDeviceStateChanged)(LPCWSTR, DWORD) { return post(); }
    STDMETHOD(OnDeviceAdded)(LPCWSTR) { return post(); }
    STDMETHOD(OnDeviceRemoved)(LPCWSTR) { return post(); }
    STDMETHOD(OnDefaultDeviceChanged)(EDataFlow, ERole, LPCWSTR) { return post(); }
    STDMETHOD(OnPropertyValueChanged)(LPCWSTR, const PROPERTYKEY) { return S_OK; }
    STDMETHOD(OnSessionCreated)(IAudioSessionControl*) { return post(); }
    STDMETHOD(OnDisplayNameChanged)(LPCWSTR, LPCGUID) { return S_OK; }
    STDMETHOD(OnIconPathChanged)(LPCWSTR, LPCGUID) { return S_OK; }
    STDMETHOD(OnSimpleVolumeChanged)(float, BOOL, LPCGUID c) { if (!c || *c != kCtx) PostMessageW(g_wnd, WM_VOLCHECK, 0, 0); return S_OK; }
    STDMETHOD(OnChannelVolumeChanged)(DWORD, float[], DWORD, LPCGUID) { return S_OK; }
    STDMETHOD(OnGroupingParamChanged)(LPCGUID, LPCGUID) { return S_OK; }
    STDMETHOD(OnStateChanged)(AudioSessionState) { return post(); }
    STDMETHOD(OnSessionDisconnected)(AudioSessionDisconnectReason) { return post(); }
};

ComPtr<IMMDeviceEnumerator> g_enum;
ComPtr<IPolicyConfig> g_policy;
ComPtr<IAppRouting> g_routing;
ComPtr<Events> g_events;
struct Watch { ComPtr<IAudioSessionManager2> mgr; bool reg = false; };
std::map<wstring, Watch> g_mgrs;                  // one session manager per playback device
std::vector<Session> g_hooked;                    // sessions that carry our event hook
struct Slot { std::unique_ptr<Engine> e; HANDLE proc = nullptr; };   // holding the process keeps Windows from reusing its number
std::map<DWORD, Slot> g_engines;
struct Fails { int n = 0; ULONGLONG at = 0; };
std::map<wstring, Fails> g_fails;                 // by app
std::map<wstring, ULONGLONG> g_parkedAt;          // apps we parked in this run, and when
wstring g_park;                                   // the output parked apps are sent to
std::set<wstring> g_unclear;                      // outputs where something plays that we could not identify
std::set<wstring> g_touched;                      // of those: a session on the right output already has the right volume
ULONGLONG g_settleAt = 0;
std::set<wstring> g_settle;                       // apps just moved back that still need their volume confirmed
ULONGLONG g_moving = 0;                           // when apps last left an old parking output
std::map<wstring, float> g_known;                 // app sessions whose volume we have set, and to what
std::map<wstring, std::shared_ptr<EngineParams>> g_params;
std::map<wstring, wstring> g_names;               // exe path -> readable name

wstring lower(wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
wstring stem(const wstring& p) { size_t a = p.find_last_of(L'\\'); return a == wstring::npos ? p : p.substr(a + 1); }
// Full path, so two different player.exe stay apart. Version numbers in folder names ("app-1.0.9") are folded, so an app keeps its settings when it updates.
wstring keyOf(const wstring& path) {
    wstring p = lower(path), r; auto dig = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    for (size_t a = 0; a < p.size();) {
        size_t e = p.find(L'\\', a); if (e == wstring::npos) { r += p.substr(a); break; }
        bool ver = false; for (size_t i = a + 1; i + 1 < e; i++) ver |= p[i] == L'.' && dig(p[i - 1]) && dig(p[i + 1]);
        for (size_t i = a; i <= e; i++) if (!ver || !dig(p[i])) r += p[i]; else if (r.empty() || r.back() != L'#') r += L'#';
        a = e + 1;
    }
    return r;
}

wstring prop(IPropertyStore* s, const PROPERTYKEY& k) {
    PROPVARIANT v; PropVariantInit(&v); wstring r;
    if (SUCCEEDED(s->GetValue(k, &v)) && v.vt == VT_LPWSTR && v.pwszVal) r = v.pwszVal;
    PropVariantClear(&v); return r;
}
wstring idOf(IMMDevice* d) { LPWSTR p = nullptr; wstring r; if (SUCCEEDED(d->GetId(&p)) && p) r = p; CoTaskMemFree(p); return r; }
wstring defId(EDataFlow f, ERole r = eMultimedia) { ComPtr<IMMDevice> d; return SUCCEEDED(g_enum->GetDefaultAudioEndpoint(f, r, &d)) ? idOf(d.Get()) : wstring(); }

wstring exePath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid); if (!h) return L"";
    wchar_t b[1024]; DWORD n = 1024; wstring r; if (QueryFullProcessImageNameW(h, 0, b, &n)) r = b;
    CloseHandle(h); return r;
}
wstring exeName(const wstring& path) {
    auto it = g_names.find(path); if (it != g_names.end()) return it->second;
    wstring r; DWORD z, n = audio::localFile(path) ? GetFileVersionInfoSizeW(path.c_str(), &z) : 0;
    if (n && n < 8 << 20) {
        std::vector<BYTE> b(n); struct Lang { WORD l, c; } *tr = nullptr; UINT len = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, n, b.data()) && VerQueryValueW(b.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) && tr && len >= 4) {
            wchar_t q[80]; swprintf(q, 80, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->l, tr->c);
            wchar_t* s = nullptr; len = 0; if (VerQueryValueW(b.data(), q, (void**)&s, &len) && s && len > 1) r.assign(s, wcsnlen(s, std::min<UINT>(len, 128)));
        }
    }
    while (!r.empty() && r.back() == L' ') r.pop_back();
    if (r.empty()) { r = stem(path); if (r.size() > 4 && lower(r.substr(r.size() - 4)) == L".exe") r.resize(r.size() - 4); }
    return g_names[path] = r;
}

const wchar_t* kIdPre = L"\\\\?\\SWD#MMDEVAPI#";
const wchar_t* kIdPost = L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
bool getRoute(DWORD pid, wstring& r) {             // "" = follows the main device
    HSTRING h = nullptr; r.clear();
    if (!g_routing || FAILED(g_routing->GetDevice(pid, eRender, eMultimedia, &h))) return false;
    if (h) {
        r = WindowsGetStringRawBuffer(h, nullptr); WindowsDeleteString(h);
        size_t a = r.find(L"MMDEVAPI#"), b = r.rfind(L"#{");
        r = a != wstring::npos && b != wstring::npos && b > a + 9 ? lower(r.substr(a + 9, b - a - 9)) : L"";
    }
    return true;
}
bool setRoute(DWORD pid, const wstring& id) {      // true only when Windows confirms it
    if (!g_routing) return false;
    HSTRING h = nullptr; wstring f = kIdPre + id + kIdPost;
    if (!id.empty() && FAILED(WindowsCreateString(f.c_str(), (UINT32)f.size(), &h))) return false;
    HRESULT a = g_routing->SetDevice(pid, eRender, eConsole, h), b = g_routing->SetDevice(pid, eRender, eMultimedia, h);
    WindowsDeleteString(h); wstring now;
    return SUCCEEDED(a) && SUCCEEDED(b) && getRoute(pid, now) && now == lower(id);
}

void listDevices(EDataFlow flow, std::vector<Device>& v, bool open) {
    ComPtr<IMMDeviceCollection> c; UINT n = 0; v.clear();
    if (FAILED(g_enum->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &c))) return;
    c->GetCount(&n); wstring def = defId(flow);
    for (UINT i = 0; i < n; i++) {
        Device d; if (FAILED(c->Item(i, &d.dev))) continue;
        d.id = idOf(d.dev.Get()); if (d.id.empty()) continue;
        d.def = d.id == def; d.parking = g_cfg.parks.count(d.id) != 0;
        ComPtr<IPropertyStore> ps; if (FAILED(d.dev->OpenPropertyStore(STGM_READ, &ps))) continue;
        PROPVARIANT pv; PropVariantInit(&pv); d.form = UnknownFormFactor;
        if (SUCCEEDED(ps->GetValue(kFormFactor, &pv)) && pv.vt == VT_UI4) d.form = (int)pv.ulVal;
        PropVariantClear(&pv);
        wstring desc = prop(ps.Get(), PKEY_Device_DeviceDesc), itf = prop(ps.Get(), PKEY_DeviceInterface_FriendlyName);
        // A TV or monitor has its own name in the description, a USB device in the interface name.
        d.name = d.form == DigitalAudioDisplayDevice || d.form == SPDIF || itf.empty() ? desc : itf;
        if (d.name.empty()) d.name = L"Audio device";
        d.icon = flow == eCapture ? ICON_MIC : d.form == DigitalAudioDisplayDevice ? ICON_TV : d.form == Headphones || d.form == Headset ? ICON_HEADPHONES : ICON_SPEAKER;
        auto it = g_cfg.devs.find(d.id);
        if (it != g_cfg.devs.end()) { if (!it->second.alias.empty()) d.name = it->second.alias; d.hidden = it->second.hidden; if (it->second.icon) d.icon = it->second.icon; }
        if (open) d.dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &d.ev);
        v.push_back(std::move(d));
    }
}

void setVol(Session& s, float v) { if (SUCCEEDED(s.vol->SetMasterVolume(v, &kCtx))) { auto it = g_known.find(s.id); if (it != g_known.end()) it->second = v; } }
float ownVol(const AppCfg& c) { return c.vol < 0 ? 1.0f : std::min(c.vol, 1.0f); }      // the part of the slider that is plain Windows volume

bool cfgNeedsWatch() {
    for (auto& [k, a] : g_cfg.apps) if (a.eq || a.vol > 1 || a.parked || a.pendRoute || a.pendVol || a.settle) return true;
    return !g_cfg.parks.empty();
}

std::shared_ptr<EngineParams>& params(const wstring& key) { auto& p = g_params[key]; if (!p) p = std::make_shared<EngineParams>(); return p; }

struct Proc { DWORD pid, parent; wstring exe; };
std::vector<Proc> processes() {
    std::vector<Proc> v; HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); PROCESSENTRY32W e{ sizeof e };
    if (h == INVALID_HANDLE_VALUE) return v;
    for (BOOL ok = Process32FirstW(h, &e); ok; ok = Process32NextW(h, &e)) v.push_back({ e.th32ProcessID, e.th32ParentProcessID, lower(e.szExeFile) });
    CloseHandle(h); return v;
}

void dropEngine(std::map<DWORD, Slot>::iterator& it) { it->second.e.reset(); if (it->second.proc) CloseHandle(it->second.proc); it = g_engines.erase(it); }
void dropEngines(const wstring& ofKey) { for (auto it = g_engines.begin(); it != g_engines.end();) { HANDLE h = it->second.proc; wchar_t b[1024]; DWORD n = 1024; if (ofKey.empty() || (h && QueryFullProcessImageNameW(h, 0, b, &n) && keyOf(b) == ofKey) || WaitForSingleObject(h, 0) == WAIT_OBJECT_0) dropEngine(it); else ++it; } }

// ------------------------------------------------------------------ parking
// An app with EQ is sent to an output nobody uses, which we mute. g_cfg remembers it on disk first, and
// forgets it only after Windows has confirmed the app is back where the user wants it.
bool muteDevice(const wstring& id, bool m, bool* was = nullptr) {
    ComPtr<IMMDevice> d; ComPtr<IMMEndpoint> ep; EDataFlow flow = eCapture; ComPtr<IAudioEndpointVolume> ev; BOOL old = FALSE, now = FALSE; DWORD st = 0;
    if (FAILED(g_enum->GetDevice(id.c_str(), &d)) || FAILED(d.As(&ep)) || FAILED(ep->GetDataFlow(&flow)) || flow != eRender) return false;      // never touch a microphone
    if (FAILED(d->GetState(&st)) || st != DEVICE_STATE_ACTIVE || FAILED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &ev)) || FAILED(ev->GetMute(&old))) return false;
    if (was) { *was = old != 0; return true; }
    if ((old != 0) != m) ev->SetMute(m, &kCtx);
    return SUCCEEDED(ev->GetMute(&now)) && (now != 0) == m;
}

// Tells us when someone unmutes the parking output, or the app would be heard there as well.
class ParkWatch : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IAudioEndpointVolumeCallback> {
public:
    STDMETHOD(OnNotify)(PAUDIO_VOLUME_NOTIFICATION_DATA d) { if (d && !d->bMuted && d->guidEventContext != kCtx) PostMessageW(g_wnd, WM_REFRESH, 0, 0); return S_OK; }
};
ComPtr<ParkWatch> g_watch; ComPtr<IAudioEndpointVolume> g_watched; wstring g_watchedId;
void watchPark(const wstring& id) {
    if (id == g_watchedId) return;
    if (g_watched) g_watched->UnregisterControlChangeNotify(g_watch.Get());
    g_watched.Reset(); g_watchedId.clear(); if (id.empty() || !g_wnd) return;
    ComPtr<IMMDevice> d; if (!g_watch) g_watch = Make<ParkWatch>();
    if (g_watch && SUCCEEDED(g_enum->GetDevice(id.c_str(), &d)) && SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &g_watched)) && SUCCEEDED(g_watched->RegisterControlChangeNotify(g_watch.Get()))) g_watchedId = id; else g_watched.Reset();
}

// Every app session on every output: fn(output, control, volume, process, state). False if Windows could not list them all.
bool eachSession(const std::function<void(const wstring&, IAudioSessionControl*, ISimpleAudioVolume*, DWORD, AudioSessionState)>& fn, const wstring& only = L"") {
    ComPtr<IMMDeviceCollection> c; UINT n = 0; bool all = true; if (FAILED(g_enum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c)) || FAILED(c->GetCount(&n))) return false;
    for (UINT i = 0; i < n; i++) {
        ComPtr<IMMDevice> d; ComPtr<IAudioSessionManager2> m; ComPtr<IAudioSessionEnumerator> se; int k = 0;
        if (FAILED(c->Item(i, &d))) { all = false; continue; }
        const wstring id = idOf(d.Get()); if (!only.empty() && id != only) continue;
        if (FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &m)) || FAILED(m->GetSessionEnumerator(&se)) || FAILED(se->GetCount(&k))) { all = false; continue; }
        for (int j = 0; j < k; j++) {
            ComPtr<IAudioSessionControl> sc; ComPtr<IAudioSessionControl2> s2; ComPtr<ISimpleAudioVolume> v; DWORD pid = 0; AudioSessionState st;
            if (FAILED(se->GetSession(j, &sc)) || FAILED(sc.As(&s2)) || FAILED(sc.As(&v)) || FAILED(sc->GetState(&st))) { all = false; continue; }
            if (st == AudioSessionStateExpired || s2->IsSystemSoundsSession() == S_OK || FAILED(s2->GetProcessId(&pid)) || !pid) continue;
            fn(id, sc.Get(), v.Get(), pid, st);
        }
    }
    return all;
}

// Is one of our apps still playing on this output although it belongs somewhere else? Then it must stay muted.
bool stillLeaving(const wstring& id) {
    bool busy = false; const wstring def = defId(eRender);
    bool all = eachSession([&](const wstring&, IAudioSessionControl*, ISimpleAudioVolume*, DWORD pid, AudioSessionState st) {
        if (st != AudioSessionStateActive || pid == GetCurrentProcessId()) return;
        auto it = g_cfg.apps.find(keyOf(exePath(pid))); if (it == g_cfg.apps.end()) return;
        wstring r; if (it->second.parked || !getRoute(pid, r) || (r.empty() ? def : r) != id) busy = true;
    }, id);
    return busy || !all;
}
enum { MUTE_DONE, MUTE_BUSY, MUTE_UNPLUGGED };
// Give outputs back as we found them. An unplugged one keeps its note until it returns, one that is still in use stays muted.
int releaseParks(const wstring& except, bool& changed) {
    int left = MUTE_DONE;
    for (auto it = g_cfg.parks.begin(); it != g_cfg.parks.end();) {
        if (it->first == except) { ++it; continue; }
        ComPtr<IMMDevice> d; DWORD st = 0; const bool here = SUCCEEDED(g_enum->GetDevice(it->first.c_str(), &d)) && SUCCEEDED(d->GetState(&st)) && st == DEVICE_STATE_ACTIVE;
        if (here && !stillLeaving(it->first) && muteDevice(it->first, it->second)) { it = g_cfg.parks.erase(it); changed = true; continue; }
        if (here) left = MUTE_BUSY; else if (left == MUTE_DONE) left = MUTE_UNPLUGGED;
        ++it;
    }
    return left;
}

void settleLoad() { g_settle.clear(); for (auto& [k, c] : g_cfg.apps) if (c.settle) g_settle.insert(k); }
void settleDone(const wstring& key) { g_settle.erase(key); g_touched.erase(key); auto it = g_cfg.apps.find(key); if (it != g_cfg.apps.end()) it->second.settle = it->second.pendVol = false; }

// Set the user's volume on every session these apps have outside the parking outputs. Reports the apps that are playing there, confirmed.
std::set<wstring> applyVolumes(const std::set<wstring>& keys) {
    std::set<wstring> done; if (keys.empty()) return done;
    eachSession([&](const wstring& dev, IAudioSessionControl*, ISimpleAudioVolume* v, DWORD pid, AudioSessionState st) {
        if (g_cfg.parks.count(dev)) return;
        wstring key = keyOf(exePath(pid)); auto it = g_cfg.apps.find(key); if (it == g_cfg.apps.end() || !keys.count(key)) return;
        const float want = ownVol(it->second); float now = -1;
        if (FAILED(v->SetMasterVolume(want, &kCtx)) || FAILED(v->GetMasterVolume(&now)) || fabsf(now - want) >= .01f) return;
        g_touched.insert(key); if (st == AudioSessionStateActive) done.insert(key);
    });
    return done;
}
void settle(int ms) {                              // right after a move: catch the new session as it starts
    for (ULONGLONG t0 = GetTickCount64(); !g_settle.empty();) {
        for (auto& k : applyVolumes(g_settle)) settleDone(k);
        if (g_settle.empty() || GetTickCount64() - t0 >= (ULONGLONG)ms) break;
        Sleep(10);
    }
}

// The app may have been turned down in Windows' own mixer a moment ago. Never put back something louder than what is playing.
void noteQuieter(const wstring& key, AppCfg& c) {
    float v = -1; bool act = false;
    eachSession([&](const wstring& dev, IAudioSessionControl*, ISimpleAudioVolume* vol, DWORD pid, AudioSessionState st) {
        wstring r; float x = 0; if (!g_cfg.parks.count(dev) || keyOf(exePath(pid)) != key || !getRoute(pid, r) || r != dev || FAILED(vol->GetMasterVolume(&x))) return;
        const bool a = st == AudioSessionStateActive; if (v < 0 || (a && !act) || (a == act && x < v)) { v = x; act = a; }
    });
    if (v >= 0 && v < ownVol(c) - .004f) c.vol = v;
}

bool unpark(const wstring& key, AppCfg& c) {
    std::map<wstring, bool> exes; const wstring exe = lower(stem(c.path));      // Windows remembers this per program file
    noteQuieter(key, c); if (c.vol >= 0) applyVolumes({ key });
    for (auto& p : processes()) if (p.exe == exe) { wstring path = exePath(p.pid); if (keyOf(path) == key) { bool ok = setRoute(p.pid, c.route); exes[path] |= ok; } }
    if (exes.empty()) return false;                // not running: Windows only takes this for a running app, so the note stays
    for (auto& [k, ok] : exes) if (!ok) return false;
    c.parked = false; g_parkedAt.erase(key); if (c.vol >= 0) { c.pendVol = c.settle = true; g_settle.insert(key); g_settleAt = GetTickCount64(); }
    return true;
}
bool parkUsable(const Device& d) {
    using namespace audio;
    if (d.icon == ICON_HEADPHONES || d.form == Headphones || d.form == Headset || d.form == Handset || g_unclear.count(d.id)) return false;      // nobody's headphones
    for (ERole r : { eConsole, eMultimedia, eCommunications }) if (defId(eRender, r) == d.id) return false;
    for (auto& [k, a] : g_cfg.apps) if ((a.parked || a.pendRoute) && a.route == d.id) return false;
    for (auto& a : apps) {
        auto c = g_cfg.apps.find(a.key); if (c != g_cfg.apps.end() && c->second.parked) continue;
        if (a.route == d.id) return false;
        for (auto& s : a.s) if (s.dev == d.id && s.st == AudioSessionStateActive) return false;
    }
    return true;
}
bool ensurePark() {
    using namespace audio;
    const Device* pick = nullptr; int best = -99;
    for (auto& d : outs) if (parkUsable(d)) {
        int s = (d.form == SPDIF || d.form == LineLevel ? 3 : d.form == DigitalAudioDisplayDevice ? 1 : 0) + (d.hidden ? 4 : 0) - (d.id == g_cfg.prevOut ? 6 : 0) + (d.id == g_park ? 100 : g_cfg.parks.count(d.id) ? 50 : 0) + (d.id == g_cfg.set.spare ? 1000 : 0);
        if (s > best) { best = s; pick = &d; }
    }
    if (!pick) return false;
    if (g_park != pick->id) { if (!g_park.empty()) g_moving = GetTickCount64(); g_park = pick->id; g_parkedAt.clear(); }
    if (!g_cfg.parks.count(g_park)) {
        bool was = false; if (!muteDevice(g_park, true, &was)) return false;
        g_cfg.parks[g_park] = was; if (!g_cfg.save()) { g_cfg.parks.erase(g_park); return false; }          // on disk before we mute it
    }
    if (!muteDevice(g_park, true)) return false;
    watchPark(g_park); return true;
}

bool gaveUp(const wstring& key) { auto it = g_fails.find(key); return it != g_fails.end() && it->second.n >= 4 && GetTickCount64() - it->second.at < 60000; }
void fail(const wstring& key, int n) { auto& f = g_fails[key]; ULONGLONG now = GetTickCount64(); if (now - f.at > 30000) f.n = 0; f.n += n; f.at = now; }
bool wantsEngine(const wstring& key, const AppCfg& c) {
    if (key == L":system" || gaveUp(key)) return false;
    return c.eq || c.vol > 1 || (audio::panelOpen && c.parked);     // while the panel is open keep it, so sliding past 100 % has no gap
}

// Parked app: keep its Windows volume and our slider the same. A session counts as the user's wish only if its own
// volume moved since we last set it. While the app is playing, only what can be heard counts, and if several moved
// at once the quietest wins. All the others are then brought in line.
void adopt(App& a, AppCfg& c) {
    bool playing = false; float wish[2] = { -1, -1 };              // quietest change among idle and among playing sessions
    for (auto& s : a.s) {
        float v = 0; AudioSessionState st = s.st; if (s.dev != g_park) continue;
        s.ctl->GetState(&st); const bool on = st == AudioSessionStateActive; playing |= on;
        auto k = g_known.find(s.id); if (k == g_known.end() || FAILED(s.vol->GetMasterVolume(&v)) || fabsf(v - k->second) < .004f) continue;
        if (wish[on] < 0 || v < wish[on]) wish[on] = v;
    }
    const float v = wish[playing];
    if (v >= 0 && fabsf(v - ownVol(c)) >= .004f) { const bool down = v < ownVol(c); c.vol = v; audio::pushEq(a.key); if (down) g_cfg.save(); else SetTimer(g_wnd, 4, 1000, nullptr); }
    const float want = ownVol(c);
    for (auto& s : a.s) {
        float x = 0; if (s.dev != g_park || FAILED(s.vol->GetMasterVolume(&x))) continue;
        if (fabsf(x - want) >= .004f) { setVol(s, want); if (FAILED(s.vol->GetMasterVolume(&x)) || fabsf(x - want) >= .01f) continue; }
        g_known[s.id] = x;
    }
}

bool inside0(App* a) {                             // were we opened from this app?
    std::map<DWORD, DWORD> par; for (auto& p : processes()) par[p.pid] = p.parent;
    DWORD p = GetCurrentProcessId(); for (int i = 0; i < 32; i++) { for (auto& s : a->s) if (s.pid && s.pid == p) return true; auto it = par.find(p); if (it == par.end() || !it->second || it->second == p) break; p = it->second; }
    return false;
}

void reconcile() {
    using namespace audio;
    bool dirty = false, again = false; const ULONGLONG now = GetTickCount64();
    auto find = [](const wstring& key) -> App* { for (auto& a : audio::apps) if (a.key == key) return &a; return nullptr; };

    for (auto it = g_engines.begin(); it != g_engines.end();) {
        if (it->second.e->state == 2) { wchar_t b[1024]; DWORD n = 1024; if (QueryFullProcessImageNameW(it->second.proc, 0, b, &n)) fail(keyOf(b), 1); dropEngine(it); } else ++it;
    }
    std::vector<App*> run;
    for (auto& [key, c] : g_cfg.apps) {
        App* a = find(key); if (a) a->note.clear();
        if (wantsEngine(key, c)) { if (a && a->live()) run.push_back(a); continue; }
        if (a && gaveUp(key) && (c.eq || c.vol > 1)) a->note = inside0(a) ? L"Quit ToneDock and open it from its folder to EQ this app" : L"This app does not allow EQ";
        if (c.parked) { dropEngines(key); if (unpark(key, c)) dirty = true; }
    }
    const bool can = run.empty() || (guardReady() && ensurePark());
    if (!can) { for (App* a : run) { a->note = L"EQ needs a second sound output that is not in use"; AppCfg& c = g_cfg.apps[a->key]; if (c.parked) { dropEngines(a->key); if (unpark(a->key, c)) dirty = true; } } run.clear(); }

    std::vector<App*> parked;
    for (App* a : run) {
        AppCfg& c = g_cfg.apps[a->key]; std::set<DWORD> pids; for (auto& s : a->s) pids.insert(s.pid);
        if (!g_parkedAt.count(a->key)) for (auto& s : a->s) g_known.erase(s.id);
        if (!g_parkedAt.count(a->key) && !c.pendVol) {       // the volume it has right now counts, not what we saved some other day
            const bool was = c.parked; float v = -1, x = 0; bool act = false;
            auto counts = [&](Session& s) { wstring r; return was ? getRoute(s.pid, r) && r == s.dev : !g_cfg.parks.count(s.dev); };
            for (auto& s : a->s) if (counts(s) && SUCCEEDED(s.vol->GetMasterVolume(&x)) && (v < 0 || (s.st == AudioSessionStateActive && !act))) { v = x; act = s.st == AudioSessionStateActive; }
            if (c.vol < 0) c.vol = v < 0 ? 1 : v;
            else if (v >= 0 && (was ? v < ownVol(c) : c.vol <= 1 || v < .995f)) c.vol = v;
        }
        if (!c.parked) {
            wstring home; if (!getRoute(*pids.begin(), home)) { a->note = L"Windows does not allow moving this app"; continue; }
            if (!c.pendRoute) c.route = g_cfg.parks.count(home) ? L"" : home; c.parked = true; c.pendRoute = false;
            if (!repairAtLogon(true) || !g_cfg.save()) { c.parked = false; a->note = L"Could not save settings, so EQ stays off"; continue; }     // on disk before we touch the app
        }
        bool ok = true, moved = false;
        for (DWORD p : pids) {
            wstring r; if (!getRoute(p, r)) { ok = false; continue; }
            if (r == g_park) continue;
            if (g_parkedAt.count(a->key) && !moved) { c.route = g_cfg.parks.count(r) ? L"" : r; dirty = true; }       // changed in Windows' settings meanwhile: respect that
            ok &= setRoute(p, g_park); moved = true;
        }
        a->route = c.route;
        if (!ok) { fail(a->key, 4); dropEngines(a->key); unpark(a->key, c); a->note = L"Windows does not allow moving this app"; dirty = true; continue; }
        if (moved || !g_parkedAt.count(a->key)) g_parkedAt[a->key] = now;
        adopt(*a, c);
        pushEq(a->key); parked.push_back(a);
    }

    // Which processes to capture. A capture contains child processes too, whatever device they play on.
    struct Want { App* a; std::vector<ComPtr<ISimpleAudioVolume>> vols; std::vector<wstring> ids; };
    std::map<DWORD, Want> want; std::map<DWORD, DWORD> par;
    if (!parked.empty()) for (auto& p : processes()) par[p.pid] = p.parent;
    auto inside = [&](DWORD p, DWORD top) { for (int i = 0; i < 256; i++) { if (p == top) return true; auto it = par.find(p); if (it == par.end() || !it->second || it->second == p) return false; p = it->second; } return true; };
    const bool blind = !parked.empty() && !par.count(GetCurrentProcessId());      // no process list, no way to rule out hearing ourselves
    for (App* a : parked) {
        bool on = false, off = false;
        for (auto& s : a->s) if (s.st == AudioSessionStateActive && s.pid) {
            if (s.dev != g_park) { off = true; continue; }
            on = true; auto& w = want[s.pid]; w.a = a; w.vols.push_back(s.vol); w.ids.push_back(s.id);
        }
        if (off && !on) { if (now - g_parkedAt[a->key] > 2500) a->note = L"Restart the app to hear the EQ"; else again = true; }   // still plays normally until then
    }
    std::set<wstring> bad;
    for (auto& [pid, w] : want) for (auto& a : apps) for (auto& s : a.s)
        if (s.st == AudioSessionStateActive && s.dev != g_park && s.pid && inside(s.pid, pid)) bad.insert(w.a->key);          // would be heard twice
    for (auto it = want.begin(); it != want.end();) {
        bool drop = false; const wstring key = it->second.a->key;
        if (blind || inside(GetCurrentProcessId(), it->first)) {              // ToneDock was opened from this app: its capture would contain our own output and feed back
            fail(key, 4); dropEngines(key); unpark(key, g_cfg.apps[key]); it->second.a->note = L"Quit ToneDock and open it from its folder to EQ this app"; dirty = true; it = want.erase(it); continue;
        }
        if (bad.count(key)) {
            drop = true; if (now - g_parkedAt[key] > 2500) { fail(key, 4); dropEngines(key); AppCfg& c = g_cfg.apps[key]; unpark(key, c); it->second.a->note = L"This app plays on two outputs, EQ is not possible"; dirty = true; } else again = true;
        }
        else for (auto& [q, w2] : want) if (q != it->first && inside(it->first, q) && !bad.count(w2.a->key)) {                     // the parent's capture already has it
            w2.vols.insert(w2.vols.end(), it->second.vols.begin(), it->second.vols.end()); w2.ids.insert(w2.ids.end(), it->second.ids.begin(), it->second.ids.end()); drop = true; if (w2.a->key != key) it->second.a->note = L"Started by " + w2.a->name + L", which sets its EQ"; break;
        }
        it = drop ? want.erase(it) : std::next(it);
    }
    const wstring def = defId(eRender);
    auto target = [&](App* a) { for (auto& d : outs) if (d.id == a->route && d.id != g_park) return d.id; return def; };
    for (auto& [pid, w] : want) std::sort(w.ids.begin(), w.ids.end());
    auto joined = [](const std::vector<wstring>& v) { wstring r; for (auto& x : v) r += x + L"\n"; return r; };
    for (auto it = g_engines.begin(); it != g_engines.end();) {
        auto w = want.find(it->first);
        if (w == want.end() || it->second.e->dev != target(w->second.a) || it->second.e->ids != joined(w->second.ids)) dropEngine(it); else ++it;
    }
    for (auto& [pid, w] : want) if (!g_engines.count(pid)) {
        wstring to = target(w.a); HANDLE h = to.empty() || to == g_park ? nullptr : OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) { const wstring key = w.a->key; fail(key, 4); unpark(key, g_cfg.apps[key]); w.a->note = L"This app does not allow EQ"; dirty = true; continue; }      // never leave it muted without a player
        Slot& s = g_engines[pid]; s.proc = h; s.e = std::make_unique<Engine>(); s.e->ids = joined(w.ids); s.e->start(pid, to, params(w.a->key), w.vols, g_wnd);
    }
    // Outputs we no longer need, but not while a parked app is still on its way out of one.
    int left = MUTE_DONE;
    if (parked.empty()) { watchPark(L""); g_park.clear(); g_moving = 0; left = releaseParks(L"", dirty); }
    else if (g_cfg.parks.size() > 1) {
        std::vector<App*> late; for (App* a : parked) { bool on = false; for (auto& s : a->s) on |= s.st == AudioSessionStateActive && s.dev != g_park && g_cfg.parks.count(s.dev); if (on) late.push_back(a); }
        if (!late.empty() && now - g_moving >= 2500) for (App* a : late) { fail(a->key, 4); dropEngines(a->key); unpark(a->key, g_cfg.apps[a->key]); a->note = L"Restart the app to use the EQ again"; dirty = true; }    // will not move: give up its EQ, never play it twice
        if (late.empty() || now - g_moving >= 2500) left = releaseParks(g_park, dirty); else again = true;
    }
    if (left == MUTE_BUSY) again = true;
    if (!g_settle.empty()) { const bool fresh = now - g_settleAt < 3000; const size_t n = g_settle.size(); settle(fresh ? 150 : 0); dirty |= g_settle.size() != n; if (!g_settle.empty() && fresh) again = true; }     // later on, Windows tells us when the app plays
    if (!g_cfg.anyParked() && g_cfg.parks.empty() && g_settle.empty()) repairAtLogon(false);
    if (again) SetTimer(g_wnd, 2, g_cfg.parks.size() > 1 && left != MUTE_BUSY ? 150 : 700, nullptr);
    if (dirty) g_cfg.save();
}
}

namespace audio {
std::vector<Device> outs, ins;
std::vector<App> apps;
bool panelOpen = false;

bool localFile(const wstring& p) {                 // never let a path make Windows reach out over the network
    if (p.size() < 4 || p[1] != L':' || p[2] != L'\\') return false;
    const wchar_t root[] = { p[0], L':', L'\\', 0 }; UINT t = GetDriveTypeW(root); return t == DRIVE_FIXED || t == DRIVE_REMOVABLE;
}

bool init(HWND notify) {
    g_wnd = notify;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&g_enum)))) return false;
    CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&g_policy));
    HSTRING cn = nullptr; const wchar_t nm[] = L"Windows.Media.Internal.AudioPolicyConfig";
    if (SUCCEEDED(WindowsCreateString(nm, ARRAYSIZE(nm) - 1, &cn))) { RoGetActivationFactory(cn, IID_PPV_ARGS(&g_routing)); WindowsDeleteString(cn); }
    g_events = Make<Events>(); if (!g_events) return false;
    if (notify) g_enum->RegisterEndpointNotificationCallback(g_events.Get());
    return true;
}

static void unhook() { for (auto& s : g_hooked) s.ctl->UnregisterAudioSessionNotification(g_events.Get()); g_hooked.clear(); }
static void dropManagers() { for (auto& [k, m] : g_mgrs) if (m.reg) m.mgr->UnregisterSessionNotification(g_events.Get()); g_mgrs.clear(); }

static bool g_open = true;                         // is an app we wait for open right now?
int repair() {
    bool dirty = false; settleLoad();
    if (g_cfg.parks.empty() && (g_cfg.anyParked() || !g_settle.empty())) {       // only apps left, and none of them open: nothing to do yet
        bool work = false; std::set<wstring> open; for (auto& p : processes()) open.insert(p.exe);
        for (auto& [k, c] : g_cfg.apps) if (c.parked || c.settle) work |= open.count(lower(stem(c.path))) || g_touched.count(k);
        g_open = work;
        if (!work) {
            // An app that was uninstalled will never open again. Windows keeps its choice per program file, so there is nothing left to undo.
            static std::map<wstring, int> missing; bool gone = false;
            for (auto& [k, c] : g_cfg.apps) if ((c.parked || c.settle) && localFile(c.path)) {
                SetLastError(0); const bool no = GetFileAttributesW(c.path.c_str()) == INVALID_FILE_ATTRIBUTES && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
                if (!no) missing.erase(k); else if (++missing[k] >= 60) { c.parked = false; settleDone(k); gone = true; }      // missing for two minutes, so not just being updated
            }
            if (gone && !g_cfg.save()) return REPAIR_WAIT;
            return g_cfg.anyParked() || !g_settle.empty() ? REPAIR_WAIT : REPAIR_DONE;
        }
    } else g_open = true;
    for (auto& [k, c] : g_cfg.apps) if (c.parked && unpark(k, c)) dirty = true;
    if (!g_settle.empty()) { const size_t n = g_settle.size(); settle(dirty ? 1000 : 0); dirty |= g_settle.size() != n; }
    for (auto& k : std::set<wstring>(g_settle)) if (g_touched.count(k)) {        // closed again, but Windows has the right volume for it now
        bool runs = false; wstring exe = lower(stem(g_cfg.apps[k].path)); for (auto& p : processes()) runs |= p.exe == exe;
        if (!runs) { settleDone(k); dirty = true; }
    }
    int left = releaseParks(L"", dirty);
    if (dirty && !g_cfg.save()) return REPAIR_WAIT;
    if (g_cfg.anyParked() || !g_settle.empty() || left == MUTE_BUSY) return REPAIR_WAIT;
    return left == MUTE_UNPLUGGED ? REPAIR_LATER : REPAIR_DONE;
}
void shutdown() {
    if (!g_enum) return;
    g_enum->UnregisterEndpointNotificationCallback(g_events.Get());
    watchPark(L""); dropEngines(L""); unhook(); apps.clear(); dropManagers();
    repairAtLogon(repair() != REPAIR_DONE);                      // an app that is not running right now is handled by the guard, or at the next logon
}

void refresh(bool open) {
    g_pending = false; panelOpen = open; settleLoad();
    listDevices(eRender, outs, open); listDevices(eCapture, ins, open);
    if (!open && !cfgNeedsWatch() && g_engines.empty()) {                       // nothing to look after: hold nothing
        trim(); return;
    }
    for (auto it = g_mgrs.begin(); it != g_mgrs.end();) {                       // forget unplugged devices
        bool there = std::any_of(outs.begin(), outs.end(), [&](Device& d) { return d.id == it->first; });
        if (!there) { if (it->second.reg) it->second.mgr->UnregisterSessionNotification(g_events.Get()); it = g_mgrs.erase(it); } else ++it;
    }
    std::vector<App> list; bool dirty = false; std::set<wstring> ids; g_unclear.clear();
    auto appFor = [&](const wstring& key) -> App& { for (auto& a : list) if (a.key == key) return a; list.emplace_back(); list.back().key = key; return list.back(); };
    std::map<DWORD, wstring> paths;

    for (auto& d : outs) {
        auto& w = g_mgrs[d.id]; ComPtr<IAudioSessionEnumerator> se; int n = 0;
        if (!w.mgr && FAILED(d.dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &w.mgr))) { g_unclear.insert(d.id); g_mgrs.erase(d.id); continue; }
        if (!w.reg) w.reg = SUCCEEDED(w.mgr->RegisterSessionNotification(g_events.Get()));
        if (FAILED(w.mgr->GetSessionEnumerator(&se)) || FAILED(se->GetCount(&n))) { g_unclear.insert(d.id); if (w.reg) w.mgr->UnregisterSessionNotification(g_events.Get()); g_mgrs.erase(d.id); SetTimer(g_wnd, 2, 2000, nullptr); continue; }   // sound service restarted: get a new one
        for (int i = 0; i < n; i++) {
            ComPtr<IAudioSessionControl> c; Session s; s.dev = d.id;
            if (FAILED(se->GetSession(i, &c)) || FAILED(c.As(&s.ctl)) || FAILED(c.As(&s.vol))) { g_unclear.insert(d.id); continue; }
            c.As(&s.meter);
            if (FAILED(c->GetState(&s.st))) { g_unclear.insert(d.id); continue; }
            if (s.st == AudioSessionStateExpired) continue;
            bool sys = s.ctl->IsSystemSoundsSession() == S_OK;
            if (sys && !g_cfg.set.sysSounds) { if (s.st == AudioSessionStateActive) g_unclear.insert(d.id); continue; }
            s.ctl->GetProcessId(&s.pid);
            if (s.pid == GetCurrentProcessId()) continue;
            if (!sys && !paths.count(s.pid)) paths[s.pid] = exePath(s.pid);
            wstring path = sys ? L"" : paths[s.pid];
            if (!sys && path.empty()) { if (s.st == AudioSessionStateActive) g_unclear.insert(d.id); continue; }
            LPWSTR sid = nullptr; if (SUCCEEDED(s.ctl->GetSessionInstanceIdentifier(&sid)) && sid) s.id = sid; else s.id = d.id + std::to_wstring(s.pid) + L"/" + std::to_wstring(i); CoTaskMemFree(sid); ids.insert(s.id);
            App& a = appFor(sys ? L":system" : keyOf(path));
            a.sys = sys;
            if (a.path.empty() && !sys) { a.path = path; a.name = exeName(path); }
            if (sys) a.name = L"System Sounds";
            a.s.push_back(std::move(s));
        }
    }
    for (auto& a : list) {
        auto it = g_cfg.apps.find(a.key);
        if (!a.sys) getRoute(a.s[0].pid, a.route);
        if (it == g_cfg.apps.end()) continue;
        AppCfg& c = it->second; a.star = c.star;
        if (!a.sys && c.path != a.path) { c.path = a.path; c.name = a.name; dirty = true; }
        if (c.parked) a.route = c.route;
        else if (c.pendRoute) { bool ok = true; std::set<DWORD> done; for (auto& s : a.s) if (done.insert(s.pid).second) ok &= setRoute(s.pid, c.route); if (ok) { a.route = c.route; c.pendRoute = false; dirty = true; } }
        if (c.pendVol) {
            bool set = false; for (auto& s : a.s) { if (!c.parked && g_cfg.parks.count(s.dev)) continue; float v = -1; setVol(s, ownVol(c)); set |= s.st == AudioSessionStateActive && SUCCEEDED(s.vol->GetMasterVolume(&v)) && fabsf(v - ownVol(c)) < .01f; }
            if (set) { settleDone(a.key); dirty = true; }
        }
    }
    for (auto& [k, c] : g_cfg.apps) if (c.star && (g_cfg.set.sysSounds || k != L":system") && std::none_of(list.begin(), list.end(), [&](App& a) { return a.key == k; })) {   // starred but not running
        App a; a.key = k; a.name = c.name; a.path = c.path; a.star = true; a.sys = k == L":system"; a.route = c.pendRoute || c.parked ? c.route : L""; a.vol = c.vol < 0 ? 1 : c.vol; list.push_back(a);
    }
    std::stable_sort(list.begin(), list.end(), [](const App& x, const App& y) {
        auto rank = [](const App& a) { return a.star ? 0 : a.sys ? 2 : 1; };
        if (rank(x) != rank(y)) return rank(x) < rank(y);
        return CompareStringOrdinal(x.name.c_str(), -1, y.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    unhook(); apps = std::move(list);
    if (cfgNeedsWatch()) for (auto& a : apps) for (auto& s : a.s) if (SUCCEEDED(s.ctl->RegisterAudioSessionNotification(g_events.Get()))) g_hooked.push_back(s);
    if (dirty) g_cfg.save();
    reconcile(); for (auto it = g_known.begin(); it != g_known.end();) it = ids.count(it->first) ? std::next(it) : g_known.erase(it);
    for (auto& d : outs) d.parking = g_cfg.parks.count(d.id) != 0;
    if (open) poll();
}

void trim() {
    for (auto* v : { &outs, &ins }) for (auto& d : *v) d.ev.Reset();
    if (cfgNeedsWatch() || !g_engines.empty()) return;
    unhook(); apps.clear(); dropManagers(); g_params.clear(); g_known.clear(); g_names.clear();
}

void poll() {
    for (auto* v : { &outs, &ins }) for (auto& d : *v) if (d.ev) { BOOL m = FALSE; d.ev->GetMasterVolumeLevelScalar(&d.vol); d.ev->GetMute(&m); d.mute = m != 0; }
    for (auto& a : apps) {
        if (!a.live()) continue;
        auto it = g_cfg.apps.find(a.key); const bool has = it != g_cfg.apps.end();
        Session* s = &a.s[0]; for (auto& x : a.s) if (x.st == AudioSessionStateActive) { s = &x; break; }      // the one that is really playing
        float v = a.vol; BOOL m = FALSE; s->vol->GetMute(&m); a.mute = m != 0;
        if (has && it->second.parked) a.vol = it->second.vol;
        else if (SUCCEEDED(s->vol->GetMasterVolume(&v))) { a.vol = v; if (has && !it->second.pendVol && it->second.vol <= 1) it->second.vol = v; }
        float pk = 0;
        for (auto& x : a.s) {
            auto e = g_engines.find(x.pid); float p = 0;
            if (e != g_engines.end()) p = e->second.e->peak; else if (x.meter) x.meter->GetPeakValue(&p);
            pk = std::max(pk, p);
        }
        a.peak = g_cfg.set.meters ? pk : 0;
    }
}

void checkVolumes() { for (auto& a : apps) { auto it = g_cfg.apps.find(a.key); if (it != g_cfg.apps.end() && it->second.parked) adopt(a, it->second); } }

AppCfg& cfgOf(App& a) {
    auto it = g_cfg.apps.find(a.key);
    if (it == g_cfg.apps.end()) { AppCfg c; c.name = a.name; c.path = a.path; c.vol = a.vol; it = g_cfg.apps.emplace(a.key, c).first; }
    return it->second;
}

void pushEq(const wstring& key) {
    auto it = g_cfg.apps.find(key); if (it == g_cfg.apps.end()) return;
    auto& p = params(key); p->eq = it->second.eq; p->gain = std::clamp(it->second.vol, 1.0f, MAX_VOL); p->cap = ownVol(it->second);
    for (int i = 0; i < BANDS; i++) p->db[i] = it->second.db[i];
}

void setDefault(const wstring& id) {
    if (!g_policy || id.empty()) return;
    for (auto& d : outs) if (d.def && d.id != id && std::any_of(outs.begin(), outs.end(), [&](Device& x) { return x.id == id; })) g_cfg.prevOut = d.id;
    // Calls follow along only if they were on the same device before. Someone who gave calls their own device keeps it.
    EDataFlow flow = std::any_of(ins.begin(), ins.end(), [&](Device& d) { return d.id == id; }) ? eCapture : eRender;
    const int how = g_cfg.set.calls; bool calls = how == 1 || (how == 0 && defId(flow, eCommunications) == defId(flow));
    for (ERole r : { eConsole, eMultimedia }) g_policy->SetDefaultEndpoint(id.c_str(), r);
    if (calls) g_policy->SetDefaultEndpoint(id.c_str(), eCommunications);
    g_cfg.save();
}

void swapOutput() {                                 // middle-click on the tray icon: back to the previous output
    refresh(panelOpen);
    for (auto& d : outs) if (d.id == g_cfg.prevOut && !d.def) { setDefault(wstring(d.id)); return; }
    for (auto& d : outs) if (!d.def && !d.hidden && !d.parking) { setDefault(wstring(d.id)); return; }
}

void setDevVol(Device& d, float v) { if (d.parking) return; d.vol = std::clamp(v, 0.0f, 1.0f); if (d.ev) { d.ev->SetMasterVolumeLevelScalar(d.vol, &kCtx); if (d.mute && d.vol > 0) setDevMute(d, false); } }
void setDevMute(Device& d, bool m) { if (d.parking) return; d.mute = m; if (d.ev) d.ev->SetMute(m, &kCtx); }

void setAppVol(App& a, float v) {
    if (a.sys) v = std::min(v, 1.0f);
    v = std::clamp(v, 0.0f, MAX_VOL); a.vol = v;
    auto it = g_cfg.apps.find(a.key);
    if (it == g_cfg.apps.end() && v <= 1) { for (auto& s : a.s) setVol(s, v); return; }     // plain Windows volume, nothing for us to remember
    AppCfg& c = cfgOf(a); const float old = ownVol(c); c.vol = v;
    if (!a.live()) { c.pendVol = true; return; }
    if (ownVol(c) >= old) pushEq(a.key);
    for (auto& s : a.s) setVol(s, ownVol(c));
    if (ownVol(c) < old) pushEq(a.key);
    if (v > 1 && !c.parked && wantsEngine(a.key, c)) reconcile();
}
void setAppMute(App& a, bool m) { a.mute = m; for (auto& s : a.s) s.vol->SetMute(m, &kCtx); }

void setAppRoute(App& a, const wstring& id) {
    a.route = id; auto it = g_cfg.apps.find(a.key);
    if (it != g_cfg.apps.end() && it->second.parked) { it->second.route = id; g_cfg.save(); reconcile(); return; }     // the app stays parked, its EQ output moves
    bool ok = a.live(); std::set<DWORD> done; for (auto& s : a.s) if (done.insert(s.pid).second) ok &= setRoute(s.pid, id);
    if (!ok) { AppCfg& c = cfgOf(a); c.route = id; c.pendRoute = true; g_cfg.save(); }
    else if (it != g_cfg.apps.end() && it->second.pendRoute) { it->second.pendRoute = false; g_cfg.save(); }
}

void resetApp(const wstring& key) {
    for (auto& a : apps) if (a.key == key) {
        AppCfg& c = cfgOf(a); c.eq = false; c.preset = L"Flat"; std::fill(c.db, c.db + BANDS, 0.f);
        setAppVol(a, 1); if (!a.sys) setAppRoute(a, L"");
        if (!c.star && !c.parked && !c.pendRoute && !c.pendVol) g_cfg.apps.erase(key);
        g_cfg.save(); return;
    }
}

const Device* defOut() { for (auto& d : outs) if (d.def) return &d; return nullptr; }
const Device* defIn() { for (auto& d : ins) if (d.def) return &d; return nullptr; }
bool settling() { return !g_settle.empty() && g_open; }
int engineCount() { return (int)g_engines.size(); }
}
