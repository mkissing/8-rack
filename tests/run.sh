#!/bin/bash
# Stage 1 tests on this computer. Usage: tests/run.sh <path-to-mpc-plugin-builder-sdk>
# macOS: needs the Xcode command line tools. Linux: g++ and python3, see tests/linux.sh.
# The SDK is read, never written. Says nothing about a real MPC.
set -e
SDK=$(cd "$1" && pwd); H=$(cd "$(dirname "$0")/.." && pwd); B=$H/tests/build; mkdir -p "$B"
WARN="-Wall -Wextra -Werror"
INC=("-I$H/host-core" -isystem "$SDK/framework")
SO="-shared -fPIC -fvisibility=hidden"
CORE=("$H/host-core/ChildPlugin.cpp" "$H/host-core/Slot.cpp" "$H/host-core/Rack.cpp" "$H/host-core/Discovery.cpp")
if [ "$(uname)" = Darwin ]; then
  CXX="clang++ -std=c++17 -O2 -g"; CORES=$(sysctl -n hw.ncpu); LIBS=""
else
  CXX="g++ -std=c++17 -O2 -g"; CORES=$(nproc); LIBS="-ldl -lpthread"
fi

echo "== build"
# Compiles in parallel, on at most half of the cores.
MAX=$(( CORES / 2 )); [ "$MAX" -lt 1 ] && MAX=1; PIDS=()
job() { while [ "$(jobs -rp | wc -l)" -ge "$MAX" ]; do sleep 0.05; done; "$@" & PIDS+=($!); }
finish() { local p; for p in "${PIDS[@]}"; do wait "$p"; done; PIDS=(); }
for n in StereoDelay Bloom Cathedral Sympathy; do job $CXX -w $SO "${INC[@]}" "$SDK/examples/$n/src/$n.cpp" -o "$B/$n.so"; done
job $CXX -w $SO "${INC[@]}" "$SDK/examples/SimpleSynth/src/SimpleSynth.cpp" -o "$B/synth.so"
for c in 1 2 3 4 5 6 7 8 9 10 11 12; do job $CXX -w $SO "${INC[@]}" -DCASE=$c "$H/tests/BadPlugin.cpp" -o "$B/bad$c.so"; done
echo "not a library" > "$B/text.so"
mkdir -p "$B/rack/VST" "$B/rack/Content"
echo '{"name": "Rack PoC"}' > "$B/rack/plugin.json"      # marks the plugin folder
job $CXX $WARN $SO "${INC[@]}" "$H/mpc-adapter/RackPoc.cpp" "${CORE[@]}" -o "$B/rack/VST/rack-poc.so" $LIBS
finish
if [ "$(uname)" = Darwin ]; then
  OTHER=x86_64; [ "$(uname -m)" = x86_64 ] && OTHER=arm64
  $CXX -w $SO "${INC[@]}" -arch $OTHER -DCASE=5 "$H/tests/BadPlugin.cpp" -o "$B/wrong-arch.so"
else
  # A healthy library whose ELF header claims another machine (SPARC).
  python3 -c 'import sys; b=bytearray(open(sys.argv[1],"rb").read()); b[18:20]=b"\x02\x00"; open(sys.argv[2],"wb").write(b)' "$B/bad5.so" "$B/wrong-arch.so"
