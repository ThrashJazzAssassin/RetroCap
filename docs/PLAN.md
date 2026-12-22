# RetroCap — Lean Bitwig Retrospective Recorder, Beat/Bar Repeater & Patchbay Bridge

## Goal Description

Build **RetroCap** in a clean, standalone repository at `C:\dev\Audio Plugin\RetroCap` — completely decoupled from `C:\dev\Audio Plugin\Looper`, carrying forward **only** RetroLoop's cleanest DSP primitives (beat-derived host sync, real post-roll equal-power seam crossfade, `Beats` 1–8 multiplier, Window Shift, and log-compressed right-to-left waveform geometry) with **zero JUCE and zero multi-track/standalone/mixer debt**.

RetroCap has two tightly focused components:

1. **`RetroCap.clap` (Lean Native C++20 CLAP Plugin — Windows-first):**
   - **Dependencies:** Only header-only **`free-audio/clap`** (MIT) + Windows SDK (`Direct2D`, `DirectWrite`, `WinSock2`). No JUCE, no ImGui, no VST3/AU/Standalone wrappers, ~1–2 s incremental MSVC/Ninja builds.
   - **Single Circular Audio + MIDI Recorder & Repeater per Instance:** Bitwig's tracks, mixer, and Clip Launcher handle multi-track layering and scenes. Each `RetroCap.clap` instance continuously records stereo Audio **and** MIDI up to **64 bars** (default **160 s** ring buffer ≈ 61 MB at 48 kHz, covering 64 bars down to 96 BPM; configurable up to **256 s** for 60 BPM) — **never pausing recording while repeating/playing back**.
   - **Transparent Inline Insert:** Idle passes Audio & MIDI straight through at unity. During repeat playback, replaces live signal cleanly (avoiding doubling while continuing to record live input in the background), with a lightweight `Thru` toggle when jamming over a loop.
   - **Instant Power-of-2 Beat & Bar Repeat (`1/64` beat .. `64` bars) × `Beats` (`1..8`):** 15 power-of-2 steps (`1/64, 1/32, 1/16, 1/8, 1/4, 1/2, 1, 2` beats; `1, 2, 4, 8, 16, 32, 64` bars, meter-aware) × `Beats` (1–8) for odd musical lengths, plus **Window Shift** to slide the active loop backward/forward across the 64-bar buffer.
   - **Right-to-Left 64-Bar Logarithmic Waveform + MIDI Piano-Roll Display (Direct2D):** 14 exact log2 octaves from `1/64` beat on the right edge (`NOW`) to `64` bars on the left edge — newest audio & MIDI are horizontally widest and progressively squash leftward as they age. Supports momentary click-and-hold/drag beat-repeat **and** latched auditioning.
   - **Non-Destructive Full-Buffer Export + Localhost Bridge:** Exports the full recorded buffer (`.wav` with `acid` + `smpl` chunks and/or `.mid` 960 PPQN SMF, or configurable `±4 bars` / `Loop only` margin) with exact bar-quantized loop points over localhost IPC.

2. **`bitwig-retrocap` (Bitwig Studio 6.1.10 Patchbay Mod — BML `0.36.0-dev.17`):**
   - Built with official Patchbay frameworks (`action-menu-composition-framework`, `preferences-composition-framework`, `notifications-framework`) + Java 25's bundled `jdk.httpserver`.
   - Registers native Bitwig Actions bindable to **both keyboard shortcuts AND MIDI notes/CCs** in Bitwig's native *Settings -> Shortcuts*:
     - `RetroCap: Capture Previous 1 Bar`
     - `RetroCap: Capture Previous 2 Bars`
     - `RetroCap: Capture Previous 4 Bars`
     - `RetroCap: Transfer Active Loop to Clip Launcher`
   - **Track-Aware Placement & Seamless Handoff:** Places the clip in the **next empty Clip Launcher slot** on the target track (Audio clip on Audio tracks, Note clip on Instrument tracks, both in adjacent slots on Hybrid tracks), sets Bitwig's native clip **`play_start`, `loop_start`, `loop_length`, and `loop_enabled`**, and on **Transfer Active Loop** launches the new Bitwig clip quantized to the grid while releasing `RetroCap.clap` back to idle on the exact boundary so audio/MIDI never doubles.

## System Architecture

