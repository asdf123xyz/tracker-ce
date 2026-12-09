# WEAVE — macro-oscillator synth with note-to-note carry-over

`WEAVE.psyn` is a 60-model macro oscillator in the spirit of the Mutable Instruments Braids module
and the Dirtywave M8 "MacroSynth": pick a **Model**, then shape it with two macro controls,
**Timbre** and **Color**. All DSP is an original float implementation written for this SDK.

Status: verified offline (`make -C synth-plugin-sdk weave-test`) and builds for the hardware, but
**not yet auditioned on a device**.

## Models

| Group | Models |
|---|---|
| Plucked (19) | Pluck, Nylon, Steel, 12-String, Strum, Harp, Koto, Sitar, Banjo, Clav, Harpsichord, Dulcimer, Bass, Muted, Harmonic, Kalimba, Marimba, Tine, Synth Pluck |
| Struck / percussion | Bell, Drum, Kick, Snare, Cymbal |
| Bowed / blown | Bowed, Blown, Flute |
| Analog-style | CSaw, Morph, Saw Square, Fold, Buzz, Square Sub, Saw Sub, Sync, Saw x3, Square x3, Triangle x3, Sine x3, Ring, Swarm, Comb, Toy |
| Digital | Z Lowpass, Z Peak, Z Bandpass, Z Highpass, Vosim, Vowel, Harmonics, FM, Feedback FM, Chaos FM |
| Wavetable | Wave Map, Wave Chord |
| Noise | Noise, Twin Peaks, Clocked Noise, Cloud, Particle |

On the plucked models **Timbre** is generally brightness / pick hardness and **Color** is the
model's character control (decay, pick position, detune, buzz, body ...).

## Carry-over: a hard first pluck, softer follow-up notes

On a real string instrument (and on the M8/Braids plucked model) a note played while the previous
one is still ringing does not start from silence. WEAVE reproduces that:

* The **first** note of a phrase is a full, hard strike.
* A note that **directly follows** another note of the same instrument on the same track takes
  over the still-ringing sound of that note (sample-accurately, re-tuned to the new pitch) and adds
  only a reduced new pluck on top.
* Once the old note has died away (or after a rest), the next note is a hard strike again.

| Parameter (`Voice` section) | What it does |
|---|---|
| `Carry` (0–100 %, default 75 %) | How much is carried. 0 % = every note is a fresh hard pluck. 100 % = a follow-up note is purely the old string re-tuned, with no new pluck while it is still audible. |
| `Carry Mode` | `Off`: disabled. `Track` (default): only a note that immediately replaces the previous note carries over, i.e. consecutive notes on one track. `Ring`: any still-ringing released note of this instrument can be picked up, also after a rest. |
| `Carry Glide` | Optional glide time from the old pitch to the new one for carried notes. |
| `Strike` | Forces a hard strike with no carry-over (see below). |

For sustained (non-struck) models carry-over makes follow-up notes continue the running oscillator,
envelopes and filter instead of restarting them (legato).

## Crunch: distortion that carries into the next note

`Crunch` is an amp-style distortion after the oscillator (low end tightened before the clipper,
slightly asymmetric clipping, speaker-style roll-off after it). How hard each note drives it is
called its **heat**:

* **Heat comes from the `Crunch` parameter, not from velocity.** Velocity stays the note's volume,
  so a quiet note can crunch and a loud note can ring clean. To crunch single notes from a
  pattern, put `Crunch` on a macro (the crunch patches use Macro 6) and give those steps a macro
  FX. The Tracker keeps a macro FX value until it changes, so end the hit with a `0` (or `!OFF`)
  on the next step; the heat then carries over and cools as described below. The
  per-voice `Velocity` system macro can still be routed to `Crunch` if a patch wants it (none do).
* **Heat carries over.** The next note of the instrument starts with the heat of the previous note
  (scaled by `Crunch Carry`) and cools down to its own heat over `Crunch Cool`. A clean note right
  after a crunchy one is still gritty and then clears up. This also works with a single voice,
  after a `Strike` and with `Carry Mode` `Off`: the amp's heat is not the string.
