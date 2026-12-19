#!/bin/sh
# Builds and runs the host unit tests with a Linux g++ (e.g. inside WSL).
# Used because Windows Smart App Control blocks the unsigned test executable
# that `pio test -e native` builds on Windows.
#
# From Windows:  wsl sh test/run_native_tests.sh
# Needs g++ in WSL and the Unity library that PlatformIO downloads into .pio/libdeps
# (run any `pio run` or `pio test` once first).
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
UNITY=$(ls -d "$ROOT"/.pio/libdeps/*/Unity/src 2>/dev/null | head -n 1 || true)
if [ -z "$UNITY" ]; then
    echo "Unity not found under .pio/libdeps; run 'pio test -e native' or 'pio run' once to download it." >&2
    exit 2
fi

# Hardware-independent sources (no Arduino.h). Keep in sync with build_src_filter in [env:native].
SOURCES="SafetyMonitor.cpp PidController.cpp HeatingProfile.cpp HeatingProfileExecutor.cpp FiringLogSession.cpp FirmwareUpdatePolicy.cpp"

OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

status=0
for suite in "$ROOT"/test/test_*/; do
    name=$(basename "$suite")
    echo "=== $name ==="
    g++ -std=gnu++14 -Wall -Wextra -Werror -O0 -g \
        -I"$ROOT/include" -I"$UNITY" \
        "$suite"test_main.cpp $(for f in $SOURCES; do printf '%s ' "$ROOT/src/$f"; done) "$UNITY/unity.c" \
        -o "$OUT/$name"
    "$OUT/$name" || status=1
done
exit $status
