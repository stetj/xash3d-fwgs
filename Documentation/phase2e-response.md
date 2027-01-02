# Phase 2E — acoustic response / latency tuning

Engine-only update based on Phase 2D. The user reports sound-level transitions
lag perceived direct occlusion, even when reflections are disabled. The model,
path gains, trace footprint and reflection filter/delay behavior are retained.
Default mode is 1. Switch to 0 for the preceding behavior.

## Test

Use the existing stationary diagnostic noise, F8/F9, and the same doorway or
corner where the delay was apparent. With the original legacy DSP bypassed:

    s_hrtf 1
    s_hrtf_occlusion 1
    s_hrtf_diffraction 1
    s_hrtf_reflections 0
    _snd_mixahead 0.06
    s_hrtf_response 0

Move at a normal, repeatable speed around the corner. Compare mode 1 and
mode 2, one at a time, not changing the other settings. For a quick in-scene
comparison, bind unused keys if desired:

    bind F10 "s_hrtf_response 0"
    bind F11 "s_hrtf_response 1"
    bind F12 "s_hrtf_response 2"

This avoids pausing and resetting the HRTF scene when the single-player
console is open. F9 captures probe ages, motion since direct probe, pose
age, measured engine ring lead before/after the last mix and the configured
mix-ahead. These values exclude device/driver buffering and are NOT an
end-to-end acoustic latency measurement. If all modes still lag, try
`_snd_mixahead 0.04` as a separate experiment; restore 0.06 or 0.12 if
crackling/dropouts appear. Modes do not change mix-ahead themselves.

| Mode | Direct refresh | Diffraction refresh valid / retry | Gain time constants close/open |
|---|---|---|---|
| 0 | 50 ms | 75/150 ms | 35/60 ms |
| 1 | 20 ms, movement can trigger earlier | 35/60 ms, movement can trigger earlier | 35/60 ms |
| 2 | same as 1 | same as 1 | 12/18 ms |

Fast-mode minimum motion-trigger intervals are 8 ms direct (3 units) and
16 ms diffraction (6 units). Source and/or listener movement counts.
Priority for local diagnostic voice; general round-robin budgets unchanged:
at most 12 direct bundles (60 traces) and one diffraction search (128
additional traces) per update. Desired intervals are not guaranteed in
busy scenes or at low FPS. Reflection geometry search, fades, direction
smoothing, relative delays, and gains are unchanged. Mode 2 changes only
direct/diffraction filter gain slew; no propagation delay added.

Sample-domain tests measured 90% close/open gain transition times of
80.6/138.2 ms (baseline) and 27.6/41.5 ms (fast); the high-frequency and
low-frequency target coefficients are unchanged. Test includes max sample
step and probe scheduling cases. The Windows CI runs existing engine, HRTF,
occlusion, diagnostic, diffraction and reflection tests. Actual audible
latency and workload on target machine still require interactive testing.
