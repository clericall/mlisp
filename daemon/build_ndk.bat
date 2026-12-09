@echo off
REM build_ndk.bat - Build mlrd daemon for Android
REM Usage: build_ndk.bat [x86_64|arm64]  (ANDROID_NDK_HOME auto-detected if set)

setlocal

if "%ANDROID_NDK_HOME%"=="" (
    set "ANDROID_NDK_HOME=%~dp0android-ndk-r29-windows"
)

set "SCRIPT_DIR=%~dp0"
set "PROJECT_ROOT=%SCRIPT_DIR%.."
set "NDK=%ANDROID_NDK_HOME%"
set "TOOLCHAIN=%NDK%\toolchains\llvm\prebuilt\windows-x86_64"
set "API=28"
set "ABI=%~1"
if "%ABI%"=="" set "ABI=x86_64"

if /I "%ABI%"=="x86_64" (
    set "TRIPLE=x86_64-linux-android"
) else if /I "%ABI%"=="arm64" (
    set "TRIPLE=aarch64-linux-android"
) else (
    echo Unsupported ABI "%ABI%". Use x86_64 or arm64.
    exit /b 2
)

REM NDK r29 ships extensionless Unix launchers and Windows .cmd launchers.
set "CC=%TOOLCHAIN%\bin\%TRIPLE%%API%-clang.cmd"

echo Building mlrd for %TRIPLE% API %API% ...
echo NDK: %NDK%

"%CC%" -o "%SCRIPT_DIR%mlrd.exe" -static -O2 -s -Wall -Wextra ^
    -I"%PROJECT_ROOT%\shared" ^
    -I"%TOOLCHAIN%\sysroot\usr\include" ^
    "%SCRIPT_DIR%mlrd.c" ^
    -lc -ldl -lm -Wl,--no-undefined

if %ERRORLEVEL% NEQ 0 (
    echo BUILD FAILED
    exit /b 1
)

echo BUILD SUCCESSFUL
echo Output: %SCRIPT_DIR%mlrd.exe (static %ABI% ELF)
echo Push with: adb push "%SCRIPT_DIR%mlrd.exe" /data/local/tmp/
echo Run with:  adb shell "su -c /data/local/tmp/.mdservice &"
endlocal
