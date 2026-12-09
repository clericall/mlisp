@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --fields %1'"
endlocal
