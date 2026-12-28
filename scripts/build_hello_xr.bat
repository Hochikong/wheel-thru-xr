@echo off
setlocal
rem Build Khronos hello_xr (D3D11) using the project-local OpenXR-SDK-Source and VS 2022.
rem Everything stays inside the repository (F:\Worktemp\psp_desk_portal).
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "SRC=%ROOT%\third_party\OpenXR-SDK-Source"
set "BLD=%ROOT%\build\openxr-sdk"

set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" (
  for /f "delims=" %%C in ('where cmake 2^>nul') do if not defined CMAKE set "CMAKE=%%C"
)

echo [psp] ROOT  = %ROOT%
echo [psp] SRC   = %SRC%
echo [psp] BLD   = %BLD%
echo [psp] CMAKE = %CMAKE%

if not exist "%SRC%\CMakeLists.txt" (
  echo [psp] ERROR: OpenXR-SDK-Source not found. Run: git clone --depth 1 --branch release-1.1.65 --recurse-submodules --shallow-submodules https://github.com/KhronosGroup/OpenXR-SDK-Source.git third_party\OpenXR-SDK-Source
  exit /b 1
)

"%CMAKE%" -S "%SRC%" -B "%BLD%" -G "Visual Studio 17 2022" -A x64 ^
  -DBUILD_API_LAYERS=OFF -DBUILD_CONFORMANCE_TESTS=OFF -DBUILD_TESTS=ON -DBUILD_SDK_TESTS=ON
if errorlevel 1 exit /b %errorlevel%

"%CMAKE%" --build "%BLD%" --config Release --target hello_xr -- /m
if errorlevel 1 exit /b %errorlevel%

echo [psp] Done. Looking for hello_xr.exe:
dir /s /b "%BLD%\hello_xr.exe"
endlocal
