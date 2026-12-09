@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" connect 127.0.0.1:5555 >nul 2>&1
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

echo === devices ===
"%ADB%" devices

echo.
echo === game files dir ===
"%ADB%" shell "su -c 'ls /storage/emulated/0/Android/data/com.mobile.legends/files/'"

echo.
echo === dragon2017 ===
"%ADB%" shell "su -c 'ls /storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/'"

echo.
echo === APK dirs ===
"%ADB%" shell "su -c 'ls -d /data/app/*obile.legends*/'"

echo.
echo === data dir top ===
"%ADB%" shell "su -c 'ls /data/data/com.mobile.legends/'"
endlocal
