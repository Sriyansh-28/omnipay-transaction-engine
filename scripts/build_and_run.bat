@echo off
rem Builds, tests and measures the C++ engine on Windows. Stops at the first step that fails.
setlocal
cd /d "%~dp0.."

rem Visual Studio brings the compiler and CMake. Its installer can tell where it is.
set "VS="
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo Could not find Visual Studio with the C++ tools.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cmake -S . -B build || exit /b 1
cmake --build build --config Release || exit /b 1
ctest --test-dir build -C Release --output-on-failure || exit /b 1
cmake --build build --config Release --target benchmark || exit /b 1
