# Architecture

`core` receives, decodes and measures. It knows nothing of Qt. `app` is the Qt program.

```
            thread             thread                        two threads per channel
 network ─> receiver ─> Fifo ─> demultiplexer ─┬─> Channel (service 101) ─> video: decode, measure, scale ─> Picture
                │                              │                         └> audio: decode, measure ────────> AudioOutput
                └─> TsAnalyzer                 └─> Channel (service 102) ...

 user interface, 10 x per second:  Monitor ─> observe() ─> AlarmTracker ─> event log, notifications
                 60 x per second:  Wall ─> Tile ─> newest Picture
```

| | |
|---|---|
| [Source](../core/Source.h) | One address. Receives, reconnects, splits into programmes. All streams with the same address share it. |
| [TsAnalyzer](../core/TsAnalyzer.h) | Tables, bit rates, TR 101 290 and SCTE 35, from the bytes before FFmpeg sees them |
| [Channel](../core/Channel.h) | One programme: decoders, clock, meters, recording |
| [Hardware](../core/Hardware.h) | Finds a decoder for the GPU and copies its pictures |
| [PlayClock.h](../core/PlayClock.h) | `Timeline` makes timestamps continuous, `PlayClock` decides when something is shown |
| [Alarm](../core/Alarm.h) | `observe()` finds what is wrong now, `AlarmTracker` applies the rules over time |
| [Worker](../core/Worker.h) | Threads that are used again |
| [Monitor](../app/src/Monitor.h) | The streams of the workspace, asks the core for measurements |
| [Wall](../app/src/Wall.h) | Tiles, pages, layouts |
| [Workspace](../app/src/Workspace.h), [AppSettings](../app/src/AppSettings.h) | What belongs to a task, and what to the computer |

## Decisions

**Pictures are scaled in the decoder threads, to the size of the tile.** What is left for the user interface is
copying, so that a wall needs no GPU and works over remote desktop. A tile tells its size with `Monitor::setView()`; streams
on another page are decoded and measured but not converted.

**No thread waits for the user interface**, which only asks for the latest state.

**The receiver does nothing slow.** It gives the data to the analyzer and a buffer of up to 64 MB.

**Transport streams are opened without `avformat_find_stream_info()`**, which waits for seconds until it knows
everything about all services. The decoders find out themselves.

**`Timeline` hides jumps of the timestamps** (repeated files, restarted encoders, the overflow after 26 hours). It moves all
streams of a programme by the same amount, so that sound and picture stay together.

**Live streams set the pace**: `PlayClock` moves everything back when data comes too late and slowly reduces a
delay that has become too long. Files and HTTP are read one second ahead instead.

**A decoder uses either the GPU or the processor**, never both by turns. FFmpeg would go over to software inside a decoder, but
the decoder of AV1 that knows GPUs has no software part, and the program would not notice. So `Channel` opens a new decoder with
the next method when the GPU refuses a stream or fails, and gives it the same packet again.

**Input threads never end** (`Worker`). libsrt has an object per thread; in DLLs built with MinGW its
destruction damages the heap. This was found with the FFmpeg package used here and SRT 1.5.7.

**Intervals of live streams are measured by arrival, those of files by their PCR**, because files are read in bursts.
