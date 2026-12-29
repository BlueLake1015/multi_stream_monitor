# Receiving, decoding and measuring, without Qt
add_library(MsmCore STATIC
  Alarm.cpp Alarm.h
  AudioMeter.cpp AudioMeter.h
  AudioOutput.cpp AudioOutput.h
  Channel.cpp Channel.h
  FFmpeg.h
  Hardware.cpp Hardware.h
  Log.cpp Log.h
  PacketQueue.h
  PlayClock.h
  Recorder.cpp Recorder.h
  SiTables.inc
  SiText.cpp SiText.h
  Source.cpp Source.h
  Timing.h
  TsAnalyzer.cpp TsAnalyzer.h
  VideoAnalyzer.cpp VideoAnalyzer.h
  Worker.cpp Worker.h)
target_include_directories(MsmCore PUBLIC .)
target_include_directories(MsmCore SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/miniaudio")
target_link_libraries(MsmCore PUBLIC
  FFmpeg::avdevice FFmpeg::avfilter FFmpeg::avformat FFmpeg::avcodec FFmpeg::swscale FFmpeg::swresample FFmpeg::avutil
  Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(MsmCore PUBLIC winmm ole32)
endif()
