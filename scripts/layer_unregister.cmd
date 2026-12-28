@echo off
rem Remove pspportal_layer from the OpenXR implicit layers (HKCU and, if permitted, HKLM).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0layer_control.ps1" -Action unregister %*
