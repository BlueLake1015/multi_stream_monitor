#!/usr/bin/env bash
# Builds with ThreadSanitizer and with AddressSanitizer plus UBSan, side by side, and runs the tests.
# usage: tests/sanitizers.sh [ctest options]
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
jobs=$(($(nproc) / 3 + 1))
check() { # name, first port, compiler options
  local build="$root/build-$1"
  cmake -G Ninja -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS="$3 -fno-omit-frame-pointer" >"$build.log" 2>&1 &&
    cmake --build "$build" -j "$jobs" >>"$build.log" 2>&1 || { tail -20 "$build.log"; echo "$1: build failed"; return 1; }
  # The libraries are not built with the sanitizers. setarch -R: ThreadSanitizer cannot cope with
  # the address randomisation of recent kernels ("unexpected memory mapping").
  MSM_TEST_PORTS="$2" TSAN_OPTIONS="ignore_noninstrumented_modules=1" \
    ASAN_OPTIONS="detect_leaks=1" LSAN_OPTIONS="suppressions=$root/tests/lsan.supp" UBSAN_OPTIONS="print_stacktrace=1 halt_on_error=1" \
    setarch -R ctest --test-dir "$build" -j "$jobs" --output-on-failure "${@:4}" >>"$build.log" 2>&1
  local result=$?
  grep -E "tests passed|\(Failed\)|\(Timeout\)|SUMMARY" "$build.log" | sort | uniq -c | sed "s/^/$1: /"
  return $result
}
check tsan 100 "-fsanitize=thread" "$@" & a=$!
check asan 200 "-fsanitize=address,undefined" "$@" & b=$!
wait $a; ra=$?
wait $b; rb=$?
exit $((ra || rb))
