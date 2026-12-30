<h1 align="center">
  <img src="docs/images/hero.png" alt="ToneDock: every sound on your PC, exactly where you want it">
</h1>

<p align="center">
  A small glass volume mixer that lives in the Windows 11 tray.<br>
  One click to switch outputs. Volume, output and EQ for every app.
</p>

<p align="center">
  <a href="#install">Install</a> &nbsp;·&nbsp; <a href="#use">Use</a> &nbsp;·&nbsp; <a href="#how-the-eq-works">How the EQ works</a> &nbsp;·&nbsp; <a href="#build">Build</a>
</p>

<p align="center"><img src="docs/images/demo.gif" width="800" alt="Switching to the TV and back, then giving the music app its own EQ"></p>

## What it does

- **One click to switch** between headphones, speakers and TV. Middle-click the tray icon to jump back to the previous one.
- **Per-app volume** from 0 to 200 %.
- **Per-app output.** Send one app to your headphones and leave the rest on the TV. Windows remembers it.
- **Per-app 10-band EQ**, with presets and your own saved presets.
- **Small.** One .exe of about 0.6 MB, No measurable CPU use while the panel is closed and no EQ is on. No installer, no driver, no runtime, no third-party code, no network code.

![An EQ for just one app](docs/images/card-eq.png)

![Music here, game there](docs/images/card-outputs.png)

![Make it yours](docs/images/card-settings.png)

![Six colors](docs/images/colors.png)

<sub>Drawn by the app itself, with made-up devices and apps.</sub>

## Install

> **The download is on its way.** A final version is being checked. Until then you can build it yourself, see [Build](#build).

Download `ToneDock.exe` from the Releases page, put it where you want to keep it, and open it. For the EQ it needs Windows 11 and one output you are not using.

Windows may show "Windows protected your PC", because the file is not signed. You can also build it yourself, see below.

## Use

| Do this | To |
|---|---|
| Click the tray icon | Open the panel |
| Middle-click the tray icon | Swap to the previous output |
| Click a device, or press 1-9 | Make it the main device |
| Click the device name under an app | Pick where that app plays |
| Click the sliders button on an app | Open its EQ |
| Click the gear | Settings: start with Windows, shortcut, colors, glass, size, and more |
| Right-click a device | Rename, change icon, hide |
| Right-click an app | Star it, or reset it |
| Right-click an EQ point | Set that band to 0 |
| Double-click an app's volume | Back to 100 % |

## Build

Needs Windows 11, Microsoft's C++ Build Tools and the Windows SDK.

    build.cmd           builds ToneDock.exe
    build.cmd test      builds build\enginetest.exe, which measures the EQ on an output you name (it mutes it first)

The build is repeatable: with the compiler and SDK versions listed in the release, the same code gave the same file, byte for byte, in every folder we tried. Each release lists its
SHA-256 and the versions used, so you can build that tag yourself and compare.

The icon is rendered by `icon\make_icon_blender.py` in Blender and packed by `tools\make-icon.ps1`.

The pictures on this page: `build.cmd screens` draws the app with made-up data, `graphics\make_backdrops.py` renders the background in Blender,
and `graphics\compose.py` puts them together. That last one needs Python with Pillow. The app itself needs none of this.

## How the EQ works

Windows has no per-app EQ. For an app with EQ on, or above 100 %, ToneDock sends that app to an output you are not using and mutes
that output. It captures the app with Windows' process loopback, runs the EQ and a limiter, and plays the result where you want it.
Apps without EQ or boost keep playing the normal way.

Good to know:

- **EQ and boost are new.** They passed the measurements in `tests`, but have not been tried with many real apps yet. If one crackles, echoes or goes quiet, turn its EQ off, set its volume to 100 % or less, and please open an issue.
- **It needs one spare output**, for example an unused S/PDIF or monitor output. The panel shows which one is in use. With only one output everything else still works, EQ and boost do not.
- ToneDock avoids your main device, your calls device, outputs that are playing something, and anything Windows reports as headphones. Windows does not always describe devices correctly. If it picks the wrong one, choose another under Settings, or right-click your headphones and pick "Show as headphones".
- **Try EQ and boost at a low volume first.** The limiter keeps the peaks in check, it does not protect your ears.
- EQ adds a short delay, roughly 50 ms. Fine for music. For games or video, leave EQ off for that app.
- EQ output is stereo. The capture includes helper programs that the app itself starts.
- Some apps only move to another output after a restart. The panel says so.
- Apps that pick their own output, take exclusive control of it, or block capture cannot be EQ'd.
- If ToneDock quits or crashes, a small waiting copy of it moves the apps back. This can take a moment. If an app was closed at that time, the copy waits until that app has been opened once.
- After a power cut it tries the same at the next sign-in. If an app ever stays silent: Windows Settings > System > Sound > Volume mixer > Reset, and check that no output is left muted.
- Turn EQ off everywhere, set boosted apps back to 100 %, and quit ToneDock before you delete it.
- Switching devices and per-app output use two Windows interfaces that Microsoft does not document (`IPolicyConfig` and the `AudioPolicyConfig` factory). Their identifiers and layout are publicly known from community reverse engineering. A Windows update could change them.
- App icons and names are only read from paths on local drives.

## Files it touches

- Opening ToneDock.exe shows the panel. With "Start with Windows" on, it starts quietly in the tray.
- `%APPDATA%\ToneDock\settings.txt`: your settings, including the names and folders of apps you changed. Do not post it publicly.
- `HKCU\...\CurrentVersion\Run\ToneDock`: only if you turn on "Start with Windows".
- `HKCU\...\CurrentVersion\RunOnce\ToneDockRepair`: only while there is something to put back at the next sign-in.
- `HKCU\Control Panel\NotifyIconSettings`: once, to show its own icon on the taskbar.

## License

MIT, see [LICENSE](LICENSE).
