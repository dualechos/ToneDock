// Settings: one small text file, %APPDATA%\ToneDock\settings.txt, tab separated.
#include "app.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

Config g_cfg;

//                                              32    64   125   250   500    1k    2k    4k    8k   16k
const std::vector<Preset> kPresets = {
    { L"Flat",          {   0,    0,    0,    0,    0,    0,    0,    0,    0,    0 } },
    { L"Bass Boost",    {   6,  5.5,  4.5,    2,    0,    0,    0,    0,    0,    0 } },
    { L"Bass Cut",      {  -8,   -6,   -4,   -2,    0,    0,    0,    0,    0,    0 } },
    { L"Treble Boost",  {   0,    0,    0,    0,    0,    0,  1.5,    3,  4.5,    5 } },
    { L"Podcast",       {  -5,   -3, -1.5, -0.5,    0,    2,    4,    3,    1,    0 } },
    { L"Vocal",         {  -3,   -2,   -1,    1,    3,    4,    4,  2.5,    1,    0 } },
    { L"Rock",          { 4.5,  3.5,    2,    0,   -1, -0.5,    1,  2.5,  3.5,    4 } },
    { L"Electronic",    {   5,  4.5,    2,    0, -1.5,    0,    1,    2,    4,  4.5 } },
    { L"Acoustic",      {   3,    3,    2,    1,  1.5,    1,    2,    3,  2.5,  1.5 } },
    { L"Loudness",      {   5,    4,    1,    0,   -1,    0,    0,    1,    4,    5 } },
    { L"Late Night",    {  -6,   -4,   -1,    1,    2,  2.5,  2.5,    1,   -1,   -3 } },
};

static wstring dir() {
    PWSTR p = nullptr; wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) r = wstring(p) + L"\\ToneDock";
    CoTaskMemFree(p); return r;
}
wstring Config::file() { return dir() + L"\\settings.txt"; }
static std::vector<wstring> split(const wstring& s, wchar_t c) {
    std::vector<wstring> v; size_t a = 0, b;
    while ((b = s.find(c, a)) != wstring::npos) { v.push_back(s.substr(a, b - a)); a = b + 1; }
    v.push_back(s.substr(a)); return v;
}
static float num(const wstring& s, float lo, float hi, float def) {
    wchar_t* e; double d = wcstod(s.c_str(), &e);
    return e == s.c_str() || !std::isfinite(d) ? def : (float)std::clamp(d, (double)lo, (double)hi);
}
static wstring clean(wstring s) { for (auto& c : s) if (c < 32) c = L' '; return s; }

struct Field { const wchar_t* name; int Settings::*at; int lo, hi; };
static const Field kFields[] = {
    { L"middle_click_swaps", &Settings::middle, 0, 1 }, { L"shortcut", &Settings::hotkey, 0, 3 }, { L"calls_device", &Settings::calls, 0, 2 },
    { L"color", &Settings::color, 0, 5 }, { L"glass", &Settings::glass, 0, 2 }, { L"size", &Settings::size, 80, 150 },
    { L"level_bars", &Settings::meters, 0, 1 }, { L"system_sounds", &Settings::sysSounds, 0, 1 }, { L"show_hidden", &Settings::showHidden, 0, 1 },
};

