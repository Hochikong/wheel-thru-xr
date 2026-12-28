# Install the Windows "Graphics Tools" optional feature (D3D11 debug layer: d3d11sdklayers.dll).
# Run via scripts\install_graphics_tools.cmd (double-click) or:
#   powershell -ExecutionPolicy Bypass -File scripts\install_graphics_tools.ps1 [-CheckOnly]

param([switch]$CheckOnly)

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if ($CheckOnly) {
    Get-WindowsCapability -Online -Name 'Tools.Graphics.DirectX*' | Format-Table Name, State -AutoSize
    Write-Host ("d3d11sdklayers.dll present: " + (Test-Path "$env:WINDIR\System32\d3d11sdklayers.dll"))
    exit 0
}

if (-not $isAdmin) {
    Write-Host "Elevation required - requesting UAC..."
    $args = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList $args
    exit 0
}

Write-Host "== Before =="
Get-WindowsCapability -Online -Name 'Tools.Graphics.DirectX*' | Format-Table Name, State -AutoSize

foreach ($c in (Get-WindowsCapability -Online -Name 'Tools.Graphics.DirectX*')) {
    if ($c.State -ne 'Installed') {
        Write-Host ("Installing " + $c.Name + " ... (may take a few minutes)")
        try {
            $r = Add-WindowsCapability -Online -Name $c.Name -ErrorAction Stop
            Write-Host ("  Result: RestartNeeded=" + $r.RestartNeeded)
        } catch {
            Write-Host ("  FAILED: " + $_.Exception.Message)
        }
    }
}

Write-Host ""
Write-Host "== After =="
Get-WindowsCapability -Online -Name 'Tools.Graphics.DirectX*' | Format-Table Name, State -AutoSize
Write-Host ("d3d11sdklayers.dll present: " + (Test-Path "$env:WINDIR\System32\d3d11sdklayers.dll"))
Read-Host "Press Enter to close"
