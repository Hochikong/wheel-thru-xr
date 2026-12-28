# Register / unregister / enable / disable / inspect the PSP Desk Portal OpenXR implicit layer.
#
#   layer_control.ps1 -Action register|unregister|enable|disable|status [-Machine]
#
# By default everything is done in HKCU (current user, no admin needed):
#   HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit   value = manifest path, DWORD 0=on / 1=off
# The OpenXR loader reads HKLM first and then HKCU. Use -Machine for HKLM (all users, needs admin;
# required if the game runs elevated). The layer only loads in OpenXR apps; temporarily disable
# without touching the registry by setting PSP_DISABLE_LAYER=1 (manifest "disable_environment").

param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('register', 'unregister', 'enable', 'disable', 'status')]
    [string]$Action,
    [switch]$Machine
)

$root = Split-Path -Parent $PSScriptRoot
# Layer folder: repository build output (build\portal\portal\layer) or release package layout (layer\).
function Find-LayerDir {
    foreach ($c in @((Join-Path $root 'build\portal\portal\layer'), (Join-Path $root 'layer'), $root)) {
        if ((Test-Path (Join-Path $c 'pspportal_layer.json')) -and (Test-Path (Join-Path $c 'pspportal_layer.dll'))) { return $c }
    }
    return (Join-Path $root 'build\portal\portal\layer')
}
$layerDir = Find-LayerDir
$manifest = Join-Path $layerDir 'pspportal_layer.json'
$keyUser = 'HKCU:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit'
$keyMachine = 'HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit'
$key = if ($Machine) { $keyMachine } else { $keyUser }

function Test-Admin {
    ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Show-Hive([string]$label, [string]$k) {
    Write-Host "${label}: $k"
    if (Test-Path $k) {
        $props = (Get-Item $k).Property
        if ($props.Count -eq 0) { Write-Host "  (empty)" }
        foreach ($p in $props) {
            $v = (Get-ItemProperty $k -Name $p).$p
            Write-Host ("  [{0}] {1}" -f $v, $p)
        }
    } else {
        Write-Host "  (key not present)"
    }
}

function Show-State {
    $runtime = (Get-ItemProperty 'HKLM:\SOFTWARE\Khronos\OpenXR\1' -ErrorAction SilentlyContinue).ActiveRuntime
    Write-Host "ActiveRuntime: $runtime"
    Show-Hive "Implicit (HKCU)" $keyUser
    Show-Hive "Implicit (HKLM)" $keyMachine
}

if ($Action -eq 'status') {
    Show-State
    exit 0
}

if ($Machine -and -not (Test-Admin)) {
    Write-Host "HKLM requires elevation - requesting UAC..."
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Action', $Action, '-Machine')
    Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList $argList
    exit 0
}

$hiveLabel = if ($Machine) { 'HKLM' } else { 'HKCU' }

switch ($Action) {
    'register' {
        if (-not (Test-Path $manifest)) {
            Write-Host "Manifest not found: $manifest"
            Write-Host "Run scripts\build_portal.bat first."
            if ($Machine) { Read-Host "Press Enter to close" }
            exit 1
        }
        New-Item -Path $key -Force | Out-Null
        New-ItemProperty -Path $key -Name $manifest -PropertyType DWord -Value 0 -Force | Out-Null
        Write-Host "Registered implicit layer in $hiveLabel (enabled, DWORD 0): $manifest"
    }
    'unregister' {
        foreach ($k in @($keyUser, $keyMachine)) {
            if ($k -like 'HKLM*' -and -not (Test-Admin)) { continue }
            if (Test-Path $k) { Remove-ItemProperty -Path $k -Name $manifest -ErrorAction SilentlyContinue }
        }
        Write-Host "Unregistered implicit layer (HKCU and, if permitted, HKLM): $manifest"
    }
    'enable' {
        if (-not (Test-Path $key) -or -not ((Get-Item $key).Property -contains $manifest)) {
            Write-Host "Layer is not registered in $hiveLabel`: $manifest"
            exit 1
        }
        Set-ItemProperty -Path $key -Name $manifest -Value 0
        Write-Host "Enabled in $hiveLabel`: $manifest"
    }
    'disable' {
        if (-not (Test-Path $key) -or -not ((Get-Item $key).Property -contains $manifest)) {
            Write-Host "Layer is not registered in $hiveLabel`: $manifest"
            exit 1
        }
        Set-ItemProperty -Path $key -Name $manifest -Value 1
        Write-Host "Disabled in $hiveLabel`: $manifest"
    }
}

Write-Host ""
Show-State
if ($Machine) { Read-Host "Press Enter to close" }
