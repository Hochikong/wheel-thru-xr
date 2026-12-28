@echo off
setlocal
rem Test the PSP layer against psp_testapp posing as the target app (PSP_APPS=psp_testapp).
rem psp_testapp submits blend=OPAQUE and layerFlags=0 (like iRacing); the layer forces
rem ALPHA_BLEND + layerFlags 0x6 + writes the alpha hole mask into the swapchain.
rem Expected in headset: black hole in the centre first, then (after VST starts, a few
rem seconds) the real world shows through the hole. Runs for 30 seconds.
set "PSP_APPS=psp_testapp"
call "%~dp0run_testapp.bat" --blend opaque --layer-flags none --seconds 30
endlocal
