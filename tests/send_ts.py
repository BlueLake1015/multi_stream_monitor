#!/usr/bin/env python3
"""Sends a transport stream file in real time, unchanged, over UDP or RTP.

usage: send_ts.py FILE udp://GROUP:PORT|rtp://GROUP:PORT [--seconds S] [--drop N] [--gap FROM,TO] [--loop]

  --drop N        leaves out every Nth datagram
  --gap FROM,TO   sends nothing between these seconds
"""
import argparse
import re
import socket
import struct
import sys
import time

parser = argparse.ArgumentParser(usage=__doc__)
parser.add_argument("file")
parser.add_argument("target")
parser.add_argument("--seconds", type=float, default=1e9)
parser.add_argument("--drop", type=int, default=0)
parser.add_argument("--gap", default="")
parser.add_argument("--loop", action="store_true")
args = parser.parse_args()

scheme, host, port = re.fullmatch(r"(udp|rtp)://([\d.]+):(\d+)", args.target.split("?")[0]).groups()
gap = [float(v) for v in args.gap.split(",")] if args.gap else None
with open(args.file, "rb") as f:
    data = f.read()


def pcrs():
    """(position, seconds) of the clock of the first PID that has one"""
    clock_pid = None
    for at in range(0, len(data) - 187, 188):
        if data[at + 3] & 0x20 and data[at + 4] >= 7 and data[at + 5] & 0x10:
            pid = (data[at + 1] & 31) << 8 | data[at + 2]
            clock_pid = clock_pid if clock_pid is not None else pid
            if pid == clock_pid:
                yield at, ((data[at + 6] << 25 | data[at + 7] << 17 | data[at + 8] << 9 | data[at + 9] << 1 | data[at + 10] >> 7)) / 90000


points = list(pcrs())
rate = (points[-1][0] - points[0][0]) / (points[-1][1] - points[0][1])  # bytes per second, for a constant bit rate
out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
if 224 <= int(host.split(".")[0]) < 240:
    out.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
    out.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 0)
size = 188 * 7
start = time.monotonic()
sent = number = 0
while True:
    for at in range(0, len(data), size):
        due = start + sent / rate
        now = time.monotonic()
        if due > now:
            time.sleep(due - now)
        elapsed = time.monotonic() - start
        if elapsed > args.seconds:
            sys.exit()
        chunk = data[at:at + size]
        sent += len(chunk)
        number += 1
        if (args.drop and number % args.drop == 0) or (gap and gap[0] <= elapsed < gap[1]):
            continue
        if scheme == "rtp":
            chunk = struct.pack(">BBHII", 0x80, 33, number & 0xFFFF, int(elapsed * 90000) & 0xFFFFFFFF, 1) + chunk
        out.sendto(chunk, (host, int(port)))
    if not args.loop:
        break
