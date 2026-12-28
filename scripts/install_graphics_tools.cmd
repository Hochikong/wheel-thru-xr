@echo off
rem Double-click friendly wrapper: installs the Windows "Graphics Tools" optional feature (D3D11 debug layer).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_graphics_tools.ps1" %*
