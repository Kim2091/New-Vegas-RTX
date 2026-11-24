"""Color math and the tone yard's patch tables: linear <-> 8-bit sRGB, CIE L*a*b* (D50) -> linear sRGB (D65, Bradford
adaptation), primaries, secondaries, the gray ramp, the 24-patch chart, skin and foliage swatches, hue and saturation
ramps and near-white / near-black ramps.

The 24-patch chart values are the "ColorChecker24 - After November 2014" CIE L*a*b* (D50) table of the colour-science
package (BSD-3-Clause, Copyright 2013 Colour Developers; see THIRD_PARTY_LICENSES.md), which cites X-Rite (2016).
"""

import colorsys
import math

# ---- Transfer functions -----------------------------------------------------------------------------------------


def srgb_to_linear(c: float) -> float:
    """sRGB-encoded 0..1 to linear 0..1."""
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def linear_to_srgb(c: float) -> float:
    """Linear 0..1 to sRGB-encoded 0..1."""
    c = min(max(c, 0.0), 1.0)
    return c * 12.92 if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


def linear_to_code(c: float) -> int:
    """Linear 0..1 to the nearest 8-bit sRGB code."""
    return int(round(linear_to_srgb(c) * 255))


def code_to_linear(code: int) -> float:
    return srgb_to_linear(code / 255)


def codes(rgb_linear) -> tuple:
    return tuple(linear_to_code(c) for c in rgb_linear)


def code_linear(rgb_linear) -> tuple:
    """The linear values the 8-bit sRGB codes of a color actually hold (what the texture stores)."""
    return tuple(code_to_linear(c) for c in codes(rgb_linear))


# ---- L*a*b* (D50) -> linear sRGB ---------------------------------------------------------------------------------

ICC_D50_XY = (0.345702914918791, 0.358538596679933)
D65_XY = (0.3127, 0.3290)
BRADFORD = ((0.8951, 0.2664, -0.1614), (-0.7502, 1.7135, 0.0367), (0.0389, -0.0685, 1.0296))
XYZ_TO_SRGB = ((3.2404542, -1.5371385, -0.4985314), (-0.9692660, 1.8760108, 0.0415560),
               (0.0556434, -0.2040259, 1.0572252))


def _mat_vec(m, v):
    return tuple(sum(m[r][c] * v[c] for c in range(3)) for r in range(3))


def _mat_mul(a, b):
    return tuple(tuple(sum(a[r][k] * b[k][c] for k in range(3)) for c in range(3)) for r in range(3))


