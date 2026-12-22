# RetroCap — Lean Bitwig Preview-First Retrospective Looper & Patchbay Bridge

## Goal Description

Build **RetroCap** in a clean, standalone repository at `C:\dev\Audio Plugin\RetroCap` — completely decoupled from `C:\dev\Audio Plugin\Looper`, carrying forward **only** RetroLoop's cleanest DSP primitives (beat-derived host sync, real post-roll equal-power seam crossfade, `Beats` 1–8 multiplier, Window Shift, and right-to-left log-compressed waveform geometry) with **zero JUCE and zero multi-track/standalone/mixer debt**.

RetroCap is built around a single unified **Preview-First Always** workflow split cleanly across two lean components:

1. **`RetroCap.clap` (Lean Native C++20 CLAP Plugin — Windows-first):**
   - **Dependencies:** Only header-only **`free-audio/clap`** (MIT) + Windows SDK (`Direct2D`, `DirectWrite`, `WinSock2`). Zero JUCE, zero third-party GUI libs, CLAP-only (~1–2 s incremental MSVC/Ninja builds).
   - **Dual Circular Audio + MIDI Recorder & Preview Repeater per Instance (2-Ring Zero-Copy):** Continuously records stereo Audio **and** MIDI up to **64 bars** using two identical pre-allocated rings (`Ring A` / `Ring B`, default **176 s** = **160 s** 64-bar window + **16 s** grace headroom ≈ 135 MB per instance at 48 kHz; configurable up to **272 s** for 60 BPM) and two `65,536`-event MIDI rings. While idle, incoming Audio & MIDI are dual-written to both rings (zero background copy threads, zero `memcpy`, zero copy queues).
   - **Preview-First Always — One Unified Power-of-2 Ladder (`0 ms` Catch, Zero Clip Clutter):** Every length — from `1/64` beat up to `64` bars (`step 0..14`: `1/64, 1/32, 1/16, 1/8, 1/4, 1/2, 1, 2` beats; `1, 2, 4, 8, 16, 32, 64` bars, multiplied by `Beats 1–8`) — runs through **one single `triggerStep(step)` mechanism**. `1`, `2`, and `4` bars are simply steps `8`, `9`, and `10` on that ladder, not a separate feature. Whether triggered by a global Bitwig key/MIDI shortcut (even with the plugin window closed), a CLAP parameter, or clicking/holding the 64-bar strip, it immediately starts **`0 ms` rolling preview playback** ending **NOW** (e.g., triggering step `9` (`2 Bars`) at bar `5.3` instantly loops `[3.3 .. 5.3)`).
     - **4-Bar Grace Period & Safety Clamp:** After triggering at `T`, both rings keep recording for `max(4 bars, 500 ms)` past `loopEnd` (covering max `500 ms` post-roll seam crossfade and `+4 bars` margin). A hard clamp freezes early if the write head would ever overwrite `loopStart` (e.g., a 64-bar loop at extreme slow BPM). Short stutters canceled before grace ends never freeze either ring, keeping both 100% synced. Once grace ends, the capture ring freezes safely forever while the other ring continues recording live uninterrupted.
     - Triggering a **different** power-of-2 step while previewing live-resizes in `SYNC` mode (`Halve ÷2` / `Double ×2` step `-1/+1` on the same ladder).
     - Triggering the **same** step a second time **cancels** the preview cleanly back to idle unity passthrough (switching back to the live ring so dual-writing naturally refills the unfrozen ring).
     - **Window Shift** slides the preview window cleanly within the capture ring (`[-64 bars .. +4 bars]` once frozen) with zero cross-ring stitching.
   - **Signal-Aware Audio + MIDI Output & Transparent Insert:** Idle passes Audio & MIDI straight through at unity. During preview, replaces live signal cleanly (avoiding doubling, with a lightweight `Thru` toggle) and **auto-detects** preview output by recorded signal (emits MIDI when MIDI is present, Audio when Audio is present, or both), with a header **`A / M / A+M`** override pill.
   - **Right-to-Left 64-Bar Logarithmic Waveform + MIDI Piano-Roll Display (Direct2D):** 14 exact log2 octaves from `1/64` beat on the right (`NOW`) to `64` bars on the left — newest audio & MIDI are horizontally widest and progressively squash leftward as they age. Supports momentary hold/drag repeat and latched auditioning.