* Clipping squashes the decay, so a crunched note also sustains longer, like a driven guitar amp.
  The level is roughly matched (a full-crunch note is about +2 to +5 dB in the sustain).

| Parameter (`Crunch` section) | What it does |
|---|---|
| `Crunch` (default 0 %) | Heat of the current note. 0 % = no distortion stage at all (apart from carried heat). |
| `Crunch Carry` (default 60 %) | How much of the previous note's (higher) heat the next note inherits. |
| `Crunch Cool` (default 1.5 s) | Time for inherited heat to cool back down to the note's own heat. |
| `Crunch Tone` (default 50 %) | Roll-off after the clipper: dark (about 1.2 kHz) to open (about 14 kHz). |

## Feedback and Vel > Twang: sustain

| Parameter (`Voice` section) | What it does |
|---|---|
| `Feedback` (default 0 %) | While a note is held, feeds the string back into itself like a guitar held near a loud amp. Up to 50 % it stretches the decay (50 % = no decay at all); above 50 % the string swells to a steady, saturated sustain. The note decays normally once it is released. Plucked models get the full effect; `Kalimba`, `Marimba`, `Tine`, `Synth Pluck`, `Bell` and `Drum` get the longer decay but no swell. |
| `Vel > Twang` (−100 % … +100 %, default 0 %) | Ring length from velocity, for all struck and plucked models. Positive: hard notes ring longer and soft notes are short and choked (up to ×2 at velocity 127, ×1/8 at velocity 0, unchanged around velocity 95). Negative does the opposite. |

## Forcing the hard pluck from a pattern (like `TRG` on the M8)

No special FX type is needed: **Macro 1 is mapped to `Strike`** in the default patch.

* Put a **Macro 1** FX with any non-zero value on a step. If a note is on that step, the note is
  played as a full hard strike without carry-over. If there is no note on that step, the note that
  is currently sounding is struck again at its pitch.
* The value sets how hard the strike is (higher = harder).
* A strike fires whenever the value **changes to a new non-zero value**. The Tracker keeps a macro
  FX value until it changes, so to strike on several steps either alternate between two values
  (e.g. `60`, `61`, `60` ...) or put a Macro 1 `0` in between.

## Other controls

* **Modulation**: an attack/decay envelope and an LFO, each with amounts to Timbre, Color and
  pitch (`Env > Pitch`, `Vibrato`), like the internal envelope of Braids.
* **Amplifier**: ADSR. Struck models ring out by themselves; the ADSR mainly sets the release.
* **Filter**: Off / Lowpass / Bandpass / Highpass with resonance and envelope amount.
* **Shaper**: `Redux Bits` (bit reduction), `Degrade` (sample-rate reduction) and `Drive`.
* **Crunch**: amp distortion with carry-over, see above.
* Default macros: 1 Strike, 2 Timbre, 3 Color, 4 Carry, 5 Env Depth, 6 Filter Cutoff.

## Factory patches

78 patches ship in [`sd-card/System/Synths/Patches/WEAVE/`](../../../sd-card/System/Synths/Patches/WEAVE/)
(on the SD card: `/System/Synths/Patches/WEAVE/`). Load them from the synth patch browser. The
two-letter prefix groups them in the list:

| Group | Patches |
|---|---|
| `PL` Plucked strings (19) | Classic Carry, Legato Lead, Every Note Hard, LoFi Tape Pluck, Campfire Nylon, Nylon Near Bridge, Steel Fingerstyle, Twelve Shimmer, Open Strum, Octave Strum, Glass Harp, Koto Garden, Sitar Drone, Porch Banjo, Funk Clav, Baroque Harpsi, Hammer Dulcimer, Palm Mute Chug, Chime Harmonics |
| `PL` Crunch guitars (5) | Crunch Rhythm, Hot Lead Bloom, Power Chug, Fuzz Twelve, Ringing Overdrive |
| `BS` Basses (7) | Slap Bass, Upright Walk, Grind Bass, Filter Saw, Square Sub, Fold Growl, FM Punch |
| `KY` Crunch keys (3) | Crunch Piano, Smashed Upright, Overdriven EP |
| `KY` Keys & mallets (11) | Thumb Piano, Rosewood Marimba, Glass Marimba, Electric Tine, Barking Tine, Snap Pluck, Acid Pluck, Tubular Bell, Gamelan, FM Electric Piano, FM Glass Bell |
| `DR` Drums (6) | Deep Kick, Hard Kick, Snare, Tuned Tom, Closed Hat, Ride |
| `WD` Bowed & blown (4) | Solo Cello, Slow Strings, Clarinet, Breathy Flute |
| `LD` Leads (6) | Sync Sweep, Morph Glide, Z Reso Sweep, Z Squelch, Ring Chime, Buzz Reed |
| `PD` Pads (7) | Super Swarm, Fifth Saws, Sine Organ, Comb Sweep, Harmonic Glass, Wave Map Drift, Wave Chord |
| `VX` Voices (2) | Vowel Choir, Vosim Talker |
| `FX` Effects & noise (8) | Feedback Scream, Chaos Radio, Toy Glitch, Wind, Whistle Peaks, Bit Noise, Grain Cloud, Rain |

