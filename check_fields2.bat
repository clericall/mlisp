@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
echo === HP region (ShowEntity+0x190) ===
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read 78FD581A2190 40'"
echo.
echo === camp region (ShowEntity+0xd0) ===
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read 78FD581A20D0 20'"
echo.
echo === acid region (ShowEntity+0x60) ===
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read 78FD581A2060 20'"
endlocal
