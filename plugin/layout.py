"""Where things are on the pages, shared by make_art.py (pictures) and make_skin.py (what moves on them). x, y, w, h."""
SIZE = (1280, 628)


def slot(p):        # one of the eight modules on CHAIN
    return 20 + 313 * (p % 4), 44 + 112 * (p // 4), 301, 106


SCREEN = (42, 6, 251, 36)           # inside a module: name display
POWER = (8, 48, 84, 52)             # key ON
FADER = (100, 44, 193, 60)          # dry/wet, the cap runs in the lower part
KEYS = [("SELECT EFFECT", None), ("MOVE", "left"), ("MOVE", "right"), ("REMOVE", None)]


def key(n):         # keys below the modules
    return 20 + 232 * n, 268, 224, 52


LEVEL = (948, 268, 312, 52)
LEVEL_FADER = (1022, 268, 146, 52)
NAME = (20, 326, 412, 58)           # display with the selected effect
BANDS = [("FULL", 444, 112), ("LOW", 564, 112), ("MID", 848, 112), ("HIGH", 1132, 128)]
BAND_Y, BAND_H = 326, 58
CROSS = [(682, 326, 160, 58), (966, 326, 160, 58)]      # small knob and value between two bands


def small(n):       # one of the eight controls on CHAIN
    return 20 + 313 * (n % 4), 390 + 119 * (n // 4), 301, 115


def large(n):       # one of the sixteen on CONTROLS
    return 20 + 313 * (n % 4), 82 + 136 * (n // 4), 301, 130


KNOB, CROSS_KNOB = 100, 56          # sizes of one frame
FRAMES, CROSS_FRAMES = 101, 61
HEAD = (20, 10, 1240, 60)           # display across the page
LIST_HEAD, CANCEL = (20, 10, 920, 66), (959, 10, 301, 66)
LIST = (20, 86, 1240, 452)
PREV, NEXT, PAGE = (20, 548, 301, 70), (959, 548, 301, 70), (333, 548, 614, 70)


def row(i):         # an effect in the list
    return 30 + 614 * (i // 6), 92 + 73 * (i % 6), 606, 71


def value(h):       # value display inside a control of this height
    return 112, h - 58, 181, 46


# MASTER: where the bands meet, for all slots, and the band of every slot
SPECTRUM = (20, 10, 1240, 288)
COLUMNS, STEPS = 60, 61             # lamps across three decades, 20 Hz to 20 kHz
BARS = (40, 70, 1200, 160)          # x, y, w, h of the lamps
ZONES = [("LOW", 44), ("MID", 454), ("HIGH", 864)]
VALUES = [(40, 258, 560, 36), (640, 258, 560, 36)]
LINE = 40                           # width of the picture that marks a crossover


def hertz(f):       # x of a frequency
    import math
    return BARS[0] + BARS[2] * math.log10(f / 20.0) / 3


CROSS_RANGE = [(40.0, 1000.0), (400.0, 16000.0)]     # as in BandSplit.h


def strip(p):       # one slot on MASTER
    return 20 + 156 * p, 304, 148, 318


STRIP_SCREEN = (6, 6, 136, 38)


def strip_key(i):   # its key for band i
    return 5, 48 + 66 * i, 138, 64
