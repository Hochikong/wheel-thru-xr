@echo off
setlocal
rem Build the PSP Desk Portal layer (pspportal_layer.dll) and psp_testapp.exe (x64 Release).
rem Requires: scripts\build_hello_xr.bat has been run once (OpenXR SDK built in build\openxr-sdk).
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" (
  for /f "delims=" %%C in ('where cmake 2^>nul') do if not defined CMAKE set "CMAKE=%%C"
)

if not exist "%ROOT%\build\openxr-sdk\src\loader\Release\openxr_loader.lib" (
  echo [psp] OpenXR SDK build not found - running scripts\build_hello_xr.bat first...
  call "%ROOT%\scripts\build_hello_xr.bat" || exit /b 1
)

"%CMAKE%" -S "%ROOT%" -B "%ROOT%\build\portal" -G "Visual Studio 17 2022" -A x64
if errorlevel 1 exit /b %errorlevel%

"%CMAKE%" --build "%ROOT%\build\portal" --config Release --target pspportal_layer psp_testapp -- /m
if errorlevel 1 exit /b %errorlevel%

echo.
echo [psp] Build OK:
echo   %ROOT%\build\portal\portal\layer\pspportal_layer.dll
echo   %ROOT%\build\portal\portal\layer\pspportal_layer.json
echo   %ROOT%\build\portal\portal\testapp\psp_testapp.exe
endlocal
