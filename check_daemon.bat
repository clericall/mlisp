@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
echo Waiting 180s for discovery ...
ping -n 181 127.0.0.1 >nul
"%ADB%" shell "su -c 'cat /data/local/tmp/.mdservice.log'"
echo.
echo --- frame test ---
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0test_frame.ps1"
endlocal
