@echo off
setlocal
set NDK=C:\Users\kolaimn\Desktop\MLESP\daemon\android-ndk-r29-windows
set TOOLCHAIN=%NDK%\toolchains\llvm\prebuilt\windows-x86_64
set API=28
set CC=%TOOLCHAIN%\bin\aarch64-linux-android%API%-clang++
set SYSROOT=%TOOLCHAIN%\sysroot
set SRC=C:\Users\kolaimn\Desktop\MLESP\daemon\mlrd.c
set OUT=C:\Users\kolaimn\Desktop\MLESP\daemon\mlrd.exe
set SHARED=C:\Users\kolaimn\Desktop\MLESP\shared

echo Building mlrd for aarch64-linux-android API %API% ...

%CC% -o "%OUT%" -static -O2 -Wall -Wextra -I%SHARED% -I%SYSROOT%\usr\include "%SRC%" -Wl,--no-undefined

if %ERRORLEVEL% NEQ 0 (
    echo BUILD FAILED
    pause
    exit /b 1
)

echo BUILD SUCCESSFUL
echo Output: %OUT% (static ARM64 ELF)
echo Push with: adb push %OUT% /data/local/tmp/
echo Run with:  adb shell "su -c /data/local/tmp/.mdservice &"
pause
