@echo off
set ADB=%~dp0platform-tools\adb.exe

echo === adb devices ===
"%ADB%" devices

echo.
echo === all MLBB-related processes ===
"%ADB%" shell "su -c 'ps -A'" | findstr /i "legends"

echo.
echo === pidof parent ===
"%ADB%" shell "su -c 'pidof com.mobile.legends'"

echo.
echo === pidof unity child ===
"%ADB%" shell "su -c 'pidof com.mobile.legends:UnityKillsMe'"

echo.
echo === liblogic mapped in any process? ===
"%ADB%" shell "su -c 'ps -A'" > %TEMP%\psall.txt 2>nul
for /f "tokens=2" %%p in ('findstr /i "legends" %TEMP%\psall.txt') do (
    echo checking PID %%p ...
    "%ADB%" shell "su -c 'cat /proc/%%p/maps'" 2>nul | findstr /i "liblogic" | findstr /c:"00000000" >nul
    if not errorlevel 1 echo   PID %%p has liblogic.so
)