2. **`bitwig-retrocap` (Bitwig Studio 6.1.10 Patchbay Mod — BML `0.36.0-dev.17`):**
   - Built with official Patchbay frameworks (`action-menu-composition-framework`, `preferences-composition-framework`, `notifications-framework`) + Java 25's bundled `jdk.httpserver`.
   - Registers native Bitwig Actions bindable to **both keyboard shortcuts AND MIDI notes/CCs** in Bitwig *Settings -> Shortcuts* — all invoking the exact same power-of-2 ladder (`POST /v1/trigger { "step": ... }` / `delta`):
     - `RetroCap: Trigger 1 Bar (Step 8, Toggle)`
     - `RetroCap: Trigger 2 Bars (Step 9, Toggle)`
     - `RetroCap: Trigger 4 Bars (Step 10, Toggle)`
     - `RetroCap: Halve Length (÷2)` & `RetroCap: Double Length (×2)` (steps cleanly across all 15 powers of 2 from `1/64` beat to `64` bars)
     - `RetroCap: Toggle Last Length`
     - `RetroCap: Commit Loop to Clip Launcher`
     - `RetroCap: Cancel Preview`
   - **Exact Preview-to-Clip Parity & Bar-Aligned Launching:** On **Commit** (or clicking `-> Bitwig Clip` in the plugin; if pressed while idle, commits the last-used length, default 4 bars), exports the **full recorded buffer** (`.wav` with `acid` + `smpl` chunks and/or `.mid` 960 PPQN SMF; configurable `Full / ±4 bars / Loop only` margin), places the clip in the **next empty Clip Launcher slot** on the target track (track-aware: Audio -> Audio clip, Instrument -> Note clip, Hybrid -> both in adjacent slots), keeps the **exact captured loop `[loop_start, loop_length]`** intact (preserving pickup notes and preview parity), and sets Bitwig's separate **`play_start` to the first bar downbeat inside that loop** (e.g., `4.0` inside `[3.3 .. 5.3)`) so launching on any bar stays 100% locked to Bitwig's grid.
   - **Launch-Quantized Seamless Handoff:** While Bitwig asynchronously imports the file (~50–250 ms), `RetroCap.clap` keeps playing the preview smoothly with a subtle `Committing...` pulse. Once imported, Bitwig launches the new Clip Launcher clip following Bitwig's own launch quantization and sends `POST /v1/release { "atBeat": <launchBeat> }` so Bitwig's clip starts on the exact beat `RetroCap.clap` crossfades back to idle unity passthrough (zero doubling). When transport is stopped, creates the clip stopped and releases preview immediately.

## System Architecture

```mermaid
flowchart LR
    subgraph BW["Bitwig Studio 6.1.10 (JVM - Patchbay BML 0.36)"]
        ACT["RetroCapActions (bml.actions)\nKeys & MIDI Learn (one ladder):\nTrigger Step (1/2/4 Bars, ÷2, ×2)\nCommit Loop / Cancel"]
        SET["RetroCapSettings (bml.preferences)\n& Notifications (bml.notifications)"]
        SRV["BridgeHttpServer\n127.0.0.1 (jdk.httpserver)\nbitwig-bridge.json + Token"]
        IMP["ClipLauncherImporter\nTrack-Aware Slot Finder +\nLauncherClipInsertionPoint +\nloop_start / loop_length / play_start\n+ Quantized Launch & Release"]
    end

    subgraph CLAP["BitwigPluginHost (C++20 - RetroCap.clap)"]
        RT["process() Real-Time Thread\nDualAudioRingBuffer (2x 176s stereo + 2-level peaks)\nDualMidiRingBuffer (2x 65k beat-stamped events)\nPreviewEngine (0-ms rolling NOW catch, 4-bar grace,\n1/64 bt..64 bars x Beats 1..8, Bi-Dir Shift,\nPost-Roll Crossfade, Auto A/M/A+M, Sync)"]
        GUI["Direct2D / DirectWrite UI\nRight-to-Left 64-Bar Log Waveform +\nLog MIDI Piano-Roll + Momentary/Latch\n+ A/M/A+M Pill + Commit Button"]
        IO["Background Bridge & File Worker\nZero-Copy Pinned Capture Ring ->\nFull WAV (acid+smpl) + SMF .mid\nWinSock2 Loopback IPC (<0.2 ms)"]
    end

    ACT -->|"1. Trigger power-of-2 step or Cancel (<0.2 ms)\n2. Commit active loop"| SRV
    SRV <-->|"JSON over 127.0.0.1\n(/v1/register, /v1/trigger, /v1/cancel,\n/v1/commit, /v1/release, /v1/push-clip)"| IO
    IO <-->|"Lock-free cmd, ring pin\n& quantized release"| RT
    RT -->|"Double-buffered\nAudio + MIDI Scope"| GUI
    GUI -->|"Commit to Bitwig"| IO
    IO -->|"WAV + .mid + loop_start,\nloop_length, play_start"| IMP
    IMP -->|"Schedule clip launch +\nrelease plugin at launchBeat"| SRV
    IMP --> SET
```

