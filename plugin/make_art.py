#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
"""Draws the pictures of the rack into art/: anthracite 19-inch studio gear that has seen a few sessions.

Usage: make_art.py <path-to-mpc-plugin-builder-sdk>     needs Pillow
The pictures are checked in, so this only has to run again after a change here or in layout.py. No colours: lamps and
displays are white, what is chosen is lit. Always the same scratches, because the random numbers start from a fixed seed.
"""
import json, math, os, random, sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont
import layout as L

SDK, OUT = sys.argv[1], os.path.join(os.path.dirname(os.path.abspath(__file__)), "art")
S = 2                       # drawn at twice the size
R = random.Random(19)
PRINT, DIM = (222, 221, 215), (150, 150, 148)
BLACK = (9, 9, 10)


with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "plugin.json")) as f:
    NAME = json.load(f)["name"]


def font(size, weight="SemiBold"):
    return ImageFont.truetype(os.path.join(SDK, "tools", "fonts", "TitilliumWeb-%s.ttf" % weight), int(size * S))


def noise(w, h, cw, ch, amount):
    """Random grey around 128, w x h, in grains of cw x ch."""
    gw, gh = max(2, w // cw), max(2, h // ch)
    small = Image.frombytes("L", (gw, gh), bytes(int(128 + R.uniform(-amount, amount)) for _ in range(gw * gh)))
    return small.resize((w, h), Image.BICUBIC)


def shade(img, grain, strength=1.0):
    """Lightens and darkens img by a grey picture around 128."""
    light = grain.point(lambda v: int(max(0, v - 128) * strength * 2))
    dark = grain.point(lambda v: int(max(0, 128 - v) * strength * 2))
    a = img.getchannel("A")
    rgb = ImageChops.subtract(ImageChops.add(img.convert("RGB"), Image.merge("RGB", [light] * 3)), Image.merge("RGB", [dark] * 3))
    rgb.putalpha(a)
    return rgb


def ramp(w, h, top, bottom):
    g = Image.new("RGBA", (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        g.putpixel((0, y), tuple(int(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    return g.resize((w, h))


def rounded(w, h, r):
    m = Image.new("L", (w * 2, h * 2), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, w * 2 - 1, h * 2 - 1], r * 2, fill=255)
    return m.resize((w, h), Image.LANCZOS)


def metal(w, h, base, spread=8):
    """Brushed, painted sheet: w x h real pixels of the big picture."""
    img = ramp(w, h, tuple(c + spread for c in base), tuple(c - spread for c in base))
    img = shade(img, noise(w, h, 90, 1, 9), 0.55)       # brushing
    img = shade(img, noise(w, h, 1, 1, 10), 0.5)        # grain of the paint
    return shade(img, noise(w, h, 260, 200, 12), 0.35)   # years of hands


def scratches(img, count, longest, alpha=70):
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    w, h = img.size
    for _ in range(count):
        x, y, n = R.uniform(0, w), R.uniform(0, h), R.uniform(0.15, 1) ** 2 * longest * S
        a = R.gauss(0, 0.35) if R.random() < 0.7 else R.uniform(0, math.pi)
        bend, points = R.uniform(-0.12, 0.12), []
        for i in range(9):
            points.append((x, y))
            x, y, a = x + math.cos(a) * n / 8, y + math.sin(a) * n / 8, a + bend / 8
        strength = int(R.uniform(0.25, 1) * alpha)
        d.line([(px, py + 1) for px, py in points], fill=(0, 0, 0, strength), width=1)
        d.line(points, fill=(205, 205, 205, strength), width=1)
    layer.putalpha(ImageChops.multiply(layer.getchannel("A"), img.getchannel("A")))
    return Image.alpha_composite(img, layer)


def wear(img, x, y, w, h, r, amount):
    """Paint rubbed off along the edges of a plate, down to bare metal."""
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for _ in range(int(amount * (w + h) / 30)):
        along, corner = R.random(), R.random() < 0.45
        side = R.randrange(4)
        t = (R.betavariate(0.5, 6) if along < 0.5 else 1 - R.betavariate(0.5, 6)) if corner else along
        n = R.uniform(1, 8) * S
        thick = R.uniform(0.4, 1.1) * S
        px, py = (x + t * w, y if side == 0 else y + h) if side < 2 else (x if side == 2 else x + w, y + t * h)
        c = R.randint(125, 185)
        box = [px - n / 2, py - thick, px + n / 2, py + thick] if side < 2 else [px - thick, py - n / 2, px + thick, py + n / 2]
        d.ellipse(box, fill=(c, c, c - 3, R.randint(50, 150)))
    mask = Image.new("L", img.size, 0)
    mask.paste(rounded(w, h, r), (x, y))
    layer.putalpha(ImageChops.multiply(layer.getchannel("A"), mask))
    img.alpha_composite(layer)


def shadow(img, x, y, w, h, r, blur, alpha, dy=0):
    s = Image.new("L", img.size, 0)
    s.paste(rounded(w, h, r).point(lambda v: v * alpha // 255), (x, y + dy))
    black = Image.new("RGBA", img.size, (0, 0, 0, 255))
    black.putalpha(s.filter(ImageFilter.GaussianBlur(blur)))
    img.alpha_composite(black)


def plate(img, rect, base=(74, 76, 80), worn=1.0, r=5):
    """A raised panel."""
    x, y, w, h = (v * S for v in rect)
    r *= S
    shadow(img, x, y, w, h, r, 4 * S, 170, 2 * S)
    face = scratches(metal(w, h, base), int(7 * worn * w * h / 60000), 46)
    edge = ramp(w, h, (128, 129, 132), (26, 26, 28))
    edge.putalpha(rounded(w, h, r))
    img.alpha_composite(edge, (x, y))
    face = face.crop((0, 0, w - 2 * S, h - 2 * S))
    face.putalpha(rounded(w - 2 * S, h - 2 * S, r - S))
    img.alpha_composite(face, (x + S, y + S))
    wear(img, x, y, w, h, r, worn)


def screen(img, rect, lit=False, r=4):
    """A display behind glass, sunk into the panel."""
    x, y, w, h = (v * S for v in rect)
    r *= S
    rim = ramp(w + 4 * S, h + 4 * S, (16, 16, 17), (104, 105, 108))
    rim.putalpha(rounded(w + 4 * S, h + 4 * S, r + 2 * S))
    img.alpha_composite(rim, (x - 2 * S, y - 2 * S))
    glass = ramp(w, h, (246, 246, 240), (214, 214, 208)) if lit else ramp(w, h, (5, 5, 6), (15, 15, 17))
    d = ImageDraw.Draw(glass)
    for row in range(0, h, 2 * S):      # the lines of the display
        d.line([(0, row), (w, row)], fill=(226, 226, 220, 255) if lit else (3, 3, 4, 255))
    glass.putalpha(rounded(w, h, r))
    img.alpha_composite(glass, (x, y))


def words(img, text, size, x, y, colour=PRINT, weight="SemiBold", anchor="mm", spacing=0, worn=True):
    """Printed on the metal: a little rubbed off."""
    layer = Image.new("L", img.size, 0)
    d = ImageDraw.Draw(layer)
    f = font(size, weight)
    if spacing:
        total = sum(d.textlength(c, font=f) + spacing * S for c in text) - spacing * S
        px = x * S - (total / 2 if anchor[0] == "m" else total if anchor[0] == "r" else 0)
        for c in text:
            d.text((px, y * S), c, font=f, fill=255, anchor="l" + anchor[1])
            px += d.textlength(c, font=f) + spacing * S
    else:
        d.text((x * S, y * S), text, font=f, fill=255, anchor=anchor)
    if worn:
        rub = noise(img.size[0], img.size[1], 3, 3, 120).point(lambda v: min(255, 175 + v))
        layer = ImageChops.multiply(layer, rub)
    ink = Image.new("RGBA", img.size, colour + (255,))
    ink.putalpha(layer)
    img.alpha_composite(ink)


def screw(img, cx, cy, radius):
    cx, cy, r = cx * S, cy * S, radius * S
    shadow(img, int(cx - r), int(cy - r), int(2 * r), int(2 * r), int(r), 2 * S, 220, S)
    n = int(2 * r)
    head = shade(ramp(n, n, (178, 178, 180), (84, 84, 87)), noise(n, n, 3, 3, 26), 0.8)
    head.putalpha(rounded(n, n, n // 2))
    img.alpha_composite(head, (int(cx - r), int(cy - r)))
    d = ImageDraw.Draw(img)
    turn = R.uniform(0, math.pi)
    points = [(cx + 0.55 * r * math.cos(turn + i * math.pi / 3), cy + 0.55 * r * math.sin(turn + i * math.pi / 3)) for i in range(6)]
    d.polygon(points, fill=(20, 20, 21, 255))
    d.line(points[:3], fill=(8, 8, 8, 255), width=S)
    if radius > 7:                                  # paint chipped where the washer sat
        for _ in range(9):
            a = R.uniform(0, 2 * math.pi)
            q = r * R.uniform(1.03, 1.16)
            c = R.randint(120, 170)
            d.ellipse([cx + q * math.cos(a) - S, cy + q * math.sin(a) - S * 0.7, cx + q * math.cos(a) + S, cy + q * math.sin(a) + S * 0.7], fill=(c, c, c, 150))


def groove(img, x, y, w):
    """The slit a fader runs in."""
    x, y, w, h = x * S, y * S, w * S, 5 * S
    slit = ramp(w, h, (4, 4, 5), (92, 93, 96))
    slit.putalpha(rounded(w, h, h // 2))
    img.alpha_composite(slit, (x, y - h // 2))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([x + S, y - h // 2 + S, x + w - S, y + h // 2 - S], S, fill=BLACK + (255,))


def marks(img, x, y, w, n=11):
    d = ImageDraw.Draw(img)
    for i in range(n):
        px = (x + w * i / (n - 1)) * S
        d.line([(px, y * S), (px, (y + (6 if i % 5 == 0 else 3)) * S)], fill=DIM + (190,), width=S)


def blank(w, h):
    return Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))


def save(img, name):
    img.resize((img.size[0] // S, img.size[1] // S), Image.LANCZOS).save(os.path.join(OUT, name), optimize=True)


def cap(name, w, h, caption, lit, arrow=None, size=22):
    """A rubber key. Lit from behind when it is on."""
    img = blank(w, h)
    x, y, kw, kh = 3, 3, w - 6, h - 7
    shadow(img, x * S, y * S, kw * S, kh * S, 6 * S, 2 * S, 210, 2 * S)
    if lit:
        glow = Image.new("RGBA", img.size, (255, 255, 250, 255))
        g = Image.new("L", img.size, 0)
        g.paste(rounded(kw * S, kh * S, 6 * S).point(lambda v: v * 150 // 255), (x * S, y * S))
        glow.putalpha(g.filter(ImageFilter.GaussianBlur(2 * S)))
        img.alpha_composite(glow)
    rim = ramp(kw * S, kh * S, (250, 250, 246) if lit else (112, 113, 116), (150, 150, 146) if lit else (14, 14, 15))
    rim.putalpha(rounded(kw * S, kh * S, 6 * S))
    img.alpha_composite(rim, (x * S, y * S))
    face = ramp((kw - 3) * S, (kh - 3) * S, (244, 244, 238) if lit else (52, 53, 55), (216, 216, 210) if lit else (36, 37, 39))
    face = shade(face, noise(face.size[0], face.size[1], 2, 2, 12), 0.3)
    if not lit:
        face = scratches(face, 3, 16, 40)
    face.putalpha(rounded((kw - 3) * S, (kh - 3) * S, 5 * S))
    img.alpha_composite(face, (int((x + 1.5) * S), int((y + 1.5) * S)))
    ink = (24, 24, 26) if lit else (236, 236, 230)
    cx, cy = w / 2, h / 2 - 1
    if arrow:
        d = ImageDraw.Draw(img)
        f = font(size, "Bold")
        tw = d.textlength(caption, font=f) / S
        way = -1 if arrow == "left" else 1
        tip = cx + way * (tw / 2 + 22)
        d.polygon([(tip * S, cy * S), ((tip - way * 15) * S, (cy - 9) * S), ((tip - way * 15) * S, (cy + 9) * S)], fill=ink + (255,))
    words(img, caption, size, cx, cy, ink, "Bold", worn=not lit)
    save(img, name)


def fader_cap(name, w, h, cap_h):
    """h: height of the control. The cap sits at its lower end, everything above stays clear."""
    img = blank(w, h)
    y, kw, kh = h - cap_h, w - 6, cap_h - 5
    shadow(img, 3 * S, y * S, kw * S, kh * S, 3 * S, 2 * S, 230, 2 * S)
    body = ramp(kh * S, kw * S, (92, 93, 96), (30, 30, 32)).rotate(90, expand=True)
    body.putalpha(rounded(kw * S, kh * S, 3 * S))
    img.alpha_composite(body, (3 * S, y * S))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([3 * S, y * S, (3 + kw) * S, (y + kh) * S], 3 * S, outline=(146, 147, 150, 255), width=S)
    d.rectangle([(w / 2 - 1.5) * S, (y + 2) * S, (w / 2 + 1.5) * S, (y + kh - 2) * S], fill=(250, 250, 245, 255))
    save(img, name)


def knob_strip(name, size, frames, dots, body, ring):
    """Rotary control with a ring of lamps, one frame below the other."""
    k = 3
    n = size * k
    c = n / 2
    still = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    s = Image.new("L", (n, n), 0)
    ImageDraw.Draw(s).ellipse([c - body * k, c - body * k + 5 * k, c + body * k, c + body * k + 5 * k], fill=235)
    dark = Image.new("RGBA", (n, n), (0, 0, 0, 255))
    dark.putalpha(s.filter(ImageFilter.GaussianBlur(3 * k)))
    still.alpha_composite(dark)
    d = ImageDraw.Draw(still)
    grip = 40 if body > 25 else 24
    outline = []
    for i in range(grip * 8):
        a = 2 * math.pi * i / (grip * 8)
        q = body * k * (1.0 if (i // 4) % 2 else 0.955)
        outline.append((c + q * math.cos(a), c + q * math.sin(a)))
    skirt = ramp(n, n, (98, 99, 102), (14, 14, 15))
    m = Image.new("L", (n, n), 0)
    ImageDraw.Draw(m).polygon(outline, fill=255)
    skirt.putalpha(m)
    still.alpha_composite(skirt)
    t = int(2 * body * k * 0.8)
    top = shade(ramp(t, t, (104, 105, 108), (42, 43, 45)), noise(t, t, 2, 2, 14), 0.4)
    top.putalpha(rounded(t, t, t // 2))
    still.alpha_composite(top, (int(c - t / 2), int(c - t / 2)))
    d.ellipse([c - t / 2, c - t / 2, c + t / 2, c + t / 2], outline=(150, 151, 154, 255), width=k // 2 + 1)
    out = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    lamp = 2.6 if body > 25 else 1.7
    for f in range(frames):
        v = f / (frames - 1)
        img = still.copy()
        d = ImageDraw.Draw(img)
        glow = Image.new("RGBA", (n, n), (255, 255, 250, 0))
        gd = ImageDraw.Draw(glow)
        for i in range(dots):
            a = math.radians(135 + 270 * i / (dots - 1))
            x, y = c + ring * k * math.cos(a), c + ring * k * math.sin(a)
            on = 1.0 if i == 0 else max(0.0, min(1.0, v * (dots - 1) - i + 1))
            if on > 0:
                gd.ellipse([x - 2 * lamp * k, y - 2 * lamp * k, x + 2 * lamp * k, y + 2 * lamp * k], fill=(255, 255, 250, int(90 * on)))
            g = int(26 + 229 * on)
            d.ellipse([x - lamp * k, y - lamp * k, x + lamp * k, y + lamp * k], fill=(g, g, min(255, g), 255))
        img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(1.6 * k)))
        d = ImageDraw.Draw(img)
        a = math.radians(135 + 270 * v)
        d.line([(c + body * k * 0.30 * math.cos(a), c + body * k * 0.30 * math.sin(a)), (c + body * k * 0.90 * math.cos(a), c + body * k * 0.90 * math.sin(a))],
               fill=(250, 250, 245, 255), width=int((4 if body > 25 else 3) * k))
        out.paste(img.resize((size, size), Image.LANCZOS), (0, size * f))
    out.save(os.path.join(OUT, name), optimize=True)


def faceplate():
    w, h = L.SIZE
    img = scratches(metal(w * S, h * S, (56, 58, 62), 4), 34, 150, 60)
    return img


def control(img, rect):
    """Plate of one control, with room for the knob on the left and its value display on the right."""
    plate(img, rect, (68, 70, 74), 0.8)
    x, y, _, h = rect
    vx, vy, vw, vh = L.value(h)
    screen(img, (x + vx, y + vy, vw, vh))


def chain():
    img = faceplate()
    for x in (24, 1256):
        screw(img, x, 22, 11)
    if os.path.exists(os.path.join(OUT, "nocolorsleft-logo.png")):     # not under the GPL, see LICENSE-EXCEPTIONS.md
        logo = Image.open(os.path.join(OUT, "nocolorsleft-logo.png")).convert("RGBA")
        lh = 28 * S
        logo = logo.resize((round(logo.size[0] * lh / logo.size[1]), lh), Image.LANCZOS)
        glow = Image.new("RGBA", img.size, (255, 255, 250, 0))
        a = Image.new("L", img.size, 0)
        a.paste(logo.getchannel("A").point(lambda v: v * 110 // 255), (50 * S, 9 * S))
        glow.putalpha(a.filter(ImageFilter.GaussianBlur(3 * S)))
        img.alpha_composite(glow)
        img.alpha_composite(logo, (50 * S, 9 * S))
    words(img, NAME.upper(), 24, 1232, 21, PRINT, "Bold", "rm", 4)
    words(img, "8-SLOT EFFECT RACK", 18, 1058, 22, DIM, "Regular", "rm", 1)
    for p in range(8):
        x, y, w, h = L.slot(p)
        plate(img, (x, y, w, h))
        words(img, str(p + 1), 24, x + 23, y + 24, PRINT, "Bold")
        sx, sy, sw, sh = L.SCREEN
        screen(img, (x + sx, y + sy, sw, sh))
        fx, fy, fw, fh = L.FADER
        groove(img, x + fx, y + fy + fh - 18, fw)
        words(img, "DRY/WET", 16.5, x + fx, y + 57, PRINT, "SemiBold", "lm")
    x, y, w, h = L.LEVEL
    plate(img, L.LEVEL, (68, 70, 74), 0.7)
    words(img, "LEVEL", 18, x + 12, y + h // 2, PRINT, "SemiBold", "lm")
    fx, fy, fw, fh = L.LEVEL_FADER
    groove(img, fx, fy + fh // 2, fw)
    screen(img, (1176, y + 8, 76, h - 16))
    screen(img, (L.NAME[0] + 2, L.NAME[1] + 4, L.NAME[2] - 4, L.NAME[3] - 8))
    for x, y, w, h in L.CROSS:
        screen(img, (x + 62, y + 9, w - 64, h - 18))
    for n in range(8):
        control(img, L.small(n))
    save(img, "chain.png")


def controls():
    img = faceplate()
    screen(img, L.HEAD)
    for n in range(16):
        control(img, L.large(n))
    save(img, "controls.png")


def master():
    img = faceplate()
    screen(img, L.SPECTRUM)
    x, y, w, h = L.BARS
    d = ImageDraw.Draw(img)
    for c in range(L.COLUMNS):
        lamps(d, x + w * c // L.COLUMNS, y, (40, 40, 42))
    for f in (20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000):
        px = min(max(L.hertz(f), 52), 1226)
        words(img, "%dk" % (f // 1000) if f >= 1000 else str(f), 17, px, y + h + 14, DIM, "SemiBold", worn=False)
    for p in range(8):
        plate(img, L.strip(p))
        sx, sy, sw, sh = L.STRIP_SCREEN
        px, py, _, _ = L.strip(p)
        screen(img, (px + sx, py + sy, sw, sh))
        words(img, str(p + 1), 18, px + sx + 11, py + sy + sh // 2, DIM, "Bold", worn=False)
    save(img, "master.png")


def lamps(d, x, y, colour):
    for r in range(10):
        d.rounded_rectangle([(x + 2) * S, (y + 16 * r + 2) * S, (x + 17) * S, (y + 16 * r + 13) * S], S, fill=colour + (255,))


def master_parts():
    img = blank(20, L.BARS[3])
    d = ImageDraw.Draw(img)
    for r in range(10):         # brighter towards the bottom, as on a level display
        g = 176 + 8 * r
        d.rounded_rectangle([2 * S, (16 * r + 2) * S, 17 * S, (16 * r + 13) * S], S, fill=(g, g, g - 4, 255))
    save(img, "lamps.png")
    h = L.BARS[3] + 8
    img = blank(L.LINE, h)      # marks a crossover: dark gap with a white line
    d = ImageDraw.Draw(img)
    d.rectangle([(L.LINE / 2 - 6) * S, 0, (L.LINE / 2 + 6) * S, h * S], fill=(8, 8, 9, 255))
    d.rectangle([(L.LINE / 2 - 1.5) * S, 0, (L.LINE / 2 + 1.5) * S, h * S], fill=(255, 255, 250, 255))
    save(img, "line.png")
    img = blank(L.LINE, h // 2)
    shadow(img, 4 * S, 16 * S, (L.LINE - 8) * S, 50 * S, 5 * S, 2 * S, 230, S)
    body = ramp((L.LINE - 8) * S, 50 * S, (132, 133, 136), (44, 45, 47))
    body.putalpha(rounded((L.LINE - 8) * S, 50 * S, 5 * S))
    img.alpha_composite(body, (4 * S, 16 * S))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([4 * S, 16 * S, (L.LINE - 4) * S, 66 * S], 5 * S, outline=(190, 190, 190, 255), width=S)
    for k in (-7, 0, 7):
        d.rectangle([(L.LINE / 2 + k - 1) * S, 26 * S, (L.LINE / 2 + k + 1) * S, 56 * S], fill=(250, 250, 245, 255))
    save(img, "grip.png")
    x, y, w, h = L.strip(0)
    img = blank(w, h)
    plate(img, (0, 0, w, h), (64, 66, 70), 1.3)
    for sx in (14, w - 14):
        for sy in (14, h - 14):
            screw(img, sx, sy, 6)
    d = ImageDraw.Draw(img)
    for v in range(9):
        d.rounded_rectangle([34 * S, (104 + 16 * v) * S, (w - 34) * S, (110 + 16 * v) * S], 3 * S, fill=(10, 10, 11, 255), outline=(94, 95, 98, 255), width=S // 2)
    save(img, "blank_strip.png")
    for caption, _, _ in L.BANDS:
        for lit in (True, False):
            cap("strip_%s_%s.png" % (caption.lower(), "on" if lit else "off"), L.strip_key(0)[2], L.strip_key(0)[3], caption, lit)
        if caption != "FULL":   # small lit sign on CHAIN
            img = blank(54, 24)
            screen(img, (2, 2, 50, 20), True, 3)
            words(img, caption, 16, 27, 11.5, (22, 22, 24), "Bold", worn=False)
            save(img, "sign_%s.png" % caption.lower())


def effect_list():
    img = faceplate()
    screen(img, L.LIST_HEAD, True)
    screen(img, L.LIST)
    d = ImageDraw.Draw(img)
    for i in range(12):
        x, y, w, h = L.row(i)
        if i % 6:
            d.line([((x + 8) * S, (y - 1) * S), ((x + w - 8) * S, (y - 1) * S)], fill=(52, 52, 54, 255), width=S)
    d.line([(640 * S, 100 * S), (640 * S, 524 * S)], fill=(52, 52, 54, 255), width=S)
    save(img, "list.png")


def own():
    img = faceplate()
    for x in (30, 1250):
        for y in (30, 598):
            screw(img, x, y, 12)
    screen(img, (120, 170, 1040, 260))
    save(img, "own.png")


def parts():
    x, y, w, h = L.slot(0)
    for i in range(2):          # a place without an effect is closed with a blank panel
        img = blank(w, h)
        plate(img, (0, 0, w, h), (64, 66, 70), 1.3)
        for sx in (14, w - 14):
            for sy in (14, h - 14):
                screw(img, sx, sy, 6)
        d = ImageDraw.Draw(img)
        for v in range(12):
            vx = (w / 2 - 99 + 18 * v) * S
            d.rounded_rectangle([vx, 66 * S, vx + 7 * S, 92 * S], 3 * S, fill=(10, 10, 11, 255), outline=(94, 95, 98, 255), width=S // 2)
        save(img, "blank%d.png" % i)
    img = blank(w, h)           # light around the chosen module
    m = Image.new("L", img.size, 0)
    ImageDraw.Draw(m).rounded_rectangle([S, S, (w - 1) * S, (h - 1) * S], 5 * S, outline=255, width=3 * S)
    glow = Image.new("RGBA", img.size, (255, 255, 250, 255))
    glow.putalpha(ImageChops.lighter(m, m.filter(ImageFilter.GaussianBlur(3 * S)).point(lambda v: min(255, v))))
    save(glow, "chosen.png")
    sx, sy, sw, sh = L.SCREEN
    img = blank(sw + 4, sh + 4)
    screen(img, (2, 2, sw, sh), True)
    save(img, "screen_lit.png")
    nx, ny, nw, nh = L.NAME
    img = blank(nw, nh)
    screen(img, (2, 4, nw - 4, nh - 8), True)
    save(img, "message.png")
    cap("on.png", L.POWER[2], L.POWER[3], "ON", True)
    cap("off.png", L.POWER[2], L.POWER[3], "OFF", False)
    for n, (caption, arrow) in enumerate(L.KEYS):
        cap("key%d.png" % n, L.key(n)[2], L.key(n)[3], caption, False, arrow)
    for caption, _, bw in L.BANDS:
        for lit in (True, False):
            cap("band_%s_%s.png" % (caption.lower(), "on" if lit else "off"), bw, L.BAND_H, caption, lit)
    cap("cancel.png", L.CANCEL[2], L.CANCEL[3], "CANCEL", False, size=25)
    cap("prev.png", L.PREV[2], L.PREV[3], "PREVIOUS", False, "left", 25)
    cap("next.png", L.NEXT[2], L.NEXT[3], "NEXT", False, "right", 25)
    fader_cap("fader.png", 28, L.FADER[3], 36)
    fader_cap("fader_level.png", 26, L.LEVEL_FADER[3], 46)
    knob_strip("knob.png", L.KNOB, L.FRAMES, 21, 32, 45)
    knob_strip("knob_small.png", L.CROSS_KNOB, L.CROSS_FRAMES, 13, 18, 25)


os.makedirs(OUT, exist_ok=True)
parts()
chain()
controls()
effect_list()
own()
master_parts()
master()
print("art/ written")
