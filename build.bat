@echo off
setlocal enableextensions

rem -----------------------------------------------------------------
rem Abbey DMA Test - Windows build script (MSVC, x64, via CMake)
rem -----------------------------------------------------------------
rem Requirements:
rem   - Visual Studio 2022 with "Desktop development with C++" workload
rem   - CMake 3.16+ (bundled with VS, or from https://cmake.org)
rem -----------------------------------------------------------------

pushd "%~dp0"

cmake -S . -B build -A x64 -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 (echo [CMake configure failed] & popd & exit /b 1)

cmake --build build --config Release -j
if errorlevel 1 (echo [Build failed] & popd & exit /b 1)

copy /Y "build\Release\abbey-dma-test.exe" ".\abbey-dma-test.exe" >nul

echo.
echo === Build OK ===
echo Output: %~dp0abbey-dma-test.exe
popd
endlocal
