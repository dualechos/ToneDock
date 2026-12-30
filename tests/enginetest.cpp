// End-to-end test of the EQ engine. Usage:
//   enginetest.exe "<part of an output's name>"   Measures the engine on that output. It is muted first and put back after.
//   enginetest.exe --player [seconds] [two]       "two" adds a second, idle session. A very quiet tone (-66 dB) on the main device, to try the app itself with.
//   enginetest.exe --sessions [playing idle]      Lists the sessions of player and ToneDock, or sets the player's volumes (0 to 1).
// The tone player and the measuring part are two separate children: a capture of a process includes its children.
#include "../src/app.h"
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
using namespace Microsoft::WRL;
struct LoopP { DWORD pid; int mode; }; struct ActP { int type; LoopP p; };
class Done : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IActivateAudioInterfaceCompletionHandler> { public: HANDLE e = CreateEventW(0, 0, 0, 0); STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation*) { SetEvent(e); return S_OK; } };
static WAVEFORMATEX fmt() { WAVEFORMATEX f{}; f.wFormatTag = 3; f.nChannels = 2; f.nSamplesPerSec = 48000; f.wBitsPerSample = 32; f.nBlockAlign = 8; f.nAvgBytesPerSec = 384000; return f; }
static ComPtr<IMMDeviceEnumerator> en; static const double AMP = 0.02;
static ComPtr<IMMDevice> dev(const wchar_t* name) {
    ComPtr<IMMDeviceCollection> c; UINT n = 0; if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c))) return nullptr; c->GetCount(&n);
    for (UINT i = 0; i < n; i++) { ComPtr<IMMDevice> d; ComPtr<IPropertyStore> s; if (FAILED(c->Item(i, &d)) || FAILED(d->OpenPropertyStore(STGM_READ, &s))) continue; PROPVARIANT v; PropVariantInit(&v); s->GetValue(PKEY_Device_FriendlyName, &v); bool hit = v.vt == VT_LPWSTR && wcsstr(v.pwszVal, name); PropVariantClear(&v); if (hit) return d; }
    return nullptr;
}
static ComPtr<IAudioClient> activate(const wchar_t* path, PROPVARIANT* pv) { auto h = Make<Done>(); ComPtr<IActivateAudioInterfaceAsyncOperation> op; HRESULT hr = E_FAIL; ComPtr<IUnknown> u; ComPtr<IAudioClient> a; if (FAILED(ActivateAudioInterfaceAsync(path, __uuidof(IAudioClient), pv, h.Get(), &op)) || WaitForSingleObject(h->e, 3000) || FAILED(op->GetActivateResult(&hr, &u)) || FAILED(hr)) return nullptr; u.As(&a); return a; }
static void play(ComPtr<IAudioClient> a, HANDLE until, DWORD ms, HANDLE pause, double amp, int tones) {
    auto f = fmt(); ComPtr<IAudioRenderClient> r; UINT32 B = 0; if (!a || FAILED(a->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 1000000, 0, &f, 0)) || FAILED(a->GetService(IID_PPV_ARGS(&r))) || FAILED(a->GetBufferSize(&B))) return; double t = 0; a->Start(); bool paused = false;
    for (ULONGLONG t0 = GetTickCount64(); GetTickCount64() - t0 < ms && (!until || WaitForSingleObject(until, 0) == WAIT_TIMEOUT);) {
        bool want = pause && WaitForSingleObject(pause, 0) == WAIT_OBJECT_0; if (want != paused) { if (want) a->Stop(); else a->Start(); paused = want; }
        UINT32 p = 0; BYTE* b; if (FAILED(a->GetCurrentPadding(&p))) return; UINT32 n = B - p;
        if (n && !paused && SUCCEEDED(r->GetBuffer(n, &b))) { float* o = (float*)b; for (UINT32 i = 0; i < n; i++) { double s = 0; for (int q = 0; q < tones; q++) s += amp * sin(6.283185307179586 * (tones == 1 ? 440 : kFreq[q]) * t / 48000 + q); t++; o[2 * i] = o[2 * i + 1] = (float)s; } r->ReleaseBuffer(n, 0); } Sleep(5);
    }
    a->Stop();
}
static std::vector<float> capture(int ms) {
    ActP ap{ 1, { GetCurrentProcessId(), 0 } }; PROPVARIANT v{}; v.vt = VT_BLOB; v.blob.cbSize = sizeof ap; v.blob.pBlobData = (BYTE*)&ap; std::vector<float> x; auto a = activate(L"VAD\\Process_Loopback", &v); auto f = fmt(); ComPtr<IAudioCaptureClient> c;
    if (a && SUCCEEDED(a->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 2000000, 0, &f, 0)) && SUCCEEDED(a->GetService(IID_PPV_ARGS(&c)))) {
        a->Start(); ULONGLONG t0 = GetTickCount64(); while (GetTickCount64() - t0 < (ULONGLONG)ms) { Sleep(5); UINT32 n; while (SUCCEEDED(c->GetNextPacketSize(&n)) && n) { BYTE* b; DWORD fl; if (FAILED(c->GetBuffer(&b, &n, &fl, 0, 0))) break; for (UINT32 i = 0; i < n; i++) x.push_back(fl & 2 ? 0 : ((float*)b)[2 * i]); c->ReleaseBuffer(n); } } a->Stop();
    }
    x.resize(std::max<size_t>(x.size(), (size_t)ms * 48)); return x;       // too short a capture reads as silence and fails the checks
}
static double amp(const std::vector<float>& x, size_t s, size_t N, double f) { double a = 0, b = 0, ws = 0; for (size_t i = 0; i < N; i++) { double w = .5 - .5 * cos(6.283185307179586 * i / N), p = 6.283185307179586 * f * i / 48000; a += w * x[s + i] * sin(p); b += w * x[s + i] * cos(p); ws += w; } return 2 * sqrt(a * a + b * b) / ws; }
static double db(const std::vector<float>& x, size_t N, double f) { return 20 * log10(amp(x, 24000, N, f) / AMP + 1e-9); }
static float peakOf(const std::vector<float>& x, size_t from = 0) { float p = 0; for (size_t i = from; i < x.size(); i++) p = std::max(p, fabsf(x[i])); return p; }

