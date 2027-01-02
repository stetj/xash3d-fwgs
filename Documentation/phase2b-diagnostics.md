# Phase 2B — acoustic diagnostics

This engine-only experimental build extends the earlier direct-path HRTF and
three-band occlusion builds. It does not change the occlusion algorithm, add
diffraction, or include game data. Keep the previous engine installation as a
known working fallback. The new source is generated in memory; no additional
sound files or map changes are required.

## Quick test

In an active 3D scene with the engine's built-in audio mixer, stand at the
location you want the noise source to occupy. Enable the experimental audio:

    s_hrtf 1
    s_hrtf_occlusion 1
    s_diag place
    s_diag isolate 1
    s_diag dsp 0

Close the console and walk away from the source. Walk across a doorway or
around a wall with the source still fixed in place. Compare occlusion on/off
with `s_hrtf_occlusion 1` and `s_hrtf_occlusion 0`. Restore it afterwards.
Keep headphone volume comfortable; begin at a low level.

Use `s_diag info` to read the source position, distance, HRTF state, sampled
clear path percentage and current/target low-, mid- and high-band amplitude
gains (linear, not dB). Wait a moment after movement for the probes/filter to
settle. In single player, opening the console suspends in-game spatial\nprocessing, so bind `s_diag info` to an unused key (e.g. F9) and press it\nwhile in the scene, then open the console to read the captured result.\nFor fast source placement you can likewise bind `s_diag place` to an unused\nkey (e.g. F8). A clear-path percentage is a five-ray estimate, not the energy of all
possible sound paths. The source must be audible/in range to have a current
probe; at exactly the listener position the HRTF direction is undefined.

## Commands

- `s_diag place`: replace the source at the listener's current eye position.
- `s_diag place 64`: place a source 64 engine units ahead, with a collision
  check (optional distance 0–512, requires world trace availability).
- `s_diag signal noise`: continuous repeatable broadband noise (default).
- `s_diag signal pulse`: a 40 ms raised-cosine noise burst once per second.
- `s_diag volume 0.5`: source level (0–1). Lower this if necessary.
- `s_diag range 1500`: linear distance attenuation range (128–8192 units).
- `s_diag isolate 1`: discard other sound outputs while their normal
  playback and state continue; `s_diag isolate 0` restores the usual mix.
- `s_diag dsp 0`: bypass the legacy room DSP using the existing room_off
  setting; `s_diag dsp 1` enables it. Explicit changes clear prior delay
  history without changing the selected room preset.
- `s_diag info`: show the diagnostic state.
- `s_diag stop`: release the diagnostic channel and disable isolation.

The diagnostic source runs through the ordinary static-channel mixer and
uses the same distance, HRTF and occlusion paths as other eligible sounds.
It is not serialized into game saves. Stopping all sounds or changing
scene clears it. The room_off cvar is archived; restore DSP explicitly
with `s_diag dsp 1` if you want it enabled for normal listening.

## Verification

The signal test checks repeatability, RMS, peak level, DC bias, loop seam and
pulse duration/silence. CI additionally builds the x86 engine and runs the
existing engine, HRTF and direct-occlusion tests. Real-time behaviour in an
interactive scene still needs headphone listening and movement tests.
