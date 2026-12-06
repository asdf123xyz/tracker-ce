#!/usr/bin/env python3
"""Generate the factory `.patch` bank for the DRONE synth engine (engines/drone.cpp).

A `.patch` file is the nanopb-encoded `polysynth.Patch` message
(synth/source/patch/Patch.proto). This script writes that wire format directly, so it
needs neither protoc nor the firmware:

    python3 synth-plugin-sdk/tools/drone_presets.py            # -> sd-card/System/Synths/Patches/DRONE/
    python3 synth-plugin-sdk/tools/drone_presets.py --out DIR
    python3 synth-plugin-sdk/tools/drone_presets.py --list

Parameter IDs are read from the `DroneParamId` enum in drone.cpp, so presets are written
by name and stay valid if the enum is extended (new parameters fall back to INIT).
"""

import argparse
import re
import struct
import sys
from pathlib import Path

SDK_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = SDK_DIR.parent
ENGINE_SRC = SDK_DIR / "engines" / "drone.cpp"
DEFAULT_OUT = REPO_ROOT / "sd-card" / "System" / "Synths" / "Patches" / "DRONE"

# DRONE's fixed InstrumentTypeId (--type-id-wave / --type-id-play-tracker in the SDK Makefile).
TYPE_ID = 200

# Enum parameter values, in engine order.
STRUCTURES = ["Unison", "Octaves", "Fifths", "Major", "Minor", "Sus4",
              "Harmonic", "Subharm", "Cluster", "Metal"]
SWEEP_SHAPES = ["Sine", "Triangle", "Rise", "Fall", "Drift", "Steps"]
FILTER_TYPES = ["Lowpass", "Bandpass", "Highpass"]
ENUMS = {"Structure": STRUCTURES, "SweepShape": SWEEP_SHAPES, "FilterType": FILTER_TYPES}

# Engine defaults (the "Init Patch" values in drone.cpp). Every preset starts from these.
INIT = {
    "Structure": "Octaves", "Tune": 0, "Fine": 0, "Shape": 0.5, "Detune": 0.25, "Drift": 0.2,
    "OscLevel": 1.0, "SubLevel": 0.0, "NoiseLevel": 0.0, "NoiseColor": 0.5, "Width": 0.8,
    "EvolveDepth": 0.3, "EvolveRate": 0.2, "SweepRate": 0.1, "SweepDepth": 0.25,
    "SweepShape": "Sine",
    "FilterType": "Lowpass", "Cutoff": 1800.0, "Resonance": 0.2, "EnvAmount": 0.0,
    "KeyTrack": 0.3, "Drive": 0.0, "Fold": 0.0,
    "Attack": 1.5, "Release": 3.0, "Volume": 1.0,
    "ChorusMix": 0.4, "ChorusRate": 0.4, "ReverbMix": 0.3, "ReverbSize": 0.5, "ReverbDamp": 0.4,
    "Glide": 0.0, "Hold": 0,
}

# Default macro assignments, mirroring `initDefaultMacros` in drone.cpp:
# (name, bipolar, [(param, amount), ...]). Slots 6 / 7 are the system velocity / pressure macros.
MACROS = [
    ("Darkness", True, [("Cutoff", -0.5), ("ReverbDamp", 0.5), ("NoiseColor", -0.5)]),
    ("Sweep", False, [("SweepDepth", 0.7), ("Resonance", 0.3)]),
    ("Evolve / Drift", False, [("EvolveDepth", 0.8), ("Drift", 0.6)]),
    ("Dirt", False, [("Drive", 0.8), ("Fold", 0.5)]),
    ("Space", True, [("ReverbMix", 0.6), ("ReverbSize", 0.4)]),
    ("Detune / Width", True, [("Detune", 0.6), ("ChorusMix", 0.5)]),
    ("Velocity", False, [("Volume", 1.0)]),
    ("Pressure", False, []),
]

# Sweep Rate is in Hz; these read better as "one sweep every N seconds".
def every(seconds):
    return 1.0 / seconds


# Reverb Decay is a 0..1 knob mapped exponentially to 0.4 s .. 60 s.
# Rough guide: 0.3 = 1.8 s, 0.5 = 5 s, 0.7 = 13 s, 0.85 = 28 s, 1.0 = 60 s.

