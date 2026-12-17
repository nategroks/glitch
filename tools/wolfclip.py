#!/usr/bin/env python3
"""Cut the wolf out of her clip and write the pixel art dew and glitch draw.

    tools/wolfclip.py CLIP.mp4 [--out src/wolfart.c] [--guard DEW] [--preview out.png]

The clip is a square video of a white wolf with periwinkle markings on black:
she gallops right, slows, turns, stands facing left, rears onto her hind legs
and howls while a pixel heart blinks above her. Chosen frames are pulled out
with ffmpeg, the wolf is separated from the black by brightness (holes in the
silhouette filled, so her dark line work stays in), every frame is cropped to
one shared canvas that stands on the ground and keeps her centred, reduced to
art pixels and snapped to a small role palette. The heart is drawn here, not
cut: it is a plain pixel heart in two looks, solid and scan-lined, that the
apps alternate. Needs ffmpeg and Pillow.
"""
import os
import subprocess
import sys
import tempfile
from collections import Counter

from PIL import Image, ImageFilter

# Clip frames (0-based, 24 fps). RUN is one gallop stride, facing right.
# REST plays once: slowing, turning through the camera, standing facing left,
# rearing, howling. The clip zooms in after frame 96, so the howl ends there.
RUN = [0, 2, 5, 8, 10, 12]
REST = [21, 24, 31, 34, 60, 66, 69, 72, 75, 78, 82, 86, 90, 94]
ART_W = 48           # art pixels across the canvas
LIT = 72             # brighter than this (max channel) is wolf, not background

# Roles: index -> (name, rgb in the clip's own colours). 0 is transparent.
PALETTE = [
    ("none", None),
    ("snow", (0xF2, 0xF0, 0xE4)),    # cream-white fur
    ("frost", (0xCF, 0xD0, 0xE2)),   # fur in light shade
    ("shade", (0x9A, 0x9C, 0xC4)),   # fur in deep shade
    ("mark", (0x8A, 0x92, 0xE8)),    # periwinkle markings
    ("deep", (0x56, 0x5C, 0xB4)),    # markings in shade, under-body
    ("dark", (0x26, 0x28, 0x40)),    # line work, nose, claws' shadow
    ("mouth", (0xD8, 0x6A, 0x5C)),   # open mouth
]
ROLE = {name: i for i, (name, _) in enumerate(PALETTE)}

# A pixel heart, 11 x 9: R rim, F fill, H highlight. The scan-lined look swaps
# every other fill row for the rim colour.
HEART = [
    "..RRR.RRR..",
    ".RFFFRFFFR.",
    "RFHHFFFFFFR",
    "RFHFFFFFFFR",
    "RFFFFFFFFFR",
    ".RFFFFFFFR.",
    "..RFFFFFR..",
    "...RFFFR...",
    "....RFR....",
    ".....R.....",
]
HEART_RGB = [(0, 0, 0), (0xF4, 0x9A, 0xC1), (0xE8, 0x3E, 0x78), (0xFF, 0xD6, 0xE7)]


def frames(clip, picks):
    with tempfile.TemporaryDirectory() as tmp:
        sel = "+".join("eq(n\\,%d)" % n for n in picks)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", clip, "-vf",
                        "select='%s'" % sel, "-vsync", "0", os.path.join(tmp, "f%03d.png")],
                       check=True)
        names = sorted(os.listdir(tmp))
        if len(names) != len(picks):
            sys.exit("ffmpeg gave %d frames, wanted %d" % (len(names), len(picks)))
        return [Image.open(os.path.join(tmp, n)).convert("RGB") for n in names]


def silhouette(im):
    """The wolf's mask: bright pixels, closed and with holes filled."""
    w, h = im.size
    lit = im.convert("L").point(lambda v: 0).copy()
    src, dst = im.load(), lit.load()
    for y in range(h):
        for x in range(w):
            if max(src[x, y]) > LIT:
                dst[x, y] = 255
    closed = lit.filter(ImageFilter.MaxFilter(7)).filter(ImageFilter.MinFilter(7))
    # fill holes: flood the background from the border, everything else is wolf
    m = closed.load()
    out = Image.new("L", (w, h), 255)
    o = out.load()
    stack = [(x, y) for x in range(w) for y in (0, h - 1)] + \
            [(x, y) for y in range(h) for x in (0, w - 1)]
    while stack:
        x, y = stack.pop()
        if 0 <= x < w and 0 <= y < h and o[x, y] and not m[x, y]:
            o[x, y] = 0
            stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    return out


