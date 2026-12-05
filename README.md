# MyNAS-Nestdrive

A cross-platform, native desktop NAS (Network Attached Storage) application built with **C++17 and Qt6**.
Runs directly on the OS with zero browser dependency — lightweight, fast, and privacy-first.

---

## Table of Contents
- [Documentation](#documentation)
- [Overview](#overview)
- [Features](#features)
- [Tech Stack](#tech-stack)
- [Project Structure](#project-structure)
- [Install a release](#install-a-release)
- [Platform support](#platform-support)
- [Getting Started](#getting-started)
- [Build Instructions](#build-instructions)
- [Roadmap](#roadmap)
- [Contributing](#contributing)
- [License](#license)

---

## Documentation

**If you are using NestDrive, start with the [User Guide](docs/GUIDE.md).** It covers
choosing the folder to share, the three ways of reaching your files from outside the
house, setting up a public link (router port forwarding and a dynamic DNS hostname),
email notifications, HTTPS, and what to check when something is not working.

The same guide is built into the application — press **User guide** on the toolbar.
It is compiled into the binary rather than fetched, because it is most needed exactly
when the network is not cooperating. There is only one copy of the text:
`docs/GUIDE.md` is what the application renders.

| Document | For | Covers |
|---|---|---|
| [GUIDE.md](docs/GUIDE.md) | **Users** | Setup, remote access, port forwarding, DDNS, email, HTTPS, troubleshooting |
| [REMOTE-ACCESS.md](docs/REMOTE-ACCESS.md) | Users and developers | Remote access in depth, with the reasoning and the failure modes |
| [CI-CD.md](docs/CI-CD.md) | Developers | Pipelines, packaging, release process, debugging techniques |
| [MANUAL-TESTS.md](docs/MANUAL-TESTS.md) | Developers | Acceptance checks that cannot be automated |

---

## Overview

NestDrive-NAS turns your always-on laptop or PC into a personal Network Attached Storage system.
All your files are accessible from anywhere — no cloud subscriptions, no third-party servers,
full control over your own data.

Future versions will include AI-powered photo management (blur detection, face clustering)
using locally running Ollama Vision models — completely offline and private.

---

## Features

### Currently Available (v0.1)
- [x] Native file browser pointing to dedicated storage drive
- [x] System tray daemon — app stays alive in background when window is closed
- [x] Double-click tray icon to reopen window
- [x] Quit from tray context menu

### Coming Soon
- [ ] LAN file server — access files over local network
- [ ] Port forwarding + DDNS — access from anywhere via internet
- [ ] Settings panel — configure NAS root folder, port, and network options
- [ ] User authentication — JWT-based login for remote access
- [ ] AI Photo Management — blur detection via OpenCV
- [ ] Face clustering — group photos by person using Ollama Vision + ChromaDB
- [ ] Semantic photo search — "Show me beach photos" using local LLM
- [x] Linux and macOS builds — packaged by CI, not yet verified on real hardware

---

## Tech Stack

| Layer | Technology |
|---|---|
| Language | C++17 |
| UI Framework | Qt6 Widgets |
| Build System | CMake 3.16+ |
| File I/O | Qt QFileSystemModel + std::filesystem |
| Networking (upcoming) | Qt Network → Boost.ASIO (Phase 2) |
| Database (upcoming) | Qt SQL + SQLite |
| AI Layer (upcoming) | OpenCV + Ollama Vision (Llama 3.2) |
| Compiler (Windows) | MinGW 64-bit / MSVC2022 |

---

## Project Structure

MyNAS/
├── CMakeLists.txt # CMake build configuration
├── README.md # Project documentation
├── .gitignore # Git ignore rules
└── src/
├── main.cpp # Application entry point
└── ui/
├── MainWindow.h # Main window declaration
├── MainWindow.cpp # Main window — file browser UI
├── TrayManager.h # System tray declaration
└── TrayManager.cpp # System tray icon and context menu


> Architecture is intentionally modular — UI, networking, database, and AI layers
> are kept separate so each component can be swapped independently as the project scales.

## Configuration

**Use the Settings button in the application.** Nothing here has to be edited by
hand: the storage folder, the port, how the library is reached from outside, the
Tailscale program's location and your own certificate paths are all in there, with
the current status of each shown beside it.

Settings are stored in a `config.ini` that is **never committed to GitHub**, since it
holds credentials. From v0.7 it lives in a per-user directory rather than beside the
executable:

| Platform | Location |
|---|---|
| Windows | `%APPDATA%\NestDrive\config.ini` |
| macOS | `~/Library/Application Support/NestDrive/config.ini` |
| Linux | `~/.local/share/NestDrive/config.ini` |

The Settings dialog shows the exact path under **Advanced**, and the same directory
holds the database, the thumbnail caches and any certificate NestDrive manages itself.

### Why it moved

Beside the executable is not writable on an installed build. On Windows that is
`C:\Program Files\NestDrive`, where a standard account cannot write — so every
setting changed in the window was silently forgotten, and the file was never created
for anyone to hand-edit either. Inside a macOS `.app` bundle it is signed payload,
and inside a Linux AppImage the mount is read-only and vanishes on exit.

A `config.ini` in either old location is imported once, automatically, the first time
the new one is absent. Nothing is deleted, and a file already in the new location
always wins.

### Editing the file directly

Still supported, and occasionally useful for a backup or for copying a setup between
machines. Close NestDrive first — it writes the file on exit from the Settings dialog
and will overwrite your edits. `config.ini.example` documents every key.

---

## Install a release

Download from the [Releases](https://github.com/RamKrishnakumar/personal-nas-cloud/releases)
page. Nothing needs to be built.

| Platform | File | Notes |
|---|---|---|
| **Windows 10/11 (x64)** | `NestDrive-<version>-windows-x64.exe` | Installer. A portable `.zip` is published alongside it. SmartScreen warns because the binary is unsigned — **More info → Run anyway**. |
| **macOS (Apple Silicon)** | `NestDrive-<version>-macos-arm64.dmg` | Open it and drag NestDrive to Applications. First launch is blocked — see below. |
| **Linux (x86_64)** | `NestDrive-<version>-linux-x86_64.AppImage` | `chmod +x` and run. No installation. TIFF photos get no thumbnail — see [docs/CI-CD.md §6](docs/CI-CD.md). |

Video features need `ffmpeg` on `PATH`; photos, browsing and sharing work without it.
Reaching your library from outside the house is set up in the app under **Settings →
Remote access**, which reports exactly how far the setup has got and what is stopping
it — see [docs/REMOTE-ACCESS.md](docs/REMOTE-ACCESS.md).

### Upgrading on Windows

NestDrive keeps running in the notification area after its window is closed, and
Windows will not let a running program be overwritten. Up to v0.7 the installer hit
that and reported:

> Error opening file for writing: `C:\Program Files\NestDrive\MyNAS.exe`

From v0.8 the installer notices, offers to close NestDrive, and waits for it to go.
On an older installer, quit NestDrive from its tray icon first.

### Opening it on macOS the first time

macOS will say NestDrive **"is not verified"** or **"cannot be opened"**, and the only
button offered is **Move to Bin**. Do not use it. The app is not damaged; it has no
Apple Developer signature, and since macOS 15 Apple no longer accepts right-click →
Open as a way past that.

1. Click **Done** or **Cancel** — *not* Move to Bin.
2. Open **System Settings → Privacy & Security**.
3. Scroll down. There is a line reading *"NestDrive was blocked to protect your Mac"*
   with an **Open Anyway** button. Click it.
4. Authenticate, then launch NestDrive again. It opens, and keeps opening from then on.

Both this and the Windows SmartScreen prompt exist because the packages are not
code-signed — a yearly certificate rather than a code change.
[docs/CI-CD.md §5](docs/CI-CD.md) covers what signing would involve and what it costs.

---

## Platform support

| Platform | Builds | Tested on real hardware |
|---|---|---|
| Windows 10/11 x64 | MinGW 13.1 and MSVC 14.50 | yes — this is the development machine |
| Linux x86_64 | GCC, in CI | **no** |
| macOS Apple Silicon | Clang, in CI | **no** |

The platform-specific code — memory and disk detection in
[HardwareTier.cpp](src/http/HardwareTier.cpp), battery detection in
[ThumbnailScanner.cpp](src/media/ThumbnailScanner.cpp), case-sensitivity in
[PathResolver.cpp](src/http/PathResolver.cpp) — has real branches for all three, but
the Linux and macOS ones are compiled by CI and have never been exercised by a person.
Treat those two as *builds and should work* rather than *verified*.

---

## Getting Started

### Prerequisites

| Tool | Version | Download |
|---|---|---|
| Qt6 + Qt Creator | 6.x or later | [qt.io/download](https://www.qt.io/download-open-source) |
| CMake | 3.16+ | Bundled with Qt installer |
| Compiler | MinGW 64-bit or MSVC2022 | Bundled with Qt (MinGW) |

### Installation

1. Clone the repository:
```bash
git clone https://github.com/YourUsername/MyNAS.git
cd MyNAS

```

2. Open in Qt Creator:

    File → Open File or Project

    Select CMakeLists.txt

    Choose kit: Desktop Qt 6.x.x MinGW 64-bit

    Click Configure Project

3. Build and Run:

    Press Ctrl+R or click the green Run button


### Build Instructions
Using Qt Creator (Recommended)

File → Open → CMakeLists.txt → Configure → Ctrl+R

Using Command Line

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The binary will be output to build/ or build/Release/.

### Tests

```bash
ctest --test-dir build --output-on-failure -j 2
```

37 suites. Two notes that cost real time to rediscover:

- **On Windows the Qt DLLs must be on `PATH`**, or every suite exits `0xc0000135`
  (`STATUS_DLL_NOT_FOUND`) with no output at all —
  `export PATH="/c/Qt/6.10.3/mingw_64/bin:/c/Qt/Tools/mingw1310_64/bin:$PATH"`.
- **`-j 2`, not more.** A dozen suites bind real TCP sockets on localhost and start
  competing for ports above that.

### What the suites deliberately do not cover

There are no widget tests. Every suite links `nestdrive_core`, `nestdrive_handlers` or
below, none of which pulls in `Qt6::Widgets` — which is what lets them run on a
headless runner with no Gui plugins deployed. Adding a `QApplication` to one suite
would mean deploying those plugins for all of them.

So the rules behind the UI live outside it and are tested there: `SettingsDraft` and
`validateSettings()` rather than `SettingsDialog`, `chooseTls()` rather than
`onToggleServer()`, `diagnoseRemoteAccess()` rather than the three dialogs that
display it. What is left untested is the arrangement of the widgets, and
[docs/MANUAL-TESTS.md](docs/MANUAL-TESTS.md) is the checklist for that.

### Building a package yourself

```bash
cmake --install build --prefix dist
```

That produces a runnable tree: on Windows the executable with its Qt DLLs and plugins
beside it, on macOS a deployed `MyNAS.app`. On Linux it produces an FHS tree that
`linuxdeploy` turns into an AppImage.

CI does this on all three platforms on every push, and publishes installers from the
`production` branch. See [docs/CI-CD.md](docs/CI-CD.md).

### Roadmap

v0.1  ✅  Native file browser + system tray (current)
v0.2  ✅  Background HTTP file server — LAN access
v0.3  ✅  Port forwarding + DDNS config in Settings UI
v0.4  ✅ Released | main | DDNS auto-updater (No-IP), AppConfig, config.ini |
More details you will find under Roadmap.md file[Roadmap.md]

### Contributing

This project is in active early development. Contributions, suggestions,
and issue reports are welcome.

    Fork the repository

    Create a feature branch: git checkout -b feature/your-feature

    Commit your changes: git commit -m "Add your feature"

    Push to the branch: git push origin feature/your-feature

    Open a Pull Request

### License

This project is licensed under the MIT License — free to use, modify, and distribute.

    Built by Ram Krishna — a personal project to learn
    systems programming, cross-platform C++, and local AI integration.
