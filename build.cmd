@echo off
rem Builds ToneDock.exe with Microsoft's C++ Build Tools and the Windows SDK. Nothing is downloaded.
setlocal
set "PATH=%PATH%;C:\Program Files (x86)\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath 2^>nul`) do set "VS=%%i"
if not defined VS set "VS=C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
rem Work files hold local folder names, so they stay out of the project folder.
set "OBJ=%TEMP%\ToneDockBuild"
if not exist build mkdir build
if not exist "%OBJ%" mkdir "%OBJ%"
set "CF=/nologo /std:c++17 /EHsc /W3 /O2 /GL /Gy /MT /GS /guard:cf /utf-8 /DNDEBUG /Brepro /experimental:deterministic "/pathmap:%CD%=." "
set "LF=/link /Brepro /LTCG /OPT:REF /OPT:ICF /guard:cf /DYNAMICBASE /HIGHENTROPYVA /CETCOMPAT /DEPENDENTLOADFLAG:0x800"
set "LIBS=ole32.lib runtimeobject.lib mmdevapi.lib avrt.lib user32.lib gdi32.lib shell32.lib advapi32.lib dwmapi.lib d2d1.lib dwrite.lib version.lib uuid.lib propsys.lib"
if "%1"=="test" (
  cl %CF% "/Fo%OBJ%\\" /Febuild\enginetest.exe tests\enginetest.cpp src\engine.cpp %LF% %LIBS%
  exit /b
)
if "%1"=="screens" (
  cl %CF% "/Fo%OBJ%\\" /Febuild\screens.exe graphics\screens.cpp src\config.cpp src\engine.cpp %LF% %LIBS% windowscodecs.lib
  exit /b
)
rc /nologo /fo "%OBJ%\app.res" src\app.rc || exit /b 1
cl %CF% "/Fo%OBJ%\\" /FeToneDock.exe src\main.cpp src\ui.cpp src\audio.cpp src\engine.cpp src\config.cpp "%OBJ%\app.res" %LF% /SUBSYSTEM:WINDOWS %LIBS%
