#!/usr/bin/env python3
"""
Generate src/zero_opm_lut.h for Koyori-TTS Zero YM2151 (OPM) FM Voice mode (-fm).
v4: Extracts 4 formant peaks (F1..F4) + relative TL attenuations + dynamic per-prototype
    formant bandwidth modulator TLs (bw_tl1..3) from zero_voice.h periodic[] prototypes,
    noise NFRQ from aperiodic[] prototypes, and 4.000 MHz X68000 YM2151 KC/KF + gain LUTs.
"""
import math
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
VOICE_H = ROOT / "src" / "zero_voice.h"
OUT_H = ROOT / "src" / "zero_opm_lut.h"


def parse_u8_array(txt: str, name: str) -> list[int]:
    m = re.search(rf"{name}\[\][^=]*=\s*\{{([^}}]+)\}}", txt, re.S)
    if not m:
        raise RuntimeError(f"Array {name} not found in {VOICE_H}")
    vals = [int(x.strip()) for x in m.group(1).split(",") if x.strip()]
    return [v - 256 if v >= 128 else v for v in vals]


def extract_formants(per: list[int], n_per: int) -> list[tuple[int, ...]]:
    # Zero-phase DFT of symmetric 97-tap impulse at 16 kHz (150..5800 Hz, 20 Hz step)
    freqs = list(range(150, 5801, 20))
    cos_tbl = [[math.cos(2.0 * math.pi * f * k / 16000.0) for k in range(1, 49)] for f in freqs]

    def pick_band(sp, pre, lo, hi):
        idxs = [i for i, f in enumerate(freqs) if lo <= f <= hi]
        best_i = -1
        best_v = -1.0
        for i in idxs:
            if 0 < i < len(freqs) - 1 and pre[i] >= pre[i - 1] and pre[i] >= pre[i + 1]:
                if pre[i] > best_v:
                    best_v = pre[i]
                    best_i = i
        if best_i < 0:
            best_i = max(idxs, key=lambda i: pre[i])
        # Measure -3 dB (0.707x) bandwidth around peak for dynamic FM modulation index
        pk_a = sp[best_i]
        thresh = pk_a * 0.707
        li = best_i
        while li > 0 and sp[li] >= thresh and (best_i - li) < 25:
            li -= 1
        ri = best_i
        while ri < len(freqs) - 1 and sp[ri] >= thresh and (ri - best_i) < 25:
            ri += 1
        bw_hz = max(40, (ri - li) * 20)
        return freqs[best_i], pk_a, bw_hz

    def bw_to_mod_tl(bw_hz: float, tl_wide: int, tl_narrow: int, bw_lo: float, bw_hi: float) -> int:
        # Wider bandwidth -> lower modulator TL (stronger FM sidebands); narrower -> higher TL
        t = (bw_hz - bw_lo) / max(bw_hi - bw_lo, 1.0)
        t = max(0.0, min(1.0, t))
        return int(round(tl_narrow + t * (tl_wide - tl_narrow)))

    results = []
    for p_idx in range(n_per):
        p = per[p_idx * 49 : (p_idx + 1) * 49]
        sp = []
        pre = []
        for fi, f in enumerate(freqs):
            val = abs(p[0] + 2.0 * sum(p[k] * cos_tbl[fi][k - 1] for k in range(1, 49)))
            sp.append(val)
            pre.append(val * (f / 500.0) ** 0.7)

        f1, a1, bw1 = pick_band(sp, pre, 220, 1020)
        f2, a2, bw2 = pick_band(sp, pre, max(f1 + 260, 950), 2650)
        f3, a3, bw3 = pick_band(sp, pre, max(f2 + 300, 2350), 3900)
        f4, a4, _   = pick_band(sp, pre, max(f3 + 350, 3500), 5600)

        # Warm, natural female vocal balance matching ADPCM:
        # Full F1 warmth (1.20x), clear F2 (1.25x), smooth F3 (0.95x), airy F4 (0.85x)
        a1_b = a1 * 1.20
        a2_b = a2 * 1.25
        a3_b = a3 * 0.95
        a4_b = a4 * 0.85
        mx = max(a1_b, a2_b, a3_b, a4_b, 1e-3)

        def to_tl(a):
            ratio = max(a / mx, 1e-4)
            db = -20.0 * math.log10(ratio)
            tl = int(round(db / 0.75))
            return max(0, min(52, tl))

        bw_tl1 = bw_to_mod_tl(bw1, tl_wide=44, tl_narrow=54, bw_lo=80.0,  bw_hi=320.0)
        bw_tl2 = bw_to_mod_tl(bw2, tl_wide=35, tl_narrow=45, bw_lo=100.0, bw_hi=400.0)
        bw_tl3 = bw_to_mod_tl(bw3, tl_wide=34, tl_narrow=44, bw_lo=120.0, bw_hi=480.0)

        results.append((
            min(255, int(round(f1 / 20.0))),
            min(255, int(round(f2 / 20.0))),
            min(255, int(round(f3 / 20.0))),
            min(255, int(round(f4 / 25.0))),
            to_tl(a1_b),
            to_tl(a2_b),
            to_tl(a3_b),
            to_tl(a4_b),
            bw_tl1,
            bw_tl2,
            bw_tl3,
        ))
    return results


