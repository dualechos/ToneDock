// Start-up, tray icon, guard process.
#include "app.h"
#include <roapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <cwchar>

static HWND g_msg;
static HICON g_icon;
static UINT g_taskbarCreated;
static wstring g_trayState;
static const wchar_t* kRun = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static wstring self() { wchar_t b[1024]; DWORD n = GetModuleFileNameW(nullptr, b, 1024); return wstring(b, n); }

static wstring autostartValue() { wchar_t b[1200]; DWORD n = sizeof b; return RegGetValueW(HKEY_CURRENT_USER, kRun, L"ToneDock", RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS ? wstring(b) : wstring(); }
bool autostartGet() { wstring v = autostartValue(), me = L"\"" + self() + L"\""; return v.size() >= me.size() && !_wcsnicmp(v.c_str(), me.c_str(), me.size()); }
void autostartSet(bool on) {
    wstring v = L"\"" + self() + L"\" --tray";
    if (on) RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"ToneDock", REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2); else RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"ToneDock");
}
static void autostartFollow() {                     // the program was moved: keep "Start with Windows" working
    // Only when the entry is the exact place we last ran from, and that drive is there but the file is gone.
    wstring v = autostartValue(), was = g_cfg.promoted; if (was.size() < 4 || was[1] != L':' || autostartGet() || _wcsnicmp(v.c_str(), (L"\"" + was + L"\"").c_str(), was.size() + 2)) return;
    if (GetFileAttributesW(was.substr(0, 3).c_str()) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(was.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError(); if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) autostartSet(true);      // gone, not just out of reach
    }
}
bool hotkeyApply() {
    static int now = 0; static bool ok = true; const int want = g_cfg.set.hotkey; if (now == want) return ok;
    if (now) UnregisterHotKey(g_msg, 1);
    const UINT keys[] = { 0, 'S', 'H', VK_F10 }; now = want; ok = !want || RegisterHotKey(g_msg, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, keys[want]); return ok;
}

// The tray icon shows what you are listening on: headphones, speakers or TV.
static HICON drawIcon(wchar_t glyph, bool lightBar) {
    int s = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()); BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB }; DWORD* px = nullptr;
    HDC dc = CreateCompatibleDC(nullptr); HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0), mask = CreateBitmap(s, s, 1, 1, nullptr); HGDIOBJ ob = SelectObject(dc, bmp);
    if (!px || !mask) { SelectObject(dc, ob); DeleteDC(dc); DeleteObject(bmp); DeleteObject(mask); return LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1)); }
    HFONT f = CreateFontW(-s, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe Fluent Icons"); HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, RGB(255, 255, 255)); SetBkMode(dc, TRANSPARENT); RECT r{ 0, 0, s, s }; DrawTextW(dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP); GdiFlush();
    for (int i = 0; i < s * s; i++) { DWORD a = px[i] & 255; px[i] = lightBar ? a << 24 : a << 24 | a << 16 | a << 8 | a; }
    SelectObject(dc, of); SelectObject(dc, ob); DeleteObject(f); DeleteDC(dc);
    ICONINFO ii{ TRUE, 0, 0, mask, bmp }; HICON h = CreateIconIndirect(&ii); DeleteObject(bmp); DeleteObject(mask); return h;
}
static NOTIFYICONDATAW nid() { NOTIFYICONDATAW n{ sizeof n }; n.hWnd = g_msg; n.uID = 1; return n; }

static void trayPut(bool add) {
    const Device* d = audio::defOut(); DWORD light = 0, z = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &z);
    wchar_t g = !d ? L'' : d->icon == ICON_HEADPHONES ? L'' : d->icon == ICON_TV ? L'' : L'';
    wstring tip = d ? d->name : L"No sound device", st = tip + g + (light ? L"L" : L"D");
    if (!add && st == g_trayState) return;
    g_trayState = st; HICON old = g_icon; g_icon = drawIcon(g, light != 0);
    auto n = nid(); n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP; n.uCallbackMessage = WM_TRAY; n.hIcon = g_icon; wcsncpy_s(n.szTip, tip.c_str(), _TRUNCATE);
    if (add) { Shell_NotifyIconW(NIM_DELETE, &n); Shell_NotifyIconW(NIM_ADD, &n); n.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &n); } else Shell_NotifyIconW(NIM_MODIFY, &n);
    if (old) DestroyIcon(old);
}
void trayUpdate() { trayPut(false); }
RECT trayRect() {
    NOTIFYICONIDENTIFIER id{ sizeof id }; id.hWnd = g_msg; id.uID = 1; RECT r;
    if (FAILED(Shell_NotifyIconGetRect(&id, &r))) { SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0); r.left = r.right - 1; r.top = r.bottom; r.bottom++; }
    return r;
}

