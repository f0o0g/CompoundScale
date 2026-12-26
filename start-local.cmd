@echo off
setlocal
cd /d "%~dp0"
if not exist "build\compoundscale.exe" (
  echo Missing build\compoundscale.exe. See README.md for build instructions.
  pause
  exit /b 1
)
if not exist "web\dist\index.html" (
  echo Build the web bundle first. See README.md.
  pause
  exit /b 1
)
echo CompoundScale - owner account. Press Ctrl+C to stop.
"build\compoundscale.exe"
if errorlevel 1 pause
