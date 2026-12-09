# PlanetCapture Rust

## Requirements

- Windows 10/11 x64
- Current stable Rust toolchain with the MSVC target
- Visual Studio 2022 C++ Build Tools
- Optional vendor runtimes and devices for hardware operation

FFmpeg is required for UVC and network-video cameras. ASCOM device support uses
the installed Windows COM drivers. Optional external executables are configured
inside the application or QuickStart.

## Build and test

```powershell
cd D:\Unity\PlanetCapture\rust
cargo build -p planetcapture-app
cargo build -p planetcapture-quickstart
cargo test --workspace
cargo clippy --workspace --all-targets -- -D warnings
```

Outputs:

- `target\debug\planetcapture-app.exe`
- `target\debug\planetcapture_quickstart.exe`

The debug executables retain symbols and unoptimized dependency code, so they
are substantially larger than distributable builds. Build an optimized release
executable with:

```powershell
cargo build -p planetcapture-app --release
cargo build -p planetcapture-quickstart --release
```

Release executables are written to:

- `target\release\planetcapture-app.exe`
- `target\release\planetcapture_quickstart.exe`

The release profile uses Fat LTO, one code-generation unit, symbol stripping
and abort-on-panic to reduce executable size and compile dead code away. The
embedded 9,087-item lunar catalog is stored as gzip data and expanded when the
overlay first needs it. On the current Windows x64 build, the standalone desktop
executable is 19,649,024 bytes (18.74 MiB).

## Run

```powershell
cargo run -p planetcapture-app
cargo run -p planetcapture-quickstart
```

The `planetcapture-app` package also provides diagnostic binaries. Its
`default-run` entry selects the desktop application, so the command above is
unambiguous.

The main application starts with the built-in simulator. Select real cameras or
ASCOM devices from the visible top navigation.

To expose only the local authenticated automation API:

```powershell
$env:PLANETCAPTURE_AUTOMATION_TOKEN = "replace-with-a-long-random-token"
cargo run -p planetcapture-app -- --automation-port 8650
```

## QuickStart CLI

```powershell
cargo run -p planetcapture-quickstart -- --scan D:\Captures --output scan.json
```

Machine-readable profile errors are written as:

```json
{"ok": false, "error": "..."}
```

## Network features

- JPL Horizons and CDS Sesame add or resolve targets.
- VizieR supplies HR, Hipparcos and Gaia DR3 stars around a solved field.
- NOAA supplies GOES, SUVI and active-region data.
- Helioviewer supplies time-matched solar references.
- NASA SVS Dial-A-Moon supplies phase, libration and lunar reference images.

Reference images and metadata are cached under
`%LOCALAPPDATA%\PlanetCapture\Rust`.

## Validation records

- `MAP.md` records implementation waves and status.
- `PARITY.md` contains the software parity and external-blocker audit.
- `HANDOFF.md` contains the current verification baseline.
- `raw_frame_metrics\evidence` contains C++/Rust behavior and performance evidence.

Hardware-specific acceptance requires the actual camera, mount, focuser,
rotator, dome, switch, cover/calibrator, PHD2 installation and network endpoint.
Those optional runtimes and vendor drivers are installed separately from the
standalone executable.
