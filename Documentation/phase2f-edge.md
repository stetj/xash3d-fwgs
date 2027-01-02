# Phase 2F: responsive corner transitions (experimental)

Engine-only acoustic changes; use your own authorized game installation.
Phase 2E is retained in its own branch.

## Listening comparison
With the diagnostic source enabled in a running 3D scene, use
`s_hrtf_response 2`, `_snd_mixahead 0.06`, `s_hrtf_occlusion 1` and
`s_hrtf_diffraction 1`. First compare with `s_hrtf_reflections 0`:
`s_hrtf_edge_blend 0` (previous behavior) versus
`s_hrtf_edge_blend 1` (new default). Strafe around the same sharp corner
in both directions and listen for the continuity of level and direction.
Then enable `s_hrtf_reflections 1` and try the preferred
`s_hrtf_reflect_db -6`. Use `s_diag info` or the existing F9 binding
while in the scene to inspect visibility, edge rays, centre/witness state,
path and gain. Retain `s_diag dsp 0` for isolated tests.

## Implementation
- Use five inexpensive sentinel rays for most sources; refine to a
  deterministic 17-point disk when partially obstructed or after a
  partial result. The footprint radius is 10 engine units instead of 6,
  still limited by source distance.
- Re-trace an obstructed peripheral witness even if the centre is clear
  to seed an early diffraction route. All legs must be validated using
  the actual listener and source; an obstructed witness alone does not
  constitute a valid route.
- While a secondary path is valid, or the direct path has fully opened,
  use complementary attack/release timing for its gain; invalid paths
  in shadow still fade using the normal closure envelope.
- Per update: up to 12 direct bundles and 120 direct traces, versus up
  to 60 previously; one diffraction search with 128 traces as before.
  Reflection search, delays, spectral floors and HRTF data are unchanged.
  Response mode 2 still uses 12/18 ms direct gain time constants.

Synthetic tests cover visibility quantization (largest step in the test
aperture 0.667 to 0.176), early validated routes, sealed-wall rejection,
trace budgets and matched gain ramps. The latter measures per-band
amplitude states, not perceived loudness of coherent binaural paths.
This is a heuristic, not physical wave diffraction. Other edge
orientations, actual door frames, round-robin latency, and CPU use in
busy scenes require listening and runtime profiling. The slightly
broader aperture may start attenuation a little earlier. Disable
`s_hrtf_edge_blend` to revert to the prior behavior.
