@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice
"%ADB%" shell "su -c 'pkill -9 -f /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe >/dev/null 2>&1 &'" >nul 2>&1
"%ADB%" forward --remove tcp:28960 >nul 2>&1
"%ADB%" forward tcp:28960 localabstract:com.android.media.codec2
"%ADB%" forward --list
"%ADB%" shell "su -c 'ps -A'" | findstr mdservice
endlocal
