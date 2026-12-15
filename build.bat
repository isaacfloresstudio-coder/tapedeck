@echo off
rem ---------------------------------------------------------------------------
rem  TapeDeck quick build
rem
rem    build.bat              Release build
rem    build.bat debug        Debug build
rem    build.bat run          Release build, then launch it
rem    build.bat debug run    Debug build, then launch it
rem    build.bat clean        Wipe the build folder, reconfigure, Release build
rem                           (use this after adding new .cpp/.h files)
rem    build.bat nopause      Never wait for a keypress (scripts/CI)
rem
rem  Double-clicking it in Explorer does a Release build and keeps the window open.
rem ---------------------------------------------------------------------------
setlocal EnableExtensions

cd /d "%~dp0"

set "FIND=%SystemRoot%\System32\find.exe"
set "CONFIG=Release"
set "RUN=0"
set "CLEAN=0"
set "NOPAUSE=0"
for %%A in (%*) do (
    if /i "%%~A"=="debug"   set "CONFIG=Debug"
    if /i "%%~A"=="release" set "CONFIG=Release"
    if /i "%%~A"=="run"     set "RUN=1"
    if /i "%%~A"=="clean"   set "CLEAN=1"
    if /i "%%~A"=="nopause" set "NOPAUSE=1"
)

rem Find cmake: PATH first, then the default install location.
set "CMAKE=cmake"
where cmake >nul 2>&1
if errorlevel 1 (
    if exist "%ProgramFiles%\CMake\bin\cmake.exe" (
        set "CMAKE=%ProgramFiles%\CMake\bin\cmake.exe"
    ) else (
        echo [ERROR] CMake not found. Install it from https://cmake.org/download/
        goto :fail
    )
)

rem A running TapeDeck locks the exe and the link step fails (LNK1168).
tasklist /FI "IMAGENAME eq TapeDeck.exe" 2>nul | "%FIND%" /i "TapeDeck.exe" >nul
if not errorlevel 1 (
    echo TapeDeck.exe is in use. Close TapeDeck and retry.
    exit /b 1
)

if "%CLEAN%"=="1" (
    echo Removing build folder...
    rmdir /s /q build 2>nul
)

rem Configure on first run (or after clean).
if not exist "build\CMakeCache.txt" (
    echo Configuring - the first run downloads JUCE and takes a few minutes...
    "%CMAKE%" -B build
    if errorlevel 1 goto :fail
)

echo Building %CONFIG%...
"%CMAKE%" --build build --config %CONFIG% -- /m /v:minimal /nologo
if errorlevel 1 goto :fail

set "EXE=%~dp0build\TapeDeck_artefacts\%CONFIG%\TapeDeck.exe"
echo.
echo [OK] %EXE%

if "%RUN%"=="1" start "" "%EXE%"

call :maybe_pause
exit /b 0

:fail
echo.
echo [FAILED] Build did not complete - see the errors above.
call :maybe_pause
exit /b 1

:maybe_pause
rem Explorer runs a double-clicked script as  cmd /c ""<full path>\build.bat" "
rem so only pause when the full path is on the command line.
if "%NOPAUSE%"=="1" exit /b 0
echo %cmdcmdline% | "%FIND%" /i "%~f0" >nul
if not errorlevel 1 pause
exit /b 0