def extract_noise_nfrq(aper: list[int], n_aper: int) -> list[int]:
    freqs = list(range(500, 7801, 100))
    cos_tbl = [[math.cos(2.0 * math.pi * f * k / 16000.0) for k in range(1, 21)] for f in freqs]
    out = []
    for a_idx in range(n_aper):
        p = aper[a_idx * 21 : (a_idx + 1) * 21]
        num = 0.0
        den = 1e-6
        for fi, f in enumerate(freqs):
            mag = abs(p[0] + 2.0 * sum(p[k] * cos_tbl[fi][k - 1] for k in range(1, 21)))
            num += f * mag * mag
            den += mag * mag
        centroid = num / den
        # True YM2151 (4.000 MHz) hyperbolic noise clock: f_noise = 4000000 / (32 * (32 - NFRQ))
        # Target noise clock ~ 4.5x spectral centroid so s/sh (4-6 kHz) land at crisp NFRQ 27..31
        target_clk = max(6000.0, min(62500.0, centroid * 4.5))
        nfrq = 32 - int(round(4000000.0 / (32.0 * target_clk)))
        out.append(max(16, min(31, nfrq)))
    return out


def gen_kckf_table() -> list[int]:
    NOTE_NIB = [0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14]
    shift_semi = 12.0 * math.log2(4.000000 / 3.579545)
    tbl = []
    for idx in range(256):
        f_hz = 80.0 + idx * 2.0
        semi = 56.0 + 12.0 * math.log2(f_hz / 440.0) - shift_semi
        semi = max(0.0, min(95.98, semi))
        i_semi = int(math.floor(semi))
        frac64 = int(round((semi - i_semi) * 64.0))
        if frac64 >= 64:
            frac64 = 0
            i_semi += 1
        oct_v = min(7, i_semi // 12)
        note_v = NOTE_NIB[i_semi % 12]
        kc = (oct_v << 4) | note_v
        kf = frac64 << 2
        tbl.append((kc << 8) | kf)
    return tbl


def gen_gain_to_tl() -> list[int]:
    tbl = [127]
    for g in range(1, 256):
        db = -20.0 * math.log10(g / 255.0)
        tl = int(round(db / 0.75))
        tbl.append(max(0, min(127, tl)))
    return tbl


def main():
    txt = VOICE_H.read_text(encoding="utf-8", errors="ignore")
    per = parse_u8_array(txt, "periodic")
    aper = parse_u8_array(txt, "aperiodic")
    n_per = len(per) // 49
    n_aper = len(aper) // 21

    formants = extract_formants(per, n_per)
    nfrqs = extract_noise_nfrq(aper, n_aper)
    kckf = gen_kckf_table()
    gtl = gen_gain_to_tl()

    lines = [
        "/* Auto-generated by tools/gen_zero_opm_lut.py - YM2151 (OPM) FM Voice LUTs (v4) */",
        "#ifndef ZERO_OPM_LUT_H",
        "#define ZERO_OPM_LUT_H",
        "#include <stdint.h>",
        "",
        f"#define Z_OPM_N_PER  {n_per}",
        f"#define Z_OPM_N_APER {n_aper}",
        "",
        "/* {f1/20, f2/20, f3/20, f4/25, tl1, tl2, tl3, tl4, bw_tl1, bw_tl2, bw_tl3} */",
        f"static const uint8_t Z_OPM_FORMANT[{n_per}][11] = {{",
    ]
    for r in formants:
        lines.append(
            f"    {{{r[0]:3d},{r[1]:3d},{r[2]:3d},{r[3]:3d}, {r[4]:2d},{r[5]:2d},{r[6]:2d},{r[7]:2d}, {r[8]:2d},{r[9]:2d},{r[10]:2d}}},"
        )
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint8_t Z_OPM_NFRQ[{n_aper}] = {{")
    for i in range(0, len(nfrqs), 16):
        lines.append("    " + ", ".join(f"{v:2d}" for v in nfrqs[i : i + 16]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("/* 4.000 MHz X68000 YM2151 (KC<<8)|KF for f_hz = 80 + idx*2 (80..590 Hz) */")
    lines.append("static const uint16_t Z_OPM_KCKF[256] = {")
    for i in range(0, 256, 8):
        lines.append("    " + ", ".join(f"0x{v:04X}" for v in kckf[i : i + 8]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("/* Linear gain 0..255 -> YM2151 TL (0..127, 0.75 dB/step) */")
    lines.append("static const uint8_t Z_OPM_GAIN_TL[256] = {")
    for i in range(0, 256, 16):
        lines.append("    " + ", ".join(f"{v:3d}" for v in gtl[i : i + 16]) + ",")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* ZERO_OPM_LUT_H */")
    OUT_H.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Generated {OUT_H} ({OUT_H.stat().st_size} bytes): {n_per} periodic, {n_aper} aperiodic")


if __name__ == "__main__":
    main()
