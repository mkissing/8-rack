#!/bin/bash
# Builds the rack for the MPC. Usage: plugin/build.sh <path-to-mpc-plugin-builder-sdk>
# Needs zig on PATH or in $ZIG. Result: plugin/dist/<name>-<version>.zip, see the README inside.
set -e
SDK=$(cd "$1" && pwd); H=$(cd "$(dirname "$0")" && pwd)
"${PYTHON:-python3}" "$H/make_skin.py"
python3 "$SDK/tools/build.py" "$H" --target arm64 --no-validate
# The validator asks for a 32-bit library too. There is none on purpose: never tried on such an MPC.
python3 "$SDK/tools/validate.py" "$H" > "$H/build/validate.txt" || true
grep "^ERROR" "$H/build/validate.txt" | grep -v "missing required keys: file32$" && exit 1
mkdir -p "$H/dist"
python3 - "$H" "$SDK" <<'P'
import json, os, sys, zipfile
here, sdk = sys.argv[1:]
top = os.path.dirname(here)
with open(os.path.join(here, "plugin.json")) as f:
    about = json.load(f)
folder = "%s - VST - %s" % (about["manufacturer"], about["name"])
out = os.path.join(here, "dist", "%s-%s.zip" % (about["name"], about["version"]))
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for path, dirs, files in os.walk(os.path.join(here, "build", folder)):
        dirs.sort()
        for f in sorted(files):
            if f != ".DS_Store":
                full = os.path.join(path, f)
                z.write(full, os.path.join("VST2 Plugins", os.path.relpath(full, os.path.join(here, "build"))))
    for name in ("INSTALL.txt", "README.md", "LICENSE", "LICENSE-EXCEPTIONS.md", "THIRD-PARTY.md"):
        if not os.path.exists(os.path.join(top, name)): continue
        z.write(os.path.join(top, name), name)
    z.write(os.path.join(sdk, "LICENSE"), "licenses/MPC-Plugin-Builder-SDK.txt")
    for name in ("chain.png", "master.png"):
        z.write(os.path.join(top, "docs", name), "docs/" + name)
print("Zip:", out)
P
