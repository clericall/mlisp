@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'"
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --scanmeta'"
endlocal
