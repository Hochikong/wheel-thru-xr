@echo off
rem Register pspportal_layer as an OpenXR implicit layer for the current user (HKCU, no admin needed).
rem Use "layer_control.ps1 -Action register -Machine" if you need it machine-wide (HKLM, UAC).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0layer_control.ps1" -Action register %*
