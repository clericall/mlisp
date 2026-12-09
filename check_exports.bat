@echo off
setlocal
set NDKBIN=C:\Users\kolaimn\Desktop\MLESP\daemon\android-ndk-r29-windows\toolchains\llvm\prebuilt\windows-x86_64\bin
set DUMP=C:\Users\kolaimn\Desktop\MLESP\dump_input

echo === ASCII class names present in on-disk metadata? ===
powershell -NoProfile -Command "$f=[IO.File]::ReadAllBytes('%DUMP%\global-metadata.dat'); $s=[Text.Encoding]::ASCII.GetString($f); foreach($n in 'BattleManager','ShowEntity','LogicFighter','UnityEngine','Camera','m_ShowPlayers'){ Write-Host ('{0} : {1}' -f $n, $s.Contains($n)) }"

echo.
echo === il2cpp exports in liblogic.so? ===
"%NDKBIN%\llvm-readelf.exe" --dyn-symbols "%DUMP%\liblogic.so" 2>nul | findstr /i "il2cpp_domain_get il2cpp_class_from_name il2cpp_field_get_offset il2cpp_class_get_method_from_name il2cpp_domain_get_assemblies" 
echo.
echo === total il2cpp export count ===
"%NDKBIN%\llvm-readelf.exe" --dyn-symbols "%DUMP%\liblogic.so" 2>nul | findstr /c:"il2cpp_" | find /c /v ""
endlocal