static int measure(DWORD pid, const wchar_t* name) {
    auto d = dev(name); HANDLE pause = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\ToneDockTestPause"); if (!d || !pause) return 99; LPWSTR id = nullptr; d->GetId(&id);
    ComPtr<IAudioSessionManager2> m; ComPtr<ISimpleAudioVolume> vol; if (FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, 0, &m))) return 99; ComPtr<IAudioSessionEnumerator> se; m->GetSessionEnumerator(&se); int n = 0; se->GetCount(&n);
    for (int i = 0; i < n; i++) { ComPtr<IAudioSessionControl> c; ComPtr<IAudioSessionControl2> c2; se->GetSession(i, &c); c.As(&c2); DWORD p = 0; c2->GetProcessId(&p); if (p == pid) c.As(&vol); } if (!vol) { puts("no session"); return 99; }
    int bad = 0; auto check = [&](const char* t, bool ok) { printf("%s %s\n", ok ? "PASS" : "FAIL", t); bad += !ok; }; vol->SetMasterVolume(1, 0);
    auto par = std::make_shared<EngineParams>(); Engine e; ULONGLONG t0 = GetTickCount64(); e.start(pid, id, par, { vol }, nullptr); while (e.state == 0) Sleep(1); printf("engine up in %llu ms\n", GetTickCount64() - t0); Sleep(500);
    auto x = capture(6000); printf("flat:"); bool ok = true; for (float f : kFreq) { double g = db(x, 192000, f); printf(" %+.2f", g); ok &= fabs(g) < .3; } puts(" dB"); check("flat is flat", ok); check("no dropouts", e.underruns == 0);
    par->db[0] = 9; par->db[3] = -9; par->db[6] = 6; Sleep(500); x = capture(4000); printf("+9@32 -9@250 +6@2k:"); for (float f : kFreq) printf(" %+.1f", db(x, 96000, f)); puts(" dB"); check("EQ hits the set bands", fabs(db(x, 96000, 32) - 9) < 1.2 && fabs(db(x, 96000, 250) + 9) < 1.2 && fabs(db(x, 96000, 2000) - 6) < 1.2);
    par->eq = false; par->gain = 2; Sleep(400); x = capture(3000); check("200 % is +6 dB", fabs(db(x, 48000, 1000) - 6.02) < .3);
    par->gain = 1000; Sleep(300); x = capture(1500); check("a crazy gain value still gives 200 %", fabs(db(x, 24000, 1000) - 6.02) < .3);
    par->gain = 2; par->eq = true; for (auto& b : par->db) b = 500; Sleep(600); x = capture(3000); printf("everything at maximum: peak %.3f\n", peakOf(x, 24000)); check("limiter holds after everything else", peakOf(x, 24000) <= .981f && peakOf(x, 24000) > .5f);
    for (auto& b : par->db) b = NAN; Sleep(600); x = capture(1500); check("not-a-number settings are ignored", peakOf(x, 24000) > .05f && peakOf(x, 24000) < .5f);
    for (auto& b : par->db) b = 0; par->gain = 1; par->cap = .2f; Sleep(300); x = capture(1500); printf("app at 100 %% with slider at 20 %%: %+.1f dB\n", db(x, 24000, 1000)); check("app louder than its slider is brought down", fabs(db(x, 24000, 1000) + 13.98) < .5); par->cap = 1;
    Sleep(300); SetEvent(pause); Sleep(400); x = capture(1500); printf("after the app stops: peak %.6f\n", peakOf(x)); check("a stopped app is silent, nothing repeats", peakOf(x) < 1e-5f); ResetEvent(pause); Sleep(600); x = capture(1000); check("and comes back", fabs(db(x, 24000, 1000)) < .3);
    unsigned u0 = e.underruns; FILETIME c, ex, k0, us0, k1, us1; auto q = [](FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime) / 1e7; }; for (auto& b : par->db) b = 3; GetProcessTimes(GetCurrentProcess(), &c, &ex, &k0, &us0); Sleep(10000); GetProcessTimes(GetCurrentProcess(), &c, &ex, &k1, &us1);
    printf("CPU with all 10 bands: %.2f %% of one core\n", (q(k1) + q(us1) - q(k0) - q(us0)) * 10); check("still no dropouts", e.underruns == u0); e.stop(); printf("%d failed\n", bad); return bad;
}
// Lists the sound sessions of the test player and of ToneDock. With two numbers it also sets the player's playing and idle sessions.
static int sessions(float playing, float idle) {
    ComPtr<IMMDeviceCollection> c; UINT n = 0; if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c))) return 1; c->GetCount(&n); ComPtr<IMMDevice> df; LPWSTR did = nullptr; en->GetDefaultAudioEndpoint(eRender, eMultimedia, &df); if (df) df->GetId(&did);
    for (UINT i = 0; i < n; i++) {
        ComPtr<IMMDevice> d; ComPtr<IAudioSessionManager2> m; ComPtr<IAudioSessionEnumerator> se; ComPtr<IAudioEndpointVolume> ev; BOOL mute = FALSE; int k = 0; LPWSTR id = nullptr; c->Item(i, &d); d->GetId(&id); d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, 0, &ev); if (ev) ev->GetMute(&mute);
        if (FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, 0, &m)) || FAILED(m->GetSessionEnumerator(&se))) continue; se->GetCount(&k); if (mute) printf(" MUTED:%u", i);
        for (int j = 0; j < k; j++) {
            ComPtr<IAudioSessionControl> s; ComPtr<IAudioSessionControl2> s2; ComPtr<ISimpleAudioVolume> v; DWORD pid = 0; AudioSessionState st; if (FAILED(se->GetSession(j, &s)) || FAILED(s.As(&s2)) || FAILED(s.As(&v)) || FAILED(s->GetState(&st)) || st == AudioSessionStateExpired) continue; s2->GetProcessId(&pid);
            wchar_t p[1024] = L""; DWORD z = 1024; if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { QueryFullProcessImageNameW(h, 0, p, &z); CloseHandle(h); } const bool mine = wcsstr(p, L"enginetest") != nullptr, on = st == AudioSessionStateActive; if (!mine && !(wcsstr(p, L"ToneDock.exe") && on)) continue;
            if (mine && (on ? playing : idle) >= 0) v->SetMasterVolume(on ? playing : idle, 0); float f = 0; v->GetMasterVolume(&f); printf(" [%s output %u%s %s %.2f]", mine ? "player" : "ToneDock", i, did && !wcscmp(id, did) ? "(main)" : "", on ? "PLAYING" : "idle", f);
        }
    }
    puts(""); return 0;
}
int wmain(int ac, wchar_t** av) {
    setvbuf(stdout, nullptr, _IONBF, 0); CoInitializeEx(0, COINIT_MULTITHREADED); if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), 0, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return 99;
    if (ac > 3 && !wcscmp(av[1], L"--measure")) return measure(wcstoul(av[2], 0, 10), av[3]);
    if (ac > 1 && !wcscmp(av[1], L"--sessions")) return sessions(ac > 2 ? (float)_wtof(av[2]) : -1, ac > 3 ? (float)_wtof(av[3]) : -1);
    if (ac > 1 && !wcscmp(av[1], L"--player")) {
        ComPtr<IAudioClient> idle; if (ac > 3) { idle = activate(L"{E6327CAD-DCEC-4949-AE8A-991E976A79D2}", nullptr); GUID g; CoCreateGuid(&g); auto f = fmt(); if (idle) idle->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 1000000, 0, &f, &g); }     // a second session that never plays
        play(activate(L"{E6327CAD-DCEC-4949-AE8A-991E976A79D2}", nullptr), nullptr, (ac > 2 ? wcstoul(av[2], 0, 10) : 60) * 1000, nullptr, .0005, 1); return 0; }
    if (ac > 2 && !wcscmp(av[1], L"--tones")) { ComPtr<IAudioClient> a; auto d = dev(av[2]); if (d) d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, &a); play(a, nullptr, 120000, OpenEventW(SYNCHRONIZE, FALSE, L"Local\\ToneDockTestPause"), AMP, BANDS); return 0; }
    if (ac < 2) { puts("usage: enginetest \"<part of an output's name>\"  (it is muted during the test)"); return 1; }
    auto d = dev(av[1]); ComPtr<IAudioEndpointVolume> ev; BOOL was = FALSE, now = FALSE; if (!d || FAILED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, 0, &ev)) || FAILED(ev->GetMute(&was)) || FAILED(ev->SetMute(TRUE, 0)) || FAILED(ev->GetMute(&now)) || !now) { puts("no such output, or it cannot be muted"); return 1; }
    HANDLE pause = CreateEventW(0, TRUE, FALSE, L"Local\\ToneDockTestPause"), job = CreateJobObjectW(0, 0); JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    if (!job || !pause || !QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li, nullptr) || !(li.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)) { ev->SetMute(was, 0); puts("could not set up the test"); return 1; }
    wchar_t me[MAX_PATH]; GetModuleFileNameW(0, me, MAX_PATH); DWORD rc = 99;
    auto spawn = [&](const wstring& args) { wstring cl = L"\"" + wstring(me) + L"\" " + args + L" \"" + av[1] + L"\""; STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi{}; if (CreateProcessW(me, &cl[0], 0, 0, TRUE, 0, 0, 0, &si, &pi) && !AssignProcessToJobObject(job, pi.hProcess)) { TerminateProcess(pi.hProcess, 1); pi = {}; } return pi; };
    auto tones = spawn(L"--tones"); Sleep(700); auto m = spawn(L"--measure " + std::to_wstring(tones.dwProcessId));
    if (m.hProcess) { WaitForSingleObject(m.hProcess, 100000); GetExitCodeProcess(m.hProcess, &rc); }
    CloseHandle(job); if (tones.hProcess) WaitForSingleObject(tones.hProcess, 5000); ev->SetMute(was, 0); return (int)rc;             // closing the job ends both
}
