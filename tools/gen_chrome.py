#!/usr/bin/env python3
"""
gen_chrome.py - render the static "SYSTEM RESEARCH" chrome (panel frames, titles, row
labels, ring backdrops, footer) once per colour theme at build time, and write it as
320x240 RGB565 headers for flash. The firmware only draws the *live* widgets on top.

  python3 tools/gen_chrome.py        # -> src/assets/bg_*.h, src/assets/layout.h, tools/art/bg_*.png

Geometry follows research-monitor/index.html (the source of truth) and
research_monitor.c (exact pixel positions). Where the concept image shows more than the
HTML (per-core bars, CPU power / voltage / fan, NVMe ring) those widgets are fitted
into the same panels. LAYOUT below is the single owner of every rectangle: it is also
emitted as src/assets/layout.h so the C++ renderer can never drift from the art.

Run tools/make_fonts.py first if you changed fonts. Requires Pillow + numpy.
"""
import math
import os

import numpy as np
from PIL import Image, ImageDraw

import gen_font
from make_fonts import FONT_SPECS, TITLE_TTF, resolve

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
SS = 4  # supersampling for shapes; text is drawn at 1x so it stays crisp

# ---- palette (index.html :root + theme() colours) ------------------------------------------
COMMON = dict(bg=0x060A0D, panel=0x091116, line=0x25414B, dim=0x80939C, white=0xEAFFFF,
              warn=0xFFAC37, red=0xFF4659, track=0x1A2C33, disc=0x081015, disc_edge=0x27404A,
              inner_line=0x18313B, divider=0x213740, foot=0x62767E, label=0xC8E1E5)
THEMES = {
    #        accent    accent2   lime (secondary)
    "ice":    (0x21DDF3, 0x73F5FF, 0xA8F437),
    "violet": (0xBB79FF, 0xDFBAFF, 0x56E0CC),
    "amber":  (0xFFAB37, 0xFFD078, 0xB3F250),
}

# ---- layout: (x, y, w, h) in screen px ------------------------------------------------------
LAYOUT = {
    # panels (no header bar: the panels use the full height down to the footer)
    "CPU":       (9, 8, 137, 128),
    "RAM":       (151, 8, 160, 38),        # right column: memory / GPU / network
    "GPU":       (151, 51, 160, 40),
    "NET":       (151, 96, 160, 40),
    "DISK":      (9, 143, 302, 89),        # down to the bottom edge (no footer bar)
    # live regions (each one is composed + pushed on its own); CPU_NAME / DISK_NAME
    # start where their baked title ends - see fit_layout()
    "CPU_NAME":  (38, 12, 104, 13),
    "CPU_RING":  (16, 32, 66, 66),
    "CPU_TEMP":  (82, 30, 60, 22),
    "CPU_ROWS":  (82, 56, 60, 46),
    "CPU_CORES": (15, 103, 126, 29),
    "RAM_LIVE":  (155, 11, 152, 31),
    "GPU_LIVE":  (155, 54, 152, 34),
    "NET_RATES": (180, 99, 127, 12),       # x is moved to just after the NET title - fit_layout()
    "NET_GRAPH": (158, 113, 146, 19),
    "DISK_NAME": (66, 146, 240, 12),
    "DISK_ROW0": (13, 175, 289, 25),       # one row per NVMe drive (agent "disks" list)
    "DISK_ROW1": (13, 203, 289, 25),
    "BANNER":    (50, 70, 220, 64),
}
POINTS = {
    "CPU_RING_CX": 49, "CPU_RING_CY": 65, "CPU_RING_R": 31, "CPU_RING_W": 6,
    "CPU_ROW_Y0": 72, "CPU_ROW_DY": 16,          # baselines of CLK / FAN
    "CPU_COL_X": 83, "CPU_COL_R": 142,           # label x, value right edge
    "NET_GRAPH_N": 48,                           # samples across NET_GRAPH
    "RAM_SEGS": 36,
    # NVMe rows: column x positions (name left edge, load bar left edge / segments, right edges of values)
    "DISK_NAME_X": 17, "DISK_NAME_W": 76,
    "DISK_BAR_X": 98, "DISK_BAR_SEGS": 10,
    "DISK_PCT_R": 176, "DISK_READ_R": 222, "DISK_WRITE_R": 268, "DISK_TEMP_R": 302,
    "DISK_ROW_BASE": 17,                         # text baseline, relative to the row's top
}

