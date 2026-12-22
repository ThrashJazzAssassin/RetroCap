# RetroCap

Lean, Windows-first **Bitwig Studio** retrospective Audio + MIDI circular recorder, instant power-of-2 beat/bar repeater (`1/64` beat .. `64` bars × `Beats 1–8`), and **Patchbay (BML)** Clip Launcher bridge.

- **CLAP plugin (`RetroCap.clap`):** Pure C++20 + header-only `free-audio/clap` (MIT) + Direct2D / DirectWrite (zero JUCE).
- **Bitwig Patchbay mod (`bitwig-retrocap`):** Targets Bitwig Studio 6.1.10 + Patchbay BML `0.36.0-dev.17` for single-keystroke / MIDI-command 1, 2, or 4 bar Clip Launcher capture and seamless active-loop transfer.

See [`docs/PLAN.md`](docs/PLAN.md) for the full architecture and phased implementation plan.
