// Per-app EQ. Windows has no per-app EQ, so for one app audio.cpp sends it to an unused, muted output,
// and this file captures just that app (Windows "process loopback"), runs the EQ, and plays it where you
// want it. The capture has the app's normal level, so nothing here ever amplifies by more than the
// 200 % slider and the EQ bands, and the result is limited last thing before it is played.
#include "app.h"
#include <avrt.h>
#include <emmintrin.h>
#include <algorithm>
#include <cmath>
using namespace Microsoft::WRL;

const float kFreq[BANDS] = { 32, 64, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };

namespace {
constexpr int RATE = 48000;
constexpr unsigned RING = 8192;                // frames, power of two
constexpr unsigned TARGET = 960;               // frames kept waiting between capture and playback (20 ms)
constexpr int TAPS = 16, PHASES = 256;

// audioclientactivationparams.h is not in the installed SDK; these are its documented layouts.
struct LoopbackParams { DWORD pid; int mode; };             // mode 0 = include process tree
struct ActivationParams { int type; LoopbackParams p; };    // type 1 = process loopback

class Activated : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Activated() { CloseHandle(ev); }
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation*) { SetEvent(ev); return S_OK; }
};

struct Biquad {                                 // left and right processed together
    __m128d b0, b1, b2, a1, a2, z1 = _mm_setzero_pd(), z2 = _mm_setzero_pd();
    void peaking(double f, double db) {
        const double A = pow(10.0, db / 40), w = 6.283185307179586 * f / RATE;
        const double al = sin(w) / (2 * 1.41), c = cos(w), a0 = 1 + al / A;
        b0 = _mm_set1_pd((1 + al * A) / a0); b1 = _mm_set1_pd(-2 * c / a0); b2 = _mm_set1_pd((1 - al * A) / a0);
        a1 = b1; a2 = _mm_set1_pd((1 - al / A) / a0);
    }
    __m128d run(__m128d x) {
        __m128d y = _mm_add_pd(_mm_mul_pd(b0, x), z1);
        z1 = _mm_add_pd(_mm_sub_pd(_mm_mul_pd(b1, x), _mm_mul_pd(a1, y)), z2);
        z2 = _mm_sub_pd(_mm_mul_pd(b2, x), _mm_mul_pd(a2, y));
        return y;
    }
};

struct SincTable {                              // for the tiny speed corrections between two sound card clocks
    float t[PHASES + 1][TAPS];
    static double i0(double x) { double s = 1, k = 1; for (int i = 1; i < 25; i++) { k *= (x / 2 / i) * (x / 2 / i); s += k; } return s; }
    SincTable() {
        for (int p = 0; p <= PHASES; p++) {
            double sum = 0, v[TAPS];
            for (int i = 0; i < TAPS; i++) {
                double x = i - (TAPS / 2 - 1) - (double)p / PHASES, r = x / (TAPS / 2);
                double w = fabs(r) >= 1 ? 0 : i0(7.0 * sqrt(1 - r * r)) / i0(7.0);
                v[i] = (fabs(x) < 1e-9 ? 1 : sin(3.141592653589793 * x) / (3.141592653589793 * x)) * w;
                sum += v[i];
            }
            for (int i = 0; i < TAPS; i++) t[p][i] = (float)(v[i] / sum);
        }
    }
};

WAVEFORMATEX floatStereo() {
    WAVEFORMATEX f{}; f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; f.nChannels = 2; f.nSamplesPerSec = RATE;
    f.wBitsPerSample = 32; f.nBlockAlign = 8; f.nAvgBytesPerSec = RATE * 8; return f;
}
struct Handle { HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr); ~Handle() { CloseHandle(h); } };
}

void Engine::start(DWORD p, const wstring& d, std::shared_ptr<EngineParams> par,
                   std::vector<ComPtr<ISimpleAudioVolume>> vols, HWND notify) {
    pid = p; dev = d; par_ = std::move(par); vols_ = std::move(vols); notify_ = notify;
    quit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    th_ = std::thread([this] { run(); });
}

void Engine::stop() {
    if (quit_) SetEvent(quit_);
    if (th_.joinable()) th_.join();
    if (quit_) { CloseHandle(quit_); quit_ = nullptr; }
}

void Engine::run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    _mm_setcsr(_mm_getcsr() | 0x8040);           // treat near-zero numbers as zero, they are slow
    DWORD task = 0; HANDLE mm = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    bool clean = session();
    if (mm) AvRevertMmThreadCharacteristics(mm);
    peak = 0;
    if (!clean) { state = 2; PostMessageW(notify_, WM_REFRESH, 0, 0); }
    CoUninitialize();
}