TITLE_SIZE, TITLE_TRACK = 10, 0.8                # panel titles

# polygon clip-paths from the HTML (percent of the panel box)
CHAMFER = {
    "CPU":    [(0, 0), (95, 0), (100, 6), (100, 92), (95, 100), (0, 100)],
}


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


class Face:
    """A font as the firmware will see it (real .ttf if present, else the Pillow fallback)."""

    def __init__(self, ttf, size, fallback):
        path, self.emb, self.cond = resolve(ttf, fallback)
        self.font = gen_font.load_font(path, size)

    def width(self, text, tracking=0.0):
        return gen_font.text_width(text, self.font, tracking / self.cond if self.cond else tracking,
                                   self.emb, 1.0) * self.cond

    def draw(self, img, xy, text, fill, tracking=0.0):
        gen_font.draw_text(img, xy, text, self.font, fill, tracking, self.emb, self.cond)


def title_face(size):
    return Face(TITLE_TTF[0], size, TITLE_TTF[1])


def small_face(name="font_sm"):
    ttf, size, _, fb = FONT_SPECS[name]
    return Face(ttf, size, fb)


def title_end(text, x, size, tracking):
    """Right edge of a panel title drawn at x, so dynamic text can start right after it."""
    return int(math.ceil(x + title_face(size).width(text, tracking)))


def fit_layout():
    """Dynamic text that follows a baked title starts where that title ends (font-independent)."""
    e = title_end("CPU", 17, TITLE_SIZE, TITLE_TRACK) + 6
    LAYOUT["CPU_NAME"] = (e, 12, 142 - e, 13)
    e = title_end("NVMe SSD", 17, TITLE_SIZE, TITLE_TRACK) + 6
    LAYOUT["DISK_NAME"] = (e, 146, 306 - e, 12)
    e = title_end("NET", 159, TITLE_SIZE, TITLE_TRACK) + 6
    POINTS["NET_SUB_X"] = e
    LAYOUT["NET_RATES"] = (e, 99, 307 - e, 12)
    POINTS["GPU_SUB_X"] = title_end("GPU", 159, TITLE_SIZE, TITLE_TRACK) + 6


fit_layout()


def panel_poly(name, inset=0.0):
    x, y, w, h = LAYOUT[name]
    pts = CHAMFER.get(name, [(0, 0), (100, 0), (100, 100), (0, 100)])
    return [(x + inset + px * (w - 2 * inset) / 100.0, y + inset + py * (h - 2 * inset) / 100.0) for px, py in pts]


def mask_of(draw_fn):
    """Render draw_fn at SS x, return a 320x240 float coverage mask (0..1)."""
    im = Image.new("L", (320 * SS, 240 * SS), 0)
    draw_fn(ImageDraw.Draw(im), SS)
    return np.asarray(im.resize((320, 240), Image.BOX), dtype=np.float32) / 255.0


def composite(canvas, mask, color):
    c = np.array(rgb(color) if isinstance(color, int) else color, dtype=np.float32)
    canvas[:] = canvas * (1 - mask[..., None]) + c * mask[..., None]


def gradient(x, y, w, h, c1, c2):
    yy, xx = np.mgrid[0:240, 0:320].astype(np.float32)
    t = np.clip(((xx - x) / max(w, 1) * 0.6 + (yy - y) / max(h, 1) * 0.4), 0, 1)[..., None]
    return np.array(rgb(c1), np.float32) * (1 - t) + np.array(rgb(c2), np.float32) * t


def poly_fill(name):
    return mask_of(lambda d, s: d.polygon([(px * s, py * s) for px, py in panel_poly(name)], fill=255))


