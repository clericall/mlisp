@echo off
setlocal enabledelayedexpansion
set ADB=%~dp0platform-tools\adb.exe
set PROC=com.mobile.legends:UnityKillsMe

echo === direct call ===
"%ADB%" shell "su -c 'pidof %PROC%'"

echo.
echo === for /f without redirect ===
set PID=
for /f "usebackq tokens=*" %%i in (`"%ADB%" shell "su -c 'pidof %PROC%'"`) do set PID=%%i
echo PID=[!PID!]

echo.
echo === for /f with 2^>nul ===
set PID2=
for /f "usebackq tokens=*" %%i in (`"%ADB%" shell "su -c 'pidof %PROC%'" 2^>nul`) do set PID2=%%i
echo PID2=[!PID2!]

echo.
echo === for /f pipe-to-findstr variant ===
set PID3=
for /f "usebackq tokens=*" %%i in (`"%ADB%" shell "su -c 'ps -A'" ^| findstr /i "UnityKillsMe"`) do echo raw=%%i
