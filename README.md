# NestDrive
<img width="4800" height="2520" alt="MyNAS-Nestdrive · Open Graph" src="https://github.com/user-attachments/assets/fbbac69e-a157-422e-80e6-dcc3aeacb96d" />



**Turn a PC you already own into private network-attached storage, reachable from anywhere, with no cloud subscription and no third-party server holding your files.**

A native cross-platform desktop application in **C++17 and Qt 6** — not an Electron wrapper, not a browser extension, and not a container. It runs as a tray application, serves your files over HTTP/HTTPS to any device with a browser, and handles the genuinely hard part: being reachable from outside your house without you needing to understand NAT.

```
┌─ Your laptop ─────────────┐        ┌─ Your phone, anywhere ─┐
│  NestDrive (tray)         │        │                        │
│    ├─ HTTP server         │◄──────►│  Any browser           │
│    ├─ SQLite + sessions   │        │  No app to install     │
│    └─ Thumbnails, video   │        │                        │
└───────────────────────────┘        └────────────────────────┘
         ▲
         └─ Tailscale overlay · public link + DDNS · LAN only
```

| | |
|---|---|
| **Language** | C++17 |
| **Framework** | Qt 6.10 (Widgets, Network, Sql) |
| **Platforms** | Windows 10/11, macOS (Apple Silicon), Linux x86_64 |
| **Source** | ~25,900 lines across 114 files |
| **Tests** | 767 cases in 46 suites, no mocking framework |
| **CI** | Three-platform build and test on every push |
| **License** | MIT |

---

## Contents

