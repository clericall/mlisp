@echo off
REM fetch_game_data.bat - Pull liblogic.so + global-metadata.dat off the live
REM MLBB process so Il2CppDumper can recover class/field/method offsets.
REM NOTE: never use `for /f` on a command with nested quotes - cmd breaks.
REM All adb output goes to temp files, which are then parsed safely.
setlocal enabledelayedexpansion

set ADB=%~dp0platform-tools\adb.exe
set PROC=com.mobile.legends:UnityKillsMe
set OUT=%~dp0dump_input
set TMPD=%TEMP%\mlesp_fetch

if not exist "%OUT%" mkdir "%OUT%"
if exist "%TMPD%" rmdir /s /q "%TMPD%"
mkdir "%TMPD%"

echo [1/4] Checking adb connection ...
"%ADB%" devices | findstr /c:"device" > "%TMPD%\dev.txt" 2>nul
findstr /v /c:"List of" "%TMPD%\dev.txt" | findstr /r "." >nul 2>&1
if errorlevel 1 (
    echo ERROR: no adb device. Run: platform-tools\adb.exe connect 127.0.0.1:5555
    exit /b 1
)

echo [2/4] Finding Unity process (%PROC%) ...
"%ADB%" shell "su -c 'pidof %PROC%'" > "%TMPD%\pid.txt" 2>nul
set PID=
for /f "usebackq delims= " %%i in ("%TMPD%\pid.txt") do if not defined PID set PID=%%i
if not defined PID (
    echo ERROR: process not found. Start MLBB until the loading screen first.
    echo        Direct check run for you:
    "%ADB%" shell "su -c 'ps -A'" | findstr /i legends
    exit /b 1
)
echo       PID = !PID!

echo [3/4] Reading /proc/!PID!/maps ...
"%ADB%" shell "su -c 'cat /proc/!PID!/maps'" > "%OUT%\maps.txt" 2>nul
findstr /c:"liblogic.so" "%OUT%\maps.txt" >nul 2>&1
if errorlevel 1 (
    echo ERROR: maps unreadable or liblogic.so not mapped. Root enabled? Game past loading?
    exit /b 1
)

echo       Locating file paths ...
findstr /i "liblogic.so" "%OUT%\maps.txt" > "%TMPD%\lib.txt" 2>nul
set LIBPATH=
for /f "usebackq tokens=6 delims= " %%p in ("%TMPD%\lib.txt") do if not defined LIBPATH set LIBPATH=%%p
if not defined LIBPATH (
    echo ERROR: could not extract liblogic.so path from maps.
    exit /b 1
)
echo       liblogic.so  = !LIBPATH!

set METAPATH=
findstr /i "global-metadata.dat" "%OUT%\maps.txt" > "%TMPD%\meta.txt" 2>nul
for /f "usebackq tokens=6 delims= " %%p in ("%TMPD%\meta.txt") do if not defined METAPATH set METAPATH=%%p

echo [4/4] Pulling files (staging via /data/local/tmp for app-private paths) ...

"%ADB%" shell "su -c 'cp !LIBPATH! /data/local/tmp/mlesp_liblogic.so && chmod 644 /data/local/tmp/mlesp_liblogic.so'"
if errorlevel 1 (
    echo ERROR: su copy failed on liblogic.so
    exit /b 1
)
"%ADB%" pull /data/local/tmp/mlesp_liblogic.so "%OUT%\liblogic.so"
if errorlevel 1 (
    echo ERROR: pull failed on liblogic.so
    exit /b 1
)
"%ADB%" shell "su -c 'rm -f /data/local/tmp/mlesp_liblogic.so'" >nul 2>&1

if defined METAPATH (
    echo       metadata    = !METAPATH!
    "%ADB%" shell "su -c 'cp !METAPATH! /data/local/tmp/mlesp_meta.dat && chmod 644 /data/local/tmp/mlesp_meta.dat'" >nul 2>&1
    if not errorlevel 1 (
        "%ADB%" pull /data/local/tmp/mlesp_meta.dat "%OUT%\global-metadata.dat" >nul 2>&1
        "%ADB%" shell "su -c 'rm -f /data/local/tmp/mlesp_meta.dat'" >nul 2>&1
    )
)

if not exist "%OUT%\global-metadata.dat" (
    echo       global-metadata.dat not in maps - trying known locations ...
    "%ADB%" shell "su -c 'ls /data/data/com.mobile.legends/files/il2cpp_cache/Metadata/global-metadata.dat'" >nul 2>&1
    if not errorlevel 1 (
        "%ADB%" shell "su -c 'cat /data/data/com.mobile.legends/files/il2cpp_cache/Metadata/global-metadata.dat'" > "%OUT%\global-metadata.dat" 2>nul
    )
)

if not exist "%OUT%\global-metadata.dat" (
    echo.
    echo WARNING: global-metadata.dat not pulled automatically.
    echo Find it manually:
    echo   adb shell "su -c 'find /data/data/com.mobile.legends -iname global-metadata.dat'"
    echo then:  adb pull ^<path^> dump_input\global-metadata.dat
)

echo.
echo DONE. Files in %OUT% :
for %%f in ("%OUT%\*") do echo   %%~nxf  (%%~zf bytes)

if exist "%OUT%\global-metadata.dat" (
    echo.
    echo Next: run Il2CppDumper:
    echo   cd Il2CppDumper-net6-win-v6.7.46
    echo   Il2CppDumper.exe ..\dump_input\liblogic.so ..\dump_input\global-metadata.dat
)
endlocal
