@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice >nul 2>&1
"%ADB%" shell "su -c 'pkill -9 -f /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
echo Scanning ShowEntity 0x%1 for screen-position floats...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --findxy %1 %2'"
endlocal
