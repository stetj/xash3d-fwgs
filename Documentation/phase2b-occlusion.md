# Phase 2B — native direct-path occlusion (Windows x86)

Experimental standalone Xash3D engine overlay with Steam Audio. No game assets.
Keep a separate copy of the working Phase 2A installation, with legally obtained
compatible content. Extract this archive into that copy, replacing the matching
engine binaries. Use the same launch options, including `-console`.

## Test

In the console:

- `s_hrtf 1`: binaural direct spatialisation enabled.
- `s_hrtf_occlusion 1`: geometry-aware occlusion enabled.
- `s_hrtf_occlusion 0`: identical HRTF-only reference after a short smoothing ramp.
- `s_info`: HRTF blocks rendered, occlusion status, tracked/obstructed sources,
  and cumulative probe/trace counts. If it reports "waiting for HRTF/world",
  ensure HRTF is active and you're in an actual 3D scene, not the menu.

With headphones, compare a sustained, spatialised mono world sound in a clear
line of sight, then behind a solid wall or closing solid brush door. Compare
occlusion on/off at the same location. Move slowly across a doorway and listen
for unnatural level jumps, unexpectedly bright leakage, or crackles. Rotation
in place should not change the geometry-based attenuation. Voices, stereo,
listener-attached sounds, streams, and non-attenuated sounds retain the Phase 2A
legacy eligibility rules; an unaffected sound may simply be outside the HRTF path.

## Implementation

- Client prediction's point-hull collision trace on the current BSP world and
  solid brush entities, including rotated/moving brush transforms. Excludes
  actors, triggers, custom collision callbacks, and an emitter's own brush.
  Uses the latest client physics snapshot (not guaranteed render interpolation).
- Five weighted parallel rays (6 engine-unit footprint), in a world-space
  basis, independent of head orientation; short endpoint tolerance. Weighted
  clear fraction, not acoustic diffraction or a ray-energy simulation.
- Round-robin probe scheduling: priority to new sources, target refresh about
  50 ms per audible source, up to 12 bundles/60 rays per sound update.
  Traces outside DMA painting lock, no new allocations in the mixer.
- Three-band complementary filtering at 400/2400 Hz, approximate blocked
  low/mid/high amplitude floors 0.12/0.025/0.004, per-sample gain smoothing
  (35 ms closing, 60 ms opening time constants), exact clear bypass.
- Original HRTF, distance gain, legacy room DSP and sound scheduling retained.
  One generic transmission profile only; no wall thickness, surface material,
  portal routing, path-dependent delay, reflection, or room models.
- If the physics scene is not ready, direct spatialisation continues without
  occlusion. The cvar defaults off. Very crowded scenes may refresh more slowly.
  Collision geometry is only a proxy for acoustic visibility, not an acoustic mesh.
- Synthetic tests exercise a fully clear/blocked/partially open wall,
  vertical and reversed rays, low-to-high frequency attenuation, smooth gain
  transitions, exact clear-path bypass and independent states. Actual in-engine
  wall/door behaviour and subjective quality require listening verification.

See PHASE2A.md and included SDK notices. Source on branch phase2b-occlusion.