bool Config::load(bool forRepair) {
    *this = Config{};
    const wstring file = dir() + L"\\settings.txt";
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); unreadable = e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND; return !unreadable; }
    LARGE_INTEGER sz{}; bool read = GetFileSizeEx(f, &sz) != 0;
    std::string raw; DWORD got = 0;
    if (sz.QuadPart > 0 && sz.QuadPart < 1 << 20) { raw.resize((size_t)sz.QuadPart); if (!ReadFile(f, &raw[0], (DWORD)raw.size(), &got, nullptr)) read = false; raw.resize(got); }
    CloseHandle(f);
    if (!read) { unreadable = true; return false; }
    if (raw.compare(0, 9, "tonedock\t")) {               // not ours, damaged or absurdly big: put it aside instead of overwriting it
        if (forRepair) { unreadable = true; return false; }
        MoveFileExW(file.c_str(), (file + L".bad").c_str(), MOVEFILE_REPLACE_EXISTING); return true;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)raw.size(), nullptr, 0);
    wstring t(n, 0); MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)raw.size(), &t[0], n);
    for (auto& line : split(t, L'\n')) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();          // edited by hand on Windows
        auto v = split(line, L'\t');
        if (v[0] == L"app" && v.size() >= 13 + BANDS) {
            AppCfg a; a.name = v[2]; a.path = v[3]; a.preset = v[4];
            a.star = v[5] == L"1"; a.eq = v[6] == L"1"; a.parked = v[7] == L"1"; a.vol = num(v[8], -1, MAX_VOL, 1);
            a.pendRoute = v[9] == L"1"; a.pendVol = v[10] == L"1"; a.route = v[11];
            a.settle = v[12 + BANDS] == L"1"; for (int i = 0; i < BANDS; i++) a.db[i] = num(v[12 + i], -MAX_DB, MAX_DB, 0);
            if (!v[1].empty()) apps[v[1]] = a;
        } else if (v[0] == L"dev" && v.size() >= 5) {
            DevCfg d; d.alias = v[2]; d.hidden = v[3] == L"1"; d.icon = (int)num(v[4], 0, ICON_MIC, 0); devs[v[1]] = d;
        } else if (v[0] == L"preset" && v.size() >= 2 + BANDS) {
            Preset p; p.name = v[1]; for (int i = 0; i < BANDS; i++) p.db[i] = num(v[2 + i], -MAX_DB, MAX_DB, 0); presets.push_back(p);
        } else if (v[0] == L"prev" && v.size() >= 2) prevOut = v[1];
        else if (v[0] == L"promoted" && v.size() >= 2) promoted = v[1];
        else if (v[0] == L"set" && v.size() >= 3) {
            if (v[1] == L"spare_output") set.spare = v[2];
            for (auto& f : kFields) if (v[1] == f.name) set.*f.at = (int)num(v[2], (float)f.lo, (float)f.hi, (float)(Settings{}.*f.at));
        }
        else if (v[0] == L"park" && v.size() >= 3) parks[v[1]] = v[2] == L"1";
    }
    return true;
}

bool Config::save() {
    if (unreadable) return false;
    wstring t = L"tonedock\t1\n"; wchar_t b[32];
    auto f = [&](float x) { swprintf(b, 32, L"\t%.4g", x); t += b; };
    for (auto& e : kFields) t += L"set\t" + wstring(e.name) + L"\t" + std::to_wstring(set.*e.at) + L"\n";
    if (!set.spare.empty()) t += L"set\tspare_output\t" + set.spare + L"\n";
    for (auto& [k, a] : apps) {
        t += L"app\t" + clean(k) + L"\t" + clean(a.name) + L"\t" + clean(a.path) + L"\t" + clean(a.preset);
        for (bool x : { a.star, a.eq, a.parked }) t += x ? L"\t1" : L"\t0";
        f(a.vol);
        for (bool x : { a.pendRoute, a.pendVol }) t += x ? L"\t1" : L"\t0";
        t += L"\t" + clean(a.route);
        for (float d : a.db) f(d);
        t += a.settle ? L"\t1\n" : L"\t0\n";
    }
    for (auto& [k, d] : devs) t += L"dev\t" + k + L"\t" + clean(d.alias) + (d.hidden ? L"\t1\t" : L"\t0\t") + std::to_wstring(d.icon) + L"\n";
    for (auto& p : presets) { t += L"preset\t" + clean(p.name); for (float d : p.db) f(d); t += L"\n"; }
    if (!prevOut.empty()) t += L"prev\t" + prevOut + L"\n";
    if (!promoted.empty()) t += L"promoted\t" + promoted + L"\n";
    for (auto& [id, m] : parks) t += L"park\t" + id + (m ? L"\t1\n" : L"\t0\n");

    int n = WideCharToMultiByte(CP_UTF8, 0, t.data(), (int)t.size(), nullptr, 0, nullptr, nullptr);
    std::string raw(n, 0); WideCharToMultiByte(CP_UTF8, 0, t.data(), (int)t.size(), &raw[0], n, nullptr, nullptr);
    if (raw.size() >= 1 << 20) return false;              // load() would refuse it, and then nobody could undo the parking
    wstring d = dir(); CreateDirectoryW(d.c_str(), nullptr);
    wstring tmp = d + L"\\settings.tmp", dst = d + L"\\settings.txt";      // write, then swap: never a half file
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0; BOOL ok = WriteFile(h, raw.data(), (DWORD)raw.size(), &wr, nullptr) && wr == raw.size() && FlushFileBuffers(h);
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