def classify(mean, red, dark):
    """A role for a block of clip pixels: its mean colour, and the share of it
    that is red (mouth) or near black (line work)."""
    if red > 0.22:
        return ROLE["mouth"]
    if dark > 0.62:
        return ROLE["dark"]
    r, g, b = mean
    v = (r + g + b) / 3
    blue = b - (r + g) / 2
    if blue > 34:
        return ROLE["mark"] if v > 118 else ROLE["deep"]
    if v > 196:
        return ROLE["snow"]
    if v > 160:
        return ROLE["frost"]
    if v > 112:
        return ROLE["shade"]
    return ROLE["deep"] if blue > 14 else ROLE["dark"]


def reduce(im, mask, box, cell):
    """Art pixels for the clip-pixel box (x0, y0) .. + canvas * cell."""
    x0, y0, aw, ah = box
    src, m = im.load(), mask.load()
    w, h = im.size
    art = []
    for ay in range(ah):
        row = []
        for ax in range(aw):
            n = tot = red = dark = 0
            sr = sg = sb = 0
            for y in range(y0 + ay * cell, y0 + (ay + 1) * cell):
                for x in range(x0 + ax * cell, x0 + (ax + 1) * cell):
                    tot += 1
                    if 0 <= x < w and 0 <= y < h and m[x, y]:
                        r, g, b = src[x, y]
                        n += 1
                        sr += r
                        sg += g
                        sb += b
                        if r > 150 and r > g + 45 and r > b + 25:
                            red += 1
                        elif max(r, g, b) < LIT:
                            dark += 1
            if n * 2 < tot:
                row.append(0)
                continue
            row.append(classify((sr / n, sg / n, sb / n), red / n, dark / n))
        art.append(row)
    return art


def tidy(art):
    """Drops lone specks: a pixel unlike all four neighbours takes the role most of
    them share. Line work and the mouth are left alone, and so is the outline."""
    h, w = len(art), len(art[0])
    out = [row[:] for row in art]
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            k = art[y][x]
            if k in (0, ROLE["dark"], ROLE["mouth"]):
                continue
            nb = [art[y - 1][x], art[y + 1][x], art[y][x - 1], art[y][x + 1]]
            if k in nb or 0 in nb:
                continue
            best, n = Counter(nb).most_common(1)[0]
            if n >= 3:
                out[y][x] = best
    return out


def bounds(mask):
    bb = mask.getbbox()
    xs = ys = n = 0
    m = mask.load()
    w, h = mask.size
    for y in range(0, h, 2):
        for x in range(0, w, 2):
            if m[x, y]:
                xs += x
                ys += y
                n += 1
    return bb, xs / n


