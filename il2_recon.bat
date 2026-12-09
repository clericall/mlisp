@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

for /f "tokens=2" %%p in ('"%ADB%" shell "su -c 'ps -A'" ^| findstr UnityKillsMe') do set PID=%%p
echo game pid=%PID%

echo.
echo === il2cpp in maps ===
"%ADB%" shell "su -c 'grep -i il2cpp /proc/%PID%/maps'"

echo.
echo === metadata in maps ===
"%ADB%" shell "su -c 'grep -i metadata /proc/%PID%/maps'"

echo.
echo === find libil2cpp.so ===
"%ADB%" shell "su -c 'find /data -name libil2cpp.so 2>/dev/null'"

echo.
echo === find global-metadata.dat ===
"%ADB%" shell "su -c 'find /storage/emulated/0/Android/data/com.mobile.legends -iname global-metadata.dat 2>/dev/null'"
endlocal
