@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
set R=/storage/emulated/0/Android/data/com.mobile.legends/files/dragon2017/assets/UI/android
set D=%~dp0game_assets
if not exist "%D%" mkdir "%D%"
"%ADB%" disconnect 127.0.0.1:5555 >nul 2>&1

for %%f in (
  m_HeroHeadIcon.unity3d
  Atlas_HeroIcon.unity3d
  Atlas_OneHeroIcon01.unity3d
  Atlas_OneHeroIcon02.unity3d
  Atlas_OneHeroIcon04.unity3d
  Atlas_OneHeroIcon07.unity3d
  Atlas_OneHeroIcon16.unity3d
  Atlas_OneHeroIcon28.unity3d
  Atlas_OneHeroIcon30.unity3d
  Atlas_OneHeroIconHead01.unity3d
  Atlas_OneHeroIconHead02.unity3d
  Atlas_OneHeroIconHead03.unity3d
  Atlas_OneHeroIconHead04.unity3d
  Atlas_OneHeroIconHead05.unity3d
) do (
  echo pulling %%f
  "%ADB%" pull "%R%/%%f" "%D%"
)

echo.
echo === pulled ===
dir /b "%D%"
endlocal
