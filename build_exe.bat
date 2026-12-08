@echo off
setlocal
cd /d "%~dp0"
if not exist build\src\app\Release\tinyquery.exe (
  call setup.bat || exit /b 1
)
if not defined QT_DIR set /p QT_DIR=<build\qt_dir.txt
if exist dist rmdir /s /q dist
mkdir dist\tinyquery
copy /y build\src\app\Release\tinyquery.exe dist\tinyquery >nul
copy /y build\Release\tinyquery-cli.exe dist\tinyquery >nul
"%QT_DIR%\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --verbose 0 dist\tinyquery\tinyquery.exe || exit /b 1
xcopy /e /i /q tests\slt dist\tinyquery\conformance >nul
copy /y LICENSE dist\tinyquery >nul
copy /y THIRD_PARTY_NOTICES.md dist\tinyquery >nul
echo Portable build ready in dist\tinyquery
