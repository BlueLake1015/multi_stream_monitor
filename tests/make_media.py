#!/usr/bin/env python3
"""Makes the clips for the tests with ffmpeg.

usage: make_media.py DIRECTORY [FFMPEG]
"""
import os
import pathlib
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

target = pathlib.Path(sys.argv[1])
ffmpeg = sys.argv[2] if len(sys.argv) > 2 else "ffmpeg"
target.mkdir(parents=True, exist_ok=True)
os.environ["SVT_LOG"] = "1"  # the AV1 encoder only reports errors


def make(name, *args):
    path = target / name
    if path.exists():
        return
    part = target / f"part-{os.getpid()}-{name}"  # two builds may do this at the same time
    subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-y", *args, str(part)], check=True)
    part.replace(path)


def lavfi(*graphs):
    return [a for g in graphs for a in ("-f", "lavfi", "-i", g)]


x264 = ["-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-g", "25"]
ts = ["-f", "mpegts", "-metadata", "service_provider=MSP"]
jobs = [
    # Three services: a clean one, one with sound on two tracks, an interlaced one with a wide picture
    ("mpts.ts", *lavfi("testsrc2=s=1280x720:r=25:d=8", "sine=440:r=48000:d=8,volume=0.5", "testsrc2=s=640x360:r=25:d=8",
                       "sine=880:r=48000:d=8,volume=0.5", "anullsrc=r=48000:cl=stereo:d=8", "testsrc2=s=720x576:r=25:d=8,setsar=64/45",
                       "anoisesrc=r=48000:d=8:a=0.05"),
     *(a for i in range(7) for a in ("-map", str(i))), *x264, "-c:v:2", "mpeg2video", "-flags:v:2", "+ildct+ilme", "-b:v:2", "2M", "-b:v:0", "2M", "-b:v:1", "1M",
     "-c:a", "aac", "-c:a:1", "mp2", "-c:a:3", "ac3", "-metadata:s:3", "language=eng", "-metadata:s:4", "language=ger",
     "-program", "title=News One:program_num=101:st=0:st=1", "-program", "title=Sport Zwei:program_num=102:st=2:st=3:st=4",
     "-program", "title=Culture 3:program_num=103:st=5:st=6", "-muxrate", "8M", *ts),
    ("clean.ts", *lavfi("testsrc2=s=640x360:r=25:d=6", "sine=440:r=48000:d=6,volume=0.5"), *x264, "-b:v", "1M", "-c:a", "aac", "-muxrate", "2M", *ts),
    ("black.ts", *lavfi("color=black:s=640x360:r=25:d=6", "anullsrc=r=48000:cl=stereo:d=6"), *x264, "-c:a", "aac", "-muxrate", "2M", *ts),
    ("still.ts", *lavfi("smptebars=s=640x360:r=25:d=6", "sine=440:r=48000:d=6,volume=4"), *x264, "-c:a", "aac", "-muxrate", "2M", *ts),
    # A small moving clock in an otherwise still picture
    ("clock.ts", *lavfi("color=0x404040:s=640x360:r=25:d=6[bg];testsrc2=s=64x36:r=25:d=6[t];[bg][t]overlay=560:20"), *x264, "-muxrate", "2M", *ts),
    # Sound that is only recognised by its content: AAC as LATM, and DTS
    ("latm.ts", *lavfi("testsrc2=s=640x360:r=25:d=6", "sine=440:r=48000:d=6,volume=0.5"), "-map", "0", "-map", "1", "-map", "1", *x264, "-c:a:0", "aac", "-strict", "-2",
     "-c:a:1", "dca", "-ac:a:1", "2", "-mpegts_flags", "latm", *ts),
    ("av1.mkv", *lavfi("testsrc2=s=640x360:r=25:d=6"), "-c:v", "libsvtav1", "-preset", "12", "-g", "25", "-pix_fmt", "yuv420p"),
    ("clip.mp4", *lavfi("testsrc2=s=640x360:r=30:d=4", "sine=440:r=44100:d=4"), *x264, "-c:a", "aac"),
    ("hdr.mkv", *lavfi("testsrc2=s=640x360:r=25:d=3,format=yuv420p10le,setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc"),
     "-c:v", "libx264", "-preset", "ultrafast", "-color_trc", "smpte2084", "-colorspace", "bt2020nc", "-color_primaries", "bt2020"),
]
(target / "hls").mkdir(exist_ok=True)
jobs.append(("hls/index.m3u8", *lavfi("testsrc2=s=640x360:r=25:d=6", "sine=440:r=48000:d=6"), *x264, "-c:a", "aac", "-f", "hls", "-hls_time", "2",
             "-hls_playlist_type", "vod", "-hls_segment_filename", str(target / "hls" / "s%d.ts")))