fi
cp "$B/StereoDelay.so" "$B/rack/Content/child-native.so"
cp "$B/StereoDelay.so" "$B/rack/Content/child-arm64.so"
python3 "$H/tests/make_tree.py" "$B"
H2="$B/tree/VST2 Plugins/Multirack - VST - Rack H2 Test"; mkdir -p "$H2/VST"; echo '{"name": "Rack H2 Test", "manufacturer": "Multirack", "kind": "effect", "file64": "VST/h2.so", "fileNative": "VST/h2.so"}' > "$H2/plugin.json"
WITH_H2=""; [ -d "$H/poc/h2" ] && WITH_H2=1      # the hardware test plugin is not part of the public sources
H2SRC=("$H/poc/h2/src/RackH2Test.cpp" "$H/poc/h2/src/HostCore.cpp")
# Each H2 run gets a drive of its own, because the plugin writes its log to the drive.
drive() { rm -rf "$B/$1"; mkdir -p "$B/$1"; cp -R "$B/tree" "$B/$1/tree"; echo "$B/$1/tree/VST2 Plugins/Multirack - VST - Rack H2 Test/VST/h2.so"; }
P=$(drive d1); PA=$(drive d2); PT=$(drive d3); PS=$(drive d4)
[ -n "$WITH_H2" ] && job $CXX $WARN $SO "${INC[@]}" "${H2SRC[@]}" -o "$P" $LIBS
[ -n "$WITH_H2" ] && job $CXX $WARN $SO "${INC[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "${H2SRC[@]}" -o "$PA" $LIBS
[ -n "$WITH_H2" ] && job $CXX $WARN $SO "${INC[@]}" -fsanitize=thread "${H2SRC[@]}" -o "$PT" $LIBS
# The rack plugin stands in the place of the H2 test in the same tree.
python3 "$H/plugin/make_skin.py"
MR=("$H/plugin/src/Plugin.cpp" "$H/plugin/src/Screens.cpp" "$H/plugin/src/Strip.cpp" "$H/plugin/src/HostCore.cpp" "$H/plugin/src/HostChain.cpp")
M=$(drive m1); MA=$(drive m2); MT=$(drive m3); MS=$(drive m4)
skins() { local f; f=$(dirname "$(dirname "$1")"); cp -R "$H/plugin/Content" "$f/Content"; cp -R "$H/plugin/skins" "$f/Plugin Skins"
  f="$f/../R - VST - Many"; mkdir -p "$f/VST"; cp "$B/bad12.so" "$f/VST/x.so"     # an effect with 200 parameters
  echo '{"name": "Many", "manufacturer": "Test", "kind": "effect", "file64": "VST/x.so", "fileNative": "VST/x.so"}' > "$f/plugin.json"
  mkdir -p "$f/Plugin Skins"        # and with a screen of 1200 elements, which waits until the effect is used
  python3 -c 'import json; print(json.dumps({"pageData": {"componentDefinitions": {}, "tabs": [{"tabName": "X", "componentDefinition": {"componentsData": [{"componentData": {"type": "Focus"}}] * 1200}}]}}))' > "$f/Plugin Skins/TUI.json"; }
skins "$M"; skins "$MA"; skins "$MT"; skins "$MS"
job $CXX $WARN -fsanitize=address,undefined -fno-sanitize-recover=all "$H/tests/take.cpp" "$H/plugin/src/Screens.cpp" "$H/plugin/src/Strip.cpp" -o "$B/take" $LIBS
job $CXX $WARN $SO "${INC[@]}" "${MR[@]}" -o "$M" $LIBS
job $CXX $WARN $SO "${INC[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "${MR[@]}" -o "$MA" $LIBS
job $CXX $WARN $SO "${INC[@]}" -fsanitize=thread "${MR[@]}" -o "$MT" $LIBS
job $CXX -w "${INC[@]}" "$SDK/tools/host-sim/host_sim.cpp" -o "$B/host_sim" $LIBS
if [ "$(uname)" = Darwin ]; then
  job $CXX $WARN -dynamiclib "$H/tests/RtCheck.cpp" -install_name "$B/librtcheck.dylib" -o "$B/librtcheck.dylib"; RT=("$B/librtcheck.dylib")
else
  job $CXX $WARN -shared -fPIC "$H/tests/RtCheck.cpp" -o "$B/librtcheck.so" $LIBS; RT=(-Wl,--no-as-needed "$B/librtcheck.so" "-Wl,-rpath,$B")