- [What it does](#what-it-does)
- [Why it exists](#why-it-exists)
- [Install a release](#install-a-release)
- [Documentation](#documentation)
- [Architecture](#architecture)
- [Engineering decisions worth reading about](#engineering-decisions-worth-reading-about)
- [Testing](#testing)
- [Build it yourself](#build-it-yourself)
- [Release pipeline](#release-pipeline)
- [Contributing](#contributing)
- [Platform support](#platform-support)
- [Roadmap](#roadmap)
- [License](#license)

---

## What it does

**Share a folder.** Point NestDrive at a drive or directory. It serves a browsable file listing to any device on the network — no client software, just a browser.

**Reach it from anywhere.** Three routes, picked automatically or chosen explicitly:

| Route | How it works | Needs |
|---|---|---|
| **This network only** | Plain LAN serving | Nothing |
| **Tailscale** | WireGuard overlay, HTTPS on a real certificate | Tailscale on both devices |
| **Public link** | Port forward + dynamic DNS hostname | A router you can configure, and a public IP |

**Accounts and permissions.** Argon2-hashed passwords, server-side sessions, per-user path permissions, an audit log, and rate limiting on failed sign-ins.

**Media.** Thumbnails for photos and video (ffmpeg frame extraction), HTTP range requests so video seeks properly, on-the-fly transcoding, and admission control so three simultaneous streams do not take the machine down.

**Tells you what is wrong.** The honest differentiator. Remote access has about a dozen failure modes — carrier NAT, a second router, UPnP disabled, a DDNS hostname pointing at the wrong record type, a certificate for the wrong name, a firewall silently dropping packets — and each needs a different fix. NestDrive diagnoses which one it is and says so in a sentence, rather than reporting "could not connect".

---

## Why it exists

Cloud storage costs a subscription for ever and puts your files on somebody else's computer. The self-hosted alternatives are mostly Docker stacks that assume you are comfortable with reverse proxies and Let's Encrypt.

The gap is a thing you install on the laptop that is already on, that serves your files, and that handles the networking without a tutorial. The networking is the actual problem — not the file serving — and most of the engineering here went into it.

---

## Install a release

Download from the [Releases](https://github.com/RamKrishnakumar/personal-nas-cloud/releases) page. Nothing needs building.

| Platform | File | Notes |
|---|---|---|
| **Windows 10/11 (x64)** | `NestDrive-<version>-windows-x64.exe` | Installer; a portable `.zip` is published alongside. SmartScreen warns because the binary is unsigned — **More info → Run anyway**. |
| **macOS (Apple Silicon)** | `NestDrive-<version>-macos-arm64.dmg` | Open and drag to Applications. First launch is blocked — see below. |
| **Linux (x86_64)** | `NestDrive-<version>-linux-x86_64.AppImage` | `chmod +x` and run. No installation. |

Video features need `ffmpeg` on `PATH`; browsing, photos and sharing work without it.

Releases marked **Pre-release** are test builds. They work, and they are there to be tried before a version is cut — see [Release pipeline](#release-pipeline).

### Upgrading on Windows

Just run the new installer. It closes NestDrive if it is running — including from the notification area, where it lives after its window is closed — removes the previous version's files, and installs over the top. Your settings, database and thumbnails are in `%APPDATA%` and are untouched.

### Opening it on macOS the first time

macOS will say NestDrive **"is not verified"**, and the only button offered is **Move to Bin**. Do not use it. The app is not damaged; it has no Apple Developer signature, and since macOS 15 right-click → Open is no longer a way past that.

1. Click **Done** or **Cancel** — *not* Move to Bin.
2. **System Settings → Privacy & Security**.
3. Scroll to *"NestDrive was blocked to protect your Mac"* and click **Open Anyway**.
4. Authenticate and launch again. It opens from then on.

Both this and the SmartScreen prompt are because the packages are unsigned — a yearly certificate rather than a code change. [docs/CI-CD.md](docs/CI-CD.md) covers what signing involves.

---

## Documentation

**Using NestDrive? Start with the [User Guide](docs/GUIDE.md).** The same guide is built into the application — press **User guide** on the toolbar. It is compiled into the binary rather than fetched, because it is needed most when the network is not cooperating, and `docs/GUIDE.md` is the single copy the application renders.

| Document | For | Covers |
|---|---|---|
| [GUIDE.md](docs/GUIDE.md) | **Users** | Setup, remote access, port forwarding, DDNS, email, HTTPS, logs, troubleshooting |
| [REMOTE-ACCESS.md](docs/REMOTE-ACCESS.md) | Users and developers | Remote access in depth, with the reasoning and every known failure mode |
| [CI-CD.md](docs/CI-CD.md) | Developers | Pipelines, packaging, releases, and crash-debugging technique |
| [MANUAL-TESTS.md](docs/MANUAL-TESTS.md) | Developers | Acceptance checks that cannot be automated |
| [CHANGELOG.md](CHANGELOG.md) | Everyone | Every released version, generated from the commit history |

Around 3,800 lines of documentation. The comments in the source carry the same weight — most non-obvious decisions are explained where they are made, including the ones that were wrong first.

---

## Architecture

Layered static libraries with the GUI at the top. The constraint that shapes everything: **no test links the executable**, so anything worth testing has to live below it.

```
                 ┌───────────────────────────┐
                 │  MyNAS (executable)       │   Qt6::Widgets
                 │  MainWindow, dialogs,     │   ← no tests reach here
                 │  tray                     │
                 └───────────┬───────────────┘
                             │
        ┌────────────────────┼────────────────────┐
        │                    │                    │
┌───────▼────────┐  ┌────────▼───────┐  ┌─────────▼────────┐
│ nestdrive_core │  │ nestdrive_     │  │ nestdrive_media  │
│                │  │ handlers       │  │                  │
│ Remote access, │  │ Routing, auth  │  │ Thumbnails,      │
│ TLS choice,    │  │ gate, file API │  │ frame extraction,│
│ DDNS, SMTP,    │  │ embedded web   │  │ transcoding      │
│ settings,      │  └────────┬───────┘  └─────────┬────────┘
│ logging        │           │                    │
└───────┬────────┘  ┌────────▼───────┐  ┌─────────▼────────┐
        │           │ nestdrive_auth │  │ nestdrive_db     │
        │           │ Argon2, keys,  │  │ SQLite, schema   │
        │           │ sessions, ACL  │  │ migrations,      │
        │           └────────┬───────┘  │ audit log        │
        │                    └──────────┴─────────┬────────┘
┌───────▼──────────────────────────────────────────▼────────┐
│ nestdrive_http                                            │
│ Request parsing, range requests, MIME, compression,        │
│ admission control, worker threads, path resolution         │
└────────────────────────────────────────────────────────────┘
```

**`nestdrive_http`** — the protocol layer. Request parsing, `Range` headers for video seeking, MIME detection, gzip, a thread pool, and admission control that bounds concurrent transfers by detected hardware tier. Knows nothing about files or users.

**`nestdrive_db` / `nestdrive_auth`** — SQLite with versioned migrations, an append-only audit log, Argon2id password hashing, server-side sessions, per-path permissions, and login rate limiting.

**`nestdrive_media`** — thumbnail generation and caching, ffmpeg frame extraction, transcoding, and a background scanner that defers to battery state and to any transfer in progress.

**`nestdrive_core`** — everything about *reaching* the machine. Connection classification, UPnP, Tailscale integration, certificate selection, DDNS, SMTP (hand-written; Qt has no SMTP client), settings validation, and structured logging.

**`MyNAS`** — Qt Widgets, the tray, and the dialogs. Deliberately thin: it gathers facts, hands them to a pure function, and renders the answer.

The web interface is plain ES modules with no build step, compiled into the binary with `qt_add_resources` so the application has no companion files.

---

## Engineering decisions worth reading about

These are the ones with a story. Each is documented at length where it lives.

### Logic lives where a test can link it

The recurring lesson. Every bug that survived more than a day did so because the logic was inside a Qt object that no test could reach — a network callback, a dialog, a signal handler.

So the pattern is: gather facts in the UI, decide in a pure function in `nestdrive_core`, render the result. `planAnnouncement()`, `interpretExternalReach()`, `planSafeMode()`, `chooseTls()`, `diagnoseRemoteAccess()`, `planDdnsPush()` are all pure, all tested exhaustively, and all were extracted *after* a bug hid in the imperative version.

### Deleting a QObject inside its own signal handler

`UpnpClient` destroyed its own `QUdpSocket` from that socket's `readyRead` handler, tearing down the notifier the event dispatcher was mid-activation on. Access violation in `QObject::doActivate()`, inside Qt, with no frame of ours on the stack.

It only fired when a router actually answered SSDP, so it lay dormant for two releases. The fix is `release()` + `disconnect()` + `deleteLater()`; the same defect was in `ListenerProbe`. The regression test was verified by reverting the fix and watching it segfault.

### Measuring from outside beats reasoning from inside

A day was spent comparing addresses to work out why a public link failed. One HTTP request from an external vantage point settled it in seconds: `ECONNREFUSED`, not a timeout — so packets *were* arriving and a device *was* answering with a reset, which rules out carrier NAT and ISP filtering and leaves the router not forwarding.

That distinction became a feature. The **Check from outside** button asks an external service to connect back, and refused-versus-timed-out is the whole diagnosis.

### An RFC 1918 address means different things in different places

A private address on a *host* is normal. A private address on a **router's WAN side** is conclusive evidence of a second router in the house, because a provider's NAT hands out carrier or public space and never `192.168.x`. That distinction separates `DoubleNat` (fixable, and the public address is still yours) from `CarrierNat` (final).

It also matters which router answers: SSDP is multicast, so any UPnP device on the LAN can reply and be mistaken for the gateway. NestDrive believes only the device that is actually its default route.

### Installed builds were writing their logs to nowhere

There was no `qInstallMessageHandler`, so every `qInfo` and `qWarning` — several hundred of them, written precisely because somebody would one day need them — was formatted and discarded. A Windows GUI build sends them to `OutputDebugString`; a macOS bundle launched from Finder sends them to an unread stdout.

The cost was concrete: the line naming which TLS backend Qt actually loaded, which is the one fact that explains a handshake failing on a machine where the certificate, key, binding and firewall are all correct, had been printing to nowhere on every start while the same question was investigated twice from the outside.

There is no queue and no writer thread, because dropping `qDebug` unless verbose is asked for keeps the volume at a few lines a minute. That one decision removed the need for a bounded queue and a message-discarding policy.

### CPack passes NSIS fragments through CMake twice

`include(CPack)` writes `set(VAR "<value>")` verbatim into `CPackConfig.cmake`, and `cpack` then re-reads that file **as CMake**. So quoted-argument escapes are applied on the second pass: an NSIS newline written the obvious way, `$\n`, arrives intact and is then turned into `$` plus a real line break before `makensis` sees it. NSIS strings cannot span lines, so a one-line `MessageBox` came out across five and the installer failed to compile — reported only as "Problem running NSIS command", with the reason in a log file inside the discarded build tree.

Bracket arguments protect the first pass and not the second. `scripts/check-nsis-escapes.cmake` now performs the same round trip and fails the build if an escape would not survive it.

### A 200 response is not an address

The public-address check parses what it gets rather than trusting it. A captive portal answers with a login page, a proxy answers with its own address, and an NXDOMAIN-hijacking resolver — which this project met in the wild, serving advertisements for a mistyped hostname — answers with HTML. All three return 200.

`QHostAddress` also accepts `inet_aton`'s legacy short forms, so `1.2.3` parses cheerfully as `1.2.0.3`. Without a round-trip check, a service answering with that would have NestDrive publish an address nobody is at.

---

## Testing

**767 cases across 46 suites, roughly 17,900 lines** — about 70% as much test code as production code. No mocking framework.

Fakes are built rather than mocked where the real shape matters: a scripted SMTP server for the hand-written client, a stand-in for the `tailscale` CLI, a fake ffmpeg, an HTTP service that returns a canned address. The reasoning is that a mock asserts the code called what you expected, and a fake asserts the code works — and for a protocol with eight ordered steps, the ordering is the thing most likely to be wrong.

```bash
ctest --test-dir build --output-on-failure -j 2
```

Two notes that cost real time to rediscover:

- **On Windows the Qt DLLs must be on `PATH`**, or every suite exits `0xc0000135` (`STATUS_DLL_NOT_FOUND`) with no output at all:
  `export PATH="/c/Qt/6.10.3/mingw_64/bin:/c/Qt/Tools/mingw1310_64/bin:$PATH"`
- **`-j 2`, not more.** A dozen suites bind real TCP sockets on localhost and start competing for ports above that.

### What the suites deliberately do not cover

There are no widget tests. Every suite links `nestdrive_core`, `nestdrive_handlers` or below, none of which pulls in `Qt6::Widgets` — which is what lets them run on a headless runner with no GUI plugins deployed. Adding a `QApplication` to one suite would mean deploying those plugins for all of them.

So the rules behind the UI live outside it and are tested there: `validateSettings()` rather than `SettingsDialog`, `chooseTls()` rather than `onToggleServer()`, `diagnoseRemoteAccess()` rather than the three dialogs that display it. What is left untested is the arrangement of the widgets, and [docs/MANUAL-TESTS.md](docs/MANUAL-TESTS.md) is the checklist for that.

---

## Build it yourself

### Prerequisites

| Tool | Version | Notes |
|---|---|---|
| Qt | 6.10+ | Widgets, Network, Sql; `qtimageformats` for TIFF |
| CMake | 3.16+ | Bundled with the Qt installer |
| Compiler | MSVC 2022, MinGW 13+, GCC, or Clang | |
| Ninja | any | Bundled with the Qt installer |

### Command line

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure -j 2
```

Useful options: `-DNESTDRIVE_BUILD_TESTS=OFF`, `-DNESTDRIVE_BUILD_BENCH=OFF`, `-DNESTDRIVE_VERSION=X.Y.Z`.

### Qt Creator

Open `CMakeLists.txt`, pick a kit, Configure, then <kbd>Ctrl</kbd>+<kbd>R</kbd>.

### Packaging

```bash
cmake --install build --prefix dist
```

Produces a runnable tree: on Windows the executable with its Qt DLLs and plugins beside it, on macOS a deployed `MyNAS.app`, on Linux an FHS tree that `linuxdeploy` turns into an AppImage. CI does all three on every push — see [docs/CI-CD.md](docs/CI-CD.md) for the exact commands if you want a `.dmg` or an installer locally.

### Configuration

**Use the Settings button.** Nothing has to be edited by hand. Settings live in a `config.ini` that is **never committed** — it holds credentials — in a per-user directory:

| Platform | Location |
|---|---|
| Windows | `%APPDATA%\NestDrive\` |
| macOS | `~/Library/Application Support/NestDrive/` |
| Linux | `~/.local/share/NestDrive/` |

The same directory holds the database, the thumbnail cache, any certificate NestDrive manages, and `logs/nestdrive.log`. `config.ini.example` documents every key.

It is not beside the executable because that is not writable on an installed build — `C:\Program Files` for a standard account, signed payload inside a macOS bundle, a read-only mount inside an AppImage. Up to v0.6 it was, and every setting changed in the window was silently forgotten.

---

## Release pipeline

Releases are published by merging `main` into `production`. The design goal was to make a package testable **before** that merge, so finding a bug does not mean having already published it.

| Trigger | Builds | Publishes | Who gets it |
|---|---|---|---|
| Push to any branch | 3 platforms + 767 tests | — | nobody |
| **PR → `main`** | + all three packages | Build artifacts, labelled with the PR number and commit | you, for testing |
| **Merge to `main`** | + all three packages | **Pre-release** `v0.9.0-rc.N` | anyone you point at it |
| **PR → `production`** | + all three packages | Build artifacts | proves it will package |
| **Merge to `production`** | + all three packages | **Release** `v0.9.0`, and the changelog | everyone |

A pre-release cannot carry `-rc.3` in its version number — `project(VERSION)` takes only `MAJOR.MINOR.PATCH` — so `NESTDRIVE_BUILD_ID` carries it instead and is logged at startup. Three candidates of one version are therefore distinguishable in a bug report.

**Versions are derived, never written down.** `scripts/next-version.sh` reads the Conventional Commits since the last release tag: `feat:` raises the minor, `fix:` and `perf:` raise the patch, everything else is recorded without moving the number. Below 1.0 a breaking change raises the minor rather than announcing a stability that has not been decided on. Nothing is committed back — the tags are the record.

`CHANGELOG.md` is generated from the same history and written only when a release is published. CI checks it against the tags, so it cannot drift from what was actually released.

---

## Contributing

Issues and pull requests are welcome.

**Commit messages are published.** They decide the version number and become the changelog and the release notes, so they are checked:

```bash
git config core.hooksPath .githooks     # once, per clone
```

That installs a `commit-msg` hook rejecting anything that would not survive being published. Check a subject before committing with:

```bash
sh scripts/check-commit-subject.sh "feat(ui): add a picker for the shared folder"
```

Format is [Conventional Commits](https://www.conventionalcommits.org):

```
<type>[(<scope>)][!]: <subject>
```

`feat` (minor) · `fix`, `perf` (patch) · `refactor`, `docs`, `test`, `build`, `ci`, `chore`, `style`, `revert` (no version change). `!` before the colon marks a breaking change.

Pull requests into `main` are squash-merged, so **the PR title becomes the commit on `main`** — and is therefore what the changelog is built from. It is checked by the same script.

---

## Platform support

| Platform | Builds | Verified on real hardware |
|---|---|---|
| Windows 10/11 x64 | MinGW 13.1 and MSVC 14.50 | **yes** — primary development machine |
| macOS Apple Silicon | Clang, in CI | partly — runs, remote access still being worked through |
| Linux x86_64 | GCC, in CI | **no** |

The platform-specific code — memory and disk detection in [HardwareTier.cpp](src/http/HardwareTier.cpp), battery detection in [ThumbnailScanner.cpp](src/media/ThumbnailScanner.cpp), case-sensitivity in [PathResolver.cpp](src/http/PathResolver.cpp), default-gateway lookup in [LocalAddress.cpp](src/core/Net/LocalAddress.cpp) — has real branches for all three, but the Linux ones are compiled by CI and have never been exercised by a person. Treat Linux as *builds and should work* rather than *verified*.

---

## Roadmap

| Version | Status | |
|---|---|---|
| v0.1 | ✅ | Native file browser, system tray |
| v0.2 | ✅ | Background HTTP file server — LAN access |
| v0.3 | ✅ | Photo and video preview, inline viewer |
| v0.4 | ✅ | DDNS auto-updater, `config.ini`, settings |
| v0.5 | ✅ | Range requests, compression, admission control |
| v0.6 | ✅ | Authentication, sessions, permissions, audit log |
| v0.7 | ✅ | HTTPS by default, per-user data directory, packaging |
| v0.8 | ✅ | Remote access diagnosis, email notifications, UPnP, external reachability check |
| v0.9 | ▶ | Structured logging, release pipeline, seamless upgrade |
| Later | | Hardware-accelerated transcoding · in-app updates · local AI photo management (blur detection, face clustering, semantic search) via Ollama Vision, entirely offline |

[Roadmap.md](Roadmap.md) has the detail.

---

## License

MIT — free to use, modify and distribute.

> Built by **Ram Krishna** as a deep dive into systems programming, cross-platform C++, and the parts of home networking that are usually hidden behind somebody else's server.
