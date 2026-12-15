@echo off
rem Rebuild XINPUT1_3.dll (needs: python -m pip install ziglang)
cd /d "%~dp0"
python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -o XINPUT1_3.dll xinput1_3.c
if errorlevel 1 (
  echo BUILD FAILED
  exit /b 1
)
echo BUILD OK
if defined AUTOMATION_WIN64 (
  copy /y XINPUT1_3.dll "%AUTOMATION_WIN64%\XINPUT1_3.dll"
) else (
  echo Copy XINPUT1_3.dll into the game's Binaries\Win64 folder.
)
