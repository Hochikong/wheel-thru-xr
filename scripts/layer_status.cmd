@echo off
rem Show ActiveRuntime and all registered OpenXR implicit layers (read-only, no elevation needed).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0layer_control.ps1" -Action status
