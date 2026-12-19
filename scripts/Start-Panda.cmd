@echo off
setlocal
rem Portable launcher for Panda. Keep this file ASCII-only.
rem In the final portable layout panda_desktop.exe is the Win32 bootstrap for
rem double-click users and panda_desktop_app.exe is the Qt GUI. This script is
rem kept as an equivalent fallback entry: it configures the same environment
rem and starts the Qt GUI directly (one less process than going via bootstrap).
rem IMPORTANT: do not wrap checks in parenthesized if-blocks. cmd.exe expands
rem %VAR% before parsing a block, so an install path containing '(' or ')'
rem (for example 'Panda (2.0.0)' or 'Downloads (1)') would break parsing.
rem Use goto labels / one-line if statements instead.
set "PANDA_ROOT=%~dp0"
set "PANDA_RUNTIME=%PANDA_ROOT%runtime"
set "PANDA_QT=%PANDA_RUNTIME%\qt\bin"
if not exist "%PANDA_QT%\Qt6Core.dll" goto :missing_runtime
if not exist "%PANDA_ROOT%panda_desktop_app.exe" goto :missing_desktop
if not exist "%PANDA_ROOT%panda_host.exe" goto :missing_desktop
if not exist "%PANDA_ROOT%models\preprocess\ckpts\fastu2pp_160ms.pt" goto :missing_models
set "PATH=%PANDA_QT%;%PANDA_RUNTIME%\torch;%PANDA_RUNTIME%\ort;%PANDA_RUNTIME%\crt;%PATH%"
set "QT_PLUGIN_PATH=%PANDA_QT%"
set "QT_QPA_PLATFORM_PLUGIN_PATH=%PANDA_QT%\platforms"
set "QML2_IMPORT_PATH=%PANDA_QT%\qml"
set "QML_IMPORT_PATH=%PANDA_QT%\qml"
set "PANDA_MEANVC2_ROOT=%PANDA_ROOT%models"
set "PANDA_VOICES_ROOT=%PANDA_ROOT%voices"
rem Always use the host shipped beside the launcher, even if a developer
rem shell left PANDA_HOST pointing at another build.
set "PANDA_HOST=%PANDA_ROOT%panda_host.exe"
if not exist "%PANDA_ROOT%voices" mkdir "%PANDA_ROOT%voices" >nul 2>nul
start "" "%PANDA_ROOT%panda_desktop_app.exe" %*
exit /b 0

:missing_runtime
echo [Panda] Runtime dependencies are missing.
echo Extract the Panda runtime ZIP into the "runtime" folder next to this script.
echo Expected: "%PANDA_QT%\Qt6Core.dll"
pause
exit /b 1

:missing_desktop
echo [Panda] panda_desktop_app.exe or panda_host.exe was not found next to this script.
echo Extract the Panda portable ZIP completely into one folder.
pause
exit /b 1

:missing_models
echo [Panda] Model files are missing.
echo Extract the Panda models ZIP into the "models" folder next to this script.
echo Expected: "%PANDA_ROOT%models\preprocess\ckpts\fastu2pp_160ms.pt"
pause
exit /b 1
