@echo off
REM run_bm.bat - daemon-local BattleManager discovery (fast, no client scan)
setlocal
set ADB=%~dp0platform-tools\adb.exe

echo Stopping any old daemon ...
"%ADB%" shell "su -c 'pkill -f /data/local/tmp/.mdservice'" >nul 2>&1

echo Pushing daemon ...
"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice
if errorlevel 1 exit /b 1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'"

echo Running discovery (game must be IN A MATCH) ...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --bm'"

echo.
echo Restarting daemon in server mode ...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice >/data/local/tmp/.mdservice.log 2>&1 &'" >nul 2>&1
"%ADB%" forward --remove tcp:28960 >nul 2>&1
"%ADB%" forward tcp:28960 localabstract:com.android.media.codec2
echo Done. MLESP.exe will work as before.
endlocal
