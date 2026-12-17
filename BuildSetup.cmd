@echo off
setlocal
pushd "%~dp0" || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq delims=" %%v in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%v"
)
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto buildapp
if not defined VSROOT goto fail
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto fail
:buildapp
call Build.cmd
if errorlevel 1 goto fail
pwsh -NoProfile -File Setup\Prepare-Payload.ps1
if errorlevel 1 goto fail
rc /nologo /fo build\Setup.res Setup\Setup.rc
if errorlevel 1 goto fail
cl /nologo /std:c++17 /utf-8 /W4 /WX /O2 /MT /EHsc /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Fo:build\Setup.obj Setup\Setup.cpp /link /nologo /SUBSYSTEM:WINDOWS /MANIFESTUAC:"level='asInvoker' uiAccess='false'" /OUT:build\PaperEX.Caffeine-2.0-Setup-x64.exe build\Setup.res User32.lib Shell32.lib Ole32.lib Advapi32.lib Uuid.lib Version.lib
if errorlevel 1 goto fail
popd
exit /b 0
:fail
popd
exit /b 1
