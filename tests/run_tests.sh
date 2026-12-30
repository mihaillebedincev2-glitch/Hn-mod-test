#!/usr/bin/env bash
# Runs every HNCoop unit test plus the clang++ syntax checks.
#
# Usage: ./run_tests.sh
# Requires: a C++20 compiler in PATH (clang++ or g++).

set -uo pipefail

CXX="${CXX:-clang++}"
if ! command -v "$CXX" >/dev/null 2>&1; then
    CXX=g++
fi
if ! command -v "$CXX" >/dev/null 2>&1; then
    echo "error: no C++ compiler found (set CXX=...)" >&2
    exit 1
fi

cd "$(dirname "$0")"

fail=0

run_build_test() {
    local name="$1"; shift
    echo "--- $name"
    if "$CXX" -std=c++20 -O0 -Wall -Wextra "$@" -o "$name" 2>&1 | head -20; then
        if [ -x "./$name" ]; then
            if ./"$name"; then
                :
            else
                echo "FAILED: $name"
                fail=1
            fi
            rm -f "./$name"
        else
            echo "FAILED to build: $name"
            fail=1
        fi
    else
        echo "FAILED to build: $name"
        fail=1
    fi
}

# Codec + transport (real NetTransport.cpp against winsock stubs).
run_build_test prod_test        -I../src -Istub prod_test.cpp ../src/NetTransport.cpp
run_build_test statesync_test   -I../src -Istub statesync_test.cpp ../src/NetTransport.cpp
run_build_test netcodec_test    netcodec_test.cpp

# Pure header-only parser, no stubs needed.
run_build_test ipfile_test      ipfile_test.cpp

echo
echo "--- syntax checks (plugin sources against UE4SS stubs)"
for src in ../src/CoopCommon.cpp ../src/MultiplayerManager.cpp ../src/NeighborSync.cpp \
           ../src/ObjectSync.cpp ../src/dllmain.cpp; do
    if "$CXX" -std=c++20 -fsyntax-only -fdeclspec -Wall -Wextra -I../src -Iuestub "$src" 2>&1 \
            | grep "error:" | head -5 | grep -q .; then
        echo "FAILED: $src"
        fail=1
    else
        echo "ok: $(basename "$src")"
    fi
done

for src in ../src/NetTransport.cpp; do
    if "$CXX" -std=c++20 -fsyntax-only -Wall -Wextra -Istub "$src" 2>&1 \
            | grep "error:" | head -5 | grep -q .; then
        echo "FAILED: $src"
        fail=1
    else
        echo "ok: $(basename "$src")"
    fi
done

echo
if [ "$fail" -eq 0 ]; then
    echo "ALL TESTS PASSED"
else
    echo "SOME TESTS FAILED"
fi
exit "$fail"
