@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not defined VSCMD_ARG_TGT_ARCH (
    set "NEED_VS=1"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" set "NEED_VS=1"
if defined NEED_VS (
    for /f "usebackq delims=" %%v in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%v"
)
if defined NEED_VS if not defined VSROOT goto :no_vs
if defined NEED_VS call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :failed
if not exist build mkdir build
rc /nologo /fo build\Caffeine.res Native\Caffeine.rc
if errorlevel 1 goto :failed
cl /nologo /std:c++17 /utf-8 /W4 /WX /O2 /MT /EHsc /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Fo:build\ Native\Caffeine.cpp Native\VirtualDisplay.cpp /link /nologo /SUBSYSTEM:WINDOWS /MANIFESTUAC:"level='asInvoker' uiAccess='false'" /OUT:build\PaperEX.Caffeine.exe build\Caffeine.res User32.lib Shell32.lib Setupapi.lib Cfgmgr32.lib Swdevice.lib
if errorlevel 1 goto :failed
popd
exit /b 0
:no_vs
echo MSVC x64 not found. Install Visual Studio Build Tools with Desktop development with C++ and the Windows SDK.
:failed
popd
exit /b 1
