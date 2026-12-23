# RetroCap

A lean, zero-dependency native C++20 **CLAP** retrospective Audio + MIDI circular looper for **Windows** and **Linux**.

Built with only header-only [`free-audio/clap`](https://github.com/free-audio/clap) and native platform graphics (**Direct2D / DirectWrite** on Windows, **X11 / Cairo** on Linux) — zero JUCE and zero third-party GUI frameworks.

## Features

- **Pure 2-Ring Zero-Copy Architecture + 4-Bar Grace Period:** Continuously records up to **64 bars** of stereo Audio (`176 s` default, configurable up to `272 s`) and **65,536** beat-stamped MIDI events with dual-write while idle. Once triggered, both rings keep recording for `max(4 bars, 500 ms)` before freezing the capture ring safely while the live ring continues uninterrupted.
- **Unified Power-of-2 Repeat Ladder:** 15 steps from `1/64` beat up to `64` bars (`1B`, `2B`, `4B`, `÷2`, `×2`, or click/drag the strip), multiplied by the quantised **Beats** slider (`1..8`, default `4`).
- **Phase-Locked Bi-Directional Window Shift:** Slide the loop window backward into history or forward into the grace tail without disturbing playback timing phase.
- **Signal-Aware Audio + MIDI Output:** Transparent unity passthrough when idle; auto-detects Audio, MIDI, or both during preview (`Auto / A / M / A+M` override + `Thru` toggle). Balanced MIDI note flushing prevents stuck notes on wrap, resize, shift, or release.
- **Real Post-Roll Equal-Power Seam Crossfade:** Configurable `0..500 ms` crossfade using real recorded post-roll audio plus `20 ms` de-click fades on engage/resize/shift/release.
- **Right-to-Left 64-Bar Logarithmic Waveform + MIDI Piano-Roll:** Perceptual μ-law waveform and auto-fitted newest-wins MIDI overlay with ~25% width dedicated to the most recent bar (`NOW` on the right). Visual freezes immediately at capture point.
- **Universal Drag-and-Drop Loop Export:** Works in any CLAP host with zero companion extensions. Drag the **Drag** pill directly into your DAW timeline, browser, or OS folder to export the exact current loop (`.wav` / `.mid`, or both based on `Auto / A / M / A+M`). Loops are automatically **bar-aligned** (rotated so sample 0 / tick 0 is Beat 1) with the post-roll seam crossfade baked in, plus **ACID**, **BWF `bext`**, and **`cue `** downbeat metadata embedded in the WAV.
- **Optional Bitwig Studio Clip Creation:** Bitwig integration is off by default (no background socket or polling). Toggle the compact **BW** pill on the far right edge to connect to the optional Bitwig mod and reveal the **→Clip** action.
- **Non-Toggling Left Click:** Left-clicking length pills or the strip starts or resizes the loop without accidentally cancelling an active/frozen capture. Right-click or click **Cancel** to return to live passthrough.

## Installation

Download the latest archive for your platform from [Releases](https://github.com/ThrashJazzAssassin/RetroCap/releases):

- **Windows (x64):** Extract `RetroCap.clap` to `%CommonProgramFiles%\CLAP\RetroCap.clap` (or your DAW's configured CLAP folder).
- **Linux (x64):** Extract `RetroCap.clap` to `~/.clap/RetroCap.clap` (or `/usr/lib/clap/RetroCap.clap`).

Rescan plugins in your CLAP host (Bitwig Studio, REAPER, etc.).

## Controls

| Control | Action |
|---|---|
| `1B` / `2B` / `4B` | Select 1, 2, or 4 bar loop ending at `NOW` |
| `÷2` / `×2` | Halve / double active loop length on the power-of-2 ladder |
| `Cancel` | Cancel preview and return to live passthrough |
| `Beats: 1–8` | Reversed quantised multiplier slider (left = `8`, right = `1`, default `4`); right-click/double-click resets to `4`, wheel adjusts |
| `Auto / A / M / A+M` | Preview routing override |
| `Latch / Hold` | Latch preview on click, or hold-to-loop when starting from idle |
| `Thru` | Pass live Audio & MIDI through alongside preview |
| `15ms` | Scroll wheel adjusts post-roll seam crossfade (`0..500 ms`) |
| `Drag` | Default export: drag the exact current loop (`.wav` / `.mid`) straight into any CLAP host or folder (click saves a file) |
| `BW` / `→Clip` | Optional Bitwig Studio integration toggle (off by default); when enabled, reveals `→Clip` to commit directly to Bitwig |
| Main Strip | Click/drag to select or resize loop length (never cancels an active/frozen loop) |
| Window Shift Rail | Drag horizontally for phase-locked Window Shift; double-click/right-click resets to `0.00 bt`; wheel shifts `±0.5 bt` |

## Building from Source

### Windows (Visual Studio 2022 Build Tools)

```powershell
powershell -NoProfile -File scripts/fetch-deps.ps1
powershell -NoProfile -File scripts/build.ps1
powershell -NoProfile -File scripts/test.ps1 -Configuration Release
```

Output: `dist/RetroCap.clap`

### Linux (Ubuntu / Debian)

```bash
sudo apt-get update && sudo apt-get install -y cmake ninja-build pkg-config libx11-dev libcairo2-dev
bash scripts/fetch-deps.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Output: `dist/RetroCap.clap`

## License

MIT — see [LICENSE](LICENSE).
