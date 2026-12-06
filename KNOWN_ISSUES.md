# Known Limitations & Deferred Review Notes

Tracked edge cases and intentional trade-offs identified during pre-release code reviews. Revisit if users report real-world issues.

## Runtime / Encoder

- **No hardware capability probe at plugin registration** (`src/obs-ffmpeg-qsv-plugin.c`):
  Encoders (`ffmpeg_qsv_av1`, `ffmpeg_qsv_hevc`) register whenever FFmpeg is compiled with `av1_qsv`/`hevc_qsv`. Older Intel iGPUs without AV1 hardware encode will still list `FFmpeg QuickSync AV1` and fail at encode start.
  *Why deferred*: Probing QSV hardware during OBS startup slows launch and can break multi-GPU setups where the user selects a secondary GPU via `QSV Device` (`qsv_device`).

- **Live rate-control / non-bitrate setting changes** (`src/obs-ffmpeg-qsv.c`, `qsv_apply_dynamic_bitrate`):
  The plugin advertises `OBS_ENCODER_CAP_DYN_BITRATE`, so live updates adjust CBR/VBR bitrates only. Switching rate control to CQP/ICQ or changing preset/profile/B-frames while actively recording/streaming is a no-op until restart (matching upstream OBS FFmpeg encoders).

- **16-bit canvases (`P216` / `P416`) rejected** (`src/obs-ffmpeg-qsv.c`, `qsv_validate_input_format`):
  16-bit canvases return `QSV.16bitUnsupported` instead of silently downconverting to `P010`/`NV12` (matches upstream OBS `obs-ffmpeg` validation).

- **`settings:` startup log shows pre-`ffmpeg_opts` UI values** (`src/obs-ffmpeg-qsv.c`, `qsv_update_initial`):
  Custom `ffmpeg_opts` are applied last and printed on the `ffmpeg opts:` line, while summary fields like `preset`/`profile` reflect the base UI settings (except `gop_size` and `max_b_frames`, which are read from `AVCodecContext`).

- **AV1 keyframe detection relies on `AV_PKT_FLAG_KEY`** (`src/obs-ffmpeg-qsv.c`, `qsv_encode`):
  HEVC falls back to `obs_hevc_keyframe()`, whereas AV1 uses `AV_PKT_FLAG_KEY` set by FFmpeg `qsvenc.c` from `MFX_FRAMETYPE_IDR`. Revisit if any FFmpeg/oneVPL version fails to flag AV1 keyframes.

- **Single-drain `EAGAIN` retry path** (`src/obs-ffmpeg-qsv.c`, `qsv_encode`):
  Defensive handling only; FFmpeg's `ff_encode_encode_cb` consumes `buffer_frame` on simple encoders like QSV, so `avcodec_send_frame` returning `EAGAIN` after a drain is effectively unreachable.

- **Preferred format override vs input validation** (`src/obs-ffmpeg-qsv.c`, `qsv_validate_input_format`):
  `qsv_validate_input_format` validates the canvas format (`voi->format`) rather than the final `qsv_select_video_format()` output. If an external caller forces `preferred_video_format = NV12` on a `P010` HDR canvas (not exposed in OBS UI), the 8-bit HDR check would not catch the override.

## Packaging & Tests

- **Arch `PKGBUILD` tracks `main` HEAD under static `pkgver=1.0.0`** (`arch/PKGBUILD`):
  Left unpinned while iterating before the initial release. Pin `#tag=v$pkgver` (after tagging `v1.0.0`) or add a `pkgver()` function for rolling `-git` builds once live Intel GPU testing is complete.

- **Tests require QSV-enabled FFmpeg** (`tests/test_qsv.c`, `alloc_ctx`):
  `test_qsv` fails if FFmpeg was built without `av1_qsv`/`hevc_qsv`. Revisit with a graceful skip if CI/packaging ever targets FFmpeg builds without `libvpl`/`libmfx`.

- **Headless `obs_startup()` module registration skip** (`tests/test_qsv.c`, `test_libobs_plugin_loading`):
  `libobs` requires a live X11 or Wayland display for `obs_startup()` on Linux. Headless runs (`makepkg check()`, CI) skip `obs_open_module`/`obs_init_module` while still running `os_dlopen` export checks, locale verification, and `verify_encoder_info_ui()`. Run under `xvfb-run` when full `obs_init_module` registration coverage is needed in CI.
