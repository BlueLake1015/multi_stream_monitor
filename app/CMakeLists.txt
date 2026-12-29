set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Network Widgets)
if(NOT WIN32)
  find_package(Qt6 QUIET OPTIONAL_COMPONENTS DBus)
endif()

# Everything except main(), shared with the tests
add_library(MsmUi STATIC
  src/AppSettings.cpp src/AppSettings.h
  src/DetailsPanel.cpp src/DetailsPanel.h
  src/EventLog.cpp src/EventLog.h
  src/HistoryPlot.cpp src/HistoryPlot.h
  src/KeepAwake.cpp src/KeepAwake.h
  src/Layout.cpp src/Layout.h
  src/LayoutDialog.cpp src/LayoutDialog.h
  src/MainWindow.cpp src/MainWindow.h
  src/Monitor.cpp src/Monitor.h
  src/Notifier.cpp src/Notifier.h
  src/RulesEditor.cpp src/RulesEditor.h
  src/ServiceFinder.cpp src/ServiceFinder.h
  src/SettingsDialog.cpp src/SettingsDialog.h
  src/StreamDialog.cpp src/StreamDialog.h
  src/StreamPanel.cpp src/StreamPanel.h
  src/Theme.cpp src/Theme.h
  src/Wall.cpp src/Wall.h
  src/WebServer.cpp src/WebServer.h
  src/Workspace.cpp src/Workspace.h)
target_include_directories(MsmUi PUBLIC src)
target_link_libraries(MsmUi PUBLIC MsmCore Qt6::Core Qt6::Gui Qt6::Network Qt6::Widgets)
target_compile_definitions(MsmUi PUBLIC "MSM_VERSION=\"${PROJECT_VERSION}\"")
if(TARGET Qt6::DBus)
  target_link_libraries(MsmUi PRIVATE Qt6::DBus)
  target_compile_definitions(MsmUi PRIVATE MSM_HAVE_DBUS)
endif()

add_executable(MultiStreamMonitor src/main.cpp)
target_link_libraries(MultiStreamMonitor PRIVATE MsmUi)
if(WIN32)
  set_target_properties(MultiStreamMonitor PROPERTIES WIN32_EXECUTABLE ON)
  target_sources(MultiStreamMonitor PRIVATE resources/msm.rc)
  if(MSVC)
    target_link_options(MultiStreamMonitor PRIVATE /MANIFEST:NO) # comes from the .rc file
  endif()
else()
  install(FILES resources/multistreammonitor.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
  install(FILES resources/multistreammonitor.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
  # Draws the icon files from the same code as the icon of the window
  add_executable(make_icons EXCLUDE_FROM_ALL resources/make_icons.cpp)
  target_link_libraries(make_icons PRIVATE MsmUi)
endif()
install(TARGETS MultiStreamMonitor RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