```mermaid
flowchart LR
    subgraph BW["Bitwig Studio 6.1.10 (JVM - Patchbay BML 0.36)"]
        ACT["RetroCapActions (bml.actions)\nKeys & MIDI Learn:\nCapture 1 / 2 / 4 Bars\nTransfer Active Loop"]
        SET["RetroCapSettings (bml.preferences)\n& Notifications (bml.notifications)"]
        SRV["BridgeHttpServer\n127.0.0.1 (jdk.httpserver)\nbitwig-bridge.json + Token"]
        IMP["ClipLauncherImporter\nTrack-Aware Slot Finder +\nLauncherClipInsertionPoint +\nLoop Points & Handoff Launch"]
    end

    subgraph CLAP["BitwigPluginHost (C++20 - RetroCap.clap)"]
        RT["process() Real-Time Thread\nAudioRingBuffer (160s stereo + 2-level peaks)\nMidiRingBuffer (65k beat-stamped events)\nRepeatEngine (1/64 bt..64 bars x Beats 1..8,\nWindow Shift, Post-Roll Crossfade, Host Sync)"]
        GUI["Direct2D / DirectWrite UI\nRight-to-Left 64-Bar Log Waveform +\nLog MIDI Piano-Roll + Momentary/Latch\n+ Transfer to Bitwig Button"]
        IO["Background Bridge & File Worker\nSpscQueue Snapshot ->\nFull WAV (acid+smpl) + SMF .mid\nWinSock2 Loopback IPC"]
    end

    ACT -->|"1. Resolve selected track\n(fallback: armed / master)"| SRV
    SRV <-->|"2. JSON over 127.0.0.1\n(/v1/register, /v1/capture,\n/v1/release, /v1/push-clip)"| IO
    IO <-->|"Lock-free snapshot\n& release cmd"| RT
    RT -->|"Double-buffered\nAudio + MIDI Scope"| GUI
    GUI -->|"Transfer Active Loop"| IO
    IO -->|"3. WAV + .mid +\nexact loop points"| IMP
    IMP -->|"4. Create clip, set loop,\nlaunch + release plugin"| SRV
    IMP --> SET
```

## Design Decisions & Scope Contract

