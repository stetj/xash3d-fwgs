# Phase 2C — experimental diffraction prototype

Engine-only update, based on the diagnostic branch (including console-placement
fix). Keep the earlier build as a rollback. The new feature defaults to off;
it is separate from the existing 3-band direct transmission and legacy room
DSP. No reflections, reverb replacement, absolute propagation delay, or game
content are included.

## Listening test

Load a 3D scene and use the diagnostic source. In the console:

    s_hrtf 1
    s_hrtf_occlusion 1
    s_hrtf_diffraction 1
    s_diag dsp 0
    bind F8 "s_diag place"
    bind F9 "s_diag info"

Use spare keys instead if F8/F9 already have bindings. Close the console,
stand near a doorway, press F8 and walk away, then isolate the source with
`s_diag isolate 1`. Walk past the door edge and farther around the corner.
Use `s_hrtf_diffraction 0` to compare direct transmission alone, keeping
occlusion enabled. Reenable with `s_hrtf_diffraction 1`. Use F9 in the scene
to capture the source's direct visibility, verified bend count, path length,
extra distance, first arrival position and low/mid/high amplitude gains. Read
the capture in the console (single-player console pauses spatial processing).
For normal audio use `s_diag stop` and restore legacy DSP with `s_diag dsp 1`
if desired.

## Implementation

- Existing direct-path trace/filter and HRTF renderer are preserved.
- Secondary arrival probes the obstruction from both ends, searches bounded
  perpendicular offsets and verifies every segment of one-/two-bend paths
  against the same point-hull world and moving brush traces as occlusion.
- It prefers a short path, rechecks the last path, applies small hysteresis,
  refines near an edge, and gives up when there is no verified route.
  One search per update, up to 128 additional point traces; audible
  diagnostic source receives priority, other sources round-robin; stale
  paths expire after 300 ms. Existing occlusion budget is unchanged.
- Extra path length and bend angles affect three-band gains; lower
  frequencies bend more. The secondary is weighted by the obstructed
  fraction, and travels through its own HRTF effect, arriving from the first
  waypoint. Sample gain smoothing and world-direction smoothing avoid
  hard switches. Only active/fading secondary voices are rendered, though
  a second effect pool is allocated at startup. If allocation fails, the
  direct-only pool is retried and diffraction becomes unavailable.
- This is a heuristic path search, not a full geometric edge extractor or
  a wave simulation. It cannot find arbitrary multi-room paths, may miss
  narrow or off-axis openings, and does not model material-specific
  diffraction. The limited search budget can reduce refresh rates in busy
  scenes. No variable delay or reflection paths; direct and secondary
  arrivals can therefore combine coherently in this prototype.

## Verification

Synthetic geometry tests verify unobstructed and sealed cases, an opening in
a thick wall, both-end path validation, stronger shadow loss, reciprocity,
cache invalidation, ray budget, independent band filter and smooth gain
changes. The native SDK smoke test checks the doubled 640-effect pool and
independent secondary effect state. Real-scene listening and runtime
performance remain to be checked on the target machine.
