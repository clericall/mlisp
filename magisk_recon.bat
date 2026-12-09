@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

echo === magisk ===
"%ADB%" shell "su -c 'which magisk; magisk -v; magisk -V'"

echo.
echo === /data/adb ===
"%ADB%" shell "su -c 'ls -la /data/adb/ 2>/dev/null'"

echo.
echo === magisk modules ===
"%ADB%" shell "su -c 'ls /data/adb/modules 2>/dev/null'"

echo.
echo === su binary ===
"%ADB%" shell "su -c 'ls -l /system/bin/su /system/xbin/su /sbin/su 2>/dev/null'"

echo.
echo === props ===
"%ADB%" shell "getprop ro.product.model; getprop ro.build.version.release; getprop ro.product.cpu.abi"

echo.
echo === emulator hints ===
"%ADB%" shell "getprop | grep -iE 'ldplayer|vbox|magisk|redroid|ro.build.flavor'"
endlocal
