@echo off
REM run_overlay.bat [client args] - opens the MLESP Launcher GUI.
REM The GUI shows device/game/daemon/discovery status and starts the overlay
REM for you. Pass --no-autostart to open it without starting automatically.
set "GUI=%~dp0MLESPLauncher.exe"
if not exist "%GUI%" (
  echo MLESPLauncher.exe not found. Build the solution first:
  echo   build_client.bat
  pause
  exit /b 1
)
set "ARGS=--autostart"
echo %* | find /i "--no-autostart" >nul && set "ARGS="
start "" "%GUI%" %ARGS% %*