// Windows 11 puts new tray icons in the ^ overflow. Ask once for our own icon to be on the bar; if the user moves it later, that stands.
static bool promote() {
    HKEY k; bool done = false; if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &k)) return false;
    wchar_t sub[128]; wstring me = self();
    for (DWORD i = 0;; i++) {
        DWORD n = 128; if (RegEnumKeyExW(k, i, sub, &n, nullptr, nullptr, nullptr, nullptr)) break;
        wchar_t p[1024]; DWORD z = sizeof p; if (RegGetValueW(k, sub, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, p, &z) || _wcsicmp(p, me.c_str())) continue;
        DWORD one = 1; if (!RegSetKeyValueW(k, sub, L"IsPromoted", REG_DWORD, &one, sizeof one)) done = true;
    }
    RegCloseKey(k); return done;
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == g_taskbarCreated && m) { trayPut(true); return 0; }
    switch (m) {
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case NIN_SELECT: case NIN_KEYSELECT: ui::toggle(trayRect()); break;
        case WM_MBUTTONUP: if (g_cfg.set.middle) { audio::swapOutput(); ui::changed(); } break;
        case WM_CONTEXTMENU: {
            HMENU h = CreatePopupMenu(); AppendMenuW(h, 0, 1, L"Open"); AppendMenuW(h, 0, 4, L"Settings"); AppendMenuW(h, autostartGet() ? MF_CHECKED : 0, 2, L"Start with Windows"); AppendMenuW(h, MF_SEPARATOR, 0, nullptr); AppendMenuW(h, 0, 3, L"Quit ToneDock");
            SetForegroundWindow(w); int c = TrackPopupMenu(h, TPM_RETURNCMD | TPM_RIGHTBUTTON, GET_X_LPARAM(wp), GET_Y_LPARAM(wp), 0, w, nullptr); DestroyMenu(h);
            if (c == 1) ui::show(trayRect()); if (c == 4) ui::settings(trayRect()); if (c == 2) autostartSet(!autostartGet()); if (c == 3) PostQuitMessage(0);
        } break;
        }
        return 0;
    case WM_HOTKEY: audio::swapOutput(); ui::changed(); return 0;
    case WM_OPENFLYOUT: ui::show(trayRect()); return 0;
    case WM_POWERBROADCAST: if (wp == PBT_APMRESUMEAUTOMATIC) SetTimer(w, 2, 2000, nullptr); return TRUE;
    case WM_REFRESH: audio::refresh(audio::panelOpen); trayUpdate(); ui::changed(); return 0;
    case WM_VOLCHECK: audio::checkVolumes(); return 0;
    case WM_TIMER:
        if (wp == 2) { KillTimer(w, 2); audio::refresh(audio::panelOpen); ui::changed(); }
        if (wp == 4) { KillTimer(w, 4); g_cfg.save(); }
        if (wp == 3) { KillTimer(w, 3); if (g_cfg.promoted != self() && promote()) { g_cfg.promoted = self(); g_cfg.save(); } SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }
        return 0;
    case WM_SETTINGCHANGE: trayUpdate(); return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (wp) { g_cfg.save(); audio::shutdown(); } return 0;
    case WM_CLOSE: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---- Repair. An app with EQ is parked on a muted output, and Windows remembers that for the app. If we crash, or
// the app was closed when we quit, a small waiting copy of this program puts it back, and leaves when all is done.
static HANDLE g_guard;

