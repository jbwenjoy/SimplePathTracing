@echo off
setlocal
cd /d "%~dp0"
set "config=%~1"
if not defined config set "config=Release"
if /i not "%config%"=="Debug" if /i not "%config%"=="Release" (
  echo Usage: build.cmd [Release^|Debug] [ablation^|clean]
  exit /b 1
)
set "vsdir="
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" goto missing
for /f "usebackq tokens=*" %%i in (`"%vswhere%" -latest -version 17 -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsdir=%%i"
if not defined vsdir goto missing
set "cmake=%vsdir%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%cmake%" set "cmake=cmake"
if not exist build\tmp mkdir build\tmp
set "TEMP=%CD%\build\tmp"
set "TMP=%TEMP%"
if /i "%~2"=="clean" (
  if not exist build\CMakeCache.txt exit /b 0
  "%cmake%" --build build --config %config% --target clean || exit /b 1
  exit /b 0
)
"%cmake%" -S . -B build -G "Visual Studio 17 2022" -A x64 || exit /b 1
if /i "%~2"=="ablation" (
  "%cmake%" --build build --config %config% --target ablation || exit /b 1
  exit /b 0
)
"%cmake%" --build build --config %config% --parallel || exit /b 1
echo Ready: build\bin\%config%\SimplePathTracing.exe
exit /b 0
:missing
echo Visual Studio 2022 with C++ build tools is required.
exit /b 1