## Design Decisions & Scope Contract

- **Only missing local prerequisite:** JDK 25 (`javac.exe` / `jar.exe`) for Phase 5 (`winget install EclipseAdoptium.Temurin.25.JDK`). VS 2022 Build Tools + CMake + Ninja, Bitwig Studio 6.1.10 (bundled Java 25 JRE + `jdk.httpserver`), Python 3.12.10, and Patchbay `BML-0.36.0-dev.17` (`bml-api.jar`, `bml-modkit.jar`, `maps/windows-6.1.10-map1`, `prepare-mod.ps1`) are already installed.
- **Intentionally stripped out for v1 (zero tech debt):** No JUCE, VST3, AU, or Standalone app; no multi-looper 4-slot bank, Input Looper dock, internal 4-bus mixer, or 4×8 clip/scene matrix; no internal REC tempo session; no Signalsmith time-stretch, speed, pitch, reverse, Triplet, Loop Rotate, or plugin-side Overdub. Compact ~13 CLAP parameters total.
- **Pure 2-ring zero-copy + 4-bar grace period:** Two pre-allocated Audio rings (`176 s` default = `160 s` + `16 s` grace headroom, `272 s` max; ~135 MB/instance) and two `65,536`-event MIDI rings dual-write while idle. Triggering at `bar 5.3` captures `[3.3 .. 5.3)` immediately at `0 ms` while both rings keep recording for `max(4 bars, 500 ms)` past `loopEnd` (hard-clamped so grace never overwrites `loopStart`). Short stutters (`< 4 bars`) cancel without ever freezing; longer previews freeze the capture ring while the other ring continues recording live uninterrupted. Display and Window Shift read from the capture ring (`[-64 bars .. +4 bars]`) with zero cross-ring stitching, and **Commit** pins the capture ring directly for zero-copy WAV/MIDI export. On cancel or release, switches back to the live ring and dual-writing naturally refills the unfrozen ring. On Commit, `loop_start` preserves `3.3` (exact captured seam/pickups), `loop_length = 2.0 bars`, and `play_start = 4.0` (first bar downbeat inside the loop) so Clip Launcher launches stay 100% phase-locked to Bitwig's bar grid. (Optional *Snap Loop Seam to Bar* setting if preferred.)
- **Bitwig device-chain placement & signal auto-detection:**
  - **Audio Track:** Anywhere in chain -> auto-previews Audio -> commits Audio Clip.
  - **Instrument Track (pre-instrument):** Before synth -> auto-previews MIDI live into synth (unity MIDI thru when idle) -> commits Note Clip.
  - **Hybrid / Post-Instrument Track:** After synth (or with a Bitwig Note Receiver if a third-party synth consumes notes) -> sees both Audio & MIDI, displays both waveform + piano-roll, commits both clips in adjacent slots on Hybrid tracks (or Note Clip on Instrument tracks). Header `A / M / A+M` pill overrides preview output anytime.

## Repository Layout

