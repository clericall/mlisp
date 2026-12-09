@echo off
REM dump_metadata.bat - scan live MLBB process memory for the decrypted
REM global-metadata, dump it, pull it, and leave it for Il2CppDumper.
setlocal
set ADB=%~dp0platform-tools\adb.exe
set OUT=%~dp0dump_input

"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'"

echo Scanning process memory for decrypted metadata ...
"%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --dumpmeta /data/local/tmp/meta_dump.bin'"

if errorlevel 1 (
    echo ERROR: dump failed - see daemon output above.
    exit /b 1
)

echo Pulling dump ...
"%ADB%" pull /data/local/tmp/meta_dump.bin "%OUT%\global-metadata.mem.bin"
if errorlevel 1 (
    echo ERROR: pull failed.
    exit /b 1
)
"%ADB%" shell "su -c 'rm -f /data/local/tmp/meta_dump.bin'"

echo.
echo Saved: %OUT%\global-metadata.mem.bin
dir "%OUT%\global-metadata.mem.bin"

echo.
echo Next: run_dumper.bat
endlocal