- **Only missing local prerequisite:** JDK 25 (`javac.exe` / `jar.exe`) for Phase 5 (`winget install EclipseAdoptium.Temurin.25.JDK`). VS 2022 Build Tools + CMake + Ninja, Bitwig Studio 6.1.10 (bundled Java 25 JRE + `jdk.httpserver`), Python 3.12.10, and Patchbay `BML-0.36.0-dev.17` (`bml-api.jar`, `bml-modkit.jar`, `maps/windows-6.1.10-map1`, `prepare-mod.ps1`) are already installed.
- **Intentionally stripped out for v1 (zero tech debt):** No JUCE, VST3, AU, or Standalone app; no multi-looper 4-slot bank, Input Looper dock, internal 4-bus mixer, or 4×8 clip/scene matrix; no internal REC tempo session; no Signalsmith time-stretch, speed, pitch, reverse, Triplet, Loop Rotate, or plugin-side Overdub. Compact ~12 CLAP parameters total.
- **Bitwig device-chain placement:**
  - **Audio Track:** Anywhere in chain -> Audio capture/repeat -> Audio Clip.
  - **Instrument Track:** Before the instrument -> MIDI capture/repeat live into synth (unity MIDI thru when idle) -> Note Clip.
  - **Hybrid Track (Audio + MIDI):** After an instrument (or with a Bitwig Note Receiver if a synth consumes notes) -> captures both Audio and MIDI, repeats Audio live, creates both clips in adjacent Clip Launcher slots.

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
│   │   └── ParamIds.h                   # Compact ~12 CLAP parameter IDs & metadata
│   ├── dsp/
│   │   ├── MusicalTime.h                # Bar/beat math, grid snap, positive wrap
│   │   ├── HostClock.h                  # Per-block CLAP transport snapshot + seek detection (block-size invariant)
│   │   ├── RepeatLadder.h               # 15 power-of-2 steps (1/64 bt..64 bars) x Beats (1..8)
│   │   ├── AudioRingBuffer.h/.cpp       # Single continuous stereo ring (160s default) + 2-level peak summaries + O(1) snapshot copy
│   │   ├── MidiRingBuffer.h/.cpp        # Lock-free 65,536-event beat-stamped MIDI ring + held-note tracking
│   │   ├── RepeatEngine.h/.cpp          # Audio + MIDI beat/bar repeater: SYNC/GRID/END/NOW resize, Window Shift, post-roll crossfade, clean NoteOffs
│   │   ├── LogScope.h/.cpp              # 14-octave right-to-left log Audio + MIDI piano-roll double-buffered snapshot
│   │   └── SpscQueue.h                  # Zero-allocation power-of-two lock-free SPSC queue
│   ├── io/
│   │   ├── WavWriter.h/.cpp             # Dependency-free 24-bit PCM / 32-bit float WAV writer with acid + smpl chunks
│   │   ├── MidiFileWriter.h/.cpp        # Dependency-free 960 PPQN SMF (.mid) writer with tempo/meter meta-events
│   │   └── CaptureExporter.h/.cpp       # Background worker: full-buffer export + bar-quantized loop points JSON
│   ├── bridge/
│   │   └── BitwigBridgeClient.h/.cpp    # WinSock2 127.0.0.1 HTTP/JSON client/listener (register, capture, release, push-clip)
│   └── ui/
│       ├── Win32GuiHost.h/.cpp          # CLAP_EXT_GUI (CLAP_WINDOW_API_WIN32), DPI scaling, 60 Hz timer, mouse/wheel input
│       ├── D2DRenderer.h/.cpp           # Direct2D + DirectWrite renderer: 64-bar log waveform + MIDI piano-roll + controls
│       └── LogAxis.h                    # Pure invertible coordinate math: ageBeats <-> stripX (1/64 bt..64 bars)
├── tests/
│   ├── TestMain.cpp                     # Minimal zero-dependency C++20 test runner
│   ├── TestClockAndLadder.cpp           # 1/64..64-bar ladder, Beats 1-8, bar snap, block-size invariance
│   ├── TestAudioAndMidiRepeat.cpp       # Continuous recording while repeating, post-roll crossfade, Window Shift, zero stuck MIDI notes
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
            ├── RetroCapActions.java     # bml.actions: Capture 1/2/4 Bars + Transfer Active Loop (keys + MIDI learn)
            ├── RetroCapSettings.java    # bml.preferences: margin mode, early-press grace, Hybrid mode, fallback, bit depth
            ├── BridgeHttpServer.java    # jdk.httpserver on 127.0.0.1 + instance registry + token file
            ├── BitwigClipImporter.java  # Track-aware slot finder, LauncherClipInsertionPoint, loop_start/loop_length/play_start, seamless launch + plugin release
            └── JsonMini.java            # Zero-dependency JSON serializer/parser for bridge payloads
