#!/usr/bin/env python3
"""Generates the factory patch set for the CHIP (Chiptune) synth engine.

    python3 tools/chip_presets.py [output_dir]

Writes one `<Name>.patch` per preset (default: sd-card/System/Synths/Patches/CHIP/). The files
use the firmware's patch format (synth/source/patch/Patch.proto, nanopb proto3 encoding), so
they load from the synth patch browser like patches saved on the device.

`make -C synth-plugin-sdk chip-presets` regenerates them and then loads every file with the
firmware's own decoder and renders it through the engine (see tools/chip_patch_check.cpp).
"""

import os
import struct
import sys

# Patch.instrumentTypeId of the CHIP engine on Play / Tracker (--type-id-play-tracker in the
# Makefile). The Wave id (12) is mapped to it by the firmware, so one file set serves all devices.
INSTRUMENT_TYPE_ID = 8

# Parameter order = ChipParamId in engines/chip.cpp: (name, default, min, max).
# The offline check compares this table with the plugin's metadata.
PARAMS = [
    ("Model", 0, 0, 7),
    ("Tune", 0, -24, 24),
    ("Fine", 0, -100, 100),
    ("Duty / Shape", 0.35, 0, 1),
    ("PWM Rate", 2.5, 0.1, 40),
    ("PWM Depth", 0.2, 0, 1),
    ("Sub Osc", 0.25, 0, 1),
    ("Chord Arp", 0, 0, 7),
    ("Arp Speed", 50, 5, 75),
    ("Pitch Sweep", 0, -36, 36),
    ("Sweep Time", 0.25, 0.02, 2),
    ("Vibrato Rate", 6, 0.5, 25),
    ("Vibrato Depth", 0, 0, 1),
    ("Attack", 0, 0, 5),
    ("Decay", 0.35, 0.01, 5),
    ("Sustain", 0.4, 0, 1),
    ("Release", 0.15, 0.01, 5),
    ("Cutoff", 12000, 80, 18000),
    ("Resonance", 0.15, 0, 1),
    ("Env Amt", 0.2, -1, 1),
    ("Bitcrush", 8, 2, 16),
    ("Decimate", 1, 1, 32),
    ("Glide Mode", 0, 0, 2),
    ("Glide Time", 0, 0, 2),
    ("Volume", 1, 0, 2),
]
PARAM_ID = {name: i for i, (name, _, _, _) in enumerate(PARAMS)}

MODELS = ["2A03 Pulse", "SID Saw/Tri", "Noise / LFSR", "FM Bell", "Super Square", "Zap / Laser",
          "Arp Chord", "Chip Drum"]
ARP = {"Off": 0, "Octave": 1, "Fifth": 2, "Major": 3, "Minor": 4, "Sus4": 5, "Maj7": 6, "Min7": 7}
GLIDE_MODE = {"Always": 0, "Overlap": 1, "Legato": 2}

# Default macro assignment (same as the engine's init patch): name, bipolar, [(param, amount)].
MACROS = [
    ("Timbre / PWM", True, [("Duty / Shape", 0.7), ("PWM Depth", 0.5)]),
    ("Arp / Chord", False, [("Chord Arp", 1.0)]),
    ("Sweep / Vibrato", True, [("Vibrato Depth", 0.6), ("Pitch Sweep", 0.5)]),
    ("Env Decay / Rel", True, [("Decay", 0.8), ("Release", 0.6)]),
    ("Crush / Lo-Fi", False, [("Bitcrush", -0.6), ("Decimate", 0.4)]),
    ("Filter Cutoff", True, [("Cutoff", 1.0), ("Resonance", 0.35)]),
    ("", False, [("Volume", 1.0)]),  # system macro: velocity
    ("", False, []),                 # system macro: pressure
]

KEYWORDS = {
    "tune": "Tune", "fine": "Fine",
    "pwm_hz": "PWM Rate", "pwm": "PWM Depth", "sub": "Sub Osc",
    "arp": "Chord Arp", "arp_hz": "Arp Speed",
    "sweep": "Pitch Sweep", "sweep_t": "Sweep Time",
    "vib_hz": "Vibrato Rate", "vib": "Vibrato Depth",
    "a": "Attack", "d": "Decay", "s": "Sustain", "r": "Release",
    "cutoff": "Cutoff", "res": "Resonance", "env": "Env Amt",
    "bits": "Bitcrush", "decim": "Decimate",
    "mode": "Glide Mode", "glide": "Glide Time", "vol": "Volume",
}

# Every preset starts from this neutral voice rather than the init patch, so each line below
# lists only what gives the sound its character: no sub oscillator, no PWM, filter fully open,
# full-resolution output, organ-style envelope.
BASE = dict(pwm=0.0, sub=0.0, cutoff=18000, res=0.0, env=0.0, bits=16, d=0.3, s=1.0, r=0.1)


