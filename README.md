# Multi Stream Monitor

Shows and watches many video streams at once, for Windows and Linux. Built on Qt 6 and FFmpeg.

![The main window](docs/screenshot.png)

- **Video walls** - grids up to 12 × 12, layouts with large and small tiles or your own, several
  pages that change by themselves, any number of walls on several screens
- **Mosaic of a multiplex** - all services of a transport stream from one connection
- **Alarms** - no signal, lost service or PID, black, frozen, silent, too loud, packet loss,
  TR 101 290 and more, each with its own limits, also per stream
- **Notifications** - on the tile, by sound, e-mail, SNMP trap and web hook; CSV files with all events
- **Measurements** - level meters and EBU R 128 loudness of all audio tracks, bit rates of every PID,
  picture format, programme guide, SCTE 35
- **More** - recording without conversion, pictures, DVB subtitles and closed captions, a view for web browsers

## Inputs

| | |
|---|---|
| `udp://239.1.1.1:1234`, `rtp://...` | Multicast and unicast. `udp://10.0.0.5@239.1.1.1:1234` receives on the network interface with the address 10.0.0.5 |
| `srt://host:port`, `srt://0.0.0.0:port?mode=listener` | SRT as caller or listener |
| `https://.../index.m3u8`, `.mpd`, `http://.../stream.ts` | HLS, MPEG-DASH, transport streams over HTTP |
| `rtsp://...`, `rtmp://...` | |
| Files | Everything FFmpeg can play; repeated |
| `v4l2:/dev/video0`, `dshow:video=Name` | Capture devices |
| `lavfi:testsrc2[out0];sine[out1]` | Test signals |

DVB tuners, SDI and ASI cards are not controlled directly. On Linux a tuned DVB adapter can be
read as a file, `/dev/dvb/adapter0/dvr0`.

## Use

**Add stream** takes an address; **Find services** lists what is in a multiplex, and every
checked service gets a tile. Files, playlists (`.m3u`) and links can be dropped on the wall.
Tiles are moved by dragging. A double click enlarges one and plays its sound. The menu of a
tile also offers a **clock** and the **alarm view**, which always shows the stream with the most
urgent alarm.

| Key | | Key | |
|---|---|---|---|
| Enter, double click | Enlarge | F11 | Full screen |
| M | Listen | Page Up, Page Down | Change the page |
| Space | Start, stop | R | Record |
| A, Ctrl+A | Acknowledge alarms, of all streams | P | Save picture |
| F2 | Properties | Ctrl+1 ... Ctrl+7 | Overlays |
| Ctrl+T | Add stream | Ctrl+Shift+N | New wall |

What is open is saved all the time and comes back at the next start. **Workspace > Save as**
makes a file that can be opened on another PC.

```
MultiStreamMonitor --all-services udp://239.1.1.1:1234 --layout 4x3 --full-screen --screen 2
MultiStreamMonitor channels.m3u
MultiStreamMonitor studio.json --snapshot wall.png --after 10
```

`--help` lists all options. `msm-probe ADDRESS` prints the measurements of one stream without a window.

### Alarms

**Workspace > Settings > Alarms** sets for each alarm how severe it is, its limit, and how long the
condition has to last. A cause hides its consequences: a stream without a signal is not
reported as silent. The audio alarms watch the track that is chosen for listening.

An alarm blinks and beeps until it is acknowledged. [Notifications](docs/NOTIFICATIONS.md) describes the
messages for other systems and the web view.

TR 101 290 is checked in software. PCR accuracy (2.4) is not measured, because it needs hardware
timestamps. The checks of the DVB tables (priority 3) only apply to tables that a stream has.

### How many streams

Decoding and measuring takes the time, not showing. An AMD Ryzen 7 3700X with 8 cores from 2019, without
a graphics card, manages 49 streams of 1920 × 1080p25 H.264 at 6 Mbit/s at the full picture rate
(`tests/load.py` measures it). When a computer is too slow, a note in the event list says so. **Settings > Decoding** then
has two faster modes, of which *Only key pictures* needs the least.

### Decoding with the GPU

**Settings > Decoding > Decode with the GPU where possible** is off at first. The details of a stream then show what
really decodes it, for example `h264, d3d11va` or only `h264` for the processor.

| | Windows | Linux |
|---|---|---|
| NVIDIA | Direct3D 11, NVDEC | NVDEC, VDPAU |
| Intel, AMD | Direct3D 11, DXVA2 | VA-API |

The codecs depend on the GPU: usually H.264, HEVC, VP9 and MPEG-2, on newer ones AV1. When a GPU does not know a format, has too
many streams or fails, the next method and at last the processor takes over. The pictures are copied to normal memory,
which takes a part of the gain.

The tests use a stand-in for the driver of an NVIDIA GPU (`tests/fake_gpu.c`). It has not been tried with real GPUs yet.

## Build

### Linux

Ubuntu 24.04 or later; FFmpeg 6.1 and Qt 6.4 are the minimum versions.

```bash
sudo apt install build-essential cmake ninja-build pkg-config qt6-base-dev \
     libavcodec-dev libavdevice-dev libavfilter-dev libavformat-dev libswscale-dev libswresample-dev
cmake --preset release && cmake --build --preset release
build/bin/MultiStreamMonitor
cpack --config build/CPackConfig.cmake -B dist      # .deb and .tar.gz
```

Multicast at high bit rates needs a larger buffer than the kernel allows by default:
`sudo sysctl -w net.core.rmem_max=8388608`.

### Windows

Open `MultiStreamMonitor_vs2022.sln` or `MultiStreamMonitor_vs2026.sln` and build. Neither CMake nor an extension for
Qt is needed. Two libraries have to be there:

| Library | Expected in | Property |
|---|---|---|
| Qt 6 for MSVC, x64 | `C:\Qt\6.8.3\msvc2022_64` | `MsmQtDir` |
| FFmpeg 6.1 or later, shared, with `bin`, `include` and `lib` | `deps\ffmpeg` | `MsmFFmpegDir` |

FFmpeg can only use the GPU methods it was built with: `ffmpeg -hwaccels` lists them, and `d3d11va` should be there.
`scripts/build_ffmpeg_windows.sh` makes such a build on Linux from the sources in `msp_project`.

For other places set environment variables with the names of the properties, or write a file `vs\local.props`, which git ignores:

```xml
<Project>
  <PropertyGroup>
    <MsmQtDir>D:\Qt\6.9.0\msvc2022_64</MsmQtDir>
  </PropertyGroup>
</Project>
```

The result is in `out\vs2022\Release` or `out\vs2026\Release` with all DLLs. From Linux,
`scripts/windows_build.sh Release test package` builds with both versions on a PC that is reachable over SSH, runs
the tests there and makes a `.zip` that needs no installation.

A new source file belongs in the `CMakeLists.txt`; `scripts/gen_vs_projects.py` then updates the Visual Studio projects.

## Tests

```bash
ctest --test-dir build -j 8     # about 20 seconds; needs ffmpeg and Python
tests/sanitizers.sh             # ThreadSanitizer, AddressSanitizer, UBSan
```

[Architecture](docs/ARCHITECTURE.md) shows how the program is put together.

## Licences of the components

Qt and FFmpeg are used as shared libraries under the LGPL. An FFmpeg build that contains x264 or
x265 is under the GPL, which then applies to a package that contains it. miniaudio (`third_party/`) is
public domain or MIT-0.