```text
RetroCap/
├── CMakeLists.txt                       # Lean C++20 Ninja build: RetroCap.clap + RetroCapTests
├── deps.lock                            # Pinned free-audio/clap commit (single external dep)
├── docs/
│   └── PLAN.md                          # This plan
├── scripts/
│   ├── fetch-deps.ps1                   # Clones free-audio/clap into libs/clap
│   ├── build.ps1                        # Fast Debug / Release build via VS2022 Ninja -> dist/RetroCap.clap
│   ├── test.ps1                         # Runs RetroCapTests + CLAP descriptor smoke test
│   └── build-mod.ps1                    # Builds, finishes, offline-verifies (PREPARE_OK), and installs Patchbay mod
├── src/
│   ├── clap/
│   │   ├── ClapEntry.cpp                # clap_plugin_entry, factory, descriptor (audio-effect + note-effect)
│   │   ├── RetroCapPlugin.h/.cpp        # CLAP lifecycle, audio/note ports, track-info, tail=UINT32_MAX, params, state
│   │   └── ParamIds.h                   # Compact ~13 CLAP parameter IDs & metadata
│   ├── dsp/
│   │   ├── MusicalTime.h                # Bar/beat math, internal bar-downbeat play_start calculation, positive wrap
│   │   ├── HostClock.h                  # Per-block CLAP transport snapshot + seek detection (block-size invariant)
│   │   ├── RepeatLadder.h               # 15 power-of-2 steps (1/64 bt..64 bars) x Beats (1..8)
│   │   ├── AudioRingBuffer.h/.cpp       # DualAudioRingBuffer: 2x 176s stereo ring + 2-level peaks + zero-copy grace freeze & export pin
│   │   ├── MidiRingBuffer.h/.cpp        # DualMidiRingBuffer: 2x 65,536-event beat-stamped MIDI ring + held-note tracking + grace freeze
│   │   ├── PreviewEngine.h/.cpp         # 0-ms rolling Audio+MIDI repeater: toggle/resize/bi-dir Shift, post-roll crossfade, A/M/A+M, quantized release
│   │   ├── LogScope.h/.cpp              # 14-octave right-to-left log Audio + MIDI piano-roll double-buffered snapshot
│   │   └── SpscQueue.h                  # Zero-allocation power-of-two lock-free SPSC queue
│   ├── io/
│   │   ├── WavWriter.h/.cpp             # Dependency-free 24-bit PCM / 32-bit float WAV writer with acid + smpl chunks
│   │   ├── MidiFileWriter.h/.cpp        # Dependency-free 960 PPQN SMF (.mid) writer with tempo/meter meta-events
│   │   └── CaptureExporter.h/.cpp       # Background worker: full-buffer export + loop_start/loop_length/play_start JSON
│   ├── bridge/
│   │   └── BitwigBridgeClient.h/.cpp    # WinSock2 127.0.0.1 HTTP/JSON client/listener (register, trigger, cancel, commit, release, push-clip)
│   └── ui/
│       ├── Win32GuiHost.h/.cpp          # CLAP_EXT_GUI (CLAP_WINDOW_API_WIN32), DPI scaling, 60 Hz timer, mouse/wheel input
│       ├── D2DRenderer.h/.cpp           # Direct2D + DirectWrite renderer: 64-bar log waveform + MIDI piano-roll + Committing pulse + controls
│       └── LogAxis.h                    # Pure invertible coordinate math: ageBeats <-> stripX (1/64 bt..64 bars)
├── tests/
│   ├── TestMain.cpp                     # Minimal zero-dependency C++20 test runner
│   ├── TestClockAndLadder.cpp           # 1/64..64-bar ladder, Beats 1-8, rolling capture + internal bar play_start, block-size invariance
│   ├── TestAudioAndMidiPreview.cpp      # Preview toggle/resize/cancel, continuous forward recording, bi-dir Window Shift, post-roll crossfade, quantized release, zero stuck MIDI notes
│   ├── TestLogAxisAndScope.cpp          # 14-octave right-to-left log mapping invertibility + MIDI overlay culling
│   ├── TestExportersAndBridge.cpp       # WAV (acid+smpl) + SMF (.mid) round-trip parser checks + loopback IPC mock test
│   └── ClapLoadSmokeTest.cpp            # Dynamically loads dist/RetroCap.clap via LoadLibraryW and validates CLAP entry/ports/params/tail
└── bitwig-mod/
    └── bitwig-retrocap/
        ├── mod.json                     # BML v2 manifest (built_against 6.1.10 windows x64)
        ├── build.json                   # kit: true, release: 21, framework classpaths
        ├── package/
        │   ├── actions.properties
        │   └── preferences.properties
        └── src/com/retrocap/bitwig/
            ├── RetroCapActions.java     # bml.actions: Trigger Step (1/2/4 Bars, ÷2, ×2, Last), Commit Loop, Cancel (keys + MIDI learn)
            ├── RetroCapSettings.java    # bml.preferences: margin mode, bar-seam snap, Hybrid mode, fallback, bit depth
            ├── BridgeHttpServer.java    # jdk.httpserver on 127.0.0.1 + instance registry + token file
            ├── BitwigClipImporter.java  # Track-aware slot finder, LauncherClipInsertionPoint, loop_start/loop_length/play_start, quantized launch + plugin release
            └── JsonMini.java            # Zero-dependency JSON serializer/parser for bridge payloads
```

## Implementation Phases