fi
finish
[ -n "$WITH_H2" ] && cp "$P" "$PS"; cp "$M" "$MS"
T=("$H/tests/host_core_test.cpp" "${CORE[@]}")
job $CXX $WARN "${INC[@]}" -DRT_CHECK "${T[@]}" "${RT[@]}" -o "$B/test" $LIBS
job $CXX $WARN "${INC[@]}" -DSANITIZED -fsanitize=address,undefined -fno-sanitize-recover=all "${T[@]}" -o "$B/test-asan" $LIBS
job $CXX $WARN "${INC[@]}" -DSANITIZED -fsanitize=thread "${T[@]}" -o "$B/test-tsan" $LIBS
[ -n "$WITH_H2" ] && job $CXX $WARN "${INC[@]}" "$H/tests/h2_test.cpp" -o "$B/h2test" $LIBS
job $CXX $WARN "${INC[@]}" "$H/tests/plugin_test.cpp" -o "$B/mrtest" $LIBS
job $CXX $WARN "${INC[@]}" -fsanitize=address,undefined "$H/tests/plugin_test.cpp" -o "$B/mrtest-asan" $LIBS
job $CXX $WARN "${INC[@]}" -fsanitize=thread "$H/tests/plugin_test.cpp" -o "$B/mrtest-tsan" $LIBS
[ -n "$WITH_H2" ] && job $CXX $WARN "${INC[@]}" -fsanitize=address,undefined "$H/tests/h2_test.cpp" -o "$B/h2test-asan" $LIBS
[ -n "$WITH_H2" ] && job $CXX $WARN "${INC[@]}" -fsanitize=thread "$H/tests/h2_test.cpp" -o "$B/h2test-tsan" $LIBS
finish

# The runs are independent processes, so they run side by side; each keeps its own log.
R=0; NAMES=(); LOGS=(); PATTERNS=()
start() { # title, pattern of the lines to show, command...
  NAMES+=("$1"); PATTERNS+=("$2"); LOGS+=("$B/log${#LOGS[@]}.txt"); shift 2
  "$@" > "${LOGS[${#LOGS[@]}-1]}" 2>&1 & PIDS+=($!)
}
ALL="^(PASS|FAIL|INFO|Result)"; SHORT="^(FAIL|WARN|INFO|Result)|ERROR: |runtime error|WARNING: Thread|FATAL"
start "host-core" "$ALL" "$B/test" "$B"
start "host-core, ASan and UBSan" "$SHORT" "$B/test-asan" "$B"
start "host-core, TSan" "$SHORT" "$B/test-tsan" "$B"
start "rack plugin in host_sim" "$SHORT" "$B/host_sim" "$B/rack/VST/rack-poc.so" test --seconds 2
start "8-Rack" "$ALL" "$B/mrtest" "$M"
start "8-Rack, ASan and UBSan" "$SHORT" "$B/mrtest-asan" "$MA"
start "8-Rack, TSan" "$SHORT" "$B/mrtest-tsan" "$MT"
start "original screens" "$ALL" python3 "$H/tests/screens_test.py" "$B"
start "8-Rack in host_sim" "$SHORT" "$B/host_sim" "$MS" test --seconds 2
if [ -n "$ZIG_RACK" ]; then MZ=$(drive m5); skins "$MZ"; cp "$ZIG_RACK" "$MZ"; start "8-Rack, MPC build" "$ALL" "$B/mrtest" "$MZ"; fi
export RACK_H2_FAST=1
[ -n "$WITH_H2" ] && start "H2 plugin" "$ALL" "$B/h2test" "$P"
[ -n "$WITH_H2" ] && start "H2 plugin, ASan and UBSan" "$SHORT" "$B/h2test-asan" "$PA"
[ -n "$WITH_H2" ] && start "H2 plugin, TSan" "$SHORT" "$B/h2test-tsan" "$PT"
[ -n "$WITH_H2" ] && start "H2 plugin in host_sim" "$SHORT" "$B/host_sim" "$PS" test --seconds 2
if [ -n "$WITH_H2" ] && [ -n "$ZIG_PLUGIN" ]; then   # the very file that goes on the MPC, see tests/linux.sh
  PZ=$(drive d5); cp "$ZIG_PLUGIN" "$PZ"; PY=$(drive d6); cp "$ZIG_PLUGIN" "$PY"
  start "H2 plugin, MPC build" "$ALL" "$B/h2test" "$PZ"
  start "H2 plugin, MPC build, in host_sim" "$SHORT" "$B/host_sim" "$PY" test --seconds 2
fi
for i in "${!NAMES[@]}"; do
  s=0; wait "${PIDS[$i]}" || s=$?; log=${LOGS[$i]}
  echo "== ${NAMES[$i]} (exit $s)"; grep -E "${PATTERNS[$i]}" "$log" || true
  if [ $s != 0 ] || ! grep -q "^Result" "$log" || grep -qE "^FAIL|WARNING: ThreadSanitizer|ERROR: AddressSanitizer|runtime error" "$log"; then R=1; fi
done
if [ $R = 0 ]; then echo "ALL PASSED"; else echo "FAILED"; fi
exit $R
