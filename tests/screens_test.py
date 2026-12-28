"""Tests plugin/add_screens.py on a made-up drive. Usage: screens_test.py <work folder>"""
import json, os, re, shutil, struct, subprocess, sys, zlib

ROOT = os.path.join(sys.argv[1], "screens")
TOOL = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "plugin", "add_screens.py")
results = []


def check(ok, what):
    results.append(bool(ok))
    print("PASS " if ok else "FAIL ", what)


def png(w, h):
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes((w + 1) * h))) + chunk(b"IEND", b"")


def effect(name, size=(20, 20), image="a.png", parameter=5, **manifest):
    folder = os.path.join(ROOT, "VST2 Plugins", name)
    os.makedirs(os.path.join(folder, "Plugin Skins"))
    with open(os.path.join(folder, "plugin.json"), "w") as f:
        json.dump(dict({"name": name, "kind": "effect", "uid": name[:4]}, **manifest), f)
    with open(os.path.join(folder, "Plugin Skins", "a.png"), "wb") as f:
        f.write(png(*size))
    tab = {"tabName": "X", "componentDefinition": {"image": image, "value": "Parameter %d" % parameter}}
    with open(os.path.join(folder, "Plugin Skins", "TUI.json"), "w") as f:
        json.dump({"pageData": {"componentDefinitions": {"importFiles": [], "localComponentDefinitions": []}, "tabs": [tab],
                                "replacementStrings": [{"key": "Parameter 7", "value": ["A", "B"]}]}}, f)
    return folder


def run(*args):
    return subprocess.run([sys.executable, TOOL, ROOT] + list(args), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)


def snapshot():
    out = {}
    for path, _, files in os.walk(os.path.join(ROOT, "VST2 Plugins")):
        if RACK not in path:
            for f in files:
                with open(os.path.join(path, f), "rb") as g:
                    out[os.path.join(path, f)] = g.read()
    return out


plugin = os.path.dirname(TOOL)
with open(os.path.join(plugin, "plugin.json")) as f:
    version = json.load(f)["version"]
with open(os.path.join(plugin, "src", "Plugin.cpp"), encoding="utf-8") as f:
    source = f.read()
check('kVersion = "%s"' % version in source and "i.version = %d;" % int(version.replace(".", "")) in source, "the same version everywhere")
shutil.rmtree(ROOT, ignore_errors=True)
os.makedirs(os.path.join(ROOT, "VST2 Plugins"))
RACK = "maker - VST - Rack"
check(run().returncode == 1, "no rack on the drive: says so")
rack = effect(RACK, uid="Nl8R")
os.makedirs(os.path.join(rack, "VST"))
open(os.path.join(rack, "VST", "keep.so"), "w").close()
effect("A - VST - Good", size=(10, 10)); effect("B - VST - Huge", size=(9000, 9000)); effect("C - VST - Far", parameter=200)
effect("D - VST - Escape", image="../../A - VST - Good/Plugin Skins/a.png"); effect("E - VST - Synth", kind="instrument"); effect("F - VST - Fine")
before = snapshot()
r = run()
with open(os.path.join(rack, "Content", "skins.txt")) as f:
    listed = f.read()
check(r.returncode == 0 and listed == "A - VST - Good\t7\nF - VST - Fine\t7\n", "takes what fits, leaves out the rest")
check(r.stdout.count("skipped") == 3 and "Synth" not in r.stdout, "names what was left out")
skins = os.path.join(rack, "Plugin Skins")
check(os.path.exists(os.path.join(skins, "fx1", "a.png")) and os.path.exists(os.path.join(skins, "fx2", "a.png")) and not os.path.exists(os.path.join(skins, "fx3")), "numbers have no gaps")
with open(os.path.join(skins, "TUI.json"), encoding="utf-8") as f:
    tui = f.read()
check("Parameter 56" in tui and "fx2/a.png" in tui, "controls lead to the effect")
check(not re.search(r"RangedEnabling/(\d+)/\1/", tui), "no range of a single step: the MPC hides it")
page = json.loads(tui)["pageData"]
parts = {d["key"]: d["value"] for d in page["componentDefinitions"]["localComponentDefinitions"]}
with open(os.path.join(skins, "Q-Links.json"), encoding="utf-8") as f:
    banks = {(m["Tab"], m["SubTab"]): set(m["Q-Links"].values()) for m in json.load(f)["Screen Mode Q-Links"]["map"]}
touch, lost = 0, []
for tab in page["tabs"]:
    for i in tab["componentDefinition"]["componentsData"]:
        kind, param = i["componentData"]["type"], int(i["handle remapping"]["map"][0]["value"].split()[1])
        if kind in ("Knob", "Slider"):
            lost.append(kind)       # would not bring the Q-Links along
        if kind.startswith("touch ") and [a["handler"] for a in parts[kind]["actions"]] == ["Q-Link"]:
            touch += 1
            if param not in banks[tab["fnKeyIndex"] + 1, tab["fnKeySubIndex"] + 1] and param not in (3, 315, 316):
                lost.append(param)
check(touch > 140 and not lost, "touching a knob or fader brings the Q-Links to it")
controls = [i for t in page["tabs"] for i in t["componentDefinition"]["componentsData"] + parts["controls 0"]["componentsData"] if i["componentData"]["type"].startswith("touch ")]
check(all(i["bounds"]["acceptsHWFocus"] == "Yes" for i in controls), "touching them gives them to the data wheel")
effect_page = [i for i in page["tabs"][1]["componentDefinition"]["componentsData"] if i["componentData"]["type"] == "controls 0"]
check(page["tabs"][1]["tabName"] == "EFFECT" and [i["bounds"]["additionalInvalidatingHandles"] for i in effect_page] == [["IndexedEnabling/0/64/Parameter 6"]],
      "an effect without a screen shows its controls on EFFECT")
browse = [i["bounds"]["additionalInvalidatingHandles"] for i in json.loads(tui)["pageData"]["tabs"][0]["componentDefinition"]["componentsData"]
          if i["handle remapping"]["map"][0]["value"] == "Parameter 44"]
check(all(["IndexedEnabling/0/2/Parameter 1", "IndexedEnabling/0/4/Parameter %d" % (24 + p), "IndexedEnabling/%d/8/Parameter 2" % p] in browse for p in range(8)),
      "a tap on an empty slot opens the list, also when it is selected already")
check(os.path.exists(os.path.join(rack, "VST", "keep.so")) and snapshot() == before and sorted(os.listdir(rack)) == ["Content", "Plugin Skins", "VST", "plugin.json"], "nothing else on the drive changed")
check(run("fine").returncode == 0 and not os.path.exists(os.path.join(skins, "fx2")), "only the named effect")
check(run("nonsense").returncode == 1 and os.path.exists(os.path.join(skins, "fx1")), "unknown name changes nothing")
check(run("--none").returncode == 0 and not os.path.exists(os.path.join(skins, "fx1")), "back to the plain rack")
print("Result: %d of %d passed" % (sum(results), len(results)))
sys.exit(0 if all(results) else 1)
