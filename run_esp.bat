@echo off
REM run_esp.bat [interval_ms] [iterations] - live position stream
setlocal
set ADB=%~dp0platform-tools\adb.exe
set IV=500
set IT=20
if not "%1"=="" set IV=%1
if not "%2"=="" set IT=%2

"%ADB%" push "%~dp0daemon\mlrd.exe" /data/local/tmp/.mdservice >nul 2>&1
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --esp %IV% %IT%'"

echo.
echo Restarting daemon in server mode ...
"%ADB%" shell "su -c 'pkill -f /data/local/tmp/.mdservice'" >nul 2>&1
"%ADB%" shell "su -c '/data/local/tmp/.mdservice >/data/local/tmp/.mdservice.log 2>&1 &'" >nul 2>&1
"%ADB%" forward --remove tcp:28960 >nul 2>&1
"%ADB%" forward tcp:28960 localabstract:com.android.media.codec2
endlocal
