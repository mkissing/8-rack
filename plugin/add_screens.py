#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
"""Shows the original screens of your own installed effects inside the rack, on the page EFFECT.

Usage: add_screens.py <drive> [<part of an effect's name> ...]
       add_screens.py <drive> --none        back to the rack without original screens

<drive> is the drive with the folder "VST2 Plugins", for example /Volumes/MPC or E:\\
Runs on your computer and changes only the rack's own folder on that drive. The screens are copied from the effects
that are installed there. They belong to their makers: do not pass on a rack folder that was treated with this script.

Needs Python 3.9 or newer. With Pillow (pip install pillow) long picture strips are shortened, so more effects fit.
"""
import json, os, runpy, shutil, sys, tempfile

BUDGET = 185 << 20      # bytes of decoded pictures on top of the rack's own; this much ran on an MPC Live III
UID = "Nl8R"


def manifest(folder):
    try:
        with open(os.path.join(folder, "plugin.json"), encoding="utf-8-sig") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def weight(folder):     # decoded size of the pictures
    total = 0
    for path, _, files in os.walk(os.path.join(folder, "Plugin Skins")):
        for name in files:
            with open(os.path.join(path, name), "rb") as f:
                head = f.read(24)
            if head[:4] == b"\x89PNG":
                total += int.from_bytes(head[16:20], "big") * int.from_bytes(head[20:24], "big") * 4
    return total


def main(args):
    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    root = args[0] if os.path.basename(os.path.normpath(args[0])) == "VST2 Plugins" else os.path.join(args[0], "VST2 Plugins")
    if not os.path.isdir(root):
        print("No folder \"VST2 Plugins\" on", args[0])
        return 1
    folders = [os.path.join(root, n) for n in sorted(os.listdir(root), key=str.lower) if not n.startswith(".")]
    racks = [f for f in folders if manifest(f).get("uid") == UID]
    if len(racks) != 1:
        print("Install the rack on this drive first." if not racks else "More than one rack on this drive, keep only one:\n  " + "\n  ".join(racks))
        return 1
    rack, wanted = racks[0], [a.lower() for a in args[1:]]
    effects = [] if "--none" in wanted else [
        f for f in folders if f != rack and manifest(f).get("kind") == "effect" and os.path.isfile(os.path.join(f, "Plugin Skins", "TUI.json"))
        and (not wanted or any(w in os.path.basename(f).lower() for w in wanted))]
    if not wanted:      # the small ones first, so that as many as possible fit
        effects.sort(key=weight)
    if wanted and not effects and "--none" not in wanted:
        print("No effect with a screen of its own has that name.")
        return 1

    here = os.path.dirname(os.path.abspath(__file__))
    sys.path.insert(0, here)
    with tempfile.TemporaryDirectory() as work:
        runpy.run_path(os.path.join(here, "make_skin.py"), {"EFFECTS": effects, "TARGET": work, "BUDGET": BUDGET})
        # The new screens are complete before the old ones go.
        for made, name in (("skins", "Plugin Skins"), ("Content", "Content")):
            target = os.path.join(rack, name)
            fresh, old = target + ".new", target + ".old"
            for path in (fresh, old):
                shutil.rmtree(path, ignore_errors=True)
            shutil.copytree(os.path.join(work, made), fresh)
            if os.path.isdir(target):
                os.rename(target, old)
            os.rename(fresh, target)
            shutil.rmtree(old, ignore_errors=True)
    print("Done. Eject the drive and restart the MPC.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
