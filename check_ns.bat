@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
echo === class name string @ 0x7f9499c63e0d ===
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read 7f9499c63e0d 20'"
echo === namespace string @ 0x7f949af26741 ===
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read 7f949af26741 10'"
endlocal
