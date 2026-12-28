#!/bin/bash
# Builds the rack for the MPC. Usage: plugin/build.sh <path-to-mpc-plugin-builder-sdk> [<effect folder> ...]
# Effect folders: see make_skin.py. With them the result holds other makers' artwork and must not be passed on.
# Needs zig on PATH or in $ZIG. Result: plugin/dist/<name>-<version>.zip, see the README inside.
set -e
SDK=$(cd "$1" && pwd); H=$(cd "$(dirname "$0")" && pwd); shift
"${PYTHON:-python3}" "$H/make_skin.py" "$@"
python3 "$SDK/tools/build.py" "$H" --target arm64 --no-validate
# The validator asks for a 32-bit library too. There is none on purpose: never tried on such an MPC.
python3 "$SDK/tools/validate.py" "$H" > "$H/build/validate.txt" || true
grep "^ERROR" "$H/build/validate.txt" | grep -v "missing required keys: file32$" && exit 1
mkdir -p "$H/dist"
python3 - "$H" "$SDK" $# <<'P'
import json, os, sys, zipfile
here, sdk, private = sys.argv[1], sys.argv[2], sys.argv[3] != "0"
top = os.path.dirname(here)
with open(os.path.join(here, "plugin.json")) as f:
    about = json.load(f)
folder = "%s - VST - %s" % (about["manufacturer"], about["name"])
out = os.path.join(here, "dist", "%s-%s%s.zip" % (about["name"], about["version"], "-PRIVATE" if private else ""))
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for path, dirs, files in os.walk(os.path.join(here, "build", folder)):
        dirs.sort()
        for f in sorted(files):
            if f != ".DS_Store":
                full = os.path.join(path, f)
                z.write(full, os.path.join("VST2 Plugins", os.path.relpath(full, os.path.join(here, "build"))))
    for name in ("README.md", "LICENSE", "LICENSE-EXCEPTIONS.md", "THIRD-PARTY.md"):
        z.write(os.path.join(top, name), name)
    z.write(os.path.join(sdk, "LICENSE"), "licenses/MPC-Plugin-Builder-SDK.txt")
    for name in ("chain.png", "master.png"):
        z.write(os.path.join(top, "docs", name), "docs/" + name)
    for name in ["add_screens.py", "make_skin.py", "layout.py"]:
        z.write(os.path.join(here, name), "screens/" + name)
    for name in sorted(os.listdir(os.path.join(here, "art"))):
        z.write(os.path.join(here, "art", name), "screens/art/" + name)
print("Zip:", out)
P
