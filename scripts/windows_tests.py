#!/usr/bin/env python3
"""Runs all test functions of a Visual Studio build, several at the same time.

usage: windows_tests.py OUTPUT_DIRECTORY [FIRST_PORT]
"""
import os
import pathlib
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

root = pathlib.Path(__file__).resolve().parent.parent
out = pathlib.Path(sys.argv[1])
environment = dict(os.environ, QT_QPA_PLATFORM="offscreen", MSM_TEST_PORTS=sys.argv[2] if len(sys.argv) > 2 else "0")
subprocess.run([sys.executable, root / "tests/make_media.py", root / "out/media", root / "deps/ffmpeg/bin/ffmpeg.exe"], check=True)


def run(test):
    program, function = test
    try:
        # Not over a pipe that helpers would inherit and keep open
        done = subprocess.run([out / f"{program}.exe", function, "-o", "-,txt"], env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=60)
        return test, done.returncode, done.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired as e:
        return test, "timeout", (e.stdout or b"").decode(errors="replace")


tests = []
for program in ("test_core", "test_streams", "test_ui"):
    listed = subprocess.run([out / f"{program}.exe", "-functions"], env=environment, capture_output=True, text=True, check=True)
    tests += [(program, line.strip().rstrip("()")) for line in (listed.stdout + listed.stderr).splitlines() if line.strip().endswith("()")]
failed = 0
with ThreadPoolExecutor(6) as pool:
    for (program, function), code, text in pool.map(run, tests):
        if code:
            failed += 1
            print(f"FAILED {program}.{function}: {code}\n{text}")
print(f"{len(tests) - failed} of {len(tests)} tests passed")
sys.exit(bool(failed))
