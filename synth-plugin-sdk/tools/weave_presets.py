#!/usr/bin/env python3
"""Generates the factory patch set for the WEAVE synth engine.

    python3 tools/weave_presets.py [output_dir]

Writes one `<Name>.patch` per preset (default: sd-card/System/Synths/Patches/WEAVE/). The files
use the firmware's patch format (synth/source/patch/Patch.proto, nanopb proto3 encoding), so
they load from the synth patch browser like patches saved on the device.

`make -C synth-plugin-sdk weave-presets` regenerates them and then loads every file with the
firmware's own decoder and renders it through the engine (see engines/weave/host_test.cpp).
"""

import os
import struct
import sys

# Parameter order = WeaveParamId in engines/weave.cpp: (name, default, min, max).
# The offline check compares this table with the plugin's metadata.
PARAMS = [
    ("Model", 0, 0, 59),
    ("Timbre", 0.5, 0, 1),
    ("Color", 0.5, 0, 1),
    ("Tune", 0, -24, 24),
    ("Fine", 0, -100, 100),
    ("Env Attack", 0, 0, 4),
    ("Env Decay", 0.3, 0.01, 8),
    ("Env > Timbre", 0, -1, 1),
    ("Env > Color", 0, -1, 1),
    ("Env > Pitch", 0, -24, 24),
    ("LFO Rate", 5, 0.05, 30),
    ("LFO > Timbre", 0, 0, 1),
    ("LFO > Color", 0, 0, 1),
    ("Vibrato", 0, 0, 1),
    ("Attack", 0, 0, 5),
    ("Decay", 0.5, 0.01, 8),
    ("Sustain", 1, 0, 1),
    ("Release", 0.8, 0.01, 8),
    ("Filter", 0, 0, 3),
    ("Cutoff", 4000, 40, 18000),
    ("Resonance", 0.15, 0, 1),
    ("Env > Cutoff", 0, -1, 1),
    ("Redux Bits", 16, 2, 16),
    ("Degrade", 1, 1, 32),
    ("Drive", 0, 0, 30),
    ("Carry", 0.75, 0, 1),
    ("Carry Mode", 1, 0, 2),
    ("Strike", 0, 0, 1),
    ("Carry Glide", 0, 0, 2),
    ("Volume", 1, 0, 2),
    ("Crunch Carry", 0.6, 0, 1),
    ("Crunch", 0, 0, 1),
    ("Crunch Cool", 1.5, 0.02, 10),
    ("Crunch Tone", 0.5, 0, 1),
    ("Feedback", 0, 0, 1),
    ("Vel > Twang", 0, -1, 1),
]
PARAM_ID = {name: i for i, (name, _, _, _) in enumerate(PARAMS)}

MODELS = [
    "Pluck", "Nylon", "Steel", "12-String", "Strum", "Harp", "Koto", "Sitar", "Banjo", "Clav",
    "Harpsichord", "Dulcimer", "Bass", "Muted", "Harmonic", "Kalimba", "Marimba", "Tine",
    "Synth Pluck", "Bell", "Drum", "Kick", "Snare", "Cymbal", "Bowed", "Blown", "Flute", "CSaw",
    "Morph", "Saw Square", "Fold", "Buzz", "Square Sub", "Saw Sub", "Sync", "Saw x3",
    "Square x3", "Triangle x3", "Sine x3", "Ring", "Swarm", "Comb", "Toy", "Z Lowpass", "Z Peak",
    "Z Bandpass", "Z Highpass", "Vosim", "Vowel", "Harmonics", "FM", "Feedback FM", "Chaos FM",
    "Wave Map", "Wave Chord", "Noise", "Twin Peaks", "Clocked Noise", "Cloud", "Particle",
]

FILTER = {"Off": 0, "LP": 1, "BP": 2, "HP": 3}
CARRY_MODE = {"Off": 0, "Track": 1, "Ring": 2}

# Default macro assignment (same as the engine's init patch): name, bipolar, [(param, amount)].
MACROS = [
    ("Strike", False, [("Strike", 1.0)]),
    ("Timbre", True, [("Timbre", 1.0)]),
    ("Color", True, [("Color", 1.0)]),
    ("Carry", True, [("Carry", 1.0)]),
    ("Env Depth", True, [("Env > Timbre", 0.5), ("Env Decay", 0.4)]),
    ("Filter Cutoff", True, [("Cutoff", 1.0)]),
    ("", False, [("Volume", 1.0)]),  # system macro: velocity
    ("", False, []),                 # system macro: pressure
]


