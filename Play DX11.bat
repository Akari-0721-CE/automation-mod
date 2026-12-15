@echo off
if not defined AUTOMATION_WIN64 (
  echo Please set AUTOMATION_WIN64 to the game's Binaries\Win64 folder.
  exit /b 1
)
start "" "%AUTOMATION_WIN64%\AutomationGame-Win64-Shipping.exe" -d3d11 %*
