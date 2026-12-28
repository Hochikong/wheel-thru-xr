@echo off
setlocal
rem Run psp_testapp.exe with the PSP layer explicitly enabled (no registry needed):
rem   XR_API_LAYER_PATH      -> folder containing pspportal_layer.json + dll
rem   XR_ENABLE_API_LAYERS   -> XR_APILAYER_PSPDESKPORTAL_layer
rem   PSP_LOG_DIR            -> logs stay inside the repository (logs\)
rem Any arguments are passed to psp_testapp.exe, e.g.:
rem   scripts\run_testapp.bat --mode hole --blend alpha --seconds 20
rem   scripts\run_testapp.bat --list
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

set "EXE=%ROOT%\build\portal\portal\testapp\psp_testapp.exe"
set "LAYERDIR=%ROOT%\build\portal\portal\layer"
if not exist "%EXE%" (
  echo psp_testapp.exe not found: %EXE%
  echo Run scripts\build_portal.bat first.
  exit /b 1
)

set "PSP_LOG_DIR=%ROOT%\logs"
set "XR_API_LAYER_PATH=%LAYERDIR%"
set "XR_ENABLE_API_LAYERS=XR_APILAYER_PSPDESKPORTAL_layer"
set "XR_LOADER_DEBUG=warn"
if "%PSP_TESTAPP_SECONDS%"=="" set "PSP_TESTAPP_SECONDS=20"

echo [psp] EXE=%EXE%
echo [psp] layer=%XR_ENABLE_API_LAYERS% from %XR_API_LAYER_PATH%
echo [psp] logs dir: %PSP_LOG_DIR%
echo.
if "%~1"=="" (
  "%EXE%" --blend alpha --mode hole --seconds %PSP_TESTAPP_SECONDS%
) else (
  "%EXE%" %*
)
set "RC=%ERRORLEVEL%"
echo.
echo [psp] exit code %RC%
echo [psp] layer log: %PSP_LOG_DIR%\layer.log
echo [psp] testapp log: %PSP_LOG_DIR%\testapp.log
endlocal
