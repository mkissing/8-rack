"""Tests how the rack takes over the screens of installed effects (plugin/src/Screens.cpp) on a made-up drive.

Usage: screens_test.py <folder with the program "take">"""
import json, os, re, shutil, struct, subprocess, sys, zlib

WORK = os.path.abspath(sys.argv[1])
ROOT = os.path.join(WORK, "screens")
PLUGIN = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "plugin")
RACK = os.path.join(ROOT, "VST2 Plugins", "maker - VST - Rack")
SKINS, CONTENT = os.path.join(RACK, "Plugin Skins"), os.path.join(RACK, "Content")
results = []


def check(ok, what):
    results.append(bool(ok))
    print("PASS " if ok else "FAIL ", what)


def png(w, h, tone=0):
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + bytes([(tone + y) % 256]) * w for y in range(h)))) + chunk(b"IEND", b"")


def effect(name, size=(20, 20), image="a.png", parameter=5, choices=(7,), pages=1, extra=None, text=None, files=(), tone=0):
    folder = os.path.join(ROOT, "VST2 Plugins", name)
    os.makedirs(os.path.join(folder, "Plugin Skins"))
    with open(os.path.join(folder, "plugin.json"), "w") as f:
        json.dump({"name": name, "kind": "effect"}, f)
    with open(os.path.join(folder, "Plugin Skins", "a.png"), "wb") as f:
        f.write(png(*size, tone))
    tabs = [{"tabName": "X", "componentDefinition": {"image": image, "value": "Parameter %d" % parameter, "more": extra}} for _ in range(pages)]
    if text is None:
        text = json.dumps({"pageData": {"componentDefinitions": {"importFiles": list(files), "localComponentDefinitions": []}, "tabs": tabs,
                                        "replacementStrings": [{"key": "Parameter %d" % n, "value": ["A", "B"]} for n in choices]}})
    with open(os.path.join(folder, "Plugin Skins", "TUI.json"), "w") as f:
        f.write(text)
    return folder