def poly_line(name, inset, closed=True):
    pts = panel_poly(name, inset)

    def f(d, s):
        p = [(px * s, py * s) for px, py in pts]
        d.line(p + ([p[0]] if closed else []), fill=255, width=s)
    return mask_of(f)


def ring_mask(cx, cy, r_out, r_in, dash=None):
    """Annulus mask, optionally dashed (dash = degrees on/off)."""
    def f(d, s):
        if dash is None:
            d.ellipse([(cx - r_out) * s, (cy - r_out) * s, (cx + r_out) * s, (cy + r_out) * s], fill=255)
            d.ellipse([(cx - r_in) * s, (cy - r_in) * s, (cx + r_in) * s, (cy + r_in) * s], fill=0)
        else:
            rm = (r_out + r_in) / 2
            a = 0.0
            while a < 360:
                d.arc([(cx - rm) * s, (cy - rm) * s, (cx + rm) * s, (cy + rm) * s], a - 90, a + dash - 90,
                      fill=255, width=max(1, int((r_out - r_in) * s)))
                a += dash * 2
    return mask_of(f)


def disc_mask(cx, cy, r):
    return mask_of(lambda d, s: d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s], fill=255))


def rect_mask(x, y, w, h):
    return mask_of(lambda d, s: d.rectangle([x * s, y * s, (x + w) * s - 1, (y + h) * s - 1], fill=255))


def build_theme(key):
    a, a2, lime = THEMES[key]
    C = COMMON
    img = np.zeros((240, 320, 3), np.float32)
    img[:] = rgb(C["bg"])

    # ---- panels: gradient fill + 1px frame ---------------------------------------------------
    for name, (c1, c2) in {"CPU": (0x0C171D, 0x071015),
                           "RAM": (0x0D181D, 0x081116), "GPU": (0x0C171C, 0x081116),
                           "NET": (0x0B161B, 0x081116),
                           "DISK": (0x0D181D, 0x081116)}.items():
        x, y, w, h = LAYOUT[name]
        fill = poly_fill(name)
        img[:] = img * (1 - fill[..., None]) + gradient(x, y, w, h, c1, c2) * fill[..., None]
        composite(img, poly_line(name, 0.5), C["line"])
    composite(img, poly_line("CPU", 4.5), C["inner_line"])      # inner frame of the CPU card (:after inset 4px)

    # ---- accent details: panel corner ticks ---------------------------------------------------
    for name in ("RAM", "GPU", "NET", "DISK"):
        x, y, w, h = LAYOUT[name]
        tick = rect_mask(x, y, 9, 2) + rect_mask(x, y, 2, 9)                                   # top-left bracket
        tick += rect_mask(x + w - 9, y + h - 2, 9, 2) + rect_mask(x + w - 2, y + h - 9, 2, 9)  # bottom-right
        composite(img, np.clip(tick, 0, 1) * 0.75, a)

    # ---- ring backdrops (the live code draws the annulus itself) -----------------------------
    cx, cy, R, W = POINTS["CPU_RING_CX"], POINTS["CPU_RING_CY"], POINTS["CPU_RING_R"], POINTS["CPU_RING_W"]
    ri = R - W
    composite(img, disc_mask(cx, cy, ri + 0.5), C["disc"])
    composite(img, ring_mask(cx, cy, ri + 0.5, ri - 0.5), C["disc_edge"])
    composite(img, ring_mask(cx, cy, ri - 4.5, ri - 5.5, dash=7), 0x28414A)

    # row hairlines in the CPU info column, NVMe column dividers, title rules
    for i in range(1, 2):
        composite(img, rect_mask(POINTS["CPU_COL_X"], POINTS["CPU_ROW_Y0"] + POINTS["CPU_ROW_DY"] * i - 8,
                                 POINTS["CPU_COL_R"] - POINTS["CPU_COL_X"], 1), C["divider"])
    r1 = LAYOUT["DISK_ROW1"]
    composite(img, rect_mask(17, r1[1] - 2, 286, 1), C["divider"])   # between the NVMe drive rows
    composite(img, rect_mask(17, 159, 286, 1), C["divider"])     # NVMe title rule
    composite(img, rect_mask(17, 25, 124, 1), C["divider"])      # CPU title rule

    # ---- text (1x, real glyph shapes) ----------------------------------------------------------
    out = Image.fromarray(np.clip(img + 0.5, 0, 255).astype(np.uint8), "RGB")
    sm = small_face("font_sm")
    tit = lambda size: title_face(size)

    tit(TITLE_SIZE).draw(out, (17, 22), "CPU", rgb(a2), TITLE_TRACK)
    tit(TITLE_SIZE).draw(out, (159, 21), "MEMORY", rgb(C["label"]), TITLE_TRACK)
    tit(TITLE_SIZE).draw(out, (159, 64), "GPU", rgb(C["label"]), TITLE_TRACK)
    sm.draw(out, (159, 77), "VRAM", rgb(C["dim"]), 0.3)
    tit(TITLE_SIZE).draw(out, (159, 109), "NET", rgb(C["label"]), TITLE_TRACK)
    tit(TITLE_SIZE).draw(out, (17, 155), "NVMe SSD", rgb(a2), TITLE_TRACK)
    for i, lab in enumerate(("CLK", "FAN")):
        sm.draw(out, (POINTS["CPU_COL_X"], POINTS["CPU_ROW_Y0"] + POINTS["CPU_ROW_DY"] * i), lab, rgb(C["dim"]), 0.2)
    # NVMe column headers; values in the rows are right-aligned under the right-aligned headers
    hy = 169
    sm.draw(out, (POINTS["DISK_NAME_X"], hy), "DRIVE", rgb(C["dim"]), 0.6)
    sm.draw(out, (POINTS["DISK_BAR_X"], hy), "LOAD", rgb(C["dim"]), 0.6)
    for key, lab in (("DISK_READ_R", "RD MB/s"), ("DISK_WRITE_R", "WR MB/s"), ("DISK_TEMP_R", "TEMP")):
        sm.draw(out, (POINTS[key] - sm.width(lab, 0.6), hy), lab, rgb(C["dim"]), 0.6)
    return out


