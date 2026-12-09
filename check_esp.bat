@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
echo === daemon log ===
"%ADB%" shell "su -c 'cat /data/local/tmp/.mdservice.log'"
echo.
echo === daemon process ===
"%ADB%" shell "su -c 'ps -A'" | findstr mlrd
echo.
echo === direct frame test ===
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0test_frame.ps1"
endlocal