def cut(clip, picks_list):
    allpicks = [p for picks in picks_list for p in picks]
    ims = frames(clip, allpicks)
    masks = [silhouette(im) for im in ims]
    info = [bounds(m) for m in masks]
    side = ims[0].size[0]
    cell = side // ART_W
    # one canvas for every frame: centred on the wolf's mass, standing on the ground
    half = max(max(cx - bb[0], bb[2] - cx) for bb, cx in info)
    tall = max(bb[3] - bb[1] for bb, _ in info)
    aw = min(ART_W, int(2 * half) // cell + 2)
    ah = tall // cell + 1
    arts = []
    for im, m, (bb, cx) in zip(ims, masks, info):
        x0 = int(round(cx)) - aw * cell // 2
        y0 = bb[3] + 1 - ah * cell
        arts.append(tidy(reduce(im, m, (x0, y0, aw, ah), cell)))
    out, k = [], 0
    for picks in picks_list:
        out.append(arts[k:k + len(picks)])
        k += len(picks)
    return out


def art_rows(frame):
    return ['"%s",' % "".join("." if k == 0 else str(k) for k in row) for row in frame]


def write_c(run, rest, path, guard):
    H, W = len(run[0]), len(run[0][0])
    base = os.path.splitext(os.path.basename(path))[0]
    L = ["/* Generated by tools/wolfclip.py from her clip. Do not edit. */",
         '#include "%s.h"' % base, "",
         "const uint32_t WOLF_ART_RGB[WOLF_ART_COLORS] = {",
         "    0x000000, /* transparent */"]
    for name, rgb in PALETTE[1:]:
        L.append("    0x%02X%02X%02X, /* %s */" % (rgb + (name,)))
    L += ["};", "", "/* '.' is transparent, digits index WOLF_ART_RGB. Facing right. */",
          "const char *const WOLF_ART_RUN[WOLF_RUN_FRAMES][WOLF_ART_H] = {"]
    for f in run:
        L.append("    {")
        L += ["        " + r for r in art_rows(f)]
        L.append("    },")
    L += ["};", "", "/* Slowing, turning, standing (facing left), rearing, howling. */",
          "const char *const WOLF_ART_REST[WOLF_REST_FRAMES][WOLF_ART_H] = {"]
    for f in rest:
        L.append("    {")
        L += ["        " + r for r in art_rows(f)]
        L.append("    },")
    L += ["};", "", "/* R rim, F fill, H highlight; '.' transparent. */",
          "const char *const WOLF_HEART[WOLF_HEART_H] = {"]
    L += ['    "%s",' % r for r in HEART]
    L += ["};", "", "const uint32_t WOLF_HEART_RGB[4] = {"]
    L += ["    0x%02X%02X%02X," % c for c in HEART_RGB]
    L += ["};"]
    open(path, "w").write("\n".join(L) + "\n")
    names = ", ".join("ART_" + n.upper() for n, _ in PALETTE)
    open(path[:-2] + ".h", "w").write(f"""/* Generated by tools/wolfclip.py. Do not edit. */
#ifndef {guard}_WOLFART_H
#define {guard}_WOLFART_H

#include <stdint.h>

#define WOLF_ART_W {W}
#define WOLF_ART_H {H}
#define WOLF_RUN_FRAMES {len(run)}   /* one gallop stride, facing right */
#define WOLF_REST_FRAMES {len(rest)} /* played once; the last frames are the howl */
#define WOLF_ART_COLORS {len(PALETTE)}
#define WOLF_HEART_W {len(HEART[0])}
#define WOLF_HEART_H {len(HEART)}

enum {{ {names} }};

extern const uint32_t WOLF_ART_RGB[WOLF_ART_COLORS];
extern const char *const WOLF_ART_RUN[WOLF_RUN_FRAMES][WOLF_ART_H];
extern const char *const WOLF_ART_REST[WOLF_REST_FRAMES][WOLF_ART_H];
extern const char *const WOLF_HEART[WOLF_HEART_H];
extern const uint32_t WOLF_HEART_RGB[4]; /* unused, rim, fill, highlight */

#endif
""")


def preview(seqs, path, s=6):
    H, W = len(seqs[0][0]), len(seqs[0][0][0])
    n = max(len(q) for q in seqs)
    img = Image.new("RGB", ((W + 2) * s * n, (H + 2) * s * len(seqs)), (0x2E, 0x34, 0x40))
    for r, q in enumerate(seqs):
        for i, f in enumerate(q):
            for y, row in enumerate(f):
                for x, k in enumerate(row):
                    if k:
                        X, Y = (i * (W + 2) + 1 + x) * s, (r * (H + 2) + 1 + y) * s
                        img.paste(PALETTE[k][1], (X, Y, X + s, Y + s))
    img.save(path)


def main():
    args = sys.argv[1:]
    if not args or args[0].startswith("-"):
        sys.exit(__doc__)
    opt = lambda k, d: args[args.index(k) + 1] if k in args else d
    run, rest = cut(args[0], [RUN, REST])
    if "--preview" in args:
        n = len(run)
        preview([run, rest[:n], rest[n:2 * n], rest[2 * n:]], opt("--preview", ""))
    else:
        write_c(run, rest, opt("--out", "src/wolfart.c"), opt("--guard", "DEW"))
    print("%d run + %d rest frames, %dx%d" % (len(run), len(rest), len(run[0][0]), len(run[0])))


if __name__ == "__main__":
    main()