### Phase 1 — Repo Bootstrap, Build Pipeline & Core DSP Engine (Audio + MIDI)
- `CMakeLists.txt`, `deps.lock`, `scripts/fetch-deps.ps1`, `scripts/build.ps1`, `scripts/test.ps1`: MSVC C++20 Ninja Multi-Config linking only `d2d1`, `dwrite`, `ws2_32`, `user32`, `gdi32` + header-only `libs/clap/include`.
- `MusicalTime.h`, `HostClock.h`, `RepeatLadder.h`, `SpscQueue.h`: beat-derived sample-exact timing (bit-identical across 64 vs. 512 sample blocks), 15 power-of-2 repeat steps (`1/64` beat .. `64` bars) × `Beats` (`1..8`), and helper `computeInternalBarPlayStart(loopStartBeat, loopLengthBeats, barBeats)` for bar-locked Clip Launcher starts.
- `DualAudioRingBuffer` (2× `176 s` default stereo ring = `160 s` + `16 s` grace headroom ≈ 135 MB at 48 kHz, configurable up to `272 s`, inline 128/2048 peak rings, dual-write while idle, zero-copy 4-bar grace freeze with headroom clamp, and zero-copy `pinForExport` / `unpinExport`) & `DualMidiRingBuffer` (2× `65,536` beat-stamped events + live `heldNotes[16][128]` tracking).
- `PreviewEngine`:
  - Immediate `0 ms` rolling capture ending `NOW` (same-length re-press toggles OFF back to idle; different-length press resizes live in `SYNC` mode; `SYNC`/`GRID`/`END`/`NOW` configurable).
  - Bi-directional **Window Shift** across the capture ring (`[-64 bars .. +4 bars]` once frozen: backward into earlier history AND forward into the grace-period tail).
  - Real post-roll equal-power seam crossfade (`0–500 ms`) + `20 ms` click-free engage/resize/shift/release crossfades.
  - Signal-aware Audio + MIDI playback (`Auto` / `Audio` / `MIDI` / `Both`), `Thru` toggle, zero stuck MIDI notes on wrap/resize/shift/release, and `scheduleReleaseAtBeat(double launchBeat)` for exact Bitwig Clip Launcher swap.

### Phase 2 — Native CLAP Wrapper (`free-audio/clap`)
- `ClapEntry.cpp`, `RetroCapPlugin.h/.cpp`, `ParamIds.h`:
  - `CLAP_EXT_AUDIO_PORTS` (1 stereo in/out) & `CLAP_EXT_NOTE_PORTS` (1 note in/out, CLAP + MIDI dialect).
  - `CLAP_EXT_TAIL` returning `UINT32_MAX` (keeps `process()` running when stopped/silent).
  - `CLAP_EXT_TRACK_INFO` (`name`, `color`, master/bus/return flags) for automatic track-to-instance matching.
  - `CLAP_EXT_PARAMS` (~13 parameters: `PreviewActive`, `Division`, `Beats`, `ShiftBeats`, `PreviewMode` Auto/Audio/MIDI/Both, `Thru`, `SnapMode` Off/Beat/Bar, `LengthMode` Sync/Grid/End/Now, `CrossfadeMs`, `LatencyCompMs`, `BufferSeconds`, `LatchMode`, `CommitTrigger`).
  - `CLAP_EXT_STATE` (versioned JSON, suppresses phantom captures on reload) & `CLAP_EXT_GUI` (`CLAP_WINDOW_API_WIN32` HWND + DPI scale).

### Phase 3 — Direct2D / DirectWrite 64-Bar Logarithmic Waveform + MIDI UI
- `LogAxis.h` & `LogScope.h/.cpp`: invertible 14-octave right-to-left log transform (`age = 0` at right edge `NOW` -> `age = 64 * barBeats` at left edge), max-pooled perceptual μ-law waveform + auto-fitted MIDI piano-roll overlay.
- `Win32GuiHost.h/.cpp` & `D2DRenderer.h/.cpp`: 60 Hz hardware-accelerated Direct2D canvas with compact `32 px` header (`Bitwig Linked`, track badge, `Beats 1–8`, `A/M/A+M`, `Latch`, `Thru`, `XFade`, `Latency`, `-> Commit`) above the full-width 64-bar combined waveform + MIDI strip (main zone click-hold/drag repeat; bottom `28%` rail bi-directional Window Shift; subtle `Committing...` pulse while Bitwig imports and awaits the launch-quantized handoff beat).

