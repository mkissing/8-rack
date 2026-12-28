#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
"""Writes the rack's touch screen into skins/. The pictures come from art/ (see make_art.py), their places from layout.py.

Usage: make_skin.py [<effect folder> ...]
Each effect folder is an installed effect whose own screen is taken over for the page EFFECT. That is the maker's
artwork: only for use on the device it came from, never commit or pass on the result (skins/ is ignored by git).
add_screens.py does the same for an installed rack.
"""
import json, math, os, re, shutil, sys
import layout as L
try:
    from PIL import Image
except ImportError:     # then long film strips are copied as they are
    Image = None

HERE = os.path.dirname(os.path.abspath(__file__))
# add_screens.py sets these before it runs this file
EFFECTS = globals().get("EFFECTS", sys.argv[1:])
TARGET = globals().get("TARGET", HERE)              # skins/ and Content/ go here
BUDGET = globals().get("BUDGET")                    # bytes of decoded pictures; None: an effect that does not fit is an error
OUT, CONTENT = os.path.join(TARGET, "skins"), os.path.join(TARGET, "Content")

# Same numbers as in Plugin.cpp
GUARD, VIEW, SELECT, LEVEL, MESSAGE, COUNT, SKIN, ITEMS = range(8)
ON, MIX, FILL, PICK = 8, 16, 24, 32
BROWSE, CANCEL, FORWARD, BACK, REMOVE, PREV, NEXT = range(44, 51)
DIRECT, NAMES, DIRECTS, SKINS, BAND, CROSS, ALIAS, ALIASES, USE, SHORT = 51, 179, 128, 64, 307, 315, 317, 128, 445, 448
WHITE, SOFT, INK, DARK, OFF = "fff2f2ec", "ffaeaeaa", "ff161618", "ff2f3033", "ff8a8a88"

defs, items, tid = [], [], 0


def bounds(x, y, w, h, when=(), focus="No"):
    b = {"version": 2 if when else 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show",
         "whenVisible": "Always", "boundsType": "Absolute", "bounds": "%d %d %d %d" % (x, y, w, h)}
    if when:
        b["additionalInvalidatingHandles"] = list(when)
    return b


def entry(kind, data, handle, *place, **more):
    global tid
    tid += 1
    items.append({"version": 2, "componentData": {"version": 1, "name": "item%d" % tid, "type": kind, "data": data},
                  "handle remapping": {"version": 1, "map": [{"key": "Data", "value": "Parameter %d" % handle}]},
                  "bounds": bounds(*place, **more)})


def component(colour, children):
    fill = {"version": 1, "colour": colour, "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": fill, "unfocussed": fill},
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": children}


def picture(name, x, y, w, h, when=()):
    entry("Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": name}, GUARD, x, y, w, h, when)


def text(what, size, colour, x, y, w, h, param=GUARD, when=(), align="horizontallyCentred", style="SemiBold"):
    data = {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": style, "height": float(size)},
                                        "colour": colour, "justification": align + " verticallyCentred", "case": "Original"},
            "type": "Value" if what is None else "Text", "handleName": "Data"}
    if what is not None:
        data["text"] = what
    entry("Label", data, param, x, y, w, h, when)


def key(param, on, off, x, y, w, h, when=(), index=1, group=1):
    entry("Button", {"version": 2, "onImage": on + ".png", "offImage": off + ".png", "buttonId": index, "numButtonsInGroup": group,
                     "handleName": "Data", "gestureBehaviour": "Instant"}, param, x, y, w, h, when)


def tap(param, x, y, w, h, when=(), index=1, group=1):
    key(param, "hit_area", "hit_area", x, y, w, h, when, index, group)


def turned(kind, data, param, x, y, w, h, when):
    """A control that brings the Q-Links to itself when it is touched, and the data wheel: that turns what has the focus."""
    global items
    name = "touch %s %s %d %d" % (kind, data.get("thumbImage") or data.get("filmStrip"), w, h)
    if all(d["key"] != name for d in defs):
        outside, items = items, []
        entry(kind, data, GUARD, 0, 0, w, h)
        if data.get("thumbImage") != "line.png":      # its area is the whole display, the grip has the ring
            entry("Focus", {"version": 1, "backgroundColour": "0", "outlineColour": WHITE, "backgroundInset": 0.0, "outlineThickness": 2.0}, GUARD, 0, 0, w, h)
            items[1]["bounds"]["whenVisible"] = "WhenFocussed"
        for item in items:
            item["handle remapping"]["map"] = []
        inside = component("0", items)
        inside["actions"] = [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}]
        defs.append({"key": name, "value": inside})
        items = outside
    entry(name, {"version": 1, "handleName": "Data"}, param, x, y, w, h, when, focus="Yes")