PRESETS = {
    # ------------------------------------------------------------------ dark soundscapes
    # Play these low (C2-C4) and hold: they take 10-30 s to unfold.
    "DRK Abyss": {
        # Undertone stack under a slow-breathing lowpass; mostly felt rather than heard.
        "Structure": "Subharm", "Shape": 0.12, "Detune": 0.3, "Drift": 0.45,
        "SubLevel": 0.7, "NoiseLevel": 0.25, "NoiseColor": 0.12, "Width": 0.9,
        "EvolveDepth": 0.8, "EvolveRate": 0.08,
        "SweepShape": "Drift", "SweepRate": every(14), "SweepDepth": 0.4,
        "Cutoff": 260.0, "Resonance": 0.3, "KeyTrack": 0.0, "Drive": 0.3,
        "Attack": 7.0, "Release": 12.0,
        "ChorusMix": 0.2, "ChorusRate": 0.15,
        "ReverbMix": 0.6, "ReverbSize": 0.9, "ReverbDamp": 0.7,
    },
    "DRK Dread Cluster": {
        # Minor seconds and a tritone that never stop sliding against each other.
        "Structure": "Cluster", "Shape": 0.42, "Detune": 0.55, "Drift": 0.7,
        "SubLevel": 0.3, "NoiseLevel": 0.1, "NoiseColor": 0.3,
        "EvolveDepth": 0.7, "EvolveRate": 0.15,
        "SweepShape": "Drift", "SweepRate": every(9), "SweepDepth": 0.45,
        "Cutoff": 650.0, "Resonance": 0.4, "KeyTrack": 0.2, "Drive": 0.45, "Fold": 0.2,
        "Attack": 4.0, "Release": 9.0,
        "ChorusMix": 0.3, "ChorusRate": 0.2,
        "ReverbMix": 0.55, "ReverbSize": 0.85, "ReverbDamp": 0.55,
    },
    "DRK Iron Cathedral": {
        # Inharmonic bell partials fading in and out of a resonant band, in a huge hall.
        "Structure": "Metal", "Tune": 12, "Shape": 0.08, "Detune": 0.15, "Drift": 0.3,
        "EvolveDepth": 1.0, "EvolveRate": 0.3, "Width": 1.0,
        "FilterType": "Bandpass", "Cutoff": 900.0, "Resonance": 0.5, "KeyTrack": 0.5,
        "SweepShape": "Drift", "SweepRate": every(11), "SweepDepth": 0.5,
        "Attack": 3.0, "Release": 10.0, "Volume": 1.3,
        "ChorusMix": 0.0,
        "ReverbMix": 0.7, "ReverbSize": 0.95, "ReverbDamp": 0.3,
    },
    "DRK Black Wind": {
        # Noise only: a howling resonant band that wanders on its own.
        "OscLevel": 0.0, "NoiseLevel": 1.0, "NoiseColor": 0.75, "Width": 1.0,
        "FilterType": "Bandpass", "Cutoff": 700.0, "Resonance": 0.78, "KeyTrack": 1.0,
        "SweepShape": "Drift", "SweepRate": every(5), "SweepDepth": 0.5,
        "Attack": 5.0, "Release": 8.0, "Volume": 2.0,
        "ChorusMix": 0.25, "ChorusRate": 0.1,
        "ReverbMix": 0.45, "ReverbSize": 0.75, "ReverbDamp": 0.5,
    },
    "DRK Tectonic": {
        # Sub-bass pressure with a driven, grinding top.
        "Structure": "Octaves", "Tune": -12, "Shape": 0.3, "Detune": 0.4, "Drift": 0.5,
        "SubLevel": 1.0, "NoiseLevel": 0.35, "NoiseColor": 0.05, "Width": 0.6,
        "EvolveDepth": 0.6, "EvolveRate": 0.12,
        "SweepShape": "Drift", "SweepRate": every(7), "SweepDepth": 0.35,
        "Cutoff": 180.0, "Resonance": 0.35, "KeyTrack": 0.0, "Drive": 0.75,
        "Attack": 5.0, "Release": 10.0,
        "ChorusMix": 0.0,
        "ReverbMix": 0.4, "ReverbSize": 0.8, "ReverbDamp": 0.85,
    },
    "DRK Reactor": {
        # Folded harmonics with a stepped filter: failing machinery.
        "Structure": "Harmonic", "Tune": -12, "Shape": 0.0, "Detune": 0.1, "Drift": 0.35,
        "SubLevel": 0.4, "NoiseLevel": 0.15, "NoiseColor": 0.6,
        "EvolveDepth": 0.75, "EvolveRate": 1.2,
        "SweepShape": "Steps", "SweepRate": 2.5, "SweepDepth": 0.3,
        "Cutoff": 1100.0, "Resonance": 0.6, "KeyTrack": 0.2, "Drive": 0.55, "Fold": 0.65,
        "Attack": 2.0, "Release": 6.0, "Volume": 1.0,
        "ChorusMix": 0.15, "ChorusRate": 2.0,
        "ReverbMix": 0.4, "ReverbSize": 0.7, "ReverbDamp": 0.45,
    },
    "DRK Seance": {
        # Minor-chord sines that come and go like distant voices.
        "Structure": "Minor", "Tune": 12, "Shape": 0.18, "Detune": 0.2, "Drift": 0.55,
        "EvolveDepth": 1.0, "EvolveRate": 0.45, "Width": 1.0,
        "FilterType": "Bandpass", "Cutoff": 1100.0, "Resonance": 0.3, "KeyTrack": 0.5,
        "SweepShape": "Sine", "SweepRate": every(20), "SweepDepth": 0.25,
        "Attack": 6.0, "Release": 12.0, "Volume": 1.8,
        "ChorusMix": 0.5, "ChorusRate": 0.12,
        "ReverbMix": 0.75, "ReverbSize": 0.92, "ReverbDamp": 0.35,
    },
    "DRK Static Fog": {
        # Cold and thin: high-passed cluster with hiss, no low end at all.
        "Structure": "Cluster", "Tune": 12, "Shape": 0.35, "Detune": 0.7, "Drift": 0.6,
        "NoiseLevel": 0.5, "NoiseColor": 0.95,
        "EvolveDepth": 0.9, "EvolveRate": 0.6, "Width": 1.0,
        "FilterType": "Highpass", "Cutoff": 2200.0, "Resonance": 0.45, "KeyTrack": 0.0,
        "SweepShape": "Drift", "SweepRate": every(6), "SweepDepth": 0.3,
        "Attack": 4.0, "Release": 8.0, "Volume": 1.7,
        "ChorusMix": 0.6, "ChorusRate": 0.3,
        "ReverbMix": 0.65, "ReverbSize": 0.88, "ReverbDamp": 0.1,
    },

    # ------------------------------------------------------------------ generative drones
    "GEN Eternal Drift": {
        # Hold is on: tap a note and it sustains forever, new notes glide in from the old
        # ones. Turn Hold off to let everything fade.
        "Structure": "Fifths", "Shape": 0.3, "Detune": 0.35, "Drift": 0.5,
        "SubLevel": 0.35, "NoiseLevel": 0.08, "NoiseColor": 0.4,
        "EvolveDepth": 0.85, "EvolveRate": 0.1,
        "SweepShape": "Drift", "SweepRate": every(16), "SweepDepth": 0.5,
        "Cutoff": 900.0, "Resonance": 0.3, "KeyTrack": 0.3, "Drive": 0.15,
        "Attack": 8.0, "Release": 15.0,
        "ChorusMix": 0.45, "ChorusRate": 0.2,
        "ReverbMix": 0.55, "ReverbSize": 0.85, "ReverbDamp": 0.45,
        "Glide": 4.0, "Hold": 1,
    },
    "GEN Glass Harmonics": {
        # Additive: six sine harmonics whose levels wander independently.
        "Structure": "Harmonic", "Tune": 12, "Shape": 0.0, "Detune": 0.05, "Drift": 0.15,
        "EvolveDepth": 1.0, "EvolveRate": 0.7, "Width": 1.0,
        "Cutoff": 6000.0, "Resonance": 0.0, "KeyTrack": 0.5, "SweepDepth": 0.0,
        "Attack": 2.5, "Release": 6.0, "Volume": 0.85,
        "ChorusMix": 0.35, "ChorusRate": 0.25,
        "ReverbMix": 0.5, "ReverbSize": 0.75, "ReverbDamp": 0.15,
    },

    # ------------------------------------------------------------------ synthwave pads
    # Play these as chords around C3-C5.
    "PAD Sunset Sweep": {
        # The classic: detuned saws, chorus, and a slow resonant filter sweep.
        "Structure": "Unison", "Shape": 0.5, "Detune": 0.45, "Drift": 0.1,
        "EvolveDepth": 0.1,
        "SweepShape": "Sine", "SweepRate": every(12), "SweepDepth": 0.55,
        "Cutoff": 800.0, "Resonance": 0.45, "KeyTrack": 0.5,
        "Attack": 0.8, "Release": 2.5,
        "ChorusMix": 0.7, "ChorusRate": 0.5,
        "ReverbMix": 0.3, "ReverbSize": 0.55, "ReverbDamp": 0.3,
    },
    "PAD Neon Strings": {
        # Bright octave string machine with a soft filter attack.
        "Structure": "Octaves", "Shape": 0.5, "Detune": 0.35, "Drift": 0.1,
        "EvolveDepth": 0.15, "SweepDepth": 0.08, "SweepRate": every(5),
        "Cutoff": 1800.0, "Resonance": 0.1, "EnvAmount": 0.35, "KeyTrack": 0.6,
        "Attack": 0.35, "Release": 1.8,
        "ChorusMix": 0.85, "ChorusRate": 0.65,
        "ReverbMix": 0.28, "ReverbSize": 0.5, "ReverbDamp": 0.25,
    },
    "PAD Miami PWM": {
        # Hollow square-ish unison with heavy ensemble chorus.
        "Structure": "Unison", "Shape": 0.88, "Detune": 0.3, "Drift": 0.15,
        "SubLevel": 0.2, "EvolveDepth": 0.2, "EvolveRate": 0.5,
        "SweepShape": "Triangle", "SweepRate": every(4), "SweepDepth": 0.2,
        "Cutoff": 2000.0, "Resonance": 0.25, "KeyTrack": 0.5,
        "Attack": 0.5, "Release": 2.0, "Volume": 0.8,
        "ChorusMix": 0.95, "ChorusRate": 0.8,
        "ReverbMix": 0.25, "ReverbSize": 0.45, "ReverbDamp": 0.3,
    },
    "PAD VHS Dreams": {
        # Worn tape: wobbling pitch, hiss, rolled-off top.
        "Structure": "Fifths", "Shape": 0.4, "Detune": 0.3, "Drift": 0.5,
        "NoiseLevel": 0.07, "NoiseColor": 0.9,
        "EvolveDepth": 0.35, "EvolveRate": 3.0,
        "SweepShape": "Drift", "SweepRate": every(3), "SweepDepth": 0.15,
        "Cutoff": 1500.0, "Resonance": 0.15, "KeyTrack": 0.4, "Drive": 0.2,
        "Attack": 0.6, "Release": 2.5, "Volume": 0.75,
        "ChorusMix": 0.6, "ChorusRate": 1.3,
        "ReverbMix": 0.4, "ReverbSize": 0.6, "ReverbDamp": 0.5,
    },
    "PAD Night Drive": {
        # Filter rises for 16 seconds, then drops and starts over.
        "Structure": "Sus4", "Shape": 0.5, "Detune": 0.3, "Drift": 0.1,
        "SubLevel": 0.3, "EvolveDepth": 0.15,
        "SweepShape": "Rise", "SweepRate": every(16), "SweepDepth": 0.6,
        "Cutoff": 700.0, "Resonance": 0.5, "KeyTrack": 0.4,
        "Attack": 0.3, "Release": 2.2,
        "ChorusMix": 0.6, "ChorusRate": 0.4,
        "ReverbMix": 0.35, "ReverbSize": 0.6, "ReverbDamp": 0.35,
    },
    "PAD Laser Grid": {
        # Fast falling resonant sweeps, one every two seconds.
        "Structure": "Octaves", "Shape": 0.55, "Detune": 0.2, "Drift": 0.05,
        "EvolveDepth": 0.0,
        "SweepShape": "Fall", "SweepRate": every(2), "SweepDepth": 0.65,
        "Cutoff": 900.0, "Resonance": 0.72, "KeyTrack": 0.5,
        "Attack": 0.05, "Release": 1.5, "Volume": 0.9,
        "ChorusMix": 0.5, "ChorusRate": 0.3,
        "ReverbMix": 0.3, "ReverbSize": 0.55, "ReverbDamp": 0.2,
    },
    "PAD Crystal Major": {
        # One key plays a shimmering major chord; soft, bright, wide.
        "Structure": "Major", "Shape": 0.22, "Detune": 0.25, "Drift": 0.15,
        "EvolveDepth": 0.5, "EvolveRate": 0.9, "Width": 1.0,
        "SweepShape": "Sine", "SweepRate": every(8), "SweepDepth": 0.2,
        "Cutoff": 3200.0, "Resonance": 0.1, "KeyTrack": 0.5,
        "Attack": 1.5, "Release": 4.0, "Volume": 1.1,
        "ChorusMix": 0.6, "ChorusRate": 0.35,
        "ReverbMix": 0.45, "ReverbSize": 0.7, "ReverbDamp": 0.12,
    },
    "PAD Warm Analog": {
        # Plain, dependable poly pad: no sweep, gentle drift, a little drive.
        "Structure": "Unison", "Shape": 0.45, "Detune": 0.22, "Drift": 0.25,
        "SubLevel": 0.25, "EvolveDepth": 0.2, "EvolveRate": 0.3, "SweepDepth": 0.0,
        "Cutoff": 1100.0, "Resonance": 0.15, "EnvAmount": 0.2, "KeyTrack": 0.5, "Drive": 0.15,
        "Attack": 0.25, "Release": 1.5, "Volume": 0.75,
        "ChorusMix": 0.4, "ChorusRate": 0.45,
        "ReverbMix": 0.2, "ReverbSize": 0.45, "ReverbDamp": 0.4,
    },
}


