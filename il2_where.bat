@echo off
setlocal
set ADB=%~dp0platform-tools\adb.exe
set L=/data/data/com.mobile.legends/app_libs

echo === liblogic.so: il2cpp markers ===
"%ADB%" shell "su -c 'strings %L%/liblogic.so | grep -iE \"il2cpp_init|MetadataRegistration|global-metadata|TypeInfoTable\" | head -n 12'"

echo.
echo === libunity.so: il2cpp markers ===
"%ADB%" shell "su -c 'strings /data/app/~~3Pabj0u8Ok_7BI3S9VPRXg==/com.mobile.legends-waA_Dn02HbLJPSr0VHY6-Q==/lib/arm64/libunity.so | grep -iE \"il2cpp_init|MetadataRegistration|global-metadata\" | head -n 12'"

echo.
echo === libcsharp.so: il2cpp markers ===
"%ADB%" shell "su -c 'strings %L%/libcsharp.so | grep -iE \"il2cpp_init|MetadataRegistration|global-metadata\" | head -n 12'"
endlocal