Good starting points for the carry-over behaviour: `PL Classic Carry` (default 75 %),
`PL Legato Lead` (100 % with glide), `PL Every Note Hard` (Carry Mode `Off`, for comparison) and
`PL Glass Harp` (`Ring` mode, notes keep ringing across rests). All patches keep Macro 1 as
`Strike`.

The crunch patches ring clean (or lightly driven) as they are and distort on steps with a
**Macro 6** (`Crunch`) FX, at any velocity: the macro rests at 0 and a full value adds 70-100 %
`Crunch`. Hit one note, set Macro 6 back to `0` on the next step and listen to the crunch carry
over and cool down. On these patches Macro 5 is `Feedback` (the other patches keep the default
macros):

| Patch | Character |
|---|---|
| `PL Crunch Rhythm` | Steel string that rings long and clean; crunches hard where Macro 6 hits. |
| `PL Hot Lead Bloom` | Always a little hot; held notes swell into feedback sustain, full carry with glide. |
| `PL Power Chug` | Low, short and chuggy when soft (`Vel > Twang` 100 %), long when loud; Macro 6 for the crunch. |
| `PL Fuzz Twelve` | 12-string in `Ring` mode; the fuzz of a hit strum bleeds into the next notes. |
| `PL Ringing Overdrive` | Light base drive, 50 % feedback: notes hold until released. |
| `BS Grind Bass` | Bass that growls on Macro 6 hits, dark tone. |
| `KY Crunch Piano` | Hammered strings: a clean, ringing piano that breaks up on accents. |
| `KY Smashed Upright` | Lower, darker and a little gritty even without a hit. |
| `KY Overdriven EP` | Tine electric piano into a driven amp, bark on hit notes. |

The patches are generated by [`../../tools/weave_presets.py`](../../tools/weave_presets.py);
edit the table in that script and run:

```bash
make -C synth-plugin-sdk weave-presets
```

This rewrites the `.patch` files and checks each one: it has to load with the firmware's own
patch decoder, match the plugin's parameter table and produce sound at a sane level. Add
`WEAVE_PATCH_WAVS=<dir>` to also render every patch to a `.wav`. Like the engine itself, the
patches have been checked offline but not yet tuned by ear on a device.

## Limitations

* Macros belong to the instrument, not to one track: if the same WEAVE instrument plays on several
  tracks at once, a `Strike` applies to its most recent note.
* The Tracker applies macro FX at audio-block granularity, so a `Strike` can land up to a few
  milliseconds after its note; the engine handles both orders.
* `Track` mode recognises "same track" by timing (a note that starts the moment another one of the
  same instrument is released). Two tracks that hand over on exactly the same step look the same.

## Offline test

```bash
make -C synth-plugin-sdk weave-test
```

```bash
make -C synth-plugin-sdk weave-test WEAVE_ARGS="demo synth-plugin-sdk/build/weave-demo"
```

The second form also writes audition `.wav` files (one per plucked model, all models in sequence,
and the carry / strike phrases). Sources: [`../weave.cpp`](../weave.cpp) (voice, parameters,
carry logic), [`dsp.h`](dsp.h), [`strings.h`](strings.h), [`models.h`](models.h),
[`host_test.cpp`](host_test.cpp).
