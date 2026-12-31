# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(vvi VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set(VVI_COMMIT "unknown" CACHE STRING "Commit reported by vvi --version")

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libswscale libavutil)

if(MSVC)
    add_compile_options(/W3)
else()
    add_compile_options(-Wall -Wextra)
    # floats are only compared to choose a value: several at once, then
    set_source_files_properties(src/core/pack.c PROPERTIES COMPILE_OPTIONS -fno-trapping-math)
endif()

add_library(libvvi STATIC
    src/core/chain.c
    src/core/chroma.c
    src/core/combine.c
    src/core/convert.c
    src/core/fields.c
    src/core/fifo.c
    src/core/format.c
    src/core/light.c
    src/core/memory.c
    src/core/overshoot.c
    src/core/pack.c
    src/core/parallel.c
    src/core/picture.c
    src/core/rolloff.c
    src/core/cadence.c
    src/core/thread.c
    src/core/transcode.c
    src/core/version.c
    src/core/window.c
    src/filters/hdr/hdr.c
    src/filters/boost/boost.c
    src/filters/sdr/sdr.c
    src/io/codec_thread.c
    src/io/container.c
    src/io/encoder.c
    src/io/fallback.c
    src/io/input.c
    src/io/output.c
    src/io/pixels.c
    src/io/platform.c
    src/io/sound.c
    src/io/sound_reader.c
    src/io/timeline.c)
set_target_properties(libvvi PROPERTIES OUTPUT_NAME vvi)
target_include_directories(libvvi PUBLIC include)
target_compile_definitions(libvvi PRIVATE
    VVI_VERSION="${PROJECT_VERSION}"
    VVI_COMMIT="${VVI_COMMIT}")
target_link_libraries(libvvi PUBLIC PkgConfig::FFMPEG)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(libvvi PUBLIC Threads::Threads)
endif()
# the mathematical functions are a library of their own on Linux
find_library(MATH_LIBRARY m)
if(MATH_LIBRARY AND NOT MSVC)
    target_link_libraries(libvvi PUBLIC m)
endif()

add_executable(vvi src/cli/main.c)
target_link_libraries(vvi PRIVATE libvvi)
if(WIN32)
    target_link_libraries(vvi PRIVATE shell32)
endif()

# Packaged builds keep the FFmpeg shared libraries in ../lib beside the program
if(APPLE)
    set_target_properties(vvi PROPERTIES INSTALL_RPATH "@loader_path/../lib")
elseif(UNIX)
    set_target_properties(vvi PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
endif()

include(GNUInstallDirs)
install(TARGETS vvi RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

include(CTest)
if(BUILD_TESTING)
    # tests/unit/test_<name>.c
    foreach(name IN ITEMS version fifo chain timeline rolloff window pack encoder cadence sound
            pixels chroma combine hdr boost sdr)
        add_executable(test_${name} tests/unit/test_${name}.c)
        target_link_libraries(test_${name} PRIVATE libvvi)
        add_test(NAME ${name} COMMAND test_${name})
        set_tests_properties(${name} PROPERTIES LABELS unit)
    endforeach()

    # a whole file made by the test, with sound, subtitles and chapters
    add_executable(test_follow tests/test_follow.c)
    target_link_libraries(test_follow PRIVATE libvvi)
    add_test(NAME follow COMMAND test_follow ${CMAKE_BINARY_DIR}/follow)
    set_tests_properties(follow PROPERTIES LABELS functional)

    add_executable(test_crop tests/test_crop.c)
    target_link_libraries(test_crop PRIVATE libvvi)
    add_test(NAME crop COMMAND test_crop ${CMAKE_BINARY_DIR}/crop)
    set_tests_properties(crop PROPERTIES LABELS functional)

    add_test(NAME cli_exit_codes
        COMMAND ${CMAKE_COMMAND} -DVVI=$<TARGET_FILE:vvi>
                -P ${CMAKE_SOURCE_DIR}/tests/cli_exit_codes.cmake)
    set_tests_properties(cli_exit_codes PROPERTIES LABELS functional)

    add_test(NAME transcode
        COMMAND ${CMAKE_COMMAND} -DVVI=$<TARGET_FILE:vvi> -DWORK=${CMAKE_BINARY_DIR}
                -P ${CMAKE_SOURCE_DIR}/tests/transcode.cmake)
    set_tests_properties(transcode PROPERTIES LABELS functional)
endif()