def _inverse(m):
    a, b, c = m[0]
    d, e, f = m[1]
    g, h, i = m[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return ((( e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det),
            ((f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det),
            ((d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det))


def xy_to_xyz(xy) -> tuple:
    x, y = xy
    return (x / y, 1.0, (1 - x - y) / y)


def bradford(src_xy, dst_xy):
    """The 3x3 matrix that adapts XYZ from the source white to the destination white."""
    s = _mat_vec(BRADFORD, xy_to_xyz(src_xy))
    d = _mat_vec(BRADFORD, xy_to_xyz(dst_xy))
    scale = ((d[0] / s[0], 0, 0), (0, d[1] / s[1], 0), (0, 0, d[2] / s[2]))
    return _mat_mul(_inverse(BRADFORD), _mat_mul(scale, BRADFORD))


D50_TO_D65 = bradford(ICC_D50_XY, D65_XY)


def lab_to_xyz(lab, white_xy=ICC_D50_XY) -> tuple:
    L, a, b = lab
    fy = (L + 16) / 116
    fx = fy + a / 500
    fz = fy - b / 200
    eps, kappa = 216 / 24389, 24389 / 27

    def finv(f):
        return f ** 3 if f ** 3 > eps else (116 * f - 16) / kappa

    yr = ((L + 16) / 116) ** 3 if L > kappa * eps else L / kappa
    w = xy_to_xyz(white_xy)
    return (finv(fx) * w[0], yr * w[1], finv(fz) * w[2])


def lab_d50_to_linear_srgb(lab) -> tuple:
    """Unclipped linear sRGB (D65) of a D50 L*a*b* color."""
    return _mat_vec(XYZ_TO_SRGB, _mat_vec(D50_TO_D65, lab_to_xyz(lab)))


# ---- Patch tables -----------------------------------------------------------------------------------------------
# Each table is a list of (name, linear RGB 0..1). Names are short label text.

CHART_24_LAB_D50 = [
    ("dark skin", (37.54, 14.37, 14.92)),
    ("light skin", (64.66, 19.27, 17.5)),
    ("blue sky", (49.32, -3.82, -22.54)),
    ("foliage", (43.46, -12.74, 22.72)),
    ("blue flower", (54.94, 9.61, -24.79)),
    ("bluish green", (70.48, -32.26, -0.37)),
    ("orange", (62.73, 35.83, 56.5)),
    ("purplish blue", (39.43, 10.75, -45.17)),
    ("moderate red", (50.57, 48.64, 16.67)),
    ("purple", (30.1, 22.54, -20.87)),
    ("yellow green", (71.77, -24.13, 58.19)),
    ("orange yellow", (71.51, 18.24, 67.37)),
    ("blue", (28.37, 15.42, -49.8)),
    ("green", (54.38, -39.72, 32.27)),
    ("red", (42.43, 51.05, 28.62)),
    ("yellow", (81.8, 2.67, 80.41)),
    ("magenta", (50.63, 51.28, -14.12)),
    ("cyan", (49.57, -29.71, -28.32)),
    ("white 9.5", (95.19, -1.03, 2.93)),
    ("neutral 8", (81.29, -0.57, 0.44)),
    ("neutral 6.5", (66.89, -0.75, -0.06)),
    ("neutral 5", (50.76, -0.13, 0.14)),
    ("neutral 3.5", (35.63, -0.46, -0.48)),
    ("black 2", (20.64, 0.07, -0.46)),
]


def chart_24():
    """The 24-patch chart in linear sRGB: (name, clipped linear RGB, clipped channels as a string or "")."""
    out = []
    for name, lab in CHART_24_LAB_D50:
        rgb = lab_d50_to_linear_srgb(lab)
        clipped = "".join(ch for ch, v in zip("RGB", rgb) if v < 0.0 or v > 1.0)
        out.append((name, tuple(min(max(v, 0.0), 1.0) for v in rgb), clipped))
    return out


PRIMARIES = [("red", (1.0, 0.0, 0.0)), ("green", (0.0, 1.0, 0.0)), ("blue", (0.0, 0.0, 1.0))]
SECONDARIES = [("cyan", (0.0, 1.0, 1.0)), ("magenta", (1.0, 0.0, 1.0)), ("yellow", (1.0, 1.0, 0.0))]
WHITE_BLACK = [("white", (1.0, 1.0, 1.0)), ("black", (0.0, 0.0, 0.0))]
GRAY_PERCENTS = [3, 5, 9, 18, 36, 50, 72, 90, 97]  # 3 and 97: clip guards
EXTRA_DARK_GRAY = 2


def gray_ramp():
    return [(f"gray {p}%", (p / 100,) * 3) for p in [EXTRA_DARK_GRAY] + GRAY_PERCENTS]


# Skin and foliage swatches: sRGB codes of typical reflectances (own picks, spread across the range).
SKIN_CODES = [("skin pale", (241, 208, 190)), ("skin light", (224, 172, 140)), ("skin medium", (198, 134, 96)),
              ("skin tan", (161, 102, 70)), ("skin dark", (110, 68, 46)), ("skin deep", (66, 40, 28))]
FOLIAGE_CODES = [("leaf young", (120, 160, 60)), ("leaf mature", (70, 100, 40)), ("leaf dark", (40, 60, 28)),
                 ("dry grass", (180, 160, 100)), ("desert scrub", (130, 130, 95)), ("bark", (90, 70, 55))]


def code_table(table):
    return [(name, tuple(code_to_linear(c) for c in rgb)) for name, rgb in table]


def hue_ramp(saturation: float, value: float = 1.0, steps: int = 12):
    """Hues around the circle at one saturation (HSV on sRGB-encoded values)."""
    out = []
    for i in range(steps):
        h = i / steps
        r, g, b = colorsys.hsv_to_rgb(h, saturation, value)
        out.append((f"hue {int(h * 360)} s{int(saturation * 100)}", tuple(srgb_to_linear(c) for c in (r, g, b))))
    return out


def near_white_ramp():
    return [(f"white {code}", (code_to_linear(code),) * 3) for code in (235, 240, 245, 250, 253, 255)]


def near_black_ramp():
    return [(f"black {code}", (code_to_linear(code),) * 3) for code in (0, 2, 5, 10, 15, 20)]


def label_text(name: str, rgb_linear) -> str:
    """A patch label: its name, linear albedo (3 decimals) and the sRGB codes its texture holds."""
    c = codes(rgb_linear)
    lin = code_linear(rgb_linear)
    return f"{name.upper()}\nLIN {lin[0]:.3f} {lin[1]:.3f} {lin[2]:.3f}\nSRGB {c[0]} {c[1]} {c[2]}"


def luminance(rgb_linear) -> float:
    r, g, b = rgb_linear
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def stops_label(stop: int) -> str:
    return f"{stop:+d} EV" if stop else "0 EV"


def log2(x: float) -> float:
    return math.log2(x)