def interval(semitones):
    """Timbre / Color value that tunes an 'x3' or Ring oscillator `semitones` away."""
    return 0.5 + semitones / 48.0


def fm_ratio(semitones_above_unison):
    """Color value for the FM models: modulator pitch relative to the carrier."""
    return 0.5 + (semitones_above_unison - 12.0) / 48.0


def P(name, model, timbre, color, macros=None, **kw):
    """One preset. Keyword names are the parameter names with spaces / '>' dropped.

    `macros` optionally replaces default macro slots: {slot: (name, bipolar, [(param, amount)])}.
    Macro 1 (slot 0) always stays Strike.
    """
    kw["_macros"] = macros or {}
    return (name, model, timbre, color, kw)


def crunch_macros(hit):
    """Macro slots the crunch patches use (Strike, Timbre, Color, Carry stay): Macro 5 =
    Feedback, Macro 6 = Crunch. Macro 6 is unipolar and rests at 0, so a per-step macro FX
    adds up to `hit` Crunch to that one note, independently of velocity / volume."""
    return {
        4: ("Feedback", True, [("Feedback", 1.0)]),
        5: ("Crunch", False, [("Crunch", hit)]),
    }


KEYWORDS = {
    "tune": "Tune", "fine": "Fine",
    "env_a": "Env Attack", "env_d": "Env Decay",
    "env_timbre": "Env > Timbre", "env_color": "Env > Color", "env_pitch": "Env > Pitch",
    "lfo": "LFO Rate", "lfo_timbre": "LFO > Timbre", "lfo_color": "LFO > Color",
    "vibrato": "Vibrato",
    "a": "Attack", "d": "Decay", "s": "Sustain", "r": "Release",
    "filt": "Filter", "cutoff": "Cutoff", "res": "Resonance", "env_cutoff": "Env > Cutoff",
    "bits": "Redux Bits", "degrade": "Degrade", "drive": "Drive",
    "carry": "Carry", "mode": "Carry Mode", "glide": "Carry Glide", "vol": "Volume",
    "crunch": "Crunch", "crunch_carry": "Crunch Carry", "cool": "Crunch Cool", "tone": "Crunch Tone",
    "feedback": "Feedback", "vel_twang": "Vel > Twang",
}

