set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(MSM_FFMPEG ffmpeg HINTS "${FFMPEG_ROOT}/bin")

set(media "${CMAKE_CURRENT_BINARY_DIR}/media")
add_test(NAME media COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/make_media.py" "${media}" "${MSM_FFMPEG}")
set_tests_properties(media PROPERTIES FIXTURES_SETUP media)

add_test(NAME vs_projects COMMAND Python3::Interpreter "${PROJECT_SOURCE_DIR}/scripts/gen_vs_projects.py" --check)

# Every test function is a test of its own, so that they run at the same time
function(msm_add_tests name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE MsmUi Qt6::Test)
  target_compile_definitions(${name} PRIVATE "MSM_MEDIA_DIR=\"${media}\"" "MSM_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\""
    "MSM_PYTHON=\"${Python3_EXECUTABLE}\"" "MSM_FFMPEG=\"${MSM_FFMPEG}\"")
  file(STRINGS ${name}.cpp lines REGEX "^    void [A-Za-z0-9]+\\(\\)( //.*)?$")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${name}.cpp)
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^    void ([A-Za-z0-9]+)\\(\\).*" "\\1" function "${line}")
    if(function MATCHES "^(init|cleanup)")
      continue()
    endif()
    add_test(NAME "${name}.${function}" COMMAND ${name} ${function})
    set_tests_properties("${name}.${function}" PROPERTIES TIMEOUT 60
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_RUNTIME_DIR=${CMAKE_CURRENT_BINARY_DIR}")
    if(NOT name STREQUAL test_core)
      set_tests_properties("${name}.${function}" PROPERTIES FIXTURES_REQUIRED media)
    endif()
  endforeach()
endfunction()

# Stands in for the driver of a GPU. In a folder of its own, where no other program finds it.
foreach(library cuda nvcuvid)
  add_library(fake_${library} SHARED fake_gpu.c)
  set_target_properties(fake_${library} PROPERTIES OUTPUT_NAME ${library} SOVERSION 1 AUTOMOC OFF
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_gpu" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/test_gpu")
endforeach()
if(WIN32)
  set_target_properties(fake_cuda PROPERTIES OUTPUT_NAME nvcuda)
endif()

msm_add_tests(test_core)
msm_add_tests(test_streams)
add_dependencies(test_streams fake_cuda fake_nvcuvid)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test_ui.cpp")
  msm_add_tests(test_ui)
endif()
