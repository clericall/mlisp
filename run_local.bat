@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice >nul 2>&1
"%ADB%" shell "su -c 'pkill -9 -f /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
ping -n 2 127.0.0.1 >nul
echo Probing for local-player field (be IN A MATCH)...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --local'"
endlocal
