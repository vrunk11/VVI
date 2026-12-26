# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(vvi VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set(VVI_COMMIT "unknown" CACHE STRING "Commit reported by vvi --version")

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswscale libavutil)

if(MSVC)
    add_compile_options(/W3)
else()
    add_compile_options(-Wall -Wextra)
endif()

add_library(libvvi STATIC
    src/core/fifo.c
    src/core/transcode.c
    src/core/version.c
    src/io/input.c
    src/io/output.c
    src/io/platform.c)
set_target_properties(libvvi PROPERTIES OUTPUT_NAME vvi)
target_include_directories(libvvi PUBLIC include)
target_compile_definitions(libvvi PRIVATE
    VVI_VERSION="${PROJECT_VERSION}"
    VVI_COMMIT="${VVI_COMMIT}")
target_link_libraries(libvvi PUBLIC PkgConfig::FFMPEG)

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
    add_executable(test_version tests/unit/test_version.c)
    target_link_libraries(test_version PRIVATE libvvi)
    add_test(NAME version COMMAND test_version)
    set_tests_properties(version PROPERTIES LABELS unit)

    add_test(NAME cli_exit_codes
        COMMAND ${CMAKE_COMMAND} -DVVI=$<TARGET_FILE:vvi>
                -P ${CMAKE_SOURCE_DIR}/tests/cli_exit_codes.cmake)
    set_tests_properties(cli_exit_codes PROPERTIES LABELS functional)

    add_executable(test_fifo tests/unit/test_fifo.c)
    target_link_libraries(test_fifo PRIVATE libvvi)
    add_test(NAME fifo COMMAND test_fifo)
    set_tests_properties(fifo PROPERTIES LABELS unit)

    add_test(NAME transcode
        COMMAND ${CMAKE_COMMAND} -DVVI=$<TARGET_FILE:vvi> -DWORK=${CMAKE_BINARY_DIR}
                -P ${CMAKE_SOURCE_DIR}/tests/transcode.cmake)
    set_tests_properties(transcode PROPERTIES LABELS functional)
endif()
