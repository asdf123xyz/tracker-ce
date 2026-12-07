# DRONE Synth Engine - User Guide

`DRONE` is an open-source generative drone and pad synthesizer for **Tracker+** and **Tracker Mini**, shipped as a loadable `.psyn` plugin (`/System/Synths/DRONE.psyn`). It is built for two jobs:

* **Dark soundscapes**: slowly evolving sub rumble, dissonant clusters, inharmonic metal and wind, in a very long reverb.
* **Retro synthwave pads**: detuned saw / square stacks with ensemble chorus and slow resonant filter sweeps.

Source: [`synth-plugin-sdk/engines/drone.cpp`](../synth-plugin-sdk/engines/drone.cpp). Factory patches: [`sd-card/System/Synths/Patches/DRONE/`](../sd-card/System/Synths/Patches/DRONE/).

---

## Installing

Copy `System/Synths/DRONE.psyn` and `System/Synths/Patches/DRONE/` from the SD card package to your microSD card (both are included in the `polyend-tracker-ce-sd-card` download, or build them with `make psyn`). `Drone` then appears in the Synth model selector.

`DRONE` is stereo and plays up to **6 voices** per synth slot (4 by default).

---

## How It Works

```text
            per voice (stereo)                                 once per synth slot
┌──────────────────────────────────────────────────────┐   ┌──────────────────────────┐
│ 6 partials (Structure, Shape, Detune, Drift, Evolve) │   │                          │
│ + Sub Osc + Noise                                    │──▶│ Chorus ─▶ Reverb ─▶ Limit │
│   ─▶ Drive ─▶ Fold ─▶ Filter (Sweep / Env / Key)     │   │                          │
│   ─▶ Attack / Release                                │   └──────────────────────────┘
└──────────────────────────────────────────────────────┘
```

Every note is a small ensemble of **six oscillators** ("partials"). `Structure` decides the intervals between them, so one key can be a detuned unison, an octave stack, a chord, a harmonic series, or a dissonant cluster.

The generative part is that each partial has its own slow random walk:

* `Pitch Drift` lets every partial wander in pitch independently.
* `Evolve` lets every partial fade in and out (and move in the stereo field) independently, at `Evolve Rate`.

Nothing repeats, so a held note keeps changing for as long as you hold it. The partials are free-running and never restart, so no two notes begin the same way.

---

## Parameters

### Oscillator

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Structure` | 10 options | Intervals of the six partials (see below). |
| `Shape` | Sine > Saw > Square | Waveform morph. Sine for pure / additive tones, Saw for classic pads, towards Square for hollow tones. |
| `Detune` | 0-100 % | Fixed spread between partials, up to +-50 cents. |
| `Pitch Drift` | 0-100 % | Random pitch wander per partial, up to +-70 cents. Low values = analog instability, high = seasick. |
| `Osc Level` | 0-100 % | Level of the six partials. Set to 0 for noise-only patches. |
| `Sub Osc` | 0-100 % | Sine one octave below the played note. |
| `Noise` | 0-100 % | Stereo noise layer, mixed in before the filter. |
| `Noise Color` | 0-100 % | From sub rumble (0 %) through wind to open hiss (100 %). |
| `Stereo Width` | 0-100 % | Pan spread of the partials and the noise. |
| `Tune` / `Fine` | -36..+24 st / +-100 ct | Pitch offset. |

**Structures**

| Structure | Partials | Use |
| :--- | :--- | :--- |
| `Unison` | 6x root | Supersaw-style pads (with `Detune`) |
| `Octaves` | -1 oct, root, +1 oct | String machines, big simple drones |
| `Fifths` | Root, fifth, octaves | Open, hollow pads |
| `Major` / `Minor` / `Sus4` | One-key chords | Chord pads and stabs |
| `Harmonic` | Harmonics 1-6 | Additive shimmer (with `Shape` = Sine and `Evolve`) |
| `Subharm` | Undertones 1/4 .. 3/2 | Deep, heavy drones |
| `Cluster` | Minor seconds + tritone | Tension and dread |
| `Metal` | Inharmonic ratios | Bells, gongs, machinery |

Partials below about 28 Hz are faded out automatically (and are silent under 14 Hz), so very low structures and tunings do not waste headroom on inaudible sub-bass.

### Modulation

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Evolve` | 0-100 % | How far each partial fades in and out on its own. |
| `Evolve Rate` | 0.01-8 Hz | Speed of `Evolve` (and of `Pitch Drift`). |
| `Sweep Depth` | 0-100 % | Filter sweep amount, up to +-4 octaves. |
| `Sweep Rate` | 200 s .. 12 Hz | Sweep speed. Shown as a period when slower than 1 Hz. |
| `Sweep Shape` | `Sine`, `Triangle`, `Rise`, `Fall`, `Drift`, `Steps` | `Rise` / `Fall` are one-way ramps that snap back, `Drift` is a smooth random walk, `Steps` is sample & hold. |

The sweep restarts when a silent voice is triggered, so notes played together sweep together.

### Filter

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Filter Type` | `Lowpass`, `Bandpass`, `Highpass` | 12 dB/oct state-variable filter. |
| `Cutoff` | 30 Hz - 17 kHz | Filter frequency. |
| `Resonance` | 0-100 % | Emphasis at the cutoff. |
| `Env Amt` | +-100 % | Opens (or closes) the filter with the amp envelope, up to +-5 octaves. |
| `Key Track` | 0-100 % | How much the cutoff follows the played note (centred on C4). |
| `Drive` | 0-100 % | Saturation before the filter. |
| `Fold` | 0-100 % | Wavefolder before the filter: metallic, harsh overtones. |

### Amplifier

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Attack` | 0-30 s | Fade-in time. |
| `Release` | 0.02-30 s | Fade-out time after note off. |
| `Volume` | 0-200 % | Patch level (also the velocity target). |