def fader(param, thumb, x, y, w, h, when=()):
    turned("Slider", {"version": 2, "sliderType": "TrackAndThumb", "direction": "Horizontal", "thumbImage": thumb + ".png", "handleName": "Data"},
           param, x, y, w, h, when)


def rotary(param, strip, frames, x, y, size, when=()):
    turned("Knob", {"version": 3, "knobType": "FilmStrip", "filmStrip": strip + ".png", "numFrames": frames, "invert": False,
                   "dragOrientation": "Vertical", "handleName": "Data"}, param, x, y, size, size, when)


def at(param, index, count):
    return "IndexedEnabling/%d/%d/Parameter %d" % (index, count, param)


def span(param, first, last, count):
    if first == last:       # the MPC hides a range of a single step, the preview tool does not
        return at(param, first, count)
    return "RangedEnabling/%d/%d/%d/Parameter %d" % (first, last, count, param)


def has(i):     # the effect has a parameter i
    return span(COUNT, i + 1, DIRECTS, DIRECTS + 1)


def knob(i, x, y, w, h, when=()):
    when = list(when) + [has(i)]
    vx, vy, vw, vh = L.value(h)
    rotary(DIRECT + i, "knob", L.FRAMES, x + 6, y + (h - L.KNOB) // 2, L.KNOB, when)
    text(None, 26, WHITE, x + vx, y + 8, vw, vy - 12, NAMES + i, when, "left")
    text(None, 29, WHITE, x + vx + 8, y + vy, vw - 16, vh, DIRECT + i, when, "right")


def heading(x, y, h, size, when=(), width=700):    # the selected slot and its effect
    for p in range(8):
        here = list(when) + [at(SELECT, p, 8)]
        text(str(p + 1), size, WHITE, x, y, size, h, when=here, align="left", style="Bold")
        text(None, size, WHITE, x + size, y, width, h, FILL + p, here, "left")


tabs, links = [], []


def finish(name, key, sub, qlinks, rows):
    global items
    tabs.append({"version": 1, "tabName": name, "fnKeyIndex": key, "fnKeySubIndex": sub, "componentDefinition": component(DARK, items), "qlinkBoundsData": rows})
    full = {"Q-Link %d" % n: -1 for n in range(1, 17)}
    for i, p in enumerate(qlinks):      # rows from top to bottom are Q-Links 13-16, 9-12, 5-8, 1-4
        full["Q-Link %d" % (13 + i % 4 - 4 * (i // 4))] = p
    links.append({"Tab": key + 1, "SubTab": sub + 1, "Bank Direction": "RowTopDown", "Q-Links": full})
    items = []


# ----- CHAIN: the chain, and in its place the list of effects
CHAIN, LIST = at(VIEW, 0, 2), at(VIEW, 1, 2)
page = (0, 0) + L.SIZE
picture("chain.png", *page, [CHAIN])
for p in range(8):
    x, y, w, h = L.slot(p)
    used, empty = [CHAIN, span(FILL + p, 1, 2, 4)], [CHAIN, at(FILL + p, 0, 4)]
    sx, sy, sw, sh = L.SCREEN
    picture("blank%d.png" % (p % 2), x, y, w, h, empty)
    text(str(p + 1), 28, SOFT, x + 32, y + 14, 26, 36, when=empty, style="Bold")
    text(None, 25, WHITE, x + 62, y + 14, 200, 36, FILL + p, empty, "left")
    picture("screen_lit.png", x + sx - 2, y + sy - 2, sw + 4, sh + 4, [CHAIN, at(SELECT, p, 8), span(FILL + p, 1, 3, 4)])
    text(None, 24, INK, x + sx + 8, y + sy, sw - 10, sh, FILL + p, [CHAIN, at(SELECT, p, 8), span(FILL + p, 1, 3, 4)], "left", "Bold")
    for first, last in ((0, p - 1), (p + 1, 7)):
        if first <= last:
            text(None, 24, WHITE, x + sx + 8, y + sy, sw - 10, sh, FILL + p, [CHAIN, span(SELECT, first, last, 8), span(FILL + p, 1, 3, 4)], "left")
    fx, fy, fw, fh = L.FADER
    for i, name in enumerate(("low", "mid", "high")):
        picture("sign_%s.png" % name, x + 178, y + 46, 54, 24, used + [at(BAND + p, i + 1, 4)])
    text(None, 24, WHITE, x + 232, y + 44, 61, 27, MIX + p, used, "right")
    picture("chosen.png", x, y, w, h, [CHAIN, at(SELECT, p, 8)])
    tap(SELECT, x, y, w, 46, [CHAIN], p, 8)
    tap(SELECT, x, y + 46, w, h - 46, empty, p, 8)
    # Tapping what is selected already changes no value, so the plugin would never hear of it: slot 1 after the start.
    tap(BROWSE, x, y, w, h, empty + [at(SELECT, p, 8)])
    px, py, pw, ph = L.POWER
    key(ON + p, "on", "off", x + px, y + py, pw, ph, used)
    fader(MIX + p, "fader", x + fx, y + fy, fw, fh, used)
for n, param in enumerate((BROWSE, FORWARD, BACK, REMOVE)):
    key(param, "key%d" % n, "key%d" % n, *L.key(n), [CHAIN])
fader(LEVEL, "fader_level", *L.LEVEL_FADER, [CHAIN, has(0)])
text(None, 22, WHITE, 1177, L.LEVEL[1], 74, L.LEVEL[3], LEVEL, [CHAIN, has(0)])

# The selected effect, and the band it works on. A message takes the place of the name.
x, y, w, h = L.NAME
heading(x + 14, y, h, 27, [CHAIN, at(MESSAGE, 0, 5)], w - 50)
picture("message.png", x, y, w, h, [CHAIN, span(MESSAGE, 1, 4, 5)])
for i, line in enumerate(("CAN'T LOAD THIS EFFECT. Pick another.", "EFFECT MISSING. Its settings are kept.", "NO EFFECTS FOUND on the drives.",
                          "BLOCKED. It crashed the MPC before.")):
    text(line, 24, INK, x + 12, y, w - 18, h, when=[CHAIN, at(MESSAGE, i + 1, 5)], align="left", style="Bold")
for i, (caption, bx, bw) in enumerate(L.BANDS):
    names = ["band_%s_%s" % (caption.lower(), state) for state in ("on", "off")]
    picture(names[1] + ".png", bx, L.BAND_Y, bw, L.BAND_H, [CHAIN])
    for p in range(8):
        key(BAND + p, *names, bx, L.BAND_Y, bw, L.BAND_H, [CHAIN, at(SELECT, p, 8), span(FILL + p, 1, 2, 4)], i, 4)
for i, (x, y, w, h) in enumerate(L.CROSS):
    rotary(CROSS + i, "knob_small", L.CROSS_FRAMES, x + 1, y + 1, L.CROSS_KNOB, [CHAIN])
    text(None, 23, WHITE, x + 62, y + 9, w - 64, h - 18, CROSS + i, [CHAIN])
for i in range(8):
    knob(i, *L.small(i), [CHAIN])

# The Q-Links stay with the page, so the plugin locks them while the list is open. On the Live III hideQLinkBounds does
# not hide their frame here, and a page of its own for the list (0.9.2) could not be opened by tapping an empty slot.
chain_items, items = items, []
picture("list.png", *page)
for p in range(8):
    x, y, w, h = L.LIST_HEAD
    text("SELECT AN EFFECT FOR SLOT %d" % (p + 1), 36, INK, x + 20, y, w - 40, h, when=[at(SELECT, p, 8)], align="left", style="Bold")
key(CANCEL, "cancel", "cancel", *L.CANCEL)
for i in range(12):
    (x, y, w, h), there = L.row(i), [span(ITEMS, i + 1, 12, 13)]
    text(None, 34, WHITE, x + 16, y, w - 30, h, PICK + i, there, "left")
    tap(PICK + i, x, y, w, h, there)
key(PREV, "prev", "prev", *L.PREV)
text(None, 30, WHITE, *L.PAGE, ITEMS)
key(NEXT, "next", "next", *L.NEXT)
defs.append({"key": "effect list", "value": dict(component("0", items), version=4, repeats=1, hideQLinkBounds=True)})
items = chain_items
entry("effect list", {"version": 1, "handleName": "Data"}, GUARD, *page, [LIST])
finish("CHAIN", 0, 0, [DIRECT + i for i in range(8)] + [MIX + p for p in range(8)],
       ["14 %d 1252 121" % (387 + 119 * r) for r in range(2)] + ["14 %d 1252 112" % (41 + 112 * r) for r in range(2)])

# ----- EFFECT: the effect's own screen, where one was taken over
shutil.rmtree(OUT, ignore_errors=True)
os.makedirs(OUT)
own = []        # (folder name, [component names], [parameters that have an alias])
choices = []    # replacementStrings of the aliases
# A list of choices belongs to a parameter of the rack for good, but knob 5 is something else in every effect. So
# parameters with choices get one of their own, an alias. The plugin keeps it in step with the effect.


def adopt(folder, number):
    """Copies the effect's pages with new names, new picture paths and its parameters moved to the direct ones."""
    source = os.path.join(folder, "Plugin Skins")
    with open(os.path.join(source, "TUI.json"), encoding="utf-8-sig") as f:
        page = json.load(f)["pageData"]
    if re.search(r'"type"\s*:\s*"Name"', json.dumps(page)):
        raise SystemExit("shows parameter names, not supported: " + folder)
    if page["componentDefinitions"].get("importFiles"):
        raise SystemExit("imports other files, not supported: " + folder)
    prefix, pictures = "fx%d " % number, "fx%d/" % number
    local = page["componentDefinitions"]["localComponentDefinitions"]
    known = {d["key"] for d in local}

    named = page.get("replacementStrings") or []
    aliased = [int(c["key"].split()[1]) for c in named]
    first = ALIAS + len(choices)
    if len(set(aliased)) != len(aliased) or len(choices) + len(aliased) > ALIASES:
        raise SystemExit("too many parameters with choices: " + folder)
    choices.extend({"key": "Parameter %d" % (first + i), "value": c["value"]} for i, c in enumerate(named))

    def moved(found):
        n = int(found.group(1))
        if n in aliased:
            return "Parameter %d" % (first + aliased.index(n))
        if n >= DIRECTS:
            raise SystemExit("uses parameter %d, not reachable: %s" % (n, folder))
        return "Parameter %d" % (DIRECT + n)

    def inside(name):   # a path must not lead out of the effect's folder
        if os.path.isabs(name) or ".." in re.split(r"[/\\]", name):
            raise SystemExit("picture outside its folder, not supported: " + folder)

    def thin(value):    # long film strips: the MPC keeps them all in memory, 32 to 64 positions are enough here
        name = "filmStrip" if "filmStrip" in value else "image"
        inside(value[name])
        frames, path = int(value["numFrames"]), os.path.join(source, value[name])
        if Image is None or frames < 64 or not os.path.exists(path):
            return convert({k: v for k, v in value.items()}, None)
        strip = Image.open(path).convert("RGBA")
        tall, count = strip.height // frames, frames // (frames // 32) - 1 | 1     # odd: the middle stays the middle
        target = os.path.join(OUT, pictures, value[name])
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if not os.path.exists(target):
            out = Image.new("RGBA", (strip.width, tall * count))
            for i in range(count):
                at_frame = round(i * (frames - 1) / (count - 1))
                out.paste(strip.crop((0, at_frame * tall, strip.width, (at_frame + 1) * tall)), (0, i * tall))
            out.save(target)
        return {k: count if k == "numFrames" else pictures + v if k == name else convert(v, k) for k, v in value.items()}

    def convert(value, key=""):
        if isinstance(value, dict):
            if key is not None and value.get("numFrames") and (value.get("filmStrip") or value.get("image")):
                return thin(value)
            return {k: convert(v, k) for k, v in value.items()}
        if isinstance(value, list):
            return [convert(v) for v in value]
        if not isinstance(value, str):
            return value
        if key in ("type", "additionalData") and value in known:
            return prefix + value
        if value.lower().endswith((".png", ".jpg", ".svg")):
            inside(value)
            os.makedirs(os.path.dirname(os.path.join(OUT, pictures, value)), exist_ok=True)
            shutil.copyfile(os.path.join(source, value), os.path.join(OUT, pictures, value))
            return pictures + value
        if "PageIndex" in value:
            raise SystemExit("uses PageIndex, not supported: " + folder)
        return re.sub(r"Parameter (\d+)", moved, value)

    for d in local:
        defs.append({"key": prefix + d["key"], "value": convert(d["value"])})
    names = []
    for n, tab in enumerate(page["tabs"]):
        names.append("%spage %d" % (prefix, n))
        defs.append({"key": names[-1], "value": convert(tab["componentDefinition"])})
    own.append((os.path.basename(folder.rstrip("/")), names, aliased))


def weight(folder):      # what the MPC needs for the pictures: it keeps them decoded
    total = 0
    for path, _, files in os.walk(folder):
        for name in files:
            with open(os.path.join(path, name), "rb") as f:
                head = f.read(24)
            if head[:4] == b"\x89PNG":
                total += int.from_bytes(head[16:20], "big") * int.from_bytes(head[20:24], "big") * 4
            else:
                total += 1280 * 628 * 4     # not a PNG: assume a full page
    return total


spent = 0
for folder in EFFECTS:
    number, before = len(own) + 1, (len(defs), len(choices), len(own))
    pictures, problem = os.path.join(OUT, "fx%d" % number), None
    try:
        adopt(folder, number)
        need = weight(pictures)
        if number >= SKINS:
            problem = "too many screens"
        elif BUDGET is not None and spent + need > BUDGET:
            problem = "no memory left for its pictures (%d MB)" % (need >> 20)
    except (SystemExit, OSError, ValueError, KeyError, TypeError, IndexError) as e:
        if BUDGET is None:
            raise
        problem = str(e).split(":")[0]
    if problem:
        del defs[before[0]:], choices[before[1]:], own[before[2]:]
        shutil.rmtree(pictures, ignore_errors=True)
    else:
        spent += need
    if BUDGET is not None:
        print("  %-8s %s%s" % ("skipped" if problem else "taken", os.path.basename(folder), ": " + problem if problem else ""))


def controls(first):    # 16 parameters of the selected effect
    picture("controls.png", *page)
    x, y, w, h = L.HEAD
    heading(x + 20, y, h, 34)
    text("%d to %d" % (first + 1, first + 16), 28, SOFT, x + w - 360, y, 340, h, align="right")
    for i in range(16):
        knob(first + i, *L.large(i))
    nothing = [span(COUNT, 0, first, DIRECTS + 1) if first else at(COUNT, 0, DIRECTS + 1)]
    picture("own.png", *page, nothing)
    text("No more controls here." if first else "No effect selected. Tap a slot under CHAIN.", 34, WHITE, 160, 270, 960, 60, when=nothing, align="left")


for sub in range(max([1] + [len(names) for _, names, _ in own])):
    covered = [k + 1 for k, (_, names, _) in enumerate(own) if len(names) > sub]
    controls(16 * sub)          # an effect without a screen of its own shows its controls right here
    defs.append({"key": "controls %d" % sub, "value": component(DARK, items)})
    items = []
    bare = [k for k in range(len(own) + 1) if k not in covered]
    for k in bare:
        if k - 1 not in bare:
            last = next(n for n in range(k, len(own) + 2) if n + 1 not in bare)
            entry("controls %d" % sub, {"version": 1, "handleName": "Data"}, GUARD, *page, [span(SKIN, k, last, SKINS)], focus="Children")
    for k in covered:
        entry(own[k - 1][1][sub], {"version": 1, "handleName": "Data"}, GUARD, 0, 0, 1280, 628, [at(SKIN, k, SKINS)], focus="Children")
    finish("EFFECT", 1, sub, [DIRECT + 16 * sub + i for i in range(16)], [])

# ----- CONTROLS: every parameter, 16 at a time
for sub in range(8):
    controls(16 * sub)
    finish("CONTROLS", 2, sub, [DIRECT + 16 * sub + i for i in range(16)], ["14 %d 1252 136" % (79 + 136 * r) for r in range(4)])

# ----- MASTER: where the bands meet, for all slots, and the band of every slot
picture("master.png", *page)
x, y, w, h = L.BARS
for c in range(L.COLUMNS):      # a lamp is lit when some slot works in its band
    middle = 20.0 * 10 ** (3 * (c + 0.5) / L.COLUMNS)
    step = []                   # of the two crossovers, when they are at this lamp
    for low, high in L.CROSS_RANGE:
        step.append(math.log(middle / low) / math.log(high / low) * (L.STEPS - 1))
    under = [min(max(math.ceil(s), 0), L.STEPS) for s in step]      # first step at which the crossover is above the lamp
    lit = "lamps.png", x + w * c // L.COLUMNS, y, 20, h
    if under[0] < L.STEPS:
        picture(*lit, [at(USE, 1, 2)] + ([span(CROSS, under[0], L.STEPS - 1, L.STEPS)] if under[0] else []))
    if under[0] > 0 and under[1] < L.STEPS:
        picture(*lit, [at(USE + 1, 1, 2), span(CROSS, 0, under[0] - 1, L.STEPS)] + ([span(CROSS + 1, under[1], L.STEPS - 1, L.STEPS)] if under[1] else []))
    if under[1] > 0:
        picture(*lit, [at(USE + 2, 1, 2), span(CROSS + 1, 0, under[1] - 1, L.STEPS)])
for i, (caption, zx) in enumerate(L.ZONES):
    text(caption, 28, WHITE, zx, 20, 80, 42, align="left", style="Bold")
    text("SLOT", 23, SOFT, zx + 88, 20, 56, 42, when=[at(USE + i, 1, 2)], align="left")
    for p in range(8):          # which slots work there
        text(str(p + 1), 28, WHITE, zx + 146 + 30 * p, 20, 30, 42, when=[span(FILL + p, 1, 3, 4), at(BAND + p, i + 1, 4)], style="Bold")
for picture_name, top, tall in (("line", y - 4, h + 8), ("grip", None, (h + 8) // 2)):
    for i, (low, high) in enumerate(L.CROSS_RANGE):
        left, right = L.hertz(low) - L.LINE / 2, L.hertz(high) + L.LINE / 2
        # The ranges overlap. The upper crossover is held in the upper half, the lower one in the lower half.
        fader(CROSS + i, picture_name, round(left), top if top is not None else y - 4 + (tall if i == 0 else 0), round(right - left), tall)
for i, name in enumerate(("LOW / MID", "MID / HIGH")):
    vx, vy, vw, vh = L.VALUES[i]
    text(name, 24, SOFT, vx, vy, 120, vh, align="left")
    text(None, 30, WHITE, vx + 124, vy, 160, vh, CROSS + i, (), "left", "Bold")
for p in range(8):
    x, y, w, h = L.strip(p)
    used, empty = [span(FILL + p, 1, 2, 4)], [at(FILL + p, 0, 4)]
    sx, sy, sw, sh = L.STRIP_SCREEN
    text(None, 25, WHITE, x + sx + 22, y + sy, sw - 24, sh, SHORT + p, [span(FILL + p, 1, 3, 4)], "left")
    for i, (caption, _, _) in enumerate(L.BANDS):
        kx, ky, kw, kh = L.strip_key(i)
        key(BAND + p, *["strip_%s_%s" % (caption.lower(), state) for state in ("on", "off")], x + kx, y + ky, kw, kh, used, i, 4)
    picture("blank_strip.png", x, y, w, h, empty)
    text(str(p + 1), 30, SOFT, x, y + 40, w, 44, when=empty, style="Bold")
x, y, w, h = L.SPECTRUM
finish("MASTER", 3, 0, [CROSS, CROSS + 1, -1, -1] + [BAND + p for p in range(8)] + [CROSS, CROSS + 1, -1, -1],
       ["%d %d %d %d" % (x - 6, y - 4, w + 12, h + 6), "14 300 626 326", "641 300 625 326", "%d %d %d %d" % (x - 6, y - 4, w + 12, h + 6)])

tui = {"pageData": {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": defs},
                    "replacementStrings": [{"key": "Parameter %d" % SELECT, "value": ["Slot %d" % (p + 1) for p in range(8)]}] + [
                        {"key": "Parameter %d" % (BAND + p), "value": [caption for caption, _, _ in L.BANDS]} for p in range(8)] + choices, "info": {"version": 1, "type": "CompleteDescription"}, "tabs": tabs}}
qlinks = {"version": 4, "info": {"version": 1, "type": "CompleteDescription"}, "Screen Mode Q-Links": {"version": 4, "map": links},
          "Program Mode Q-Links": links[0]["Q-Links"]}
for name, content in (("TUI.json", tui), ("Q-Links.json", qlinks)):
    with open(os.path.join(OUT, name), "w", encoding="utf-8") as f:
        json.dump(content, f, ensure_ascii=False, separators=(",", ":"))
for name in os.listdir(os.path.join(HERE, "art")):
    if name.endswith(".png") and name != "nocolorsleft-logo.png":
        shutil.copy(os.path.join(HERE, "art", name), OUT)
os.makedirs(CONTENT, exist_ok=True)
with open(os.path.join(CONTENT, "skins.txt"), "w", encoding="utf-8") as f:
    f.write("".join("%s\t%s\n" % (name, ",".join(map(str, aliased))) for name, _, aliased in own))
print("skins/ written: %d pages, own screens of %d effects" % (len(tabs), len(own)))
