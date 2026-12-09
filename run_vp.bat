@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice >nul 2>&1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c 'pkill -9 -f /data/local/tmp/.mdservice'" >nul 2>&1
ping -n 2 127.0.0.1 >nul
echo Hunting for world->screen matrix (game must be IN A MATCH)...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --vp'"
endlocal
