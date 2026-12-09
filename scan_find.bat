@echo off
REM scan_find.bat <ascii-string>  - scan MLBB memory for a decrypted string
REM scan_find.bat ptr <hexaddr>  - scan for pointers to that address
REM scan_find.bat read <hexaddr> <len> - hex dump
setlocal
set ADB=%~dp0platform-tools\adb.exe
"%ADB%" shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" >nul 2>&1

if "%1"=="ptr" (
    "%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --findptr %2'"
) else if "%1"=="read" (
    "%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --read %2 %3'"
) else (
    "%ADB%" shell "su -c '/data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe --find %1'"
)
endlocal
