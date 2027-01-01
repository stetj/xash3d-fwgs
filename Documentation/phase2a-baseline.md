# Phase 2A — Xash3D engine baseline

Upstream source: `c4107169adb3839c4b97c767042887ead6743268`.

This development branch replaces the upstream multi-platform publishing workflow with one read-only, Windows x86 build. It never publishes releases, signs executables or uploads game assets. It uses the upstream Waf build and pinned SDL/YY-Thunks versions; optional FFmpeg, utilities, terminal UI and LTO are deliberately excluded from this baseline. The artifact is unsigned engine binaries only, not a standalone game distribution.

Acceptance: compiler/configuration succeeds, Waf build/install succeeds, expected launcher and engine binaries exist, and PE headers confirm x86. A separate local smoke test and native audio bridge are subsequent steps. The original master branch remains unchanged.
