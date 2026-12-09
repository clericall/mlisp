@echo off
powershell -NoProfile -Command "$b=[IO.File]::ReadAllBytes('C:\Users\kolaimn\Desktop\MLESP\dump_input\global-metadata.dat')[0..31]; ($b | ForEach-Object { $_.ToString('X2') }) -join ' '"
echo.
echo Valid IL2CPP metadata magic: AF 1B B1 FA
powershell -NoProfile -Command "$b=[IO.File]::ReadAllBytes('C:\Users\kolaimn\Desktop\MLESP\dump_input\global-metadata.dat')[0..3]; [BitConverter]::ToUInt32($b,0)"
