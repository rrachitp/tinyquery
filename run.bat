@echo off
cd /d "%~dp0"
if not exist build\src\app\Release\tinyquery.exe (
  echo tinyquery is not built yet. Running setup.bat first...
  call setup.bat || exit /b 1
)
start "" build\src\app\Release\tinyquery.exe %*
