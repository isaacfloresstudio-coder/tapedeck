@echo off
rem ---------------------------------------------------------------------------
rem  TapeDeck Android build  -  double-click it, or run from a terminal:
rem
rem    android\build_android.bat              Release APK -> android\TapeDeck.apk
rem                                           (installed automatically if a phone/tablet
rem                                           is plugged in with USB debugging on)
rem    android\build_android.bat debug        Debug APK instead (bigger, slower, for debugging)
rem    android\build_android.bat noinstall    Build only, even if a device is connected
rem    android\build_android.bat nopause      Never wait for a keypress (scripts)
rem
rem  Full Gradle output goes to android\gradle_build.log.
rem  Needs: Android Studio (for its JDK + SDK/NDK) and one desktop build.bat run first
rem  (that downloads JUCE, which this project uses from build\_deps\juce-src).
rem ---------------------------------------------------------------------------
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

set "FIND=%SystemRoot%\System32\find.exe"
set "FINDSTR=%SystemRoot%\System32\findstr.exe"
set "CONFIG=Release"
set "TASK=assembleRelease"
set "APKDIR=Builds\Android\app\build\outputs\apk\release_\release"
set "AUTOINSTALL=1"
set "NOPAUSE=0"
set "LOG=%~dp0gradle_build.log"
for %%A in (%*) do (
    if /i "%%~A"=="debug" (
        set "CONFIG=Debug"
        set "TASK=assembleDebug"
        set "APKDIR=Builds\Android\app\build\outputs\apk\debug_\debug"
    )
    if /i "%%~A"=="noinstall" set "AUTOINSTALL=0"
    if /i "%%~A"=="nopause" set "NOPAUSE=1"
)

echo ============================================================
echo  TapeDeck for Android - %CONFIG% build
echo ============================================================

if not defined JAVA_HOME if exist "%ProgramFiles%\Android\Android Studio\jbr\bin\java.exe" set "JAVA_HOME=%ProgramFiles%\Android\Android Studio\jbr"
if not defined JAVA_HOME (
    echo [ERROR] No JDK found. Install Android Studio, or set JAVA_HOME.
    goto :fail
)
if not defined ANDROID_HOME set "ANDROID_HOME=%LOCALAPPDATA%\Android\Sdk"
set "ADB=%ANDROID_HOME%\platform-tools\adb.exe"

if not exist "..\build\_deps\juce-src\modules" (
    echo [ERROR] JUCE not downloaded yet - run build.bat in the repo root once first.
    goto :fail
)

rem APKs are signed with the standard Android debug key; create it if this machine has none.
if not exist "%USERPROFILE%\.android\debug.keystore" (
    echo Creating the Android debug signing key...
    if not exist "%USERPROFILE%\.android" mkdir "%USERPROFILE%\.android"
    "%JAVA_HOME%\bin\keytool.exe" -genkeypair -keystore "%USERPROFILE%\.android\debug.keystore" -storepass android -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >nul
    if errorlevel 1 goto :fail
)

rem Regenerate the Android Studio project from TapeDeck.jucer (picks up new/removed source files).
set "PROJUCER=..\build\projucer\extras\Projucer\Projucer_artefacts\Release\Projucer.exe"
if not exist "%PROJUCER%" (
    echo [1/3] Building Projucer once - this takes a few minutes...
    cmake -S ..\build\_deps\juce-src -B ..\build\projucer -DJUCE_BUILD_EXTRAS=ON -DJUCE_BUILD_EXAMPLES=OFF >nul
    if errorlevel 1 goto :fail
    cmake --build ..\build\projucer --config Release --target Projucer -- /m /v:minimal /nologo
    if errorlevel 1 goto :fail
)
echo [1/3] Generating the Android Studio project...
"%PROJUCER%" --resave TapeDeck.jucer >nul
if errorlevel 1 goto :fail

echo [2/3] Compiling - usually 30 s, up to ~5 min after big changes...
pushd Builds\Android
call ".\gradlew.bat" %TASK% --console=plain > "%LOG%" 2>&1
set "RESULT=!ERRORLEVEL!"
popd
if not "%RESULT%"=="0" (
    echo.
    echo ---- errors from gradle_build.log ----
    "%FINDSTR%" /i /c:"error:" /c:"What went wrong" "%LOG%"
    goto :fail
)

set "APK="
for %%F in ("%APKDIR%\*.apk") do set "APK=%%~fF"
if not defined APK (
    echo [ERROR] Gradle finished but no APK was found in %APKDIR%.
    goto :fail
)
copy /y "%APK%" "%~dp0TapeDeck.apk" >nul
set "APK=%~dp0TapeDeck.apk"

echo [3/3] Looking for a connected phone/tablet...
set "TARGET="
set "EMU="
if exist "%ADB%" (
    for /f "skip=1 tokens=1,2" %%a in ('""%ADB%" devices"') do (
        if "%%b"=="device" (
            echo %%a | "%FIND%" "emulator-" >nul
            if errorlevel 1 (set "TARGET=%%a") else (set "EMU=%%a")
        )
    )
)
if not defined TARGET set "TARGET=%EMU%"

echo.
echo ============================================================
echo  [OK] Built: %APK%
echo ============================================================

if "%AUTOINSTALL%"=="1" if defined TARGET (
    echo Installing on device %TARGET%...
    "%ADB%" -s %TARGET% install -r -g "%APK%"
    if errorlevel 1 (
        echo [ERROR] Install failed - see the message above. If it says the signatures don't match,
        echo     uninstall TapeDeck from the device once, then run this again.
        goto :fail
    )
    "%ADB%" -s %TARGET% shell monkey -p com.isaac.tapedeck -c android.intent.category.LAUNCHER 1 >nul 2>&1
    echo [OK] Installed and launched TapeDeck on %TARGET%.
    goto :done
)

echo No device connected, so nothing was installed. To get it on your phone/tablet:
echo   A) USB: Settings ^> About phone ^> tap "Build number" 7 times, then Developer
echo      options ^> USB debugging ON. Plug in, accept the prompt on the phone, and
echo      run this again - it installs automatically.
echo   B) Copy android\TapeDeck.apk to the phone (USB, Drive, email...), open it there
echo      and allow "install unknown apps".
rem Double-clicked: show the APK in Explorer.
echo %cmdcmdline% | "%FIND%" /i "%~f0" >nul
if not errorlevel 1 if "%NOPAUSE%"=="0" explorer /select,"%APK%"

:done
call :maybe_pause
exit /b 0

:fail
echo.
echo [FAILED] Android build did not complete. Full log: %LOG%
call :maybe_pause
exit /b 1

:maybe_pause
if "%NOPAUSE%"=="1" exit /b 0
echo %cmdcmdline% | "%FIND%" /i "%~f0" >nul
if not errorlevel 1 pause
exit /b 0