### FX

Shared by all voices of the synth slot.

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Chorus` | 0-100 % | Stereo ensemble chorus amount. |
| `Chorus Rate` | 0.05-6 Hz | Chorus speed. |
| `Reverb` | 0-100 % | Reverb mix. |
| `Reverb Decay` | 0.4-60 s | Reverb time. The wet level is compensated so long decays do not get louder. |
| `Reverb Damp` | 0-100 % | Darkens the reverb tail. |

### Voice

| Parameter | Range | What it does |
| :--- | :--- | :--- |
| `Hold` | `Off` / `On` | When `On`, notes keep sounding after note off. New notes take over the oldest voices; set `Hold` to `Off` to release everything. |
| `Glide Time` | 0-10 s | Pitch glide when a sounding voice is given a new note. |
| `Voice Sleep` | `On` / `Off` | Standard idle-sleep switch (see the [Synth SDK guide](custom_synth_sdk.md#10-real-time-audio-cpu--memory-guidelines)). |

### Macros

| Macro | Controls |
| :--- | :--- |
| `Darkness` | `Cutoff` down, `Reverb Damp` up, `Noise Color` down |
| `Sweep` | `Sweep Depth`, `Resonance` |
| `Evolve / Drift` | `Evolve`, `Pitch Drift` |
| `Dirt` | `Drive`, `Fold` |
| `Space` | `Reverb`, `Reverb Decay` |
| `Detune / Width` | `Detune`, `Chorus` |

**`Shift + Randomize Patch`** is supported and rolls either a dark or a pad-style patch (it leaves `Tune`, `Fine`, `Volume` and `Hold` alone).

---

## Factory Patches

Load them from **Synth > Load Patch** (`/System/Synths/Patches/DRONE/`).

### `DRK` - Dark soundscapes

Play low (C2-C4) and hold: most take 10-30 seconds to unfold.

| Patch | Character |
| :--- | :--- |
| `DRK Abyss` | Undertone stack under a slowly breathing lowpass. Mostly felt rather than heard. |
| `DRK Dread Cluster` | Minor seconds and a tritone that never stop sliding against each other. |
| `DRK Iron Cathedral` | Inharmonic bell partials fading through a resonant band in a huge hall. |
| `DRK Black Wind` | Noise only: a howling band that wanders on its own. The note sets the pitch of the howl. |
| `DRK Tectonic` | Sub-bass pressure with a driven, grinding top. |
| `DRK Reactor` | Folded harmonics with a stepped filter: failing machinery. |
| `DRK Seance` | Minor-chord tones that come and go like distant voices. |
| `DRK Static Fog` | Cold and thin: a high-passed cluster with hiss and no low end. |

### `GEN` - Generative drones

| Patch | Character |
| :--- | :--- |
| `GEN Eternal Drift` | `Hold` is on: tap a note and it sustains forever; new notes glide in. Turn `Hold` off to fade out. |
| `GEN Glass Harmonics` | Six sine harmonics whose levels wander independently. |

### `PAD` - Synthwave pads

Play as chords around C3-C5.

| Patch | Character |
| :--- | :--- |
| `PAD Sunset Sweep` | Detuned saws, chorus, and a 12-second resonant filter sweep. |
| `PAD Neon Strings` | Bright octave string machine with a soft filter attack. |
| `PAD Miami PWM` | Hollow square-ish unison with heavy ensemble chorus. |
| `PAD VHS Dreams` | Worn tape: wobbling pitch, hiss, rolled-off top. |
| `PAD Night Drive` | Filter rises for 16 seconds, then drops and starts over. |
| `PAD Laser Grid` | Fast falling resonant sweeps, one every two seconds. |
| `PAD Crystal Major` | One key plays a shimmering major chord. |
| `PAD Warm Analog` | Plain, dependable poly pad: no sweep, gentle drift, a little drive. |

---

## Tips

* **Long notes in a pattern**: drones want long `Attack` / `Release`, so give notes room, or use `Hold` and place a single note at the start of the pattern.
* **Layering with `Hold`**: with `Hold` on, each new note adds a layer until all voices are used, then replaces the oldest one.
* **Sweeps in sync**: trigger a chord on the same step and all its notes share one sweep. Notes triggered later run their own.
* **CPU**: in host benchmarks a `DRONE` voice costs roughly as much as a `CHIP` voice, plus a fixed chorus / reverb cost per synth slot (not yet profiled on hardware). Set `Chorus` and `Reverb` to 0 if you prefer the Tracker's send effects.

---

## For Developers

* Parameter IDs in `DroneParamId` are the on-disk order of `.patch` files: only append new ones.
* The factory bank is generated by [`synth-plugin-sdk/tools/drone_presets.py`](../synth-plugin-sdk/tools/drone_presets.py), which writes the `.patch` protobuf wire format directly from a readable table of presets. After editing it, run:

  ```bash
  make -C synth-plugin-sdk drone-presets
  ```

* Chorus and reverb state (about 110 KB) is allocated only by voice 0 of each synth slot, because the host calls `renderPostProcessAudio()` on the first voice only.
