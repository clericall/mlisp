@echo off
REM unload.bat - stop the daemon, remove on-device artifacts, kill the client.
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

echo Stopping daemon and cleaning artifacts...
"%ADB%" shell "su -c 'pkill -9 -f /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c 'rm -f /data/local/tmp/.mdservice /data/local/tmp/.mdservice.log /data/local/tmp/mlesp_layout.txt /data/local/tmp/mlesp_layout2.txt'" >nul 2>&1
"%ADB%" forward --remove tcp:28960 >nul 2>&1
taskkill /f /im MLESP.exe >nul 2>&1

echo Checking leftovers:
"%ADB%" shell "su -c 'ps -A | grep mdservice; ls -la /data/local/tmp/.mdservice* 2>/dev/null'"
echo Done.
endlocal
