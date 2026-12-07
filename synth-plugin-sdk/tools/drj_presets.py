#!/usr/bin/env python3
"""Generates the DRJ_ plucked and flute patches for the stock synths (ACD, FAT, DIRT, VAP, WTFM).

    python3 synth-plugin-sdk/tools/drj_presets.py [patch_root]

The stock engines are prebuilt .psyn binaries without a published parameter table, so each preset
starts from a factory patch that already has the right oscillator character and overrides only
the parameters whose meaning is known (filter, envelopes, LFO, glide, volume, and for ACD the
oscillator mix and vibrato). The index maps below were read from the factory patches' macros and
the value ranges seen across them. Files are written to <patch_root>/<SYNTH>/DRJ_<name>.patch
(default: sd-card/System/Synths/Patches). PERC (drums) and OXIDE (sample based) are skipped.
"""

import os
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                    "sd-card", "System", "Synths", "Patches")

# Parameter indices per synth (position in Patch.params). a_* = amp envelope, f_* = filter envelope.
MAPS = {
    "ACD": dict(saw=0, sq=1, sub=2, noise=3, pw=4, submode=5, vib=8, cutoff=9, res=10, ftype=11,
                env_amt=14, f_a=15, f_d=16, f_s=17, f_r=18, a_a=19, a_d=20, a_s=21, a_r=22,
                lfo_hz=23, lfo_wave=24, glide_mode=26, glide=27, vol=28),
    "FAT": dict(ftype=6, cutoff=7, res=8, env_amt=10, a_a=11, a_d=12, a_s=13, a_r=14,
                f_a=15, f_d=16, f_s=17, f_r=18, lfo_hz=19, lfo_wave=20, glide_mode=22,
                glide=23, vol=24),
    "DIRT": dict(cutoff=13, res=14, ftype=15, env_amt=18, f_a=19, f_d=20, f_s=21, f_r=22,
                 a_a=23, a_d=24, a_s=25, a_r=26, lfo_hz=27, lfo_wave=28, glide_mode=30,
                 glide=31, vol=32),
    "VAP": dict(cutoff=12, res=13, env_amt=14, a_a=19, a_d=20, a_s=21, a_r=22,
                f_a=23, f_d=24, f_s=25, f_r=26, glide_mode=35, glide=36, vol=39),
    "WTFM": dict(cutoff=16, res=17, env_amt=18, f_a=20, f_d=21, f_s=22, f_r=23,
                 a_a=24, a_d=25, a_s=26, a_r=27, glide_mode=40, glide=41, vol=42),
}

