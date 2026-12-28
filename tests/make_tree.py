"""Builds a "VST2 Plugins" folder with good and bad plugin folders. Usage: make_tree.py <folder with the libraries>"""
import json, os, shutil, sys

lib = sys.argv[1]
root = os.path.join(lib, "tree", "VST2 Plugins")
shutil.rmtree(os.path.join(lib, "tree"), ignore_errors=True)
KEYS = ("file64", "fileNative")     # fileNative: what the H2 plugin looks for when it runs on a Mac


def add(folder, library=None, text=None, inside="VST/x.so", **manifest):
    path = os.path.join(root, folder)
    os.makedirs(os.path.join(path, "VST"))
    if library:
        shutil.copy(os.path.join(lib, library), os.path.join(path, inside))
    if text is None:
        text = json.dumps(manifest)
    with open(os.path.join(path, "plugin.json"), "wb") as f:
        f.write(text if isinstance(text, bytes) else text.encode())


def fx(name, path="VST/x.so", **more):
    return dict({"name": name, "manufacturer": "Test", "kind": "effect", "nested": {"name": "no", "a": [1, {"b": None}]}},
                **{k: path for k in KEYS}, **more)


# usable
add("A - VST - Stereo Delay", "StereoDelay.so", **fx("Stereo Delay"))
add("B - VST - Bloom", "Bloom.so", text=b"\xef\xbb\xbf" + json.dumps(fx("Bloom", isInstrument=False, kind="instrument")).encode())
add("C - VST - Koenig", "bad5.so", **fx("K\u00f6nig \U0001F3B9 \"FX\"", kind="EFFECT"))
add("D - VST - Single", "Cathedral.so", name="Single File", kind="effect", file="VST/x.so")
add("E - VST - Broken", "text.so", **fx("broken library"))      # only loading can tell
skins = os.path.join(root, "A - VST - Stereo Delay", "Plugin Skins")
os.makedirs(skins)
with open(os.path.join(skins, "TUI.json"), "w") as f:       # an original screen, for the rack plugin
    json.dump({"pageData": {"componentDefinitions": {"importFiles": [], "localComponentDefinitions": []},
                            "replacementStrings": [{"key": "Parameter 1", "value": ["A", "B"]}],
                            "tabs": [{"tabName": "X", "componentDefinition": {"componentsData": []}}]}}, f)
# not usable
add("F - VST - Synth", "synth.so", **dict(fx("Synth"), kind="instrument"))
add("G - VST - No Kind", "Bloom.so", name="No Kind", file64="VST/x.so")
add("H - VST - Flag", "Bloom.so", **fx("Flag", isInstrument=True))
add("I - VST - Only 32", "Bloom.so", name="Only 32", kind="effect", file32="VST/x.so", file="VST/x.so")
add("J - VST - No File", **fx("No File"))
add("K - VST - Absolute", **fx("Absolute", path=os.path.join(os.path.abspath(lib), "Bloom.so")))
add("L - VST - Escape", **fx("Escape", path="../A - VST - Stereo Delay/VST/x.so"))
add("M - VST - Folder", **fx("Folder", path="VST"))
add("N - VST - Cut", text=json.dumps(fx("Cut"))[:-5])
add("O - VST - Deep", text="[" * 100000)
add("P - VST - Empty", text="")
add("Q - VST - No Name", "Bloom.so", **dict(fx("x"), name=""))
# 17 folders so far. host_core_test leaves out "Self" and sees the H2 plugin, h2_test the other way round: 18 each.
add("Self - VST - Self", **fx("Self"))
add("._Hidden", "Bloom.so", **fx("Hidden"))
os.makedirs(os.path.join(root, "No manifest"))