def read_param_ids():
    """Return DroneParamId names (without the leading 'k') in ID order."""
    src = ENGINE_SRC.read_text()
    match = re.search(r"enum class DroneParamId : int\s*\{(.*?)\};", src, re.S)
    if not match:
        sys.exit(f"DroneParamId enum not found in {ENGINE_SRC}")
    names = re.findall(r"\bk(\w+)\b", match.group(1))
    if not names:
        sys.exit("DroneParamId enum is empty")
    return names


def varint(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def field_bytes(field, payload):
    """Length-delimited field (wire type 2)."""
    return varint((field << 3) | 2) + varint(len(payload)) + payload


def field_varint(field, value):
    """Varint field (wire type 0); proto3 omits zero values."""
    return varint(field << 3) + varint(value) if value else b""


def field_float(field, value):
    """32-bit float field (wire type 5)."""
    return varint((field << 3) | 5) + struct.pack("<f", value)


def encode_macro(name, bipolar, modifiers, param_ids):
    if len(modifiers) > 6:
        sys.exit(f"macro '{name}' has more than 6 modifiers")
    body = field_bytes(1, name.encode("ascii")) if name else b""
    body += field_varint(2, 1 if bipolar else 0)
    body += field_varint(3, len(modifiers))
    # `modifiers` is a fixed-count array in the nanopb schema: always exactly 6 entries.
    for slot in range(6):
        entry = b""
        if slot < len(modifiers):
            param, amount = modifiers[slot]
            entry = field_varint(1, param_ids.index(param)) + field_float(2, amount)
        body += field_bytes(4, entry)
    return body


def encode_patch(values, param_ids):
    out = field_varint(1, TYPE_ID)
    for name in param_ids:
        value = values[name]
        if name in ENUMS and isinstance(value, str):
            value = ENUMS[name].index(value)
        out += field_bytes(6, field_float(1, float(value)))  # optional float: always present
    for _ in range(4):  # fixed-count sample slots (unused by DRONE)
        out += field_bytes(7, b"")
    for name, bipolar, modifiers in MACROS:  # fixed-count: 6 user + velocity + pressure
        out += field_bytes(8, encode_macro(name, bipolar, modifiers, param_ids))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT, help="output folder")
    parser.add_argument("--list", action="store_true", help="list preset names and exit")
    args = parser.parse_args()

    if args.list:
        print("\n".join(PRESETS))
        return

    param_ids = read_param_ids()
    missing = [name for name in param_ids if name not in INIT]
    stale = [name for name in INIT if name not in param_ids]
    if missing or stale:
        sys.exit(f"INIT is out of sync with DroneParamId: missing {missing}, unknown {stale}")

    args.out.mkdir(parents=True, exist_ok=True)
    for stale_file in args.out.glob("*.patch"):
        stale_file.unlink()

    for preset_name, overrides in PRESETS.items():
        unknown = [name for name in overrides if name not in INIT]
        if unknown:
            sys.exit(f"preset '{preset_name}': unknown parameters {unknown}")
        data = encode_patch({**INIT, **overrides}, param_ids)
        (args.out / f"{preset_name}.patch").write_bytes(data)

    print(f"[drone_presets] wrote {len(PRESETS)} patches ({len(param_ids)} params each) to {args.out}")


if __name__ == "__main__":
    main()