# (synth, name, base factory patch, overrides)
PRESETS = [
    # ---------------------------------------------------------------- ACD plucks
    ("ACD", "Pluck Nylon", "Synth Guitar",
     dict(cutoff=1800, res=0.15, env_amt=0.45, f_d=0.35, f_s=0, f_r=0.3, a_d=0.9, a_s=0, a_r=0.35)),
    ("ACD", "Pluck Harp", "AT-Pluck",
     dict(cutoff=2400, res=0.2, env_amt=0.5, f_d=0.5, a_d=1.4, a_s=0, a_r=1.8)),
    ("ACD", "Pluck Muted", "Subtle Pick",
     dict(cutoff=700, res=0.2, env_amt=0.3, f_d=0.15, a_d=0.18, a_s=0, a_r=0.12)),
    ("ACD", "Pluck Kalimba", "Triangle Sub",
     dict(cutoff=3500, res=0.1, env_amt=0.3, f_d=0.3, f_s=0, a_a=0, a_d=0.5, a_s=0, a_r=0.6)),
    ("ACD", "Pluck Banjo", "Pluck Man",
     dict(cutoff=3600, res=0.3, env_amt=0.4, f_d=0.25, f_s=0, a_d=0.35, a_s=0, a_r=0.2, vol=1.2)),
    ("ACD", "Pluck Koto", "Noisy Pling",
     dict(cutoff=1600, res=0.25, env_amt=0.6, f_d=0.3, f_s=0, f_r=0.4, a_d=0.45, a_s=0, a_r=1.2)),
    ("ACD", "Pluck Vangelis Soft", "Plucked Vangelis",
     dict(cutoff=1500, res=0.15, env_amt=0.3, a_d=0.7, a_s=0, a_r=0.8)),
    ("ACD", "Pluck Sub Pizz", "Triangle Sub",
     dict(cutoff=600, res=0.1, env_amt=0.2, f_d=0.2, f_s=0, a_a=0, a_d=0.25, a_s=0, a_r=0.15, vol=1.3)),
    # ---------------------------------------------------------------- ACD flutes
    ("ACD", "Flute Breathy", "Triangle Sub",
     dict(cutoff=2600, res=0.08, ftype=1, env_amt=0, noise=0.08, a_a=0.09, a_d=0.2, a_s=0.85,
          a_r=0.18, vib=0.12, lfo_hz=5.2, lfo_wave=0, glide_mode=2, glide=0.03)),
    ("ACD", "Flute Pan", "Triangle Sub",
     dict(cutoff=2000, res=0.05, ftype=1, env_amt=0, noise=0.18, a_a=0.12, a_d=0.2, a_s=0.8,
          a_r=0.25, vib=0.06, lfo_hz=4.6, lfo_wave=0)),
    ("ACD", "Flute Soft", "Triangle Sub",
     dict(cutoff=1500, res=0.05, ftype=1, env_amt=0, noise=0.03, a_a=0.15, a_d=0.3, a_s=0.9,
          a_r=0.3, vib=0.18, lfo_hz=4.8, lfo_wave=0)),
    ("ACD", "Flute Alto", "Triangle Sub",
     dict(cutoff=2200, res=0.1, ftype=1, env_amt=0.1, f_a=0.06, f_d=0.3, f_s=0.6, sq=0.15,
          noise=0.06, a_a=0.07, a_d=0.2, a_s=0.85, a_r=0.2, vib=0.14, lfo_hz=5.4, lfo_wave=0)),
    ("ACD", "Flute Shakuhachi", "Triangle Sub",
     dict(cutoff=3200, res=0.2, ftype=1, env_amt=0.25, f_a=0.05, f_d=0.5, f_s=0.5, noise=0.25,
          a_a=0.06, a_d=0.3, a_s=0.8, a_r=0.3, vib=0.25, lfo_hz=4.2, lfo_wave=0)),
    ("ACD", "Flute Recorder", "Triangle Sub",
     dict(cutoff=3800, res=0.1, ftype=1, env_amt=0, sq=0.25, noise=0.03, a_a=0.03, a_d=0.1,
          a_s=0.9, a_r=0.12, vib=0.05, lfo_hz=5.8, lfo_wave=0)),
    ("ACD", "Flute Ocarina", "Triangle Sub",
     dict(cutoff=1200, res=0.0, ftype=1, env_amt=0, noise=0, a_a=0.07, a_d=0.2, a_s=0.9, a_r=0.2,
          vib=0.2, lfo_hz=5.0, lfo_wave=0)),
    ("ACD", "Flute Wind Pad", "Triangle Sub",
     dict(cutoff=1800, res=0.1, ftype=1, env_amt=0, noise=0.2, a_a=0.5, a_d=0.5, a_s=0.9, a_r=0.8,
          vib=0.1, lfo_hz=3.5, lfo_wave=0)),
    # ---------------------------------------------------------------- FAT plucks
    ("FAT", "Pluck Pentacle Soft", "Pentacle Pluck",
     dict(cutoff=1100, res=0.1, env_amt=0.35, a_d=0.6, a_s=0, a_r=0.5, f_d=0.4, f_r=0.5)),
    ("FAT", "Pluck Eight Bit", "Plucked 8",
     dict(cutoff=1500, res=0.25, env_amt=0.3, a_d=0.3, a_s=0, a_r=0.2, f_d=0.2, f_s=0, f_r=0.2)),
    ("FAT", "Pluck Sunset Long", "Sunset Pluck",
     dict(cutoff=900, res=0.15, a_d=1.1, a_s=0, a_r=1.2, f_d=0.8, f_r=0.8)),
    ("FAT", "Pluck Harpsi Tight", "Harpsikord",
     dict(cutoff=2200, res=0.1, env_amt=0.5, a_d=0.45, a_s=0, a_r=0.25, f_d=0.3, f_s=0)),
    ("FAT", "Pluck Glass Pizz", "Basic Glass",
     dict(cutoff=2600, res=0.15, env_amt=0.4, a_d=0.25, a_s=0, a_r=0.3, f_d=0.2, f_s=0)),
    ("FAT", "Pluck Chorus Guitar", "Pentacle Pluck",
     dict(cutoff=1700, res=0.2, env_amt=0.45, a_d=0.8, a_s=0, a_r=0.7, f_d=0.5, f_r=0.4)),
    # ---------------------------------------------------------------- FAT flutes
    ("FAT", "Flute Tube", "Tube Wave",
     dict(cutoff=1800, res=0.1, env_amt=0.1, a_a=0.1, a_d=0.3, a_s=0.8, a_r=0.2)),
    ("FAT", "Flute Mellow Brass", "Mice Brass",
     dict(cutoff=1200, res=0.05, env_amt=0.1, a_a=0.12, a_d=0.3, a_s=0.85, a_r=0.25)),
    ("FAT", "Flute Sky", "Skyhorns",
     dict(cutoff=1500, res=0.05, env_amt=0.05, a_a=0.14, a_d=0.4, a_s=0.9, a_r=0.4)),
    ("FAT", "Flute Slow Air", "Tube Wave",
     dict(cutoff=1300, res=0.05, env_amt=0.0, a_a=0.3, a_d=0.5, a_s=0.9, a_r=0.6)),
    # ---------------------------------------------------------------- DIRT plucks
    ("DIRT", "Pluck Dist Soft", "Distopluck",
     dict(cutoff=1500, res=0.15, env_amt=0.5, a_d=0.6, a_s=0, a_r=0.5, f_d=0.4)),
    ("DIRT", "Pluck Plack Long", "Plack",
     dict(cutoff=900, res=0.1, a_d=0.9, a_s=0, a_r=0.7)),
    ("DIRT", "Pluck Pleenk Wood", "Pleenk",
     dict(cutoff=1800, res=0.2, a_d=0.4, a_s=0, a_r=0.31)),
    ("DIRT", "Pluck Sat Guitar", "Satupluck",
     dict(cutoff=1300, res=0.2, env_amt=0.4, a_d=0.8, a_s=0, a_r=0.6)),
    ("DIRT", "Pluck Wood Block", "Woodwork",
     dict(cutoff=2500, res=0.3, env_amt=0.3, a_d=0.15, a_s=0, a_r=0.31, f_d=0.1)),
    ("DIRT", "Pluck Bell Pick", "Belltype",
     dict(cutoff=3000, res=0.1, a_d=0.5, a_s=0, a_r=1.0)),
    # ---------------------------------------------------------------- DIRT flutes
    ("DIRT", "Flute Clean Air", "Clean Clothes",
     dict(cutoff=2000, res=0.05, env_amt=0, a_a=0.09, a_d=0.3, a_s=0.85, a_r=0.31)),
    ("DIRT", "Flute Grit Breath", "Clean Clothes",
     dict(cutoff=2800, res=0.1, env_amt=0, a_a=0.06, a_d=0.3, a_s=0.8, a_r=0.31)),
    # ---------------------------------------------------------------- VAP plucks
    ("VAP", "Pluck MTV Soft", "MTV Pluck",
     dict(cutoff=900, res=0.15, env_amt=0.3, a_d=0.5, a_s=0, a_r=0.4, f_d=0.3)),
    ("VAP", "Pluck Harp Long", "Bards Harp",
     dict(cutoff=2000, res=0.2, a_d=1.6, a_s=0, a_r=1.6)),
    ("VAP", "Pluck Keys Short", "Petite Keys",
     dict(cutoff=1600, res=0.2, a_d=0.4, a_s=0, a_r=0.4)),
    ("VAP", "Pluck Chime", "Dream Chime",
     dict(cutoff=2200, res=0.1, a_a=0, a_d=0.7, a_s=0, a_r=2.0)),
    ("VAP", "Pluck Mallet", "Crystal Chords",
     dict(cutoff=2600, res=0.1, a_a=0, a_d=0.5, a_s=0, a_r=1.2)),
    # ---------------------------------------------------------------- VAP flutes
    ("VAP", "Flute Solo", "DFT Solo",
     dict(cutoff=1400, res=0.1, env_amt=0.05, a_a=0.07, a_d=0.3, a_s=0.9, a_r=0.2)),
    ("VAP", "Flute Organ Pipe", "M1 Organ",
     dict(cutoff=1300, res=0.05, a_a=0.05, a_d=0.2, a_s=0.9, a_r=0.15)),
    ("VAP", "Flute Pad Air", "Humble Pad",
     dict(cutoff=1500, res=0.05, a_a=0.15, a_d=0.4, a_s=0.9, a_r=0.5)),
    # ---------------------------------------------------------------- WTFM plucks
    ("WTFM", "Pluck Harp FM", "Cherubs Harp",
     dict(a_d=1.2, a_s=0, a_r=1.0, vol=1.0)),
    ("WTFM", "Pluck Marimba Short", "Woozle Marimba",
     dict(a_d=0.35, a_s=0, a_r=0.3)),
    ("WTFM", "Pluck Unpredictable Soft", "Unpredictble Pluck",
     dict(cutoff=1500, a_d=0.6, a_s=0, a_r=0.5)),
    ("WTFM", "Pluck Harpsi Lofi", "Lofi Harpsi",
     dict(cutoff=1800, a_d=0.5, a_s=0, a_r=0.4)),
    ("WTFM", "Pluck Tines", "Sneaky Tines",
     dict(a_d=0.9, a_s=0, a_r=1.2)),
    ("WTFM", "Pluck Drops", "Droplets",
     dict(a_d=0.4, a_s=0, a_r=0.8)),
    # ---------------------------------------------------------------- WTFM flutes
    ("WTFM", "Flute Pipe", "Flute or Bass",
     dict(a_a=0.06, a_d=0.3, a_s=0.9, a_r=0.2, cutoff=2300)),
    ("WTFM", "Flute Soft Pipe", "Flute or Bass",
     dict(a_a=0.12, a_d=0.4, a_s=0.85, a_r=0.3, cutoff=1500)),
    ("WTFM", "Flute Bright Pipe", "Flute or Bass",
     dict(a_a=0.04, a_d=0.2, a_s=0.9, a_r=0.15, cutoff=3500)),
]


