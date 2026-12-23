<p align="center">
  <img src="assets/atrium-256.png" alt="Atrium Glass" width="112">
</p>

<h1 align="center">Atrium Glass</h1>

<p align="center">
  <b>A liquid-glass desktop for Windows 11, based on Atrium Desktop (MIT fork).</b><br>
  Windows as you know it, with real-time refracting liquid glass joining the taskbar, menu bar, start menu, Launchpad, Spotlight, control centre, notifications and desktop widgets.
</p>

<p align="center">
  <a href="https://github.com/wudixgdawang112/atrium-glass/releases/latest"><b>Download</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="#changes-since-upstream"><b>Changes</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="#installation"><b>Installation</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="CHANGELOG.md"><b>Changelog</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="docs/FAQ_EN.md"><b>FAQ</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="README.md"><b>简体中文</b></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-4.0.1-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="version 4.0.1">
  <img src="https://img.shields.io/badge/Windows-11-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="Windows 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="MIT license"></a>
</p>

## What is this

Atrium Glass is a fork of [Atrium Desktop](https://github.com/wynter-yaxley/atrium-desktop) v3.3.0. It keeps the upstream MIT licence and design language and provides a real-time refracting liquid-glass interface layer for Windows 11: a floating taskbar, menu bar, start menu, Launchpad, Spotlight, File Stacks, Now Playing, status ring and control centre, notifications, desktop widgets and Stage Manager.

- **Same habits**: pinning apps, switching windows, right-click menus and dropping files on icons work as they do in Windows.
- **One glass**: bars, panels, menus, notifications and widgets share one material that reflects the desktop behind them in real time.
- **No injection, no system files changed**; when you quit, Windows' own taskbar comes back as usual.
- For the full feature description and design rules, see the upstream documentation under [Upstream documentation and further reading](#upstream-documentation-and-further-reading).

## Relationship to upstream

- Forked from [`wynter-yaxley/atrium-desktop`](https://github.com/wynter-yaxley/atrium-desktop) **v3.3.0**. The original work is copyright `wynter-yaxley` and the Atrium Desktop contributors, used under the [MIT licence](LICENSE). Thanks to the upstream authors.
- This fork is maintained independently and versions from **v4.0.0**. The product name shown in the UI is **Atrium Glass** and the main executable is `AtriumGlass.exe`.
- For compatibility with existing settings and local pipes, the settings app `Atrium.Settings.exe`, the optional indexer service `AtriumIndexer` and the data folder `%LOCALAPPDATA%\Atrium` keep their upstream names.
- See [CHANGELOG.md](CHANGELOG.md) for the full list of changes relative to upstream.

## Changes since upstream

The main changes in Atrium Glass v4.0.0 relative to upstream v3.3.0:

### Added

- **Third glass material, "Clear glass"**: thin and crisp, zero blur and zero dispersion, the lightest of the three presets.
- **Standalone "Tint strength" slider**: at the default 0 the presets look exactly as before; raising it makes the tint stronger without lowering transparency.
- **System shortcut takeover**: `Win+S`, `Win+A`, `Win+X` and `Win+Tab` open Atrium's own Spotlight, control centre, quick links menu and Stage Manager instead of the Windows surfaces.
- **Title-bar material for all windows**: applies the system acrylic or mica backdrop to other applications' title bars without injecting into them, with an exclusion list.
- **Game protection**: new "Remember detected games" switch (off by default).
- **Launchpad desktop-shortcut import**: drag `.lnk` / `.url` shortcuts from the desktop onto the taskbar Launchpad icon (append) or onto the open Launchpad panel (placed where dropped); the right-click "Import desktop shortcuts" menu offers "Move to the Recycle Bin" and "Move to the Recycle Bin and hide system icons", with undo on the notification card.
- **Localization**: Simplified Chinese, Turkish (tr) and Russian (ru) strings for the new UI text.
- **New name and icon**: the product is renamed Atrium Glass (main executable `AtriumGlass.exe`); the app icon was redrawn — the "A" keeps the upstream geometry and colours on a newly drawn glass tile.

### Improved

- **Game protection**: recognises borderless fullscreen games; foreground changes are event-driven with pause latency under 40 ms; VRAM is released while paused; global hotkeys are no longer swallowed while a game is running.
- **Tray and notifications**: hardened interaction and notification paths.

### Fixed

- Dispersion had no visible effect under the default preset.
- Protocol URL entries in the Launchpad (such as `steam://`) could not be launched.
- Launchpad entries and desktop icons could overlap when "Auto arrange icons" was enabled.
- Repeatedly pausing and resuming game protection leaked about 15 MB of VRAM (including remote-control compatibility mode).
- The taskbar auto-hide state could remain after exiting.
- Entering or leaving a fullscreen game (when Atrium pauses) restored every background window Stage Manager had put away onto the desktop; they now stay minimized through the pause, return with no minimize animation and keep their groups and on-stage window.

### Performance

- **Idle polling backoff**: about 62 polls/s → 4 polls/s.
- **Panel capture cropping**: panel backup frames and secondary-screen capture now copy only the panel rectangle, saving about 94% of the bandwidth in a 4K drag.
- **VRAM**: dedicated VRAM use 147.7 MB → 128.1 MB.

## How this fork was made

The fork's changes were driven by the **repository maintainer**, who set the requirements, tried each change on real hardware and made the final calls. Most of the implementation was carried out by an AI agent:

- **Agent**: the main agent of MiniMax Code (MCode) desktop (routing name `mavis`), which also dispatched several sub-tasks for code changes, documentation, the icon redraw and verification.
- **Model**: `deepseek-flash`.
- **Split of work**: requirements, product judgement and final verification by the maintainer; code changes, tests, UI copy and documentation, the hand-drawn SVG icon and derived icon assets by the MCode agent under the maintainer's direction.

Every change went through automated tests and hands-on verification, but this fork is not an official upstream release and the upstream authors do not endorse it. Most changes were written by AI and may still have uncovered issues; use it with that in mind and back up important data.

**Tested on**: Windows 11 build 26300, 2560×1440 at 125% scaling, HDR, RTX 5070 Ti hybrid graphics. 807 native unit tests pass (1 skipped by design), together with settings-contract, localisation and lint checks; Settings, Launchpad, notifications, game protection and taskbar auto-hide changes were verified with real mouse and UI interaction. Other Windows versions and hardware have not been comprehensively tested.

**Feedback**: open an [Issue](https://github.com/wudixgdawang112/atrium-glass/issues) for bugs and suggestions (include your Windows build and `%LOCALAPPDATA%\Atrium\logs\core.log` if possible); report security problems privately as described in [SECURITY.md](SECURITY.md), not in a public issue.

## Installation

1. Download the latest zip from [Releases](https://github.com/wudixgdawang112/atrium-glass/releases) (the attachment name on the Release page is authoritative) and extract it into any ordinary folder.
2. Run `AtriumGlass.exe`. The glass taskbar appears at the bottom of the screen; on first run it imports the apps pinned to the Windows taskbar.
3. Double-click the Atrium Glass tray icon, or right-click it and choose 外观设置… (Appearance settings…), to open Settings: material, sizes, pinned apps, notifications, widgets and module switches are all there.
4. Right-click the tray icon and quit to exit completely. Settings live in `%LOCALAPPDATA%\Atrium`. If you turned on the optional Enhanced search in Spotlight, the `AtriumIndexer` service can be removed in Settings or during uninstall.

**Requirements**: Windows 11. GPU and driver notes follow the upstream documentation, see [docs/FAQ_EN.md](docs/FAQ_EN.md) (for example, laptops with two GPUs need one restart after first run, and remote-control/recording compatibility).

### Unsigned build and SmartScreen

The release package is not code-signed, so new files have no reputation with Windows yet and may be blocked on first run:

- **SmartScreen says "Windows protected your PC"**: choose *More info* › *Run anyway*.
- **"An Application Control policy has blocked this file"**: Smart App Control or an organisation's App Control policy refused the new files. Run `(Get-MpComputerStatus).SmartAppControlState` in PowerShell: if it says `On`, you can turn it off under Windows Security › App & browser control › Smart App Control (on some Windows versions it cannot be turned back on without reinstalling Windows); if it says `Off` and the file is still blocked, an organisation policy is the likely cause — ask the administrator to allow the Atrium Glass folder.

## Notes and known limitations

- **Fonts**: for MiSans licensing reasons the source repository does not carry the MiSans font files (kept out of Git); the GitHub Release portable zip bundles the three unmodified MiSans weights (as upstream does; credited on the Settings About page). Without them the UI falls back to **Segoe UI Variable** and the system Chinese font.
- **Third-party app icons**: trademarked logos of third-party apps (WeChat, QQ, Feishu, Spotify and others; `assets/apps/*.png` belong to their owners) are included neither in the source repository nor in the Release portable zip; in the Settings notification-sources / now-playing lists an installed app's icon is read from the program itself, otherwise a generic fallback glyph is shown.
- **Auto update**: `autoUpdate` is off by default so an update from the upstream repository cannot overwrite this fork's build. When enabled, updates are checked against this fork's Releases (`wudixgdawang112/atrium-glass`); verify the release package yourself before enabling it.
- **Translations**: the new Turkish (tr) and Russian (ru) strings have not been reviewed by native speakers; corrections are welcome.
- **Screenshots**: the README preview shows real Atrium Glass 4.0.0 captures; the other images under `docs/` are still the upstream documentation originals.
- For other known limits (remote-control/recording compatibility, hybrid-GPU fallback and so on), see [docs/FAQ_EN.md](docs/FAQ_EN.md).

### Preview

<p align="center">
  <img src="docs/images/readme/atrium-glass-desktop.jpg" alt="Atrium Glass 4.0.0: desktop with the liquid-glass dock" width="100%">
</p>

<p align="center">
  <img src="docs/images/readme/atrium-glass-launchpad.jpg" alt="Atrium Glass 4.0.0: Launchpad" width="100%">
</p>

<sub>Real Atrium Glass 4.0.0 captures on Windows 11 (2560x1440 at 125% scaling). The preview background photo is the bundled one under assets/backgrounds (Martin Martz, Unsplash License).</sub>

## Upstream documentation and further reading

The documents under `docs/` keep the upstream terminology: "Atrium" in the text refers to Atrium Glass, and `AtriumGlass.exe` is its main executable.

- **Design guidelines**: [docs/DESIGN_EN.md](docs/DESIGN_EN.md) · [docs/DESIGN.md](docs/DESIGN.md)
- **FAQ and self-check guide**: [docs/FAQ_EN.md](docs/FAQ_EN.md) · [docs/FAQ.md](docs/FAQ.md)
- **Control library**: [docs/CONTROLS_EN.md](docs/CONTROLS_EN.md) · [docs/CONTROLS.md](docs/CONTROLS.md)
- **Icon library**: [docs/ICONS_EN.md](docs/ICONS_EN.md) · [docs/ICONS.md](docs/ICONS.md)
- **Tray technical notes**: [docs/TRAY.md](docs/TRAY.md)
- **Settings protocol**: [docs/SETTINGS-PROTOCOL.md](docs/SETTINGS-PROTOCOL.md)
- **Migrating from older upstream versions**: [docs/UPGRADE-MIGRATION.md](docs/UPGRADE-MIGRATION.md)
- **This fork's changelog**: [CHANGELOG.md](CHANGELOG.md)
- **Upstream repository**: [wynter-yaxley/atrium-desktop](https://github.com/wynter-yaxley/atrium-desktop) — full feature description, original screenshots and release history.

## Building

Needs the .NET 10 SDK and Visual Studio or the Build Tools with the C++ workload and the Windows SDK (CMake 3.25+).

```powershell
./tools/build.ps1          # add -Zip for a package; see the script for the output folder
```

The core is C++20 (Win32, Direct3D 11, DirectComposition); the settings app is WinUI 3.

## Credits

- Upstream [Atrium Desktop](https://github.com/wynter-yaxley/atrium-desktop), its author `wynter-yaxley` and all contributors: the design, core implementation and documentation come from upstream.
- Icon masters start from [Tabler Icons](https://tabler.io/icons) (MIT); preview photographs are by Martin Martz (Unsplash License); input-method glyph outlines come from Noto Sans CJK SC (SIL OFL 1.1). See [NOTICE](NOTICE).

## Licence

[MIT](LICENSE). Upstream copyright belongs to `wynter-yaxley` and the Atrium Desktop contributors; modifications are copyright the Atrium Glass contributors. Visually inspired by Apple's Liquid Glass; this project is not affiliated with Apple or Microsoft.
