#!/usr/bin/env python3
"""How many streams does this computer manage? Shows N full HD streams for some seconds and prints the load.

usage: load.py PROGRAM FFMPEG SECONDS COUNT...
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import urllib.request

program, ffmpeg, seconds, counts = sys.argv[1], sys.argv[2], float(sys.argv[3]), [int(c) for c in sys.argv[4:]]
work = pathlib.Path(tempfile.gettempdir()) / "msm-load"
work.mkdir(exist_ok=True)
clip = work / "hd.ts"
if not clip.exists(): # 1080p25, 6 Mbit/s
    subprocess.run([ffmpeg, "-loglevel", "error", "-nostdin", "-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=25:d=10,noise=alls=12:allf=t", "-f", "lavfi", "-i",
                    "sine=440:r=48000:d=10", "-c:v", "libx264", "-preset", "veryfast", "-b:v", "6M", "-maxrate", "6M", "-bufsize", "6M", "-g", "50", "-c:a", "aac", "-shortest",
                    "-f", "mpegts", str(clip)], check=True)
for number, count in enumerate(counts):
    home = work / str(count)
    port = 23400 + number
    for kind in ("config", "data"):
        (home / kind).mkdir(parents=True, exist_ok=True)
    environment = dict(os.environ, QT_QPA_PLATFORM="offscreen", XDG_CONFIG_HOME=str(home / "config"), XDG_DATA_HOME=str(home / "data"))
    side = 1
    while side * side < count:
        side += 1
    # The options make every stream open the file by itself, as different addresses would
    playlist = home / "list.json"
    playlist.write_text(json.dumps({"format": "MultiStreamMonitor workspace", "version": 1,
                                    "streams": [{"id": f"s{i}", "name": f"Stream {i + 1}", "url": str(clip), "options": f"probesize={5000000 + i}"} for i in range(count)],
                                    "walls": [{"layout": {"columns": side, "rows": side}, "slots": [f"s{i}" for i in range(count)]}]}))
    p = subprocess.Popen([program, str(playlist), "--web", str(port), "-f"], env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def status():
        with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/status", timeout=10) as r:
            return json.load(r)["streams"]

    def cpu():
        if os.name == "nt":
            out = subprocess.run(["wmic", "process", "where", f"processid={p.pid}", "get", "KernelModeTime,UserModeTime", "/value"], capture_output=True, text=True).stdout
            return sum(int(line.split("=")[1]) for line in out.split() if "=" in line) / 1e7
        fields = open(f"/proc/{p.pid}/stat").read().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")

    try:
        time.sleep(4)
        first, c0, t0 = status(), cpu(), time.monotonic()
        time.sleep(seconds)
        last, c1, t1 = status(), cpu(), time.monotonic()
        pictures = sum(b["pictures"] - a["pictures"] for a, b in zip(first, last))
        dropped = sum(b["droppedPictures"] - a["droppedPictures"] for a, b in zip(first, last))
        print(f"{count:3} streams: {pictures / (t1 - t0) / count:.1f} pictures/s each, {dropped / max(pictures, 1) * 100:.2f} % dropped, "
              f"{(c1 - c0) / (t1 - t0):.1f} of {os.cpu_count()} cores", flush=True)
    finally:
        p.kill()
        p.wait()
