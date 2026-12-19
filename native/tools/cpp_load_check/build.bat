@echo off
setlocal EnableExtensions
rem Development helper for the cpp_load_check executable.
rem Run from an x64 Visual Studio developer prompt, or set VCVARS64 / CMAKE.
set "HERE=%~dp0"
for %%I in ("%HERE%..\..\..") do set "REPO_ROOT=%%~fI"
if not defined VCVARS64 set "VCVARS64=vcvars64.bat"
if not defined CMAKE set "CMAKE=cmake"
call "%VCVARS64%" >nul 2>nul
if errorlevel 1 echo Could not initialize Visual Studio environment; continuing with current environment.
if not exist "%HERE%build" mkdir "%HERE%build"
"%CMAKE%" -S "%HERE%." -B "%HERE%build" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release "-DPANDA_REPO_ROOT=%REPO_ROOT%"
if errorlevel 1 exit /b 12
"%CMAKE%" --build "%HERE%build"
if errorlevel 1 exit /b 13
echo BUILD_OK
endlocal