# Name prefixes group the patches in the browser:
#   PL plucked strings, KY keys & mallets, DR drums, WD bowed & blown, BS basses, LD leads,
#   PD pads, VX voices, FX effects & noise.
PRESETS = [
    # --- plucked strings (Timbre = decay; Color = the model's character control) -------------
    P("PL Classic Carry", "Pluck", 0.62, 0.30, carry=0.75, r=1.0),
    P("PL Legato Lead", "Pluck", 0.80, 0.25, carry=1.0, glide=0.07, r=1.2, drive=4),
    P("PL Every Note Hard", "Pluck", 0.55, 0.45, mode="Off", r=0.8),
    P("PL LoFi Tape Pluck", "Pluck", 0.50, 0.35, degrade=4, bits=10, filt="LP", cutoff=3200,
      res=0.2, carry=0.6, vibrato=0.04, lfo=0.6),
    P("PL Campfire Nylon", "Nylon", 0.62, 0.35, carry=0.7, r=1.2),
    P("PL Nylon Near Bridge", "Nylon", 0.45, 0.88, carry=0.4, r=0.7),
    P("PL Steel Fingerstyle", "Steel", 0.72, 0.30, carry=0.8, r=1.5),
    P("PL Twelve Shimmer", "12-String", 0.78, 0.62, carry=0.6, mode="Ring", r=2.0),
    P("PL Open Strum", "Strum", 0.70, interval(7), carry=0.5, mode="Ring", r=1.8),
    P("PL Octave Strum", "Strum", 0.66, interval(12), carry=0.5, r=1.5),
    P("PL Glass Harp", "Harp", 0.88, 0.65, carry=0.6, mode="Ring", r=3.0),
    P("PL Koto Garden", "Koto", 0.60, 0.72, env_pitch=0.5, env_d=0.09, carry=0.3, r=1.2),
    P("PL Sitar Drone", "Sitar", 0.86, 0.80, carry=1.0, glide=0.06, r=2.5),
    P("PL Porch Banjo", "Banjo", 0.34, 0.60, carry=0.3, r=0.5),
    P("PL Funk Clav", "Clav", 0.30, 0.72, carry=0.25, r=0.15, drive=6),
    P("PL Baroque Harpsi", "Harpsichord", 0.60, 0.40, mode="Off", r=0.3),
    P("PL Hammer Dulcimer", "Dulcimer", 0.80, 0.60, carry=0.5, mode="Ring", r=2.5),
    P("PL Palm Mute Chug", "Muted", 0.25, 0.50, tune=-12, carry=0.2, r=0.2, drive=12),
    P("PL Chime Harmonics", "Harmonic", 0.82, 0.50, carry=0.5, mode="Ring", r=2.5),
    P("BS Slap Bass", "Bass", 0.45, 0.82, tune=-12, carry=0.35, r=0.3),
    P("BS Upright Walk", "Bass", 0.55, 0.12, tune=-12, carry=0.85, glide=0.04, filt="LP",
      cutoff=1800, res=0.1, r=0.5),


    # --- crunch: clean and ringing as set, distorted when Macro 6 hits ------------------------
    # Crunch is the resting drive; Macro 6 (unipolar, at 0 by default) adds up to `hit` more,
    # so a step with a Macro 6 FX crunches whatever its velocity. The heat of a crunched note
    # carries into the following notes and cools over `cool` seconds. Feedback keeps held notes
    # ringing (0.5 = no decay, above swells). Macro 5 = Feedback.
    P("PL Crunch Rhythm", "Steel", 0.70, 0.30, macros=crunch_macros(1.0), crunch_carry=0.85,
      cool=1.5, tone=0.45, feedback=0.35, vel_twang=0.4, carry=0.8, r=1.2),
    P("PL Hot Lead Bloom", "Steel", 0.80, 0.22, macros=crunch_macros(0.7), crunch=0.3,
      crunch_carry=1.0, cool=4.0, tone=0.55, feedback=0.8, carry=1.0, glide=0.05,
      vibrato=0.05, lfo=5.5, r=0.8),
    P("PL Power Chug", "Steel", 0.40, 0.18, macros=crunch_macros(0.8), tune=-12, crunch=0.2,
      crunch_carry=0.6, cool=0.8, tone=0.35, vel_twang=1.0, feedback=0.2, carry=0.5, r=0.25),
    P("PL Fuzz Twelve", "12-String", 0.75, 0.55, macros=crunch_macros(0.9), crunch_carry=0.85,
      cool=2.5, tone=0.6, feedback=0.4, vel_twang=0.3, carry=0.6, mode="Ring", r=2.0),
    P("PL Ringing Overdrive", "Pluck", 0.75, 0.25, macros=crunch_macros(0.85), crunch=0.12,
      crunch_carry=0.9, cool=3.0, tone=0.5, feedback=0.5, vel_twang=0.5, carry=0.85,
      mode="Ring", r=1.5),
    P("BS Grind Bass", "Bass", 0.55, 0.55, macros=crunch_macros(0.9), tune=-12, crunch=0.1,
      crunch_carry=0.6, cool=1.0, tone=0.3, feedback=0.3, vel_twang=0.4, carry=0.6, r=0.3),
    P("KY Crunch Piano", "Dulcimer", 0.80, 0.55, macros=crunch_macros(0.9), crunch_carry=0.8,
      cool=1.5, tone=0.4, feedback=0.3, vel_twang=0.6, carry=0.6, mode="Ring", r=1.5),
    P("KY Smashed Upright", "Dulcimer", 0.65, 0.75, macros=crunch_macros(1.0), tune=-12,
      crunch=0.15, crunch_carry=0.8, cool=2.0, tone=0.35, feedback=0.25, vel_twang=0.8,
      carry=0.5, mode="Ring", r=1.0),
    P("KY Overdriven EP", "Tine", 0.62, 0.55, macros=crunch_macros(0.8), crunch=0.08,
      crunch_carry=0.8, cool=2.0, tone=0.5, feedback=0.35, vel_twang=0.4, carry=0.5,
      mode="Ring", r=1.0, vibrato=0.03, lfo=4.5),

    # --- keys & mallets -----------------------------------------------------------------------
    P("KY Thumb Piano", "Kalimba", 0.55, 0.50, carry=0.4, mode="Ring", r=1.5),
    P("KY Rosewood Marimba", "Marimba", 0.50, 0.40, carry=0.3, r=0.8),
    P("KY Glass Marimba", "Marimba", 0.80, 0.90, carry=0.5, mode="Ring", r=2.0),
    P("KY Electric Tine", "Tine", 0.62, 0.42, carry=0.4, mode="Ring", r=1.0, vibrato=0.03,
      lfo=4.5),
    P("KY Barking Tine", "Tine", 0.50, 0.90, carry=0.3, r=0.6, drive=5),
    P("KY Snap Pluck", "Synth Pluck", 0.40, 0.45, carry=0.3, r=0.4),
    P("KY Acid Pluck", "Synth Pluck", 0.28, 0.92, tune=-12, carry=0.6, glide=0.05, r=0.2,
      drive=8),
    P("KY Tubular Bell", "Bell", 0.82, 0.30, mode="Ring", carry=0.3, r=4.0),
    P("KY Gamelan", "Bell", 0.55, 0.85, mode="Ring", carry=0.4, r=2.0),
    P("KY FM Electric Piano", "FM", 0.22, fm_ratio(0), env_timbre=0.45, env_d=0.5, d=2.0,
      s=0.25, r=0.5, vol=0.75),
    P("KY FM Glass Bell", "FM", 0.30, fm_ratio(19), tune=12, env_timbre=0.4, env_d=1.6, d=3.0,
      s=0.0, r=2.5, vol=0.7),

    # --- drums --------------------------------------------------------------------------------
    P("DR Deep Kick", "Kick", 0.55, 0.35, tune=-12, mode="Off", r=0.4),
    P("DR Hard Kick", "Kick", 0.32, 0.90, tune=-12, mode="Off", r=0.2, drive=6),
    P("DR Snare", "Snare", 0.50, 0.65, mode="Off", r=0.3),
    P("DR Tuned Tom", "Drum", 0.50, 0.40, mode="Off", r=0.6),
    P("DR Closed Hat", "Cymbal", 0.85, 0.75, tune=12, d=0.06, s=0.0, r=0.05, mode="Off"),
    P("DR Ride", "Cymbal", 0.65, 0.30, tune=12, d=1.4, s=0.0, r=0.8, mode="Off"),

    # --- bowed & blown ------------------------------------------------------------------------
    P("WD Solo Cello", "Bowed", 0.50, 0.40, tune=-12, a=0.07, r=0.3, vibrato=0.12, lfo=5.5,
      carry=1.0, glide=0.05, vol=0.8),
    P("WD Slow Strings", "Bowed", 0.42, 0.55, a=0.5, r=1.4, vibrato=0.08, lfo=5.0,
      lfo_timbre=0.08, carry=1.0),
    P("WD Clarinet", "Blown", 0.55, 0.40, a=0.02, r=0.15, vibrato=0.05, lfo=5.0, carry=1.0, vol=0.65),
    P("WD Breathy Flute", "Flute", 0.45, 0.20, tune=12, a=0.05, r=0.3, vibrato=0.1, lfo=5.2,
      carry=1.0),

    # --- basses -------------------------------------------------------------------------------
    P("BS Filter Saw", "CSaw", 0.30, 0.50, tune=-12, filt="LP", cutoff=700, res=0.35,
      env_cutoff=0.5, env_d=0.22, d=0.6, s=0.7, r=0.15, carry=1.0, glide=0.03, vol=0.75),
    P("BS Square Sub", "Square Sub", 0.50, 0.55, tune=-12, filt="LP", cutoff=1400, res=0.1,
      s=0.9, r=0.12, vol=0.75),
    P("BS Fold Growl", "Fold", 0.25, 0.30, tune=-12, env_timbre=0.55, env_d=0.45, r=0.2,
      carry=1.0, vol=0.6),
    P("BS FM Punch", "FM", 0.20, fm_ratio(0), tune=-12, env_timbre=0.6, env_d=0.14, d=0.8,
      s=0.5, r=0.15, vol=0.7),

    # --- leads --------------------------------------------------------------------------------
    P("LD Sync Sweep", "Sync", 0.30, 0.30, env_timbre=0.6, env_d=0.9, r=0.25, carry=1.0,
      glide=0.04, vol=1.6),
    P("LD Morph Glide", "Morph", 0.62, 0.70, vibrato=0.1, lfo=5.5, carry=1.0, glide=0.08,
      r=0.3, vol=0.8),
    P("LD Z Reso Sweep", "Z Lowpass", 0.15, 0.40, env_timbre=0.7, env_d=0.5, r=0.25),
    P("LD Z Squelch", "Z Peak", 0.20, 0.60, env_timbre=0.6, env_d=0.18, tune=-12, r=0.15,
      carry=1.0, glide=0.03),
    P("LD Ring Chime", "Ring", interval(7), interval(19), d=1.5, s=0.2, r=0.8),
    P("LD Buzz Reed", "Buzz", 0.55, 0.30, a=0.01, r=0.2, vibrato=0.06, lfo=5.5),

    # --- pads ---------------------------------------------------------------------------------
    P("PD Super Swarm", "Swarm", 0.45, 0.15, a=0.4, r=1.6, filt="LP", cutoff=6000, res=0.1, vol=0.8),
    P("PD Fifth Saws", "Saw x3", interval(7), interval(12), a=0.25, r=1.2, filt="LP",
      cutoff=2600, res=0.2, env_cutoff=0.3, env_a=0.6, env_d=2.0, vol=0.85),
    P("PD Sine Organ", "Sine x3", interval(12), interval(19), a=0.01, r=0.15),
    P("PD Comb Sweep", "Comb", 0.40, 0.85, a=0.3, r=1.2, lfo=0.15, lfo_timbre=0.3),
    P("PD Harmonic Glass", "Harmonics", 0.35, 0.40, a=0.6, r=2.0, lfo=0.12, lfo_timbre=0.3, vol=0.8),
    P("PD Wave Map Drift", "Wave Map", 0.40, 0.50, a=0.5, r=1.8, lfo=0.1, lfo_timbre=0.35,
      lfo_color=0.25),
    P("PD Wave Chord", "Wave Chord", 0.30, 0.45, a=0.3, r=1.6, filt="LP", cutoff=5000,
      res=0.1),

    # --- voices -------------------------------------------------------------------------------
    P("VX Vowel Choir", "Vowel", 0.30, 0.50, a=0.3, r=1.0, lfo=0.2, lfo_timbre=0.35,
      vibrato=0.05),
    P("VX Vosim Talker", "Vosim", 0.35, 0.60, env_timbre=0.4, env_d=0.3, lfo=3.0,
      lfo_color=0.2, r=0.2),

    # --- effects & noise ----------------------------------------------------------------------
    P("FX Feedback Scream", "Feedback FM", 0.75, fm_ratio(12), env_timbre=-0.4, env_d=1.2,
      r=0.4, vibrato=0.1, lfo=6.0, vol=0.55),
    P("FX Chaos Radio", "Chaos FM", 0.60, 0.55, lfo=0.3, lfo_timbre=0.3, lfo_color=0.2, r=0.5, vol=0.6),
    P("FX Toy Glitch", "Toy", 0.55, 0.60, lfo=7.0, lfo_color=0.35, r=0.1),
    P("FX Wind", "Noise", 0.55, 0.45, a=1.0, r=2.0, lfo=0.15, lfo_color=0.25),
    P("FX Whistle Peaks", "Twin Peaks", 0.85, 0.40, a=0.1, r=0.8, vibrato=0.08, lfo=4.0),
    P("FX Bit Noise", "Clocked Noise", 0.45, 0.30, d=0.3, s=0.0, r=0.2, bits=8),
    P("FX Grain Cloud", "Cloud", 0.60, 0.40, a=0.5, r=2.0, lfo=0.2, lfo_color=0.3),
    P("FX Rain", "Particle", 0.40, 0.70, a=0.3, r=2.5),
]


