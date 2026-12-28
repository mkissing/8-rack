#!/bin/bash
# Runs tests/run.sh under Linux in a container. Usage: tests/linux.sh <path-to-mpc-plugin-builder-sdk>
# Needs docker; DOCKER_CONTEXT chooses the environment, if there are several. Nothing from the computer is
# mounted, the sources are copied in. If poc/h2/build.sh has run, its MPC library is tested as well (ARM64 only).
set -e
SDK=$(cd "$1" && pwd); H=$(cd "$(dirname "$0")/.." && pwd)
docker build -q -t multirack-test - <<'D' >/dev/null
FROM debian:trixie-slim
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends g++ python3
D
LIB="poc/h2/build/Multirack - VST - Rack H2 Test/VST/rack-h2-test-arm64.so"
cd "$H"; FILES=(host-core mpc-adapter tests/*.sh tests/*.py tests/*.cpp tests/*.h plugin/src plugin/*.py plugin/plugin.json plugin/art)
[ -d poc/h2 ] && FILES+=(poc/h2/src poc/h2/plugin.json)
RACK=$(find plugin/build -path "* - VST - *" -name "*-arm64.so" 2>/dev/null | head -1)
[ -f "$LIB" ] && FILES+=("$LIB")
[ -f "$RACK" ] && FILES+=("$RACK")
COPYFILE_DISABLE=1 tar -C "$SDK" -cf - --no-xattrs --no-mac-metadata framework examples tools/host-sim | docker run --rm -i -v multirack-sdk:/sdk multirack-test tar -xf - -C /sdk
# TSan needs fixed address layout, which setarch may only choose without docker's default syscall filter.
COPYFILE_DISABLE=1 tar -cf - --no-xattrs --no-mac-metadata --exclude '._*' "${FILES[@]}" | docker run --rm -i --security-opt seccomp=unconfined \
    -v multirack-sdk:/sdk -e LIB="$LIB" -e RACK="$RACK" multirack-test sh -c '
      mkdir /w && tar -xf - -C /w && cd /w && uname -sm && ldd --version | head -1
      [ "$(uname -m)" = aarch64 ] && [ -f "$LIB" ] && export ZIG_PLUGIN="/w/$LIB"
      [ "$(uname -m)" = aarch64 ] && [ -f "$RACK" ] && export ZIG_RACK="/w/$RACK"
      setarch -R bash tests/run.sh /sdk'
