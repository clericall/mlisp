@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1
set R=/storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/assets/UI/android

echo === UI/android total size ===
"%ADB%" shell "su -c 'du -sh %R%'"

echo.
echo === hero icon files ===
"%ADB%" shell "su -c 'ls -la %R%/ | grep -i heroicon'"
"%ADB%" shell "su -c 'ls -la %R%/ | grep -i HeroHeadIcon'"
endlocal
