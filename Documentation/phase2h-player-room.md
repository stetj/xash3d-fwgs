# Phase 2H: player-generated sounds in the room field

Engine-only update on Phase 2G. The room estimator, 8-line late reverb,
direct HRTF, occlusion, diffraction and early reflection algorithms
remain unchanged. The new player send is on by default **only when the
opt-in modern room processor is active**.

## Listening test

Stop the isolated source and play normally. Retain the established
Phase 2G settings, with the original room DSP bypassed for this A/B:

    s_diag stop
    s_diag dsp 0
    s_hrtf_room 1
    s_hrtf_room_db -9
    s_hrtf_room_decay 1
    s_hrtf_room_local 1
    s_hrtf_room_local_db -6

Compare `s_hrtf_room_local 0` against `1` while walking (footsteps)
and using ordinary player-generated sound events in a compact space
and larger space. Unlike turning the whole room processor off,
this switch changes only the new listener-owned world-event send.
Allow the old reverberation tail to drain after switching.

Try `s_hrtf_room_local_db 0` if the effect is too subtle; the default
-6 dB is a conservative trim relative to the usual spatial send.
The existing -9 dB room mix remains independent. Run `s_info` to see
cumulative processed source-block counts by weapon, body, item and
automatic channel, useful for checking whether footsteps and other
events actually qualify. Counters are blocks, not event counts.

## Routing

- The listener-owned legacy-panned channel is still mixed using the
  original volumes, pitch, resampling, loop and channel lifetime.
  Eligible events are mixed exactly once into a scratch block; their
  integer left/right contributions are added unchanged to the dry bus.
  Their stereo average independently feeds the existing late FDN.
- Eligible: listener-owned weapon, body, and item events; automatic
  events only when they have distance attenuation. Mono and stereo
  are supported. No file-name rules or game-content dependencies.
- Excluded: explicit local/menu sounds, reserved ambient channels,
  voice/stream/static and unknown channel types, sentences, other
  non-HRTF sources, diagnostic-discarded or isolated channels. Raw
  music/voice routing is untouched.
- Distinguish the engine's unlocated client name/index/pitch playback
  calls (which share the item channel with actual world events) by a
  dry-routing marker on the channel. This affects room sends only;
  original playback/looping/pause semantics and API/protocol/channel
  layout remain unchanged. Explicit positional playback remains
  eligible. Other game code can still use channel types ambiguously.
- No additional traces per local event, no second resampler call,
  no extra dry latency or local HRTF position. The existing room
  processor drains the tail after the sound finishes.

## Tests and limitations

The Phase 2G geometry and DSP tests now exercise all 320 combinations
of the routing flags, known categories and automatic attenuation.
The real FDN is driven through the stereo-fold and eligibility helpers
to verify the -6 dB trim and zero send for explicit local/UI, isolation
and unsupported categories. These are standalone synthetic tests; the
native build compiles the engine adapter but actual game-event
classification/listening still needs verification.

This phase adds the **late** field for local events, not independently
positioned early reflections or diffraction for the listener's own
sounds. Remote positional paths and the user's existing room
parameters retain Phase 2G behavior. Non-positional ambient beds,
unlocated UI and sentence channels intentionally remain dry under
modern room mode; support for spatial sentences/stereo emitters and
material/sky detection belongs to later work.