with ThreadPoolExecutor(4) as pool:
    for result in [pool.submit(make, *job) for job in jobs if "/" not in job[0]]:
        result.result()
if not (target / "hls" / "index.m3u8").exists():
    job = jobs[-1]
    subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-y", *job[1:], str(target / job[0])], check=True)


def subtitles():
    """DVB subtitles. FFmpeg only makes them from other pictures, so this writes a Blu-ray subtitle first:
    a white bar of 320 x 40 in the lower half, from second 1 to 3 and from 4 to 6."""
    def segment(time, kind, data):
        return b"PG" + struct.pack(">IIBH", int(time * 90000), 0, kind, len(data)) + data

    width, height = 320, 40
    line = b"\x00" + struct.pack(">H", 0xC000 | width) + b"\x01" + b"\x00\x00"  # one colour over the whole width
    picture = struct.pack(">HH", width, height) + line * height
    sup, number = b"", 0
    for begin, end in ((1, 3), (4, 6)):
        sup += segment(begin, 0x16, struct.pack(">HHBHBBBB", 720, 576, 0x10, number, 0x80, 0, 0, 1) + struct.pack(">HBBHH", 0, 0, 0, 200, 480))
        sup += segment(begin, 0x17, struct.pack(">BBHHHH", 1, 0, 200, 480, width, height))
        sup += segment(begin, 0x14, bytes([0, 0, 1, 235, 128, 128, 255]))
        sup += segment(begin, 0x15, struct.pack(">HBB", 0, 0, 0xC0) + struct.pack(">I", len(picture))[1:] + picture)
        sup += segment(begin, 0x80, b"")
        sup += segment(end, 0x16, struct.pack(">HHBHBBBB", 720, 576, 0x10, number + 1, 0x00, 0, 0, 0)) + segment(end, 0x80, b"")
        number += 2
    (target / "bar.sup").write_bytes(sup)
    make("bar.ts", "-i", str(target / "bar.sup"), "-c:s", "dvbsub", "-metadata:s:s:0", "language=eng", "-f", "mpegts")
    # FFmpeg writes the messages that clear the picture at the end. They belong to seconds 3 and 6.
    make("subtitles.ts", *lavfi("color=0x204060:s=720x576:r=25:d=8"), "-i", str(target / "bar.ts"), "-map", "0", "-map", "1", *x264, "-c:s", "copy",
         "-bsf:s", "setts=ts=(1+N*1.5+mod(N\\,2)*0.5)/TB", *ts)


def captions():
    """Closed captions (CEA-608 in the video): the text HELLO WORLD, again and again"""
    raw = target / "plain.h264"
    subprocess.run([ffmpeg, "-loglevel", "error", "-nostdin", "-y", *lavfi("testsrc2=s=640x360:r=25:d=6"), *x264, "-bf", "0", "-x264-params", "slices=1:sliced-threads=0",
                    "-f", "h264", str(raw)], check=True)
    text = "HELLO WORLD "
    pairs = [(0x14, 0x25)] * 2 + [(0x14, 0x2D)] * 2 + [(0x14, 0x70)] * 2 + [(ord(a), ord(b)) for a, b in zip(text[::2], text[1::2])] + [(0, 0)] * 13

    def parity(b):
        return b | (0x80 if bin(b).count("1") % 2 == 0 else 0)

    out, frame = b"", 0
    for nal in raw.read_bytes().split(b"\x00\x00\x01")[1:]:
        nal = nal.rstrip(b"\x00")
        if nal[0] & 31 in (1, 5):
            a, b = pairs[frame % len(pairs)]
            data = b"\xb5\x00\x31GA94\x03\x41\xff\xfc" + bytes([parity(a), parity(b)]) + b"\xff"
            out += b"\x00\x00\x00\x01\x06\x04" + bytes([len(data)]) + data + b"\x80"
            frame += 1
        out += b"\x00\x00\x00\x01" + nal
    (target / "captions.h264").write_bytes(out)
    make("captions.ts", "-r", "25", "-i", str(target / "captions.h264"), "-c", "copy", *ts)


for name, function in (("subtitles.ts", subtitles), ("captions.ts", captions)):
    if not (target / name).exists():
        function()
