// ToneDock - tray volume mixer. Plain Win32 + Windows' own audio APIs. No third-party code, no network.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <wrl.h>
#include <wrl/implements.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
using Microsoft::WRL::ComPtr;
using std::wstring;

constexpr int BANDS = 10;
constexpr float MAX_VOL = 2.0f;        // App sliders go to 200 %.
constexpr float MAX_DB = 12.0f;
extern const float kFreq[BANDS];

enum { WM_TRAY = WM_APP + 1, WM_REFRESH, WM_VOLCHECK, WM_OPENFLYOUT };

// ---------------------------------------------------------------- engine.cpp
struct EngineParams {
    std::atomic<float> gain{ 1.0f };   // boost only, 1 to MAX_VOL; quieter than 100 % is the app's own Windows volume
    std::atomic<float> cap{ 1.0f };    // the volume the app should have; anything above is brought down to it
    std::atomic<bool> eq{ true };
    std::atomic<float> db[BANDS]{};
};

class Engine {
public:
    ~Engine() { stop(); }
    void start(DWORD pid, const wstring& deviceId, std::shared_ptr<EngineParams> p,
               std::vector<ComPtr<ISimpleAudioVolume>> vols, HWND notify);
    void stop();
    DWORD pid = 0;
    wstring dev, ids;                  // output device, and the app sessions it was started for
    std::atomic<float> peak{ 0 };
    std::atomic<int> state{ 0 };       // 0 starting, 1 running, 2 failed
    std::atomic<unsigned> underruns{ 0 };
private:
    void run();
    bool session();
    std::shared_ptr<EngineParams> par_;
    std::vector<ComPtr<ISimpleAudioVolume>> vols_;
    HWND notify_ = nullptr;
    HANDLE quit_ = nullptr;
    std::thread th_;
};

// ---------------------------------------------------------------- config.cpp
struct AppCfg {
    wstring name, path, preset = L"Flat";
    bool star = false, eq = false;
    bool parked = false;               // its Windows route points at the parking output; stays set until undoing that is confirmed
    float vol = -1;                    // volume the user picked; -1 = never seen
    float db[BANDS]{};
    bool settle = false;               // moved back, but its volume there is not confirmed yet
    bool pendRoute = false, pendVol = false;   // chosen while the app was not running
    wstring route;                     // where the user wants it, "" = main device; meaningful with parked or pendRoute
};
struct DevCfg { wstring alias; bool hidden = false; int icon = 0; };   // icon 0 = automatic
struct Preset { wstring name; float db[BANDS]; };
struct Settings {                      // the settings page
    int middle = 1, hotkey = 0, calls = 0, color = 0, glass = 1, size = 100, meters = 1, sysSounds = 1, showHidden = 0;
    wstring spare;                     // output the EQ should borrow, "" = pick one
};
struct Config {
    Settings set;
    std::map<wstring, AppCfg> apps;
    std::map<wstring, DevCfg> devs;
    std::vector<Preset> presets;       // the user's own
    wstring prevOut;
    wstring promoted;                  // the program file whose tray icon we already put on the taskbar
    std::map<wstring, bool> parks;     // outputs we muted for parking, and whether they were muted before; each stays until undone
    bool unreadable = false;           // the file is there but could not be read: never write over it
    bool load(bool forRepair = false);
    bool save();
    static wstring file();
    bool anyParked() const { for (auto& [k, a] : apps) if (a.parked) return true; return false; }
};
extern Config g_cfg;
extern const std::vector<Preset> kPresets;

// ---------------------------------------------------------------- audio.cpp
enum { ICON_AUTO, ICON_SPEAKER, ICON_HEADPHONES, ICON_TV, ICON_MIC };
struct Device {
    wstring id, name;
    int icon = ICON_SPEAKER;
    int form = 0;
    bool def = false, hidden = false, mute = false, parking = false;
    float vol = 0;
    ComPtr<IMMDevice> dev;
    ComPtr<IAudioEndpointVolume> ev;
};
struct Session {
    DWORD pid = 0;
    wstring dev, id;
    AudioSessionState st = AudioSessionStateInactive;
    ComPtr<IAudioSessionControl2> ctl;
    ComPtr<ISimpleAudioVolume> vol;
    ComPtr<IAudioMeterInformation> meter;
};
struct App {
    wstring key, name, path, route, note;   // note: why the EQ is not working right now
    bool sys = false, star = false, mute = false;
    float vol = 1, peak = 0;
    std::vector<Session> s;
    bool live() const { return !s.empty(); }
};

namespace audio {
extern std::vector<Device> outs, ins;
extern std::vector<App> apps;
bool init(HWND notify);
bool localFile(const wstring& path);
void shutdown();                       // gives every running app its own output back
void refresh(bool open);               // re-read devices and apps, start/stop EQ engines
void poll();                           // light: volumes and meters only
void checkVolumes();                   // someone else moved a volume we manage
void trim();                           // drop what is only needed while the panel is open
enum { REPAIR_DONE, REPAIR_WAIT, REPAIR_LATER };
int repair();                          // undo leftover parking; LATER = an output is unplugged, nothing to do until it is back
void setDefault(const wstring& id);
void swapOutput();
void setDevVol(Device& d, float v);
void setDevMute(Device& d, bool m);
void setAppVol(App& a, float v);
void setAppMute(App& a, bool m);
void setAppRoute(App& a, const wstring& id);
void pushEq(const wstring& key);       // send the EQ settings of an app to its engine
void resetApp(const wstring& key);
const Device* defOut();
const Device* defIn();
AppCfg& cfgOf(App& a);
extern bool panelOpen;
int engineCount();
bool settling();
}

// ---------------------------------------------------------------- ui.cpp
namespace ui {
bool init(HINSTANCE hi);
HWND hwnd();
void toggle(RECT anchor);
void settings(RECT anchor);
void show(RECT anchor);
void hide();
void changed();                        // model changed, lay out and repaint
}

// ---------------------------------------------------------------- main.cpp
void trayUpdate();
bool hotkeyApply();                    // false when another program already has that shortcut
bool autostartGet();
void autostartSet(bool on);
RECT trayRect();
bool guardReady();                     // a waiting copy of us that repairs things if we crash
bool repairAtLogon(bool on);