def varint(n):
    out = bytearray()
    n &= (1 << 64) - 1
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def read_varint(buf, i):
    r = s = 0
    while True:
        c = buf[i]
        i += 1
        r |= (c & 0x7F) << s
        s += 7
        if c < 0x80:
            return r, i


def fields(buf):
    """Top-level protobuf fields as (tag, raw bytes of the whole field)."""
    i = 0
    while i < len(buf):
        start = i
        key, i = read_varint(buf, i)
        wire = key & 7
        if wire == 0:
            _, i = read_varint(buf, i)
        elif wire == 1:
            i += 8
        elif wire == 5:
            i += 4
        elif wire == 2:
            n, i = read_varint(buf, i)
            i += n
        else:
            raise ValueError("unsupported wire type %d" % wire)
        yield key >> 3, buf[start:i]


def param_value(raw):
    """Value of one encoded `params` entry (0 when the optional float is absent)."""
    _, i = read_varint(raw, 0)
    n, i = read_varint(raw, i)
    body = raw[i:i + n]
    return struct.unpack("<f", body[1:5])[0] if body else 0.0


def encode_param(value):
    body = b"\x0d" + struct.pack("<f", value)
    return b"\x32" + varint(len(body)) + body  # field 6, length-delimited


def build(base_bytes, overrides):
    """Rewrites the base patch with `overrides` {param index: value}."""
    out = bytearray()
    index = 0
    for tag, raw in fields(base_bytes):
        if tag == 6:
            out += encode_param(overrides[index]) if index in overrides else raw
            index += 1
        else:
            out += raw
    missing = [i for i in overrides if i >= index]
    if missing:
        raise ValueError("override index outside the patch's %d params: %s" % (index, missing))
    return bytes(out)


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else ROOT
    for synth, name, base, ov in PRESETS:
        index_map = MAPS[synth]
        overrides = {index_map[k]: float(v) for k, v in ov.items()}
        with open(os.path.join(root, synth, base + ".patch"), "rb") as f:
            data = build(f.read(), overrides)
        with open(os.path.join(root, synth, "DRJ_%s.patch" % name), "wb") as f:
            f.write(data)
    print("wrote %d patches" % len(PRESETS))


if __name__ == "__main__":
    main()
