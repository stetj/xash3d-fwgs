# Phase 2D — experimental early reflections

Engine-only update based on the validated direct-path and diffraction branch.
Keep the previous build for rollback. Reflections are independently switchable
and default off. They do not require diffraction or occlusion to be enabled.
The original legacy DSP remains independently switchable.

## Listening test

In a 3D scene use the same diagnostic commands and F8/F9 bindings as Phase 2C.

    s_hrtf 1
    s_hrtf_occlusion 1
    s_hrtf_diffraction 1
    s_diag dsp 0
    s_hrtf_reflections 1
    s_hrtf_reflect_db -12

Place a continuous noise source (F8) away from the walls, move and rotate with
the source in view, and compare reflections on/off with
`s_hrtf_reflections 1` and `s_hrtf_reflections 0`. If the effect is too
subtle/strong, adjust `s_hrtf_reflect_db` within -30 to -6 dB (default -12).
Use `s_diag signal pulse` for discrete arrivals; return to noise for artifact
testing. Press F9 in-game to capture each verified reflection's relative delay,
world-space arrival point, patch coverage and three amplitude gains. Read the
capture in the console. Test both an enclosed room and a doorway, especially
head rotation on the spot, to check for prior popping/warbling artifacts.

If the previous comfortable `_snd_mixahead 0.06` develops dropouts, restore
`0.12` and compare. Use `s_diag stop` and optionally `s_diag dsp 1` after testing.

## Model

- Discover surfaces using world-fixed rays from the source and listener, with
  world-space normals and stable brush entity identity.
- Mirror the source across each candidate plane; the line from listener to
  image source determines the first-order specular point. Both incoming and
  outgoing rays must hit the actual finite surface, not an infinite extension.
  Four small tangential checks reject or attenuate tiny/edge surface patches.
- Revalidate prior planes and prefer them on nearly equal strength. Up to three
  selected arrivals per source, with independently fading older paths.
  One bounded search per update (up to 112 traces), 80 ms desired refresh;
  stale paths fade after 350 ms. Diagnostics get priority during isolation.
- Generic hard-surface three-band response, not mapped material acoustics.
  Each arrival gets a separate HRTF effect and relative path-length amplitude
  correction. Mix -12 dB by default; direct/occlusion/diffraction remain intact.
- Relative flight time only, nominal inch-sized engine units and 343 m/s,
  maximum 4096 samples (92.9 ms). Per-source mono history and independently
  crossfaded fixed fractional taps; no moving delay pointer or absolute direct
  delay. Delayed samples drain after natural source end; explicit stop resets.
- A shared 96-effect pool, up to three selected paths and three fading paths
  per source. No stealing live reflection slots. The 736-effect allocation
  falls back to the prior 640-effect diffraction pool or direct-only pool on
  failure. The nominally 10 MB history storage resets by cursor, not memset.
- Bounded candidate discovery can miss surfaces, especially in complicated
  or crowded scenes. Generic surface absorption, approximate reflected delays,
  one bounce only, no diffuse/late reverberation or secondary diffraction of
  reflections. Crossfading may briefly combine two taps; listening tests
  remain essential. No game content is supplied.

## Verification

Synthetic tests compare the specular point/path length with an analytical
plane, reject a hole and tiny patch, verify multiple surfaces, stable identity
and ray bound; verify fractional delays, two independently delayed arrivals,
natural delayed tail, reset, wrap and smooth queued tap changes. CI runs these
plus prior engine, HRTF, occlusion, diagnostic and diffraction tests, including
native upper-pool HRTF direction/tail isolation. Real-world CPU cost and
perception on the user's machine are not yet verified.