// Returns true when asked to stop, false when the device or app went away.
bool Engine::session() {
    static const SincTable sinc;
    WAVEFORMATEX fmt = floatStereo();

    ActivationParams ap{ 1, { pid, 0 } };
    PROPVARIANT pv{}; pv.vt = VT_BLOB; pv.blob.cbSize = sizeof ap; pv.blob.pBlobData = (BYTE*)&ap;
    auto done = Make<Activated>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> op;
    if (FAILED(ActivateAudioInterfaceAsync(L"VAD\\Process_Loopback", __uuidof(IAudioClient), &pv, done.Get(), &op))) return false;
    if (WaitForSingleObject(done->ev, 3000) != WAIT_OBJECT_0) return false;
    HRESULT ar = E_FAIL; ComPtr<IUnknown> unk; ComPtr<IAudioClient> cap, ren;
    if (FAILED(op->GetActivateResult(&ar, &unk)) || FAILED(ar) || FAILED(unk.As(&cap))) return false;

    Handle capEv, renEv;
    if (FAILED(cap->Initialize(AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 200000, 0, &fmt, nullptr))) return false;
    ComPtr<IAudioCaptureClient> cc;
    if (FAILED(cap->SetEventHandle(capEv.h)) || FAILED(cap->GetService(IID_PPV_ARGS(&cc)))) return false;

    ComPtr<IMMDeviceEnumerator> en; ComPtr<IMMDevice> d;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDevice(dev.c_str(), &d)) || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &ren))) return false;
    if (FAILED(ren->Initialize(AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST,
        200000, 0, &fmt, nullptr))) return false;
    ComPtr<IAudioRenderClient> rc; UINT32 bufFrames = 0;
    if (FAILED(ren->SetEventHandle(renEv.h)) || FAILED(ren->GetService(IID_PPV_ARGS(&rc))) || FAILED(ren->GetBufferSize(&bufFrames))) return false;

    std::vector<float> ring(RING * 2, 0.0f);
    unsigned long long w = 0, r = 0; double frac = 0, level = TARGET, ratio = 1, goal = TARGET, sum = 0; int settle = 0;
    bool primed = false;
    Biquad bq[BANDS]; float db[BANDS]{}; bool used[BANDS]{};
    auto flush = [&] { r = w; frac = 0; primed = false; };      // drop what is waiting; played sound is never replayed
    for (int i = 0; i < BANDS; i++) bq[i].peaking(kFreq[i], 0);
    float gain = 0, lim = 1;

    if (FAILED(cap->Start()) || FAILED(ren->Start())) return false;
    state = 1;
    HANDLE hs[] = { quit_, capEv.h, renEv.h };
    int idle = 0;
    for (;;) {
        DWORD wr = WaitForMultipleObjects(3, hs, FALSE, 1000);
        if (wr == WAIT_OBJECT_0) { cap->Stop(); ren->Stop(); return true; }
        if (wr == WAIT_FAILED) return false;
        if (wr == WAIT_TIMEOUT) { UINT32 x; if (++idle > 3 || FAILED(ren->GetCurrentPadding(&x))) return false; }
        else idle = 0;

        // ---- capture -> gain -> EQ -> limiter -> ring
        UINT32 n = 0; HRESULT hr;
        while (SUCCEEDED(hr = cc->GetNextPacketSize(&n)) && n) {
            BYTE* p; DWORD fl;
            if (FAILED(hr = cc->GetBuffer(&p, &n, &fl, nullptr, nullptr))) break;
            const float* in = (const float*)p; const bool silent = (fl & AUDCLNT_BUFFERFLAGS_SILENT) != 0;

            // A new app session can start at a volume Windows remembered. Bring it to what the slider says.
            float fix = 1; const float cap = par_->cap;
            for (auto& v : vols_) { float cur; if (FAILED(v->GetMasterVolume(&cur))) fix = 0; else if (cur > cap + 0.02f) fix = std::min(fix, cap / cur); }

            const bool eq = par_->eq;
            bool any = false;
            for (int b = 0; b < BANDS; b++) {        // glide to new slider positions, no clicks
                float want = eq ? std::clamp(par_->db[b].load(), -MAX_DB, MAX_DB) : 0.0f;
                if (!std::isfinite(want)) want = 0;
                if (db[b] != want) {
                    db[b] += (want - db[b]) * 0.35f;
                    if (fabsf(db[b] - want) < 0.02f) db[b] = want;
                    bq[b].peaking(kFreq[b], db[b]);
                }
                bool u = db[b] != 0;
                if (u && !used[b]) bq[b].z1 = bq[b].z2 = _mm_setzero_pd();
                used[b] = u; any |= u;
            }
            float g1 = std::clamp(par_->gain.load(), 0.0f, MAX_VOL) * fix; if (!std::isfinite(g1)) g1 = 0;
            const float step = (g1 - gain) / n;
            bool good = true;
            for (UINT32 i = 0; i < n; i++) {
                gain += step;
                alignas(16) double o[2] = { 0, 0 };
                if (!silent) { o[0] = (double)in[2 * i] * gain; o[1] = (double)in[2 * i + 1] * gain; }
                if (any) {
                    __m128d x = _mm_load_pd(o);
                    for (int b = 0; b < BANDS; b++) if (used[b]) x = bq[b].run(x);
                    _mm_store_pd(o, x);
                }
                if (!(fabs(o[0]) < 1e3 && fabs(o[1]) < 1e3)) { o[0] = o[1] = 0; good = false; }    // also catches not-a-number
                unsigned k = (unsigned)(w & (RING - 1)) * 2;
                ring[k] = (float)o[0]; ring[k + 1] = (float)o[1]; w++;
            }
            if (!good) { for (auto& q : bq) q.z1 = q.z2 = _mm_setzero_pd(); flush(); }
            gain = g1;
            cc->ReleaseBuffer(n);
        }
        if (FAILED(hr)) return false;

        // ---- ring -> playback, following the playback device's clock
        UINT32 pad = 0;
        if (FAILED(ren->GetCurrentPadding(&pad))) return false;
        UINT32 want = bufFrames - pad;
        if (!want) continue;
        BYTE* p;
        hr = rc->GetBuffer(want, &p);
        if (hr == AUDCLNT_E_BUFFER_TOO_LARGE) continue;
        if (FAILED(hr)) return false;
        float* out = (float*)p;
        long long avail = (long long)(w - r);
        if (!primed && avail >= (long long)(TARGET + want + TAPS)) { primed = true; r = w - TARGET - want; frac = 0; settle = 0; sum = 0; ratio = 1; avail = (long long)(w - r); }
        if (primed && avail > (long long)(RING - 1024)) { r = w - TARGET - want; avail = (long long)(w - r); }   // we were stalled: skip ahead
        if (primed && avail < (long long)want + TAPS) { flush(); underruns++; }
        if (!primed) { peak = 0; rc->ReleaseBuffer(want, AUDCLNT_BUFFERFLAGS_SILENT); continue; }
        // The first half second shows where the buffer naturally sits. After that, only real clock drift is corrected.
        if (settle < 50) { sum += (double)(avail - want); if (++settle == 50) level = goal = std::clamp(sum / 50, TARGET * 0.5, TARGET * 2.0); }
        else { level += ((double)(avail - want) - level) * 0.01; ratio = 1 + std::clamp((level - goal) / RATE * 0.5, -0.001, 0.001); }
        float pk = 0;
        for (UINT32 i = 0; i < want; i++) {
            double ph = frac * PHASES; int pi = (int)ph; float pf = (float)(ph - pi);
            const float *ta = sinc.t[pi], *tb = sinc.t[pi + 1]; float l = 0, q = 0;
            for (int t = 0; t < TAPS; t++) {
                unsigned k = (unsigned)((r + t) & (RING - 1)) * 2; float c = ta[t] + (tb[t] - ta[t]) * pf;
                l += ring[k] * c; q += ring[k + 1] * c;
            }
            // Limiter: the last thing that touches the sound. Both ears together, instant down, slow back up.
            const float a = std::max(fabsf(l), fabsf(q)), need = a > 0.97f ? 0.97f / a : 1.0f;
            lim = std::min(need, lim + (1 - lim) * (1.0f / 4800));
            l *= lim; q *= lim; pk = std::max(pk, a * lim);
            out[2 * i] = std::clamp(l, -0.98f, 0.98f); out[2 * i + 1] = std::clamp(q, -0.98f, 0.98f);
            frac += ratio; if (frac >= 1) { unsigned s = (unsigned)frac; r += s; frac -= s; }
        }
        float old = peak; peak = pk > old ? pk : old * 0.85f + pk * 0.15f;
        rc->ReleaseBuffer(want, 0);
    }
}
