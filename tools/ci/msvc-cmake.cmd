@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Use the same encoding for CMake's /showIncludes probe and Ninja's builds.
setlocal
if not defined VSCMD_VER (
    set "vs="
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vs=%%i"
    if not defined vs (
        echo Open an x64 Visual Studio developer prompt with the C++ tools installed. 1>&2
        exit /b 1
    )
)
if not defined VSCMD_VER call "%vs%\VC\Auxiliary\Build\vcvars64.bat"
if not defined VSCMD_VER exit /b 1
for /f "tokens=2 delims=:" %%i in ('chcp') do set "original=%%i"
chcp 65001 >nul || exit /b 1
cmake %*
set "result=%errorlevel%"
if defined original chcp %original% >nul
exit /b %result%
