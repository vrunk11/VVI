@echo off
rem build.bat - configure and build into .\build
rem
rem Usage: build.bat [extra cmake arguments...]
rem   Dependencies come from a project-local vcpkg (vcpkg.json), cloned on first
rem   use; the first run builds FFmpeg and takes a while. The compiler is MSVC
rem   when cl.exe is on PATH, otherwise MinGW-w64 gcc.
rem
rem SPDX-License-Identifier: GPL-3.0-or-later
rem SPDX-FileCopyrightText: 2026 vrunk11

setlocal
cd /d "%~dp0"

set "VCPKG_DIR=%CD%\vcpkg"
if not exist "%VCPKG_DIR%\.git" (
    git clone https://github.com/microsoft/vcpkg.git "%VCPKG_DIR%" || goto :error
)
if not exist "%VCPKG_DIR%\vcpkg.exe" (
    call "%VCPKG_DIR%\bootstrap-vcpkg.bat" -disableMetrics || goto :error
)

set "TRIPLET=x64-mingw-dynamic"
set "HOST_ARG=-DVCPKG_HOST_TRIPLET=x64-mingw-dynamic"
where cl >nul 2>&1 && (set "TRIPLET=x64-windows" & set "HOST_ARG=")

set "GENERATOR="
where ninja >nul 2>&1 && set "GENERATOR=-G Ninja"

set "COMMIT=unknown"
for /f "delims=" %%C in ('git rev-parse --short HEAD 2^>nul') do set "COMMIT=%%C"

cmake -S . -B build %GENERATOR% ^
    -DCMAKE_BUILD_TYPE=Release ^
    "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_DIR%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_TARGET_TRIPLET=%TRIPLET% %HOST_ARG% ^
    "-DPKG_CONFIG_EXECUTABLE=%CD%\build\vcpkg_installed\%TRIPLET%\tools\pkgconf\pkgconf.exe" ^
    -DVVI_COMMIT=%COMMIT% %* || goto :error
cmake --build build --config Release --parallel || goto :error

echo Build complete: the program is in build\bin
exit /b 0

:error
echo Build failed.
exit /b 1