### Phase 4 — Full-Buffer WAV / SMF Exporters & Loopback Bridge
- `WavWriter` (32-bit float / 24-bit PCM stereo with `acid` + `smpl` chunks) & `MidiFileWriter` (960 PPQN Type-0 SMF with tempo/meter meta-events).
- `CaptureExporter`: background worker reading directly from the zero-copy pinned capture ring to export full buffer (or `±4 bars` / `Loop only`) with exact `loopStartBeats`, `loopLengthBeats`, and internal bar-downbeat `playStartBeats` (zero audio-thread I/O), then unpinning the ring.
- `BitwigBridgeClient`: WinSock2 `127.0.0.1` client/listener (<0.2 ms round-trip) reading `%LOCALAPPDATA%\RetroCap\bitwig-bridge.json`, registering instances, serving `/v1/trigger` (unified power-of-2 step `0..14` or relative `delta: -1/+1`, optional `beats`), `/v1/cancel`, `/v1/commit`, `/v1/release`, and pushing `/v1/push-clip`.

### Phase 5 — Bitwig Studio 6.1.10 Patchbay Mod (`bitwig-retrocap`)
- First inspect Bitwig 6.1.10 `bitwig.jar` via `bml-modkit.jar compile-jar` + `javap -p` to verify exact signatures for `LauncherClipInsertionPoint`, track Audio/Instrument/Hybrid type detection, Clip Launcher slot lookup/launch + launch-quantization beat calculation, and Ramona clip properties (`play_start`, `loop_start`, `loop_length`, `is_loop_enabled`).
- Implement `RetroCapActions` (`bml.actions`), `RetroCapSettings` (`bml.preferences`), `BridgeHttpServer` (`jdk.httpserver`), `BitwigClipImporter` (`bml.notifications`), and `scripts/build-mod.ps1` (compile, finish, `prepare-mod.ps1` `PREPARE_OK` offline check, `-Install`).

## Verification Plan

### Automated Tests
1. **C++20 build & unit suite:**
   ```powershell
   powershell -NoProfile -File scripts/build.ps1 -Fast
   powershell -NoProfile -File scripts/test.ps1 -Configuration Debug
   ```
   Covers `TestClockAndLadder`, `TestAudioAndMidiPreview`, `TestLogAxisAndScope`, `TestExportersAndBridge`, and `ClapLoadSmokeTest`.
2. **Patchbay mod compile, finish & offline JVM verification:**
   ```powershell
   powershell -NoProfile -File scripts/build-mod.ps1 -Install
   ```
   Asserts `COMPILE_JAR_OK`, `MODKIT_FINISH_OK`, Java bridge tests, and `PREPARE_OK` against `C:\Program Files\Bitwig Studio\bin\bitwig.jar`.
3. **Release verification:**
   ```powershell
   powershell -NoProfile -File scripts/build.ps1
   powershell -NoProfile -File scripts/test.ps1 -Configuration Release
   ```

### Manual Verification (Bitwig Studio 6.1.10 via Patchbay Launcher)
1. Enable `bitwig-retrocap` (+ `action-menu-composition-framework`, `preferences-composition-framework`, `notifications-framework`) in Patchbay Launcher and boot Bitwig 6.1.10.
2. Add `C:\dev\Audio Plugin\RetroCap\dist` to Bitwig Plug-in Locations and verify `RetroCap.clap` scans cleanly.
3. Bind both keyboard shortcuts and MIDI controller commands under *Settings -> Shortcuts -> RetroCap* (`Trigger 1 / 2 / 4 Bars`, `Halve ÷2`, `Double ×2`, `Commit Loop to Clip Launcher`, `Cancel Preview`).
4. **Unified Power-of-2 Preview Verification:** Trigger `2 Bars` (step `9`) mid-bar (e.g., bar `5.3`) -> verify instant `0 ms` rolling loop `[3.3..5.3)`, verify continuous recording lets Window Shift slip both backward and forward, verify `Double ×2` / `4 Bars` (step `10`) and `Halve ÷2` (down to `1/64` beat) live-resize smoothly in `SYNC`, and pressing the active step again toggles back to live idle.
5. **Commit & Launch-Quantized Handoff Verification:** While previewing (on Audio, Instrument, and Hybrid tracks), press `Commit Loop` -> verify `Committing...` pulse during async import, verify clip lands in next empty Clip Launcher slot with full buffer + exact `[loop_start, loop_length]` + `play_start` on internal bar downbeat, and verify Bitwig launches the clip on the launch-quantized beat while `RetroCap.clap` seamlessly releases back to idle with zero double playback.
