@echo off
setlocal

REM CMake build for d3d12-minecraft.
REM - Auto-locates the newest Visual Studio with the C++ toolchain via vswhere
REM   (works with VS 2022 / VS 2026 / any future version).
REM - Uses the Ninja generator (parallel builds). The "Visual Studio 17 2022"
REM   generator from the README is not used because it only matches VS 2022,
REM   and CMake 3.29 has no generator for newer VS releases.

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSPATH="

if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
)

if not defined VSPATH (
  echo [ERROR] No Visual Studio installation with the MSVC C++ toolchain was found.
  exit /b 1
)

set "VCVARS=%VSPATH%\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [ERROR] vcvars64.bat not found at "%VCVARS%"
  exit /b 1
)

echo Using toolchain from: %VSPATH%
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1

cmake --build build
exit /b %errorlevel%
