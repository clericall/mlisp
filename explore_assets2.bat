@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

echo === dragon2017/assets ===
"%ADB%" shell "su -c 'ls /storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/assets/'"

echo.
echo === dragon2017/android ===
"%ADB%" shell "su -c 'ls /storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/android/'"

echo.
echo === APK path ===
"%ADB%" shell "su -c 'pm path com.mobile.legends'"

echo.
echo === search head/icon names (depth 3) ===
"%ADB%" shell "su -c 'find /storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017 -maxdepth 3 -iname \"*head*\" 2>/dev/null'"

echo.
echo === search heroicon (depth 4) ===
"%ADB%" shell "su -c 'find /storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017 -maxdepth 4 -iname \"*hero*icon*\" 2>/dev/null'"
endlocal