# --- nanopb / proto3 encoding ------------------------------------------------------------------

def varint(value):
    value &= (1 << 64) - 1  # negative int32 values are sign-extended to 64 bits
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def f_varint(field, value):
    return (varint(field << 3) + varint(value)) if value != 0 else b""


def f_float(field, value, always=False):
    return (varint(field << 3 | 5) + struct.pack("<f", value)) if (value != 0.0 or always) else b""


def f_bytes(field, payload, always=True):
    return (varint(field << 3 | 2) + varint(len(payload)) + payload) if (payload or always) else b""


def encode_macro(name, bipolar, modifiers):
    body = f_bytes(1, name.encode("ascii"), always=False)
    body += f_varint(2, 1 if bipolar else 0)
    body += f_varint(3, len(modifiers))
    for slot in range(6):  # fixed-size array in the firmware
        if slot < len(modifiers):
            param, amount = modifiers[slot]
            body += f_bytes(4, f_varint(1, PARAM_ID[param]) + f_float(2, amount))
        else:
            body += f_bytes(4, b"")
    return body


# Saved projects find a patch's synth by this ID (instrumentTypeId, field 1). It must equal WEAVE's
# --type-id-wave / --type-id-play-tracker in engines/weave.psyn.args and synth-ids.toml in retrakt.
TYPE_ID = 101