bool repairAtLogon(bool on) {                       // covers a power cut
    static int last = -1; if (last == (int)on) return true;
    const wchar_t* k = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"; wstring v = L"\"" + self() + L"\" --repair";
    LSTATUS r = on ? RegSetKeyValueW(HKEY_CURRENT_USER, k, L"ToneDockRepair", REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2) : RegDeleteKeyValueW(HKEY_CURRENT_USER, k, L"ToneDockRepair");
    if (r != ERROR_SUCCESS && !(r == ERROR_FILE_NOT_FOUND && !on)) return false;
    last = on; return true;
}
static int repairLoop() {
    HANDLE m = CreateMutexW(nullptr, FALSE, L"Local\\ToneDockSingle"); if (!m || FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 1;
    int bad = 0, quick = 40, round = 0; for (bool ready = false;;) {
        DWORD w = WaitForSingleObject(m, 0); if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) return 0;      // ToneDock itself is running and takes care of it
        const bool have = g_cfg.load(true); ready = ready || audio::init(nullptr); const int r = have && ready ? audio::repair() : audio::REPAIR_WAIT;
        repairAtLogon(r != audio::REPAIR_DONE); ReleaseMutex(m); if (r != audio::REPAIR_WAIT) return 0;
        bad = have && ready ? 0 : bad + 1; if (bad > 60) return 1;                          // not readable for two minutes: leave it to the next logon
        if (!round++) SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        Sleep(audio::settling() && quick-- > 0 ? 300 : round < 60 ? 2000 : 4000);
    }
}
static int guard(const wchar_t* args) {             // gets two handles from its parent: the parent itself, and "I am ready"
    wchar_t* e; HANDLE parent = (HANDLE)(ULONG_PTR)wcstoull(args, &e, 10), ready = (HANDLE)(ULONG_PTR)wcstoull(e, nullptr, 10);
    if (GetProcessId(parent) == 0 || !SetEvent(ready)) return 1;
    CloseHandle(ready); SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    WaitForSingleObject(parent, INFINITE); return repairLoop();
}
bool guardReady() {
    if (g_guard) { if (WaitForSingleObject(g_guard, 0) == WAIT_TIMEOUT) return true; CloseHandle(g_guard); g_guard = nullptr; }
    SECURITY_ATTRIBUTES sa{ sizeof sa, nullptr, TRUE }; HANDLE hs[2]{}; hs[1] = CreateEventW(&sa, TRUE, FALSE, nullptr); if (!hs[1]) return false;
    bool ok = false; SIZE_T n = 0; InitializeProcThreadAttributeList(nullptr, 1, 0, &n); std::vector<BYTE> mem(n); auto al = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    if (DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &hs[0], SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0) && n && InitializeProcThreadAttributeList(al, 1, 0, &n)) {
        const BOOL limited = UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, hs, sizeof hs, nullptr, nullptr);    // the copy inherits these two and nothing else
        wstring me = self(), cl = L"\"" + me + L"\" --guard " + std::to_wstring((ULONG_PTR)hs[0]) + L" " + std::to_wstring((ULONG_PTR)hs[1]);
        STARTUPINFOEXW si{}; si.StartupInfo.cb = sizeof si; si.lpAttributeList = al; PROCESS_INFORMATION pi{};
        if (limited && CreateProcessW(me.c_str(), &cl[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi)) {
            CloseHandle(pi.hThread); HANDLE w[] = { hs[1], pi.hProcess }; ok = WaitForMultipleObjects(2, w, FALSE, 3000) == WAIT_OBJECT_0;
            if (ok) g_guard = pi.hProcess; else { TerminateProcess(pi.hProcess, 1); CloseHandle(pi.hProcess); }
        }
        DeleteProcThreadAttributeList(al);
    }
    if (hs[0]) CloseHandle(hs[0]); CloseHandle(hs[1]); return ok;
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmd, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);   // only load Windows' own libraries, never one sitting next to the program
    if (!wcsncmp(cmd, L"--guard ", 8)) return guard(cmd + 8);
    if (!wcsncmp(cmd, L"--repair", 8)) return repairLoop();
    HANDLE one = CreateMutexW(nullptr, FALSE, L"Local\\ToneDockSingle"); if (!one) return 1;
    auto mine = [&](DWORD ms) { DWORD r = WaitForSingleObject(one, ms); return r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; };
    if (!mine(0)) {
        if (HWND w = FindWindowW(L"ToneDockTray", nullptr)) { DWORD p; GetWindowThreadProcessId(w, &p); AllowSetForegroundWindow(p); PostMessageW(w, wcsstr(cmd, L"--quit") ? WM_CLOSE : WM_OPENFLYOUT, 0, 0); return 0; }
        if (!mine(5000)) return 0;                  // a repair was just running
    }
    if (wcsstr(cmd, L"--quit")) return 0;
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 1;
    WNDCLASSW c{}; c.lpfnWndProc = proc; c.hInstance = hi; c.lpszClassName = L"ToneDockTray"; RegisterClassW(&c);
    g_msg = CreateWindowExW(WS_EX_TOOLWINDOW, L"ToneDockTray", L"ToneDock", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hi, nullptr);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated"); for (int i = 0; i < 10 && !g_cfg.load(); i++) Sleep(100);
    if (!g_msg || !ui::init(hi) || !audio::init(g_msg)) { MessageBoxW(nullptr, L"Windows' sound service did not answer.", L"ToneDock", MB_ICONERROR); return 1; }
    audio::refresh(false); trayPut(true); SetTimer(g_msg, 3, g_cfg.promoted == self() ? 500 : 2500, nullptr);
    autostartFollow(); hotkeyApply();
    if (!wcsstr(cmd, L"--tray")) PostMessageW(g_msg, WM_OPENFLYOUT, 0, 0);
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    ui::hide(); g_cfg.save(); audio::shutdown(); auto n = nid(); Shell_NotifyIconW(NIM_DELETE, &n);
    ExitProcess(0);
}
