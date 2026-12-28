@echo off
setlocal
rem Run Khronos hello_xr (D3D11) against the current OpenXR runtime (PICO XR Runtime / PicoStreamingXR).
rem Keep this console window open: hello_xr exits when a key is pressed in its console
rem (its "Press any key to shutdown..." thread gets EOF if there is no console, e.g. when launched hidden).
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "EXE=%ROOT%\build\openxr-sdk\src\tests\hello_xr\Release\hello_xr.exe"
if not exist "%EXE%" (
  echo hello_xr.exe not found: %EXE%
  echo Run scripts\build_hello_xr.bat first.
  exit /b 1
)
echo ============================================================
echo  hello_xr  -g D3D11   (PICO XR Runtime -> PICO Connect -> Space Pro)
echo  Connect PICO Connect to the headset first.
echo  Press any key in THIS window to stop hello_xr.
echo ============================================================
echo.
"%EXE%" -g D3D11
echo.
echo hello_xr exited with code %ERRORLEVEL%.
pause
endlocal