def encode_patch(values, macro_overrides=None):
    out = f_varint(1, TYPE_ID)
    for value in values:
        out += f_bytes(6, f_float(1, float(value), always=True))  # Param { optional value }
    for _ in range(4):
        out += f_bytes(7, b"")  # no sample slots
    macros = list(MACROS)
    for slot, macro in (macro_overrides or {}).items():
        if slot == 0:
            raise ValueError("Macro 1 must stay Strike")
        macros[slot] = macro
    for name, bipolar, modifiers in macros:
        out += f_bytes(8, encode_macro(name, bipolar, modifiers))
    # Built-in arp / step sequencer: off, with the firmware's default settings.
    arp = f_varint(1, 3) + f_varint(2, 3)  # style Random, 3 octaves
    config = f_bytes(2, arp) + f_bytes(3, b"")
    step = f_bytes(2, b"\0" * 16)  # chordScheme: two packed fixed64
    sequence = b"".join(f_bytes(2, step) for _ in range(64))
    sequence += f_varint(3, 60) + f_varint(4, 0xFFF)  # root C4, chromatic scale
    out += f_bytes(9, f_bytes(1, config) + f_bytes(2, sequence))
    return out


def preset_values(preset):
    name, model, timbre, color, kw = preset
    values = [default for (_, default, _, _) in PARAMS]

    def put(param, value):
        idx = PARAM_ID[param]
        _, _, lo, hi = PARAMS[idx]
        if not lo <= value <= hi:
            raise ValueError(f"{name}: {param} = {value} is outside {lo}..{hi}")
        values[idx] = value

    put("Model", MODELS.index(model))
    put("Timbre", timbre)
    put("Color", color)
    for key, value in kw.items():
        if key == "_macros":
            continue
        if key == "filt":
            value = FILTER[value]
        elif key == "mode":
            value = CARRY_MODE[value]
        put(KEYWORDS[key], value)
    return values


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    default_dir = os.path.join(here, "..", "..", "sd-card", "System", "Synths", "Patches", "WEAVE")
    out_dir = sys.argv[1] if len(sys.argv) > 1 else default_dir
    os.makedirs(out_dir, exist_ok=True)

    names = [p[0] for p in PRESETS]
    if len(set(n.lower() for n in names)) != len(names):
        raise ValueError("duplicate preset name")
    for name in names:
        if len(name) > 24 or not all(c.isalnum() or c == " " for c in name):
            raise ValueError(f"bad preset name: {name!r}")

    for preset in PRESETS:
        with open(os.path.join(out_dir, preset[0] + ".patch"), "wb") as f:
            f.write(encode_patch(preset_values(preset), preset[4]["_macros"]))
    print(f"wrote {len(PRESETS)} WEAVE patches to {os.path.normpath(out_dir)}")


if __name__ == "__main__":
    main()
