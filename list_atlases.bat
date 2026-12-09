@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1
set R=/storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/assets/UI/android

echo === Atlas_OneHeroIcon* ===
"%ADB%" shell "su -c 'ls %R%/Atlas_OneHeroIcon*'"

echo.
echo === *HeroHead* ===
"%ADB%" shell "su -c 'ls %R%/*HeroHead*'"

echo.
echo === all names containing Hero (upper/lower) ===
"%ADB%" shell "su -c 'ls %R%/ | grep -i hero'"
endlocal
