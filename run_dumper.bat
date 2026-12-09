@echo off
set "DOTNET_ROLL_FORWARD=Major"
cd /d "%~dp0Il2CppDumper-net6-win-v6.7.46"
Il2CppDumper.exe ..\dump_input\liblogic.so ..\dump_input\global-metadata.dat
echo DUMPER_EXIT=%ERRORLEVEL%
