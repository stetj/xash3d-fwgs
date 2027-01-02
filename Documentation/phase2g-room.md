# Phase 2G: geometry-driven late reverberation (experimental)

Engine-only acoustic enhancement, independent of game assets. Phase 2F
remains available in its own branch. New room processing is **opt-in**.

## Listening test

Use the existing diagnostic source and isolate it as previously.
Keep your Phase 2F settings; explicitly disable the legacy DSP for the
first A/B so that only the new late field changes:

    s_diag dsp 0
    s_hrtf_response 2
    s_hrtf_edge_blend 1
    s_hrtf_reflections 1
    s_hrtf_reflect_db -6
    s_hrtf_room 1
    s_hrtf_room_db -9
    s_hrtf_room_decay 1

Use `s_diag mode pulse` for the tail and `s_diag mode noise` for room
character. Place the source and move a short distance from it, as before.
Compare `s_hrtf_room 0` (dry/early reflections only) and `s_hrtf_room 1`.
Try a small enclosed room, corridor, large room, and open area.
Optional: `s_hrtf_room_wet_only 1` solos the late field **only while the
diagnostic source is isolated**; restore to 0 afterward.
Try `s_hrtf_room_db -6` or `-12` if the default is too subtle or strong.
Use `s_hrtf_room_decay 0.7` / `1.4` to shorten/lengthen the tail.
For original DSP comparison, set `s_hrtf_room 0` then `s_diag dsp 1`.
The new system automatically bypasses the original DSP while enabled in
a valid scene; it never changes the original room preset or room_off.

The existing F9 diagnostic info reports hit count, enclosure, mean hit
distance, estimated X/Y/Z spans, nominal band RT60 and room strength.
Spans are capped at probe range, not measured room dimensions, and
RT60 refers to a nominal 60 dB decay estimate, not measured acoustics.

## Implementation

- 26 fixed world-space point rays (six axes, twelve edge directions,
  eight diagonals), up to 2048 engine units each. Reuse brush geometry,
  including moving doors. One listener-only probe at most every 125 ms
  when stationary, or 60 ms with substantial movement (48 units).
  No source-count multiplier. Valid geometry is independent of the
  direct occlusion and reflection switches. Invalid probes retain the
  last valid estimate for at most half a second, then fall back.
- Approximate 0.0254 m per unit; mean hit distance and enclosure serve as
  a proxy for path length and escape probability. Generic three-band
  absorption (not surface-specific). Weak diffuse field in open areas.
- One shared 8-line fixed-delay feedback delay network, three short
  input allpasses, orthogonal feedback mixing, frequency-dependent decay
  and decorrelated stereo output. First late energy ~30 ms; no variable
  delays or latency applied to direct sound. Coefficient and wet-gain
  time constants ~300 ms, so movement does not reset or retune delay
  taps. Mix adjustable -30 to 0 dB, decay factor 0.5 to 2.
- Send bus is derived **after** the direct/secondary attenuation filters:
  direct 1.0, diffraction 0.75, delayed first-order reflections 0.25.
  No raw/unoccluded sound is injected because a wall blocks the path.
  UI, raw music/voice, non-spatial channels and isolated/discarded
  channels are excluded. The tail drains with zero input as needed.
  Explicit A/B mode changes, isolation changes, pause and scene resets
  clear history. Fully submerged water uses the existing DSP instead.
- CPU/memory independent of source count for the FDN; per-source send
  summation is bounded by existing voices and reflection slots.

## Limitations

The result is listener-local diffuse stereo, not a measured binaural
impulse response or per-source multi-room wave propagation. The same
fixed delay network is used in different rooms; the geometric estimates
vary the sound's decay and level, not the delay lengths. Collision
geometry cannot yet identify sky, glass, carpet or other acoustic
materials; sky ceilings/large open areas may be misclassified. Room
proportions are sampled/reported but not assigned custom delay patterns.
Local player sounds, non-spatial ambience and sentence/stream channels
do not feed this processor yet, and original DSP is bypassed for the
entire room mix while modern room mode is active. Use the isolated
diagnostic first; full-game routing and source-space reverberation are
future work. No subjective listening or in-game performance claims are
made by the automated tests.

## Automated test

Synthetic compact and large boxes, open ground, unobstructed space and
invalid trace. Checks bounded probe count, stronger/longer closed-room
decay, spectral decay, onset, stereo decorrelation, stable feedback,
smooth target changes, tail convergence and exact reset silence.