def duty(percent):
    """Duty / Shape value for a pulse width in percent (12.5 .. 87.5) on the pulse models."""
    return (percent / 100.0 - 0.125) / 0.75


def fm_ratio(ratio):
    """Duty / Shape value that selects a modulator ratio on the FM Bell model."""
    ratios = [1, 2, 3, 3.5, 4, 5, 7, 9]
    return (ratios.index(ratio) + 0.5) / 8.0


def P(name, model, shape, **kw):
    """One preset. Keyword names are the short parameter names in KEYWORDS."""
    return (name, model, shape, kw)


# Name prefixes group the patches in the browser:
#   LD leads, BS basses, KY keys & bells, PD pads, AR chord arps, DR drums, FX effects & noise.
PRESETS = [
    # --- leads --------------------------------------------------------------------------------
    P("LD Square Lead", "2A03 Pulse", duty(50), vib=0.10, vib_hz=5.5, d=0.2, s=0.8, bits=8),
    P("LD Thin Quarter", "2A03 Pulse", duty(25), vib=0.07, vib_hz=6.0, d=0.15, s=0.75, r=0.08),
    P("LD Nasal Eighth", "2A03 Pulse", duty(12.5), d=0.12, s=0.6, r=0.06, vol=1.05),
    P("LD PWM Glide", "2A03 Pulse", duty(50), pwm=0.8, pwm_hz=0.9, sub=0.2, mode="Legato",
      glide=0.08, vib=0.06, s=0.9, r=0.15),
    P("LD Stepped Triangle", "SID Saw/Tri", 0.0, bits=4, a=0.01, vib=0.12, vib_hz=5.0, r=0.12,
      vol=1.2),
    P("LD SID Saw", "SID Saw/Tri", 0.90, cutoff=1400, res=0.45, env=0.5, d=0.5, s=0.6, r=0.2,
      mode="Legato", glide=0.05, vol=0.9),
    P("LD Ring Buzz", "SID Saw/Tri", 1.0, pwm=0.6, pwm_hz=7.0, cutoff=5000, res=0.3, env=0.2,
      d=0.4, s=0.7, r=0.15, bits=8),
    P("LD Super Square", "Super Square", 0.50, pwm=0.2, pwm_hz=1.5, vib=0.05, s=0.85, r=0.25),
    P("LD Wide Detune", "Super Square", 0.95, cutoff=6000, res=0.2, a=0.02, s=0.9, r=0.3,
      mode="Overlap", glide=0.04, vol=0.9),
    P("LD Crushed Lead", "2A03 Pulse", duty(40), sub=0.35, bits=3, decim=5, vib=0.08, d=0.25,
      s=0.7, r=0.12, vol=0.9),
    P("LD FM Reed", "FM Bell", fm_ratio(1), cutoff=4000, a=0.03, vib=0.15, vib_hz=5.5, s=0.9,
      r=0.2),

    # --- basses -------------------------------------------------------------------------------
    P("BS Triangle Bass", "SID Saw/Tri", 0.0, tune=-12, bits=4, r=0.05, vol=1.25),
    P("BS Pulse Sub", "2A03 Pulse", duty(25), tune=-12, sub=0.6, cutoff=1500, res=0.15, env=0.4,
      d=0.25, s=0.5, r=0.08, vol=0.8),
    P("BS SID Acid", "SID Saw/Tri", 0.85, tune=-12, cutoff=220, res=0.7, env=0.8, d=0.18, s=0.25,
      r=0.1, mode="Legato", glide=0.05, vol=0.8),
    P("BS Super Growl", "Super Square", 0.80, tune=-12, pwm=0.5, pwm_hz=3.0, cutoff=1200,
      res=0.4, env=0.3, decim=3, d=0.4, s=0.7, r=0.12, vol=0.78),
    P("BS FM Thump", "FM Bell", fm_ratio(1), tune=-12, pwm=0.7, d=0.22, s=0.3, r=0.1, vol=1.1),
    P("BS Crushed Fuzz", "2A03 Pulse", duty(50), tune=-12, sub=0.5, bits=3, decim=6, cutoff=3500,
      res=0.25, d=0.3, s=0.8, r=0.08, vol=0.72),
    P("BS Octave Pump", "2A03 Pulse", duty(25), tune=-12, arp="Octave", arp_hz=8.0, sub=0.3,
      cutoff=2500, res=0.2, env=0.3, d=0.3, s=0.7, r=0.08, vol=0.85),

    # --- keys & bells -------------------------------------------------------------------------
    P("KY FM Bell", "FM Bell", fm_ratio(3.5), pwm=0.15, pwm_hz=0.5, d=1.8, s=0.0, r=1.2),
    P("KY Glass Chime", "FM Bell", fm_ratio(7), tune=12, pwm_hz=0.3, d=1.2, s=0.0,
      r=1.0),
    P("KY Toy Piano", "FM Bell", fm_ratio(4), pwm=0.2, d=0.5, s=0.0, r=0.3),
    P("KY Soft Tine", "FM Bell", fm_ratio(1), pwm=0.2, pwm_hz=4.5, d=1.4, s=0.2, r=0.4),
    P("KY Reed Organ", "FM Bell", fm_ratio(2), sub=0.3, cutoff=3000, vib=0.04, vib_hz=6.5,
      r=0.06, vol=0.85),
    P("KY Pulse Pluck", "2A03 Pulse", duty(25), cutoff=700, res=0.3, env=0.8, d=0.25, s=0.0,
      r=0.2, vol=0.9),
    P("KY Chip Harpsi", "2A03 Pulse", duty(12.5), cutoff=3000, res=0.1, env=0.5, d=0.6, s=0.0,
      r=0.15, bits=8),
    P("KY Music Box", "SID Saw/Tri", 0.0, tune=12, bits=5, d=0.7, s=0.0, r=0.6, vol=1.25),

    # --- pads ---------------------------------------------------------------------------------
    P("PD Super Pad", "Super Square", 0.65, pwm=0.5, pwm_hz=0.4, sub=0.2, cutoff=1800, res=0.2,
      env=0.2, a=0.6, d=1.0, s=0.8, r=1.5, vol=0.77),
    P("PD PWM Strings", "2A03 Pulse", duty(50), pwm=0.9, pwm_hz=0.7, vib=0.05, vib_hz=5.0,
      cutoff=5000, a=0.35, s=1.0, r=0.9),
    P("PD SID Morph", "SID Saw/Tri", 0.5, pwm=1.0, pwm_hz=0.25, cutoff=3000, res=0.3, a=0.8,
      s=1.0, r=1.6),
    P("PD FM Glass", "FM Bell", fm_ratio(2), pwm=0.35, pwm_hz=0.2, cutoff=5000, a=0.7, d=1.5,
      s=0.8, r=1.5),
    P("PD Lo-Fi Choir", "Super Square", 0.30, pwm=0.4, pwm_hz=0.3, vib=0.08, vib_hz=4.5,
      cutoff=1000, res=0.55, env=0.15, bits=6, decim=3, a=0.5, s=0.9, r=1.2, vol=0.58),

    # --- chord arps (hold one note, hear a chord) ---------------------------------------------
    P("AR Major Arp", "Arp Chord", duty(50), arp="Major", arp_hz=30.0, s=0.7, r=0.15, bits=8),
    P("AR Minor Blur", "2A03 Pulse", duty(25), arp="Minor", arp_hz=60.0, s=0.8, r=0.2),
    P("AR Octave Bounce", "2A03 Pulse", duty(12.5), arp="Octave", arp_hz=16.0, d=0.4, s=0.3,
      r=0.2),
    P("AR Maj7 Dream", "Super Square", 0.45, arp="Maj7", arp_hz=10.0, cutoff=3500, res=0.2,
      a=0.1, s=0.8, r=0.8, vol=0.88),
    P("AR Min7 Sparkle", "FM Bell", fm_ratio(2), tune=12, arp="Min7", arp_hz=18.0, pwm=0.3,
      d=0.9, s=0.0, r=0.6),
    P("AR Sus4 Sweep", "SID Saw/Tri", 0.80, arp="Sus4", arp_hz=45.0, cutoff=500, res=0.5,
      env=0.7, d=0.8, s=0.3, r=0.3, vol=0.9),
    P("AR Fifth Power", "Super Square", 0.70, tune=-12, arp="Fifth", arp_hz=50.0, sub=0.3,
      cutoff=4500, res=0.2, s=0.85, r=0.15, vol=0.85),

    # --- drums (the model's pitch drop and noise burst do the work; play around C4) -----------
    P("DR Kick", "Chip Drum", 0.0, tune=-24, sweep=-5, sweep_t=0.12, d=0.22, s=0.0, r=0.1,
      bits=8, vol=1.05),
    P("DR Zap Kick", "Zap / Laser", 0.75, sweep_t=0.09, cutoff=2500, d=0.18, s=0.0, r=0.08),
    P("DR Tom", "Chip Drum", 0.12, tune=-12, sweep=-5, sweep_t=0.2, d=0.3, s=0.0, r=0.15,
      bits=8),
    P("DR Snare", "Chip Drum", 0.55, tune=-12, d=0.16, s=0.0, r=0.08, bits=8),
    P("DR Closed Hat", "Chip Drum", 0.75, tune=24, d=0.04, s=0.0, r=0.03),
    P("DR Open Hat", "Chip Drum", 1.0, tune=24, d=0.35, s=0.0, r=0.2),
    P("DR Noise Crash", "Noise / LFSR", 0.0, tune=24, sweep=-12, sweep_t=1.2, d=1.4, s=0.0,
      r=0.8),
    P("DR Metal Clank", "Noise / LFSR", 1.0, tune=24, cutoff=6000, res=0.4, d=0.15, s=0.0,
      r=0.1, vol=0.75),

    # --- effects & noise ----------------------------------------------------------------------
    P("FX Laser Zap", "Zap / Laser", 0.80, tune=24, sweep_t=0.18, d=0.25, s=0.0, r=0.1),
    P("FX Pickup", "2A03 Pulse", duty(50), tune=24, arp="Sus4", arp_hz=14.0, d=0.45, s=0.0,
      r=0.3),
    P("FX Jump", "2A03 Pulse", duty(25), sweep=14, sweep_t=0.18, d=0.22, s=0.0, r=0.1),
    P("FX Power Up", "Arp Chord", duty(50), arp="Major", arp_hz=22.0, sweep=24, sweep_t=0.9,
      d=0.5, s=0.8, r=0.2),
    P("FX Fall Down", "2A03 Pulse", duty(50), sweep=-36, sweep_t=1.2, vib=0.5, vib_hz=12.0,
      d=1.3, s=0.0, r=0.3),
    P("FX Explosion", "Noise / LFSR", 0.0, pwm=0.4, sweep=-30, sweep_t=1.5, cutoff=1500,
      res=0.2, env=0.5, bits=4, decim=6, d=1.6, s=0.0, r=1.0, vol=0.95),
    P("FX Alarm", "Super Square", 0.35, tune=12, vib=1.0, vib_hz=8.0, s=1.0, r=0.1, vol=0.9),
    P("FX Bit Static", "Noise / LFSR", 0.0, tune=12, bits=3, decim=12, r=0.15),
    P("FX Engine Rumble", "Noise / LFSR", 1.0, sub=0.4, cutoff=1800, res=0.3, vib=0.3,
      vib_hz=9.0, a=0.2, r=0.4, vol=0.72),
    P("FX Data Burst", "FM Bell", fm_ratio(9), pwm=1.0, pwm_hz=20.0, arp="Min7", arp_hz=75.0,
      decim=8, d=0.4, s=0.5, r=0.1),
    P("FX Wind Sweep", "Noise / LFSR", 0.0, tune=24, cutoff=400, res=0.8, env=0.7, a=1.2, s=1.0,
      r=1.8, vol=0.45),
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


def encode_patch(values):
    out = f_varint(1, INSTRUMENT_TYPE_ID)
    for value in values:
        out += f_bytes(6, f_float(1, float(value), always=True))  # Param { optional value }
    for _ in range(4):
        out += f_bytes(7, b"")  # no sample slots
    for name, bipolar, modifiers in MACROS:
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
    name, model, shape, kw = preset
    values = [default for (_, default, _, _) in PARAMS]

    def put(param, value):
        idx = PARAM_ID[param]
        _, _, lo, hi = PARAMS[idx]
        if not lo <= value <= hi:
            raise ValueError(f"{name}: {param} = {value} is outside {lo}..{hi}")
        values[idx] = value

    put("Model", MODELS.index(model))
    put("Duty / Shape", shape)
    for key, value in {**BASE, **kw}.items():
        if key == "arp":
            value = ARP[value]
        elif key == "mode":
            value = GLIDE_MODE[value]
        put(KEYWORDS[key], value)
    return values


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    default_dir = os.path.join(here, "..", "..", "sd-card", "System", "Synths", "Patches", "CHIP")
    out_dir = sys.argv[1] if len(sys.argv) > 1 else default_dir
    os.makedirs(out_dir, exist_ok=True)

    names = [p[0] for p in PRESETS]
    if len(set(n.lower() for n in names)) != len(names):
        raise ValueError("duplicate preset name")
    for name in names:
        if len(name) > 24 or not all(c.isalnum() or c in " -" for c in name):
            raise ValueError(f"bad preset name: {name!r}")

    for preset in PRESETS:
        with open(os.path.join(out_dir, preset[0] + ".patch"), "wb") as f:
            f.write(encode_patch(preset_values(preset)))
    print(f"wrote {len(PRESETS)} CHIP patches to {os.path.normpath(out_dir)}")


if __name__ == "__main__":
    main()
