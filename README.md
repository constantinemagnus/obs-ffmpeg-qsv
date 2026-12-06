# OBS Studio FFmpeg QuickSync AV1 & HEVC Plugin (`obs-ffmpeg-qsv`)

An OBS Studio video encoder plugin exposing FFmpeg's Intel Quick Sync Video hardware encoders:
- **FFmpeg QuickSync AV1** (`ffmpeg_qsv_av1` -> FFmpeg `av1_qsv`)
- **FFmpeg QuickSync HEVC** (`ffmpeg_qsv_hevc` -> FFmpeg `hevc_qsv`)

Built following official OBS Studio `plugins/obs-ffmpeg` conventions and verified against FFmpeg's `qsvenc.c`, `qsvenc_av1.c`, and `qsvenc_hevc.c`.

## Features

- **Rate Control** (`rate_control`) with dynamic GUI fields:
  - **CBR**: Bitrate (`bitrate`, Kbps) — sets `bit_rate == rc_max_rate` (`MFX_RATECONTROL_CBR`)
  - **VBR**: Bitrate (`bitrate`, Kbps) and Max Bitrate (`max_bitrate`, Kbps) — sets `MFX_RATECONTROL_VBR`
  - **CQP**: Quality (`cqp`) — sets `AV_CODEC_FLAG_QSCALE` and `global_quality` (`1–63` scaled ×4 to AV1 `4–252`, `1–51` for HEVC)
  - **ICQ**: Quality (`icq_quality`, `1–51`) — sets direct `global_quality` without `QSCALE` (`MFX_RATECONTROL_ICQ`)
- **Preset** (`preset`): all 7 QSV target-usage presets:
  - `TU1: Very Slow (Best Quality)` (`veryslow`)
  - `TU2: Slower` (`slower`)
  - `TU3: Slow` (`slow`)
  - `TU4: Medium (Balanced)` (`medium`, default)
  - `TU5: Fast` (`fast`)
  - `TU6: Faster` (`faster`)
  - `TU7: Very Fast (Fastest)` (`veryfast`)
- **Profile** (`profile`, HEVC only):
  - `Main (8-bit)` (`main`, default — uses `NV12`, auto-upgrades to `main10` if OBS is configured for 10-bit `P010` / HDR)
  - `Main 10 (10-bit)` (`main10` — requests `P010` 10-bit frames from OBS automatically)
- **Max B-frames** (`bf`, `0–7`, default `3`)
- **Keyframe Interval** (`keyint_sec`, `0–20 s`, `0 = auto`)
- **QSV Device** (`qsv_device`, default `auto`): select a specific GPU on multi-GPU systems (auto-lists `/dev/dri/renderD*` on Linux, or accepts a Windows adapter index like `0`/`1` or FFmpeg QSV impl like `hw`/`hw2`).
- **Custom FFmpeg Options** (`ffmpeg_opts`): space-separated `option=value` pairs (supports quoted values and dictionary values such as `qsv_params=key1=val1:key2=val2`), applied after GUI settings so any `av1_qsv`, `hevc_qsv`, or `AVCodecContext` option can be tuned or overridden.
- **8-bit (`NV12`) and 10-bit (`P010` / HDR Rec. 2100 PQ & HLG)** support (automatically selects `main10` profile for 10-bit HEVC and attaches HDR10 Mastering Display & Content Light Level metadata for Rec. 2100 PQ).
- **Dynamic Bitrate** (`OBS_ENCODER_CAP_DYN_BITRATE`) support for live CBR/VBR bitrate changes.

## Prerequisites

- CMake >= 3.22
- C17 compiler (GCC, Clang, or MSVC)
- OBS Studio development headers (`libobs`) and `simde` (SIMD Everywhere headers required by `libobs`)
- FFmpeg development libraries (`libavcodec`, `libavutil`) built with `--enable-libvpl` (or `--enable-libmfx`)
- Intel GPU + Intel Media Driver (`iHD`) / oneVPL runtime (`vpl-gpu-rt` on Linux)

## Build & Test

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
```

## Install

### Arch Linux (`makepkg`)

```bash
cd arch
makepkg -si
```

### User Plugin Directory (Linux, no root required)

```bash
mkdir -p ~/.config/obs-studio/plugins/obs-ffmpeg-qsv/bin/64bit
mkdir -p ~/.config/obs-studio/plugins/obs-ffmpeg-qsv/data
cp build/obs-ffmpeg-qsv.so ~/.config/obs-studio/plugins/obs-ffmpeg-qsv/bin/64bit/
cp -r data/* ~/.config/obs-studio/plugins/obs-ffmpeg-qsv/data/
```

### System-Wide Install (Linux)

```bash
sudo cmake --install build --prefix /usr
```

### Windows (Advanced / Custom FFmpeg Builds Only)

> **Note:** Official OBS Studio builds for Windows bundle FFmpeg *without* `--enable-libvpl` (or `--enable-libmfx`), so this plugin will load but register no encoders on a stock Windows OBS install. Most Windows users should use OBS Studio's built-in **QuickSync AV1 / HEVC** (`obs-qsv11`) encoder instead, which uses Intel oneVPL and D3D11 zero-copy textures natively.

If you are running a custom Windows OBS/FFmpeg build whose `avcodec` DLL is compiled with `--enable-libvpl`, build with MSVC + CMake pointing `CMAKE_PREFIX_PATH` at your `libobs`, `obs-deps` (`simde`, `w32-pthreads`), and QSV-enabled FFmpeg dev prefix:

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:\path\to\obs-deps;C:\path\to\libobs;C:\path\to\ffmpeg-qsv"
cmake --build build --config RelWithDebInfo
```

Then copy the built DLL and locale files into OBS Studio's Windows plugin directory:

```powershell
New-Item -ItemType Directory -Force "$env:ProgramData\obs-studio\plugins\obs-ffmpeg-qsv\bin\64bit"
New-Item -ItemType Directory -Force "$env:ProgramData\obs-studio\plugins\obs-ffmpeg-qsv\data"
Copy-Item build\RelWithDebInfo\obs-ffmpeg-qsv.dll "$env:ProgramData\obs-studio\plugins\obs-ffmpeg-qsv\bin\64bit\"
Copy-Item -Recurse data\* "$env:ProgramData\obs-studio\plugins\obs-ffmpeg-qsv\data\"
```

*(On multi-GPU Windows systems, set **QSV Device** to the D3D11 adapter index such as `0` or `1`, or an FFmpeg QSV impl like `hw`/`hw2`.)*

## Custom FFmpeg Options Examples

- **AV1 (`av1_qsv`)**:
  `extbrc=1 look_ahead_depth=40 low_power=1 async_depth=2 tile_cols=2 b_strategy=1 adaptive_i=1 adaptive_b=1`
- **HEVC (`hevc_qsv`)**:
  `extbrc=1 look_ahead_depth=40 scenario=livestreaming rdo=1 mbbrc=1 low_power=1 async_depth=2`
- **Overriding Preset / Profile**:
  `preset=fast` or `profile=main10`