```

## Implementation Phases

### Phase 1 — Repo Bootstrap, Build Pipeline & Core DSP Engine (Audio + MIDI)
- `CMakeLists.txt`, `deps.lock`, `scripts/fetch-deps.ps1`, `scripts/build.ps1`, `scripts/test.ps1`: MSVC C++20 Ninja Multi-Config linking only `d2d1`, `dwrite`, `ws2_32`, `user32`, `gdi32` + header-only `libs/clap/include`.
- `MusicalTime.h`, `HostClock.h`, `RepeatLadder.h`, `SpscQueue.h`: beat-derived sample-exact timing (bit-identical across 64 vs. 512 sample blocks) and 15 power-of-2 repeat steps (`1/64` beat .. `64` bars) × `Beats` (`1..8`).
- `AudioRingBuffer` (160 s default stereo ring ≈ 61 MB at 48 kHz, configurable 64–256 s, inline 128/2048 peak rings, never freezes during repeat) & `MidiRingBuffer` (65,536 beat-stamped events + live `heldNotes[16][128]` tracking).
- `RepeatEngine`: synchronized Audio + MIDI beat/bar repeat, Window Shift (`-256..0` beats across 64 bars), real post-roll equal-power seam crossfade (`0–500 ms`), `SYNC`/`GRID`/`END`/`NOW` resize, clean NoteOff flushes on wrap/resize/shift/release, `Thru` toggle, and quantized `scheduleReleaseAtBeat` for seamless Bitwig handoff.

### Phase 2 — Native CLAP Wrapper (`free-audio/clap`)
- `ClapEntry.cpp`, `RetroCapPlugin.h/.cpp`, `ParamIds.h`:
  - `CLAP_EXT_AUDIO_PORTS` (1 stereo in/out) & `CLAP_EXT_NOTE_PORTS` (1 note in/out, CLAP + MIDI dialect).
  - `CLAP_EXT_TAIL` returning `UINT32_MAX` (keeps `process()` running when stopped/silent).
  - `CLAP_EXT_TRACK_INFO` (`name`, `color`, master/bus/return flags) for automatic track-to-instance matching.
  - `CLAP_EXT_PARAMS` (~12 parameters: `RepeatActive`, `Division`, `Beats`, `ShiftBeats`, `Thru`, `SnapMode`, `LengthMode`, `CrossfadeMs`, `LatencyCompMs`, `BufferSeconds`, `LatchMode`, `TransferTrigger`).
  - `CLAP_EXT_STATE` (versioned JSON, suppresses phantom captures on reload) & `CLAP_EXT_GUI` (`CLAP_WINDOW_API_WIN32` HWND + DPI scale).

### Phase 3 — Direct2D / DirectWrite 64-Bar Logarithmic Waveform + MIDI UI
- `LogAxis.h` & `LogScope.h/.cpp`: invertible 14-octave right-to-left log transform (`age = 0` at right edge `NOW` -> `age = 64 * barBeats` at left edge), max-pooled perceptual μ-law waveform + auto-fitted MIDI piano-roll overlay.
- `Win32GuiHost.h/.cpp` & `D2DRenderer.h/.cpp`: 60 Hz hardware-accelerated Direct2D canvas with compact `32 px` header (`Bitwig Linked`, track badge, `Beats 1–8`, `Latch`, `Thru`, `Snap`, `XFade`, `Latency`, `-> Bitwig Clip`) above the full-width 64-bar combined waveform + MIDI strip (main zone click-hold/drag repeat; bottom `28%` rail Window Shift).

### Phase 4 — Full-Buffer WAV / SMF Exporters & Loopback Bridge
- `WavWriter` (32-bit float / 24-bit PCM stereo with `acid` + `smpl` chunks) & `MidiFileWriter` (960 PPQN Type-0 SMF with tempo/meter meta-events).
- `CaptureExporter`: background worker exporting full buffer (or `±4 bars` / `Loop only`) with bar-quantized loop points (including `0.15`-beat early-press grace) and zero audio-thread I/O.
- `BitwigBridgeClient`: WinSock2 `127.0.0.1` client/listener reading `%LOCALAPPDATA%\RetroCap\bitwig-bridge.json`, registering instances, serving `/v1/capture` and `/v1/release`, and pushing `/v1/push-clip`.

### Phase 5 — Bitwig Studio 6.1.10 Patchbay Mod (`bitwig-retrocap`)
- First inspect Bitwig 6.1.10 `bitwig.jar` via `bml-modkit.jar compile-jar` + `javap -p` to verify exact signatures for `LauncherClipInsertionPoint`, track Audio/Instrument/Hybrid type detection, Clip Launcher slot lookup/launch, and Ramona clip properties (`play_start`, `loop_start`, `loop_length`, `is_loop_enabled`).
- Implement `RetroCapActions` (`bml.actions`), `RetroCapSettings` (`bml.preferences`), `BridgeHttpServer` (`jdk.httpserver`), `BitwigClipImporter` (`bml.notifications`), and `scripts/build-mod.ps1` (compile, finish, `prepare-mod.ps1` `PREPARE_OK` offline check, `-Install`).

## Verification Plan

### Automated Tests
1. **C++20 build & unit suite:**
   ```powershell
   powershell -NoProfile -File scripts/build.ps1 -Fast
   powershell -NoProfile -File scripts/test.ps1 -Configuration Debug
   ```
   Covers `TestClockAndLadder`, `TestAudioAndMidiRepeat`, `TestLogAxisAndScope`, `TestExportersAndBridge`, and `ClapLoadSmokeTest`.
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
3. Bind both keyboard shortcuts and MIDI controller commands under *Settings -> Shortcuts -> RetroCap* (`Capture Previous 1 / 2 / 4 Bars`, `Transfer Active Loop`).
4. Verify Audio Track capture (64-bar log waveform, `1/64` beat .. `64` bar repeats, Window Shift, full WAV + exact loop points in Clip Launcher), Instrument Track capture (MIDI piano-roll overlay, zero stuck notes, full `.mid` + loop points), and Hybrid Track + seamless `Transfer Active Loop` handoff (Bitwig launches clip quantized while plugin releases back to idle with zero double playback).