def run(run="1", memory=100, stop=-1):
    names = sorted(n for n in os.listdir(os.path.join(ROOT, "VST2 Plugins")) if n != os.path.basename(RACK))
    r = subprocess.run([os.path.join(WORK, "take"), RACK, run, str(memory), str(stop)] + [os.path.join(ROOT, "VST2 Plugins", n) for n in names],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    found = re.search(r"start (\d)\nshown (\d+)\n(?:.*\n)*result (\d)\nshown (\d+)\n$", r.stdout)
    if r.returncode or not found:
        print(r.stdout)
        return None, None, None, r.stdout
    return int(found.group(1)), int(found.group(2)), ("current", "ready", "failed", "stopped")[int(found.group(3))], r.stdout


def read(*path):
    with open(os.path.join(*path), encoding="utf-8") as f:
        return f.read()


def snapshot(rack=False):
    out = {}
    for path, _, files in os.walk(RACK if rack else os.path.join(ROOT, "VST2 Plugins")):
        if rack or RACK not in path:
            for f in files:
                with open(os.path.join(path, f), "rb") as g:
                    out[os.path.join(path, f)] = g.read()
    return out


def taken():
    return [line.split("\t")[0][0] for line in read(CONTENT, "skins.txt").splitlines()[1:]]


def install():      # as from the zip
    os.makedirs(RACK, exist_ok=True)
    for source, target in (("skins", SKINS), ("Content", CONTENT)):
        shutil.copytree(os.path.join(PLUGIN, source), target, dirs_exist_ok=True)


version = json.loads(read(PLUGIN, "plugin.json"))["version"]
source = read(PLUGIN, "src", "Plugin.cpp")
check('kVersion = "%s"' % version in source and "i.version = %d;" % sum(int(n) * f for n, f in zip(version.split("."), (10000, 100, 1))) in source, "the same version everywhere")

# ----- The plain screen
page = json.loads(read(PLUGIN, "skins", "TUI.json"))["pageData"]
parts = {d["key"]: d["value"] for d in page["componentDefinitions"]["localComponentDefinitions"]}
banks = {(m["Tab"], m["SubTab"]): set(m["Q-Links"].values()) for m in json.loads(read(PLUGIN, "skins", "Q-Links.json"))["Screen Mode Q-Links"]["map"]}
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
browse = [i["bounds"]["additionalInvalidatingHandles"] for i in page["tabs"][0]["componentDefinition"]["componentsData"]
          if i["handle remapping"]["map"][0]["value"] == "Parameter 44"]
check(all(["IndexedEnabling/0/2/Parameter 1", "IndexedEnabling/0/4/Parameter %d" % (24 + p), "IndexedEnabling/%d/8/Parameter 2" % p] in browse for p in range(8)),
      "a tap on an empty slot opens the list, also when it is selected already")
effect_page = [i for i in page["tabs"][1]["componentDefinition"]["componentsData"]]
check(page["tabs"][1]["tabName"] == "EFFECT" and [i["componentData"]["type"] for i in effect_page] == ["controls 0"], "without original screens EFFECT shows the controls")

# ----- Taking over
shutil.rmtree(ROOT, ignore_errors=True)
install()
check(run()[2] == "current", "no effects: nothing to do")
effect("A - VST - Good", size=(10, 10), pages=3); effect("B - VST - Huge", size=(9000, 9000)); effect("C - VST - Far", parameter=2000)
effect("D - VST - Escape", image="../../A - VST - Good/Plugin Skins/a.png"); effect("E - VST - Cut", text='{"pageData": {'); effect("F - VST - Fine", choices=(7, 9))
effect("G - VST - Deep", text="[" * 100000); effect("H - VST - Absolute", image="/etc/a.png"); effect("I - VST - Import", files=["/home/x.json"])
effect("J - VST - Named", size=(30, 30), extra={"componentData": {"type": "Label", "data": {"type": "Name", "handleName": "Parameter 4"}}}, files=["/usr/share/Akai/x.json"])
effect("K - VST - Many", choices=range(100), size=(31, 31)); effect("L - VST - Twice", choices=(1, 1), size=(32, 32))
before = snapshot()
start, shown, result, out = run()
check(start == 1 and shown == 0 and result == "ready" and taken() == ["F", "J", "K", "L", "A"], "takes what fits, leaves out the rest")
check(out.count("left out") == 7 and "PROGRESS 0 of 12" in out and "PROGRESS 5 of 12" in out, "names what was left out")
check(snapshot() == before, "the effects are untouched")
tui = read(SKINS, "TUI.json")
page = json.loads(tui)["pageData"]
pictures = re.findall(r'"(fx/[^"]+)"', tui)
check(len(set(pictures)) == 5 and all(os.path.isfile(os.path.join(SKINS, p)) for p in pictures), "every picture is there")
check('"value":"Parameter 56"' in tui, "controls lead to the effect")
check('"type":"Value","handleName":"Parameter 183"' in tui and "/usr/share/Akai/x.json" in page["componentDefinitions"]["importFiles"], "parameter names and the MPC's own parts work")
keys = [c["key"] for c in page["replacementStrings"]]
check(len(keys) == len(set(keys)) and read(CONTENT, "skins.txt").splitlines()[1::4] == ["F - VST - Fine\t0=7,1=9", "A - VST - Good\t0=7"], "effects share lists of choices, one effect never uses one twice")
check(not re.search(r"RangedEnabling/(\d+)/\1/", tui), "no range of a single step: the MPC hides it")
tabs = [t for t in page["tabs"] if t["tabName"] == "EFFECT"]
once = True
for sub, t in enumerate(tabs):
    seen = {}
    for i in t["componentDefinition"]["componentsData"]:
        rule = i["bounds"]["additionalInvalidatingHandles"][0].split("/")
        for k in range(int(rule[1]), int(rule[2] if rule[0] == "RangedEnabling" else rule[1]) + 1):
            once, seen[k] = once and k not in seen, i["componentData"]["type"]
    names = {d["key"] for d in page["componentDefinitions"]["localComponentDefinitions"]}
    once = once and sorted(seen) == list(range(6)) and set(seen.values()) <= names and seen[0] == "controls %d" % sub and seen[5] != seen[0]
    once = once and (seen[1] == seen[0]) == (sub > 0)
links = json.loads(read(SKINS, "Q-Links.json"))["Screen Mode Q-Links"]["map"]
check(len(tabs) == 3 and once and [t["tabName"] for t in page["tabs"]].index("EFFECT") == 1, "every effect has exactly one screen on each page of EFFECT")
check(sorted((t["fnKeyIndex"] + 1, t["fnKeySubIndex"] + 1) for t in page["tabs"]) == sorted((m["Tab"], m["SubTab"]) for m in links), "every page has its Q-Links")
check(not [f for f in snapshot(True) if f.endswith(".new") or f.endswith("busy")], "nothing is left lying around")

# ----- Later starts
check(run()[1:3] == (5, "current"), "second start: nothing to do")
shutil.rmtree(os.path.join(ROOT, "VST2 Plugins", "F - VST - Fine")); effect("M - VST - New", tone=9)
old = set(os.listdir(os.path.join(SKINS, "fx")))
check(run()[2] == "ready" and taken() == ["M", "J", "K", "L", "A"], "effects come and go")
check(run()[2] == "current" and old <= set(os.listdir(os.path.join(SKINS, "fx"))), "a rack that is still open keeps its pictures")
os.remove(os.path.join(CONTENT, "screens.trial"))       # what trialPassed() does
check(run("2")[2] == "current" and len(os.listdir(os.path.join(SKINS, "fx"))) == 5, "the next run cleans up")
install()
check(run("2")[1:3] == (0, "ready") and len(taken()) == 5, "a new version of the rack: taken over again")

# ----- When things go wrong
effect("N - VST - Later", tone=50)
state = {f: t for f, t in snapshot(True).items() if "trial" not in f}
stops = set()
for n in range(60):
    was = run("2", stop=n)
    stops.add(was[2])
    if was[2] == "ready":
        break
    now = snapshot(True)
    if any(now.get(f) != t for f, t in state.items()):
        stops.add("damaged at %d" % n)
check(stops == {"stopped", "ready"} and "N" in taken(), "stopped at any moment: the old screens stay whole, the next start goes on")
effect("O - VST - Crash")
stamp = next(iter(re.findall(r"O - VST - Crash\t.*", read(CONTENT, "screens.txt")) if run("2")[2] == "ready" else [""]))
for n in (3, 4):        # the MPC went down while this effect was read
    os.remove(os.path.join(CONTENT, "screens.txt"))
    with open(os.path.join(CONTENT, "screens.busy"), "w") as f:
        f.write("%d\n%s" % (n, stamp))
    out = run("2")
check(out[2] == "ready" and "O" not in taken() and "went down twice" in out[3] and "N" in taken(), "an effect that takes the MPC down twice is left out")
install(); run("5")
check(run("5")[0] == 1, "new screens on trial")
start, shown, result, _ = run("6")
check((start, shown, result) == (0, 0, "ready") and os.path.exists(os.path.join(CONTENT, "screens.limit")), "the MPC went down with new screens: plain screen, half the memory, new try")
limit = int(read(CONTENT, "screens.limit"))
check(0 < limit < 20 << 10 and 0 < len(taken()) < 7, "the new try stays below the limit")
before = snapshot(True)
effect("P - VST - Last", size=(2, 2), tone=99)
if os.geteuid() != 0:       # nobody can lock out root
    folders = [path for path, _, _ in os.walk(RACK)]
    for f in folders: os.chmod(f, 0o555)
    result = run("6")[2]
    for f in folders: os.chmod(f, 0o755)
    trial = os.path.join(CONTENT, "screens.trial")
    after = snapshot(True)
    check(result == "failed" and {f: t for f, t in after.items() if f != trial} == {f: t for f, t in before.items() if f != trial}, "write-protected drive: says so, changes nothing")
check(run("6")[2] == "ready" and "P" in taken(), "works again afterwards")
with open(os.path.join(SKINS, "TUI.json"), "a") as f:
    f.write(" ")
check(run("6")[1:3] == (0, "ready"), "screen and list do not belong together: not used, made anew")

# ----- Large effects
shutil.rmtree(ROOT)
install()
strip = {"filmStrip": "a.png", "numFrames": 101, "handleName": "Data"}
effect("A - VST - Strip", size=(8, 1010), extra=strip); effect("B - VST - Same", size=(8, 1010), extra=strip, choices=range(120))
effect("C - VST - Broken", size=(8, 1010), extra=strip, tone=1)
effect("D - VST - Far", size=(9, 9), parameter=1000, choices=(637,), extra={"data": {"type": "Name", "handleName": "Parameter 400"}})
effect("E - VST - Pages", pages=28); effect("F - VST - Too Many", pages=29, tone=3); effect("G - VST - Names", extra={"data": {"type": "Name", "handleName": "Parameter 600"}})
effect("H - VST - More", choices=range(200, 400), tone=4)
broken = os.path.join(ROOT, "VST2 Plugins", "C - VST - Broken", "Plugin Skins", "a.png")
with open(broken, "rb") as f:
    data = bytearray(f.read())
data[60] ^= 255
with open(broken, "wb") as f:
    f.write(data)
out = run()
check(out[2] == "ready" and sorted(taken()) == ["A", "B", "C", "D", "E", "H"] and out[3].count("left out") == 2, "far parameters, many choices, many pages")
tui = read(SKINS, "TUI.json")
page = json.loads(tui)["pageData"]
parts = {d["key"]: json.dumps(d["value"]) for d in page["componentDefinitions"]["localComponentDefinitions"]}
thin = [p for p in os.listdir(os.path.join(SKINS, "fx")) if "-33." in p]
with open(os.path.join(SKINS, "fx", thin[0]), "rb") as f:
    data = f.read()
at, rows = data.index(b"IDAT"), []
raw = zlib.decompress(data[at + 4:at + 4 + int.from_bytes(data[at - 4:at], "big")])
frames = [raw[9 * 10 * k + 1] for k in range(33)]
check(len(thin) == 1 and tui.count('"numFrames":33') == 2 and int.from_bytes(data[20:24], "big") == 330 and frames == [int(k * 100 / 32 + 0.5) * 10 % 256 for k in range(33)],
      "long film strips are thinned, the same one is there once")
own = len(re.findall(r'"numFrames": *101\b', read(CONTENT, "screen.json")))        # the rack's
check(tui.count('"numFrames":101') == own + 1, "a strip that cannot be read stays as it is")
far = next(v for k, v in parts.items() if '"Parameter %d"' % (456 + 1000 - 128) in v)
check('"handleName": "Parameter %d"' % (1544 + 400 - 128) in far and "637" in read(CONTENT, "skins.txt"), "parameters behind the first 128 and their names")
check(len(page["replacementStrings"]) == 9 + 200, "lists of choices are shared")
tabs = [(t["tabName"], t["fnKeyIndex"], t["fnKeySubIndex"]) for t in page["tabs"]]
check(len(tabs) == 32 and len(set(t[1:] for t in tabs)) == 32 and max(t[2] for t in tabs) == 7 and tabs == sorted(tabs, key=lambda t: t[1:]), "no more pages than the MPC takes")
where = [t["tabName"] for t in page["tabs"] for i in t["componentDefinition"]["componentsData"] if re.search(r" page \d+$", i["componentData"]["type"]) and i["bounds"]["additionalInvalidatingHandles"][0].split("/")[1] == str(taken().index("E") + 1)]
check([where.count(n) for n in ("EFFECT", "EFFECT 9+", "EFFECT 17+", "CONTROLS")] == [8, 8, 6, 6], "all 28 pages of an effect can be reached")
check(all([i["componentData"]["type"] for i in t["componentDefinition"]["componentsData"]].count(n) <= 1 for t in page["tabs"] if t["tabName"] != "CHAIN" for n in parts if n.startswith(("controls", "no more"))),
      "what stands in for a missing page is there only once")
names = set(parts)
check(all(i["componentData"]["type"] in names for t in page["tabs"] if t["tabName"].startswith("EFFECT") for i in t["componentDefinition"]["componentsData"]), "no page points to nowhere")

# ----- Screens that make opening the rack slow wait until their effect is used
shutil.rmtree(ROOT)
install()


def placed(n):      # a part with n elements
    return {"componentsData": [{"componentData": {"type": "Image", "name": "i%d" % i}} for i in range(n)]}


def large(name, n, tone, twice=False):
    kind = {"componentData": {"type": "group"}}
    text = {"pageData": {"componentDefinitions": {"localComponentDefinitions": [{"key": "group", "value": placed(n)}]},
                         "tabs": [{"tabName": "X", "componentDefinition": {"image": "a.png", "componentsData": [kind] * (2 if twice else 1)}}]}}
    effect(name, text=json.dumps(text), tone=tone)


large("A - VST - Small", 10, 1); large("B - VST - Just", 1000, 2); large("C - VST - Heavy", 501, 3, True)
for i in range(6):
    large("%s - VST - Many" % "DEFGHI"[i], 900, 10 + i)
out = run()
waiting = read(CONTENT, "screens.waiting").splitlines()
check(out[2] == "ready" and sorted(taken()) == list("ADEFGHI") and waiting == ["B - VST - Just", "C - VST - Heavy"], "heavy screens wait, and so do those that are too much together")
check(out[3].count("waits until the effect is used") == 2 and "1002 elements" in out[3], "says so, a part that is used twice counts twice")
check(run()[2] == "current", "nothing to do until one is used")
used = subprocess.run([os.path.join(WORK, "take"), "use", RACK, "A - VST - Small", "C - VST - Heavy", "C - VST - Heavy", "X - VST - Unknown"], stdout=subprocess.PIPE, universal_newlines=True).stdout.split()
check(used == ["0", "1", "0", "0"], "only a waiting screen is asked for, and once")
out = run()
check(out[2] == "ready" and sorted(taken()) == list("ACDEFGHI") and read(CONTENT, "screens.waiting").splitlines() == ["B - VST - Just"], "used once: it comes along, no other one gives way")
check(run("2")[2] == "current" and "C" in taken(), "and stays")
print("Result: %d of %d passed" % (sum(results), len(results)))
sys.exit(0 if all(results) else 1)
