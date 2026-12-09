@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

echo === procs: pubg ===
"%ADB%" shell "su -c 'ps -A | grep -i pubg'"

echo.
echo === procs: tencent ===
"%ADB%" shell "su -c 'ps -A | grep -i tencent'"

echo.
echo === apk path ===
"%ADB%" shell "su -c 'pm path com.tencent.ig'"

echo.
echo === native libs in apk dir ===
"%ADB%" shell "su -c 'ls /data/app/*/com.tencent.ig*/lib/arm64/ 2>/dev/null; ls /data/app/*/com.tencent.ig*/lib/x86_64/ 2>/dev/null'"

echo.
echo === data dir ===
"%ADB%" shell "su -c 'ls /data/data/com.tencent.ig/ 2>/dev/null'"

echo.
echo === maps of pubg main proc (engines) ===
"%ADB%" shell "su -c 'P=$(pidof com.tencent.ig); echo pid=$P; grep -iE \"UE4|anogs|tgpa|ace|il2cpp|unity\" /proc/$P/maps 2>/dev/null | head -n 20'"
endlocal
