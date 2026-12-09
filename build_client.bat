@echo off
cd /d "C:\Users\kolaimn\Desktop\MLESP"
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" MLESP.sln /t:Rebuild /p:Configuration=Release /p:Platform=x64 /v:m /nologo
echo MSBUILD_EXIT=%ERRORLEVEL%
