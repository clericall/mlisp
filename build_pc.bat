@echo off
cd /d "C:\Users\kolaimn\Desktop\MLESP"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64

set NDK_INC=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\include
set SDK_INC=C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0
set NDK_LIB=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231\lib\x64
set SDK_LIB=C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0\ucrt\x64
set SDK_LIB2=C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0\um\x64

cl /c /Zi /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS ^
    /I".\client" /I".\shared" /I"%NDK_INC%" /I"%SDK_INC%\ucrt" /I"%SDK_INC%\um" ^
    /Foclient\obj\AdbShellMemory.obj client\AdbShellMemory.cpp
cl /c /Zi /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS ^
    /I".\client" /I".\shared" /I"%NDK_INC%" /I"%SDK_INC%\ucrt" /I"%SDK_INC%\um" ^
    /Foclient\obj\DaemonMemory.obj client\DaemonMemory.cpp
cl /c /Zi /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS ^
    /I".\client" /I".\shared" /I"%NDK_INC%" /I"%SDK_INC%\ucrt" /I"%SDK_INC%\um" ^
    /Foclient\obj\Proc.obj client\Proc.cpp
cl /c /Zi /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS ^
    /I".\client" /I".\shared" /I"%NDK_INC%" /I"%SDK_INC%\ucrt" /I"%SDK_INC%\um" ^
    /Foclient\obj\Main.obj client\Main.cpp

if %ERRORLEVEL% NEQ 0 (
    echo BUILD FAILED
    pause
    exit /b 1
)

link /OUT:MLESP.exe /SUBSYSTEM:CONSOLE ^
    client\obj\AdbShellMemory.obj client\obj\DaemonMemory.obj client\obj\Proc.obj client\obj\Main.obj ^
    /LIBPATH:"%NDK_LIB%" /LIBPATH:"%SDK_LIB%" /LIBPATH:"%SDK_LIB2%" ws2_32.lib crypt32.lib

if %ERRORLEVEL% NEQ 0 (
    echo LINK FAILED
    pause
    exit /b 1
)

echo BUILD SUCCESSFUL
echo MLESP.exe ready
pause