def rgb565_header(img, name, src):
    raw = img.tobytes()
    px = [((raw[i] >> 3) << 11) | ((raw[i + 1] >> 2) << 5) | (raw[i + 2] >> 3) for i in range(0, len(raw), 3)]
    path = os.path.join(ROOT, "src", "assets", f"{name}.h")
    with open(path, "w") as f:
        f.write(f"// {name}: generated by tools/gen_chrome.py ({src}) - do not edit.\n")
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write(f"static const uint16_t {name}[320 * 240] = {{\n")
        for i in range(0, len(px), 16):
            f.write("  " + ",".join(f"0x{p:04X}" for p in px[i:i + 16]) + ",\n")
        f.write("};\n")
    print(name, "->", os.path.normpath(path))


def write_layout():
    path = os.path.join(ROOT, "src", "assets", "layout.h")
    with open(path, "w") as f:
        f.write("// Screen geometry shared by the art (tools/gen_chrome.py) and the renderer - do not edit.\n")
        f.write("#pragma once\n\nstruct Rect { int x, y, w, h; };\n\n")
        for k, (x, y, w, h) in LAYOUT.items():
            f.write(f"static const Rect L_{k} = {{ {x}, {y}, {w}, {h} }};\n")
        f.write("\n")
        for k, v in POINTS.items():
            f.write(f"#define P_{k} {v}\n")
    print("layout ->", os.path.normpath(path))


def main():
    os.makedirs(os.path.join(ROOT, "src", "assets"), exist_ok=True)
    os.makedirs(os.path.join(HERE, "art"), exist_ok=True)
    for key in THEMES:
        im = build_theme(key)
        im.save(os.path.join(HERE, "art", f"bg_{key}.png"))
        rgb565_header(im, f"bg_{key}", f"theme {key}")
    write_layout()


if __name__ == "__main__":
    main()
