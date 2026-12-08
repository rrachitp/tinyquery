@echo off
setlocal
cd /d "%~dp0"

where cmake >nul 2>nul
if errorlevel 1 (
  echo CMake was not found. Install it with:  winget install Kitware.CMake
  exit /b 1
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH goto novs

if not defined QT_DIR for /d %%d in ("C:\Qt\6.*") do if exist "%%d\msvc2022_64\bin\windeployqt.exe" set "QT_DIR=%%d\msvc2022_64"
if not defined QT_DIR if exist "%~dp0.qt\6.8.3\msvc2022_64" set "QT_DIR=%~dp0.qt\6.8.3\msvc2022_64"
if not defined QT_DIR (
  echo Qt 6 was not found. Installing Qt 6.8.3 into .qt with aqtinstall ^(about 1 GB^)...
  where py >nul 2>nul || (echo Python is needed to install Qt: winget install Python.Python.3.12 & exit /b 1)
  py -m pip install --user --quiet aqtinstall || exit /b 1
  py -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O "%~dp0.qt" || exit /b 1
  set "QT_DIR=%~dp0.qt\6.8.3\msvc2022_64"
)
echo Using Qt in %QT_DIR%

cmake -B build -A x64 -DCMAKE_PREFIX_PATH="%QT_DIR%" -DTINYQUERY_BUILD_TESTS=OFF || exit /b 1
cmake --build build --config Release --parallel || exit /b 1
> build\qt_dir.txt echo %QT_DIR%
"%QT_DIR%\bin\windeployqt.exe" --release --no-translations --verbose 0 build\src\app\Release\tinyquery.exe || exit /b 1
echo.
echo Done. Start tinyquery with run.bat
exit /b 0

:novs
echo Visual Studio 2022/2026 or Build Tools with "Desktop development with C++" is required.
echo Install it with:  winget install Microsoft.VisualStudio.2022.BuildTools --override "--wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
exit /b 1
