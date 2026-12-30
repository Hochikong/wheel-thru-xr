# PSP Desk Portal - launcher + pre-flight check
#
#   psp_launcher.ps1            GUI (double-click scripts\psp_launcher.cmd)
#   psp_launcher.ps1 -Check     console report only, changes nothing
#   psp_launcher.ps1 -Fix       apply safe fixes (layer registration + iRacing OpenXR ini; the
#                               OpenXR runtime switch is done elevated through the PICO script, UAC)
#   psp_launcher.ps1 -Launch    start the iRacing UI
#
# Checks: layer DLL/manifest built, layer registered+enabled (HKCU implicit), active OpenXR
# runtime = PicoStreamingXR, iRacing OpenXR ini (OpenXREnabled / DepthLayerExtensionEnabled),
# iRacing install, PICO service running.

param([switch]$Check, [switch]$Fix, [switch]$Launch)

$ErrorActionPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
# Layer folder: repository build output (build\portal\portal\layer) or release package layout (layer\).
$layerDir = (Join-Path $root 'build\portal\portal\layer')
foreach ($c in @((Join-Path $root 'build\portal\portal\layer'), (Join-Path $root 'layer'), $root)) {
    if ((Test-Path (Join-Path $c 'pspportal_layer.json')) -and (Test-Path (Join-Path $c 'pspportal_layer.dll'))) { $layerDir = $c; break }
}
$layerDll = Join-Path $layerDir 'pspportal_layer.dll'
$manifest = Join-Path $layerDir 'pspportal_layer.json'
$implicitKey = 'HKCU:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit'
$runtimeKey = 'HKLM:\SOFTWARE\Khronos\OpenXR\1'
$picoRuntimeDir = 'C:\Program Files\PICO Streaming Service\openxr_runtime_pc\PicoStreamingXRRuntime'
$picoRuntimeJson = Join-Path $picoRuntimeDir 'picostreaming-openxr.json'
$picoAddBat = Join-Path $picoRuntimeDir 'add_streaming_runtime.bat'
$logDir = Join-Path $env:LOCALAPPDATA 'PSPDeskPortal\logs'
$docs = [Environment]::GetFolderPath('MyDocuments')
$iniPath = Join-Path $docs 'iRacing\rendererDX11OpenXR.ini'
$watchScript = Join-Path $PSScriptRoot 'psp_car_watch.ps1'
$carFile = Join-Path $env:LOCALAPPDATA 'PSPDeskPortal\current_car.txt'
$carLog = Join-Path $env:LOCALAPPDATA 'PSPDeskPortal\car_watch.log'
$carMap = Join-Path $env:LOCALAPPDATA 'PSPDeskPortal\profiles\car_map.txt'

function Start-CarWatcher {
    if (-not (Test-Path $watchScript)) { return }
    # Always restart: a watcher started before a script update would otherwise keep running the old code.
    $old = Get-CimInstance Win32_Process -Filter "Name = 'powershell.exe'" |
        Where-Object { $_.CommandLine -like '*psp_car_watch.ps1*' -and $_.CommandLine -notlike '*Get-CimInstance*' }
    foreach ($p in $old) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 250
    Start-Process -FilePath 'powershell.exe' -WindowStyle Hidden -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$watchScript`""
}

function Get-IRacingInstall {
    $loc = $null
    foreach ($k in 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
                   'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*') {
        $p = Get-ItemProperty $k | Where-Object { $_.DisplayName -like '*iRacing*' -and $_.InstallLocation } | Select-Object -First 1
        if ($p) { $loc = $p.InstallLocation; break }
    }
    if (-not $loc) {
        foreach ($c in 'C:\Program Files\iRacing', 'C:\Program Files (x86)\iRacing') {
            if (Test-Path $c) { $loc = $c; break }
        }
    }
    return $loc
}

function Get-IRacingExe {
    $loc = Get-IRacingInstall
    if (-not $loc) { return $null }
    foreach ($rel in 'ui\iRacingUI.exe', 'iRacingUI.exe', 'iRacingLauncher64.exe', 'iRacingSim64DX11.exe') {
        $p = Join-Path $loc $rel
        if (Test-Path $p) { return $p }
    }
    return $null
}

function Get-Status {
    $items = @()

    # 1. layer artifacts
    if ((Test-Path $layerDll) -and (Test-Path $manifest)) {
        $items += [pscustomobject]@{ Name = '层文件'; Status = 'OK'; Detail = "已构建: $layerDll"; Fix = '' }
    } else {
        $items += [pscustomobject]@{ Name = '层文件'; Status = 'FAIL'; Detail = "未找到 $layerDll —— 先运行 scripts\build_portal.bat"; Fix = '' }
    }

    # 2. layer registered in the current user's OpenXR implicit layer key
    $found = $null
    if (Test-Path $implicitKey) {
        $p = Get-ItemProperty $implicitKey
        $found = $p.PSObject.Properties | Where-Object { $_.Name -like '*pspportal_layer.json' } | Select-Object -First 1
    }
    if ($found -and [int]$found.Value -eq 0) {
        $same = ($found.Name -ieq $manifest)
        if ($same) {
            $items += [pscustomobject]@{ Name = '层注册'; Status = 'OK'; Detail = '已注册并启用 (HKCU Implicit)'; Fix = '' }
        } else {
            $items += [pscustomobject]@{ Name = '层注册'; Status = 'WARN'; Detail = "注册的清单路径与当前仓库不同: $($found.Name)"; Fix = 'layer' }
        }
    } elseif ($found -and [int]$found.Value -eq 1) {
        $items += [pscustomobject]@{ Name = '层注册'; Status = 'WARN'; Detail = '已注册但被禁用 (DWORD=1)'; Fix = 'layer' }
    } else {
        $items += [pscustomobject]@{ Name = '层注册'; Status = 'FAIL'; Detail = '未注册 (HKCU\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit)'; Fix = 'layer' }
    }

    # 3. active OpenXR runtime: PicoStreamingXR -> alpha backend; Virtual Desktop VDXR -> chroma backend
    $rt = (Get-ItemProperty $runtimeKey).ActiveRuntime
    if ($rt -and (Test-Path $rt) -and ($rt -match 'picostreaming|PICO')) {
        $items += [pscustomobject]@{ Name = 'OpenXR 运行时'; Status = 'OK'; Detail = "ActiveRuntime = $rt  [PicoStreamingXR → alpha 后端]"; Fix = '' }
    } elseif ($rt -and (Test-Path $rt) -and ($rt -match 'virtualdesktop')) {
        $items += [pscustomobject]@{ Name = 'OpenXR 运行时'; Status = 'OK'; Detail = "ActiveRuntime = $rt  [VDXR → chroma-key 后端：VD 内开启 Streaming > VR Passthrough > Environment，key 色 0,0,180，Similarity/Smoothness 约 12%，VR 帧率 ≤ 90；Advanced 里勾选 Forward tracking data to PC]"; Fix = '' }
    } elseif ($rt) {
        $items += [pscustomobject]@{ Name = 'OpenXR 运行时'; Status = 'FAIL'; Detail = "当前为 $rt（需要 PicoStreamingXR 或 Virtual Desktop 的 VDXR）"; Fix = 'runtime' }
    } else {
        $items += [pscustomobject]@{ Name = 'OpenXR 运行时'; Status = 'FAIL'; Detail = '未设置 ActiveRuntime'; Fix = 'runtime' }
    }
    if (-not (Test-Path $picoRuntimeJson)) {
        $items += [pscustomobject]@{ Name = 'PICO 运行时文件'; Status = 'WARN'; Detail = "未找到 $picoRuntimeJson（未安装 PICO Streaming Service？仅用 VDXR 时可忽略）"; Fix = '' }
    }

    # 4. iRacing OpenXR ini
    if (Test-Path $iniPath) {
        $t = [IO.File]::ReadAllText($iniPath)
        $en = [regex]::Match($t, '(?m)^\s*OpenXREnabled\s*=\s*(\d+)')
        $dp = [regex]::Match($t, '(?m)^\s*DepthLayerExtensionEnabled\s*=\s*(\d+)')
        $depthInfo = if ($dp.Success) { "DepthLayerExtensionEnabled=$($dp.Groups[1].Value)" } else { 'DepthLayerExtensionEnabled 未设置' }
        if ($en.Success -and $en.Groups[1].Value -eq '1') {
            $items += [pscustomobject]@{ Name = 'iRacing OpenXR'; Status = 'OK'; Detail = "OpenXREnabled=1; $depthInfo"; Fix = '' }
        } else {
            $items += [pscustomobject]@{ Name = 'iRacing OpenXR'; Status = 'WARN'; Detail = "rendererDX11OpenXR.ini 中 OpenXREnabled 不是 1（$depthInfo）"; Fix = 'ini' }
        }
    } else {
        $items += [pscustomobject]@{ Name = 'iRacing OpenXR'; Status = 'FAIL'; Detail = "未找到 $iniPath"; Fix = '' }
    }

    # 5. iRacing install
    $exe = Get-IRacingExe
    $running = Get-Process -Name 'iRacingSim64DX11' -ErrorAction SilentlyContinue
    if ($exe) {
        $d = "启动程序: $exe"
        if ($running) { $d += '  (iRacing 正在运行，切换运行时前请先退出)' }
        $items += [pscustomobject]@{ Name = 'iRacing 安装'; Status = 'OK'; Detail = $d; Fix = '' }
    } else {
        $items += [pscustomobject]@{ Name = 'iRacing 安装'; Status = 'FAIL'; Detail = '未找到 iRacing（ui\iRacingUI.exe / iRacingLauncher64.exe）'; Fix = '' }
    }

    # 6. PICO service / connect
    $pico = Get-Process | Where-Object { $_.ProcessName -like 'PICO Streaming Service*' -or $_.ProcessName -like 'PICO Connect*' } |
        Select-Object -ExpandProperty ProcessName -Unique
    if ($pico) {
        $items += [pscustomobject]@{ Name = 'PICO 串流服务'; Status = 'OK'; Detail = ($pico -join ', '); Fix = '' }
    } else {
        $items += [pscustomobject]@{ Name = 'PICO 串流服务'; Status = 'WARN'; Detail = '未检测到 PICO Streaming Service / PICO Connect 进程（先启动 PICO Connect 并连上头显）'; Fix = '' }
    }

    # 7. car watcher output (optional: per-car profile mapping)
    if (Test-Path $carFile) {
        $kv = @{}
        foreach ($l in (Get-Content $carFile)) {
            $i = $l.IndexOf('=')
            if ($i -gt 0) { $kv[$l.Substring(0, $i)] = $l.Substring($i + 1) }
        }
        $who = "$($kv['car']) ($($kv['carName'])) track=$($kv['track'])"
        $mapInfo = ''
        if (Test-Path $carMap) {
            foreach ($l in (Get-Content $carMap)) {
                $i = $l.IndexOf('=')
                if ($i -gt 0 -and ($l.Substring(0, $i) -ieq $kv['car'] -or $l.Substring(0, $i) -ieq $kv['carName'])) {
                    $mapInfo = " -> Profile $($l.Substring($i + 1))"
                }
            }
        }
        $items += [pscustomobject]@{ Name = '车辆识别'; Status = 'OK'; Detail = "$who$mapInfo"; Fix = '' }
    } else {
        $tail = ''
        if (Test-Path $carLog) {
            $l = Get-Content $carLog -Tail 1
            if ($l -and $l.Length -gt 120) { $l = $l.Substring(0, 120) + '...' }
            $tail = "  [watcher] $l"
        }
        $items += [pscustomobject]@{ Name = '车辆识别'; Status = 'WARN'; Detail = "尚无 current_car.txt（启动监视器后进入 iRacing 会自动读取；本启动器打开时会自动启动监视器）$tail"; Fix = '' }
    }

    # 8. last layer log line (informational)
    $log = Join-Path $logDir 'layer.log'
    if (Test-Path $log) {
        $last = Get-Content $log -Tail 1
        if ($last -and $last.Length -gt 110) { $last = $last.Substring(0, 110) + '...' }
        $items += [pscustomobject]@{ Name = '层日志'; Status = 'OK'; Detail = "$log  |  $last"; Fix = '' }
    }
    return $items
}

function Fix-Layer {
    if (-not (Test-Path $manifest)) { Write-Host '无法修复：缺少清单文件'; return }
    New-Item -Path $implicitKey -Force | Out-Null
    $p = Get-ItemProperty $implicitKey
    $old = $p.PSObject.Properties | Where-Object { $_.Name -like '*pspportal_layer.json' }
    foreach ($o in $old) { Remove-ItemProperty -Path $implicitKey -Name $o.Name -ErrorAction SilentlyContinue }
    New-ItemProperty -Path $implicitKey -Name $manifest -PropertyType DWord -Value 0 -Force | Out-Null
    Write-Host "已注册层: $manifest (DWORD 0)"
}

function Fix-Ini {
    if (-not (Test-Path $iniPath)) { Write-Host '无法修复：缺少 iRacing ini'; return }
    $backup = $iniPath + '.psp_bak'
    if (-not (Test-Path $backup)) { Copy-Item $iniPath $backup }
    $t = [IO.File]::ReadAllText($iniPath)
    if ([regex]::IsMatch($t, '(?m)^\s*OpenXREnabled\s*=\s*\d+')) {
        $t2 = [regex]::Replace($t, '(?m)^(\s*OpenXREnabled\s*=\s*)\d+', '${1}1')
    } elseif ([regex]::IsMatch($t, '(?m)^\s*\[OpenXR\]\s*$')) {
        $t2 = [regex]::Replace($t, '(?m)^(\s*\[OpenXR\]\s*)$', "`$1`r`nOpenXREnabled=1                                  ; Enable OpenXR Support (set by psp_launcher)")
    } else {
        $t2 = $t + "`r`n[OpenXR]`r`nOpenXREnabled=1`r`n"
    }
    [IO.File]::WriteAllText($iniPath, $t2)
    Write-Host "已把 OpenXREnabled 设为 1（备份: $backup）"
}

function Fix-Runtime {
    if (-not (Test-Path $picoRuntimeJson)) { Write-Host '无法修复：未找到 PICO Streaming Service 的 OpenXR 运行时'; return }
    if (Test-Path $picoAddBat) {
        Write-Host '正在通过 PICO 自带脚本切换 OpenXR 运行时（请在 UAC 弹窗中确认）...'
        Start-Process -FilePath 'cmd.exe' -Verb RunAs -ArgumentList '/c', "`"$picoAddBat`"" -Wait
    } else {
        Write-Host '正在以管理员身份把 ActiveRuntime 指向 PicoStreamingXR（请在 UAC 弹窗中确认）...'
        $cmd = "Set-ItemProperty -Path 'HKLM:\SOFTWARE\Khronos\OpenXR\1' -Name ActiveRuntime -Value '$picoRuntimeJson'"
        Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList '-NoProfile', '-Command', $cmd -Wait
    }
}

function Invoke-Fix([string]$only = '') {
    $items = Get-Status
    foreach ($it in $items) {
        if (-not $it.Fix) { continue }
        if ($only -and $only -ne $it.Fix -and $it.Fix -ne 'layer') { continue }
        if ($only -eq 'layer' -and $it.Fix -ne 'layer') { continue }
        switch ($it.Fix) {
            'layer'   { Fix-Layer }
            'ini'     { Fix-Ini }
            'runtime' { Fix-Runtime }
        }
    }
}

# ---------------------------------------------------------------- console modes
if ($Check -or $Fix -or $Launch) {
    if ($Fix) { Invoke-Fix }
    if ($Launch) {
        $exe = Get-IRacingExe
        if ($exe) { Start-CarWatcher; Start-Process -FilePath $exe; Write-Host "已启动: $exe" }
        else { Write-Host '未找到 iRacing' }
    }
    if ($Check -or $Fix) {
        foreach ($it in (Get-Status)) {
            Write-Host ("[{0,-4}] {1}: {2}" -f $it.Status, $it.Name, $it.Detail)
        }
    }
    exit 0
}

# ---------------------------------------------------------------- GUI mode
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$form = New-Object System.Windows.Forms.Form
$form.Text = 'PSP Desk Portal 启动器'
$form.Size = New-Object System.Drawing.Size(760, 500)
$form.StartPosition = 'CenterScreen'
$form.MinimumSize = New-Object System.Drawing.Size(640, 420)

$list = New-Object System.Windows.Forms.ListView
$list.View = 'Details'
$list.FullRowSelect = $true
$list.GridLines = $false
$list.HeaderStyle = 'Nonclickable'
$list.Dock = 'Fill'
[void]$list.Columns.Add('项目', 150)
[void]$list.Columns.Add('状态', 60)
[void]$list.Columns.Add('说明', 500)

$panel = New-Object System.Windows.Forms.Panel
$panel.Dock = 'Bottom'
$panel.Height = 54

function New-Btn([string]$text, [int]$x, [int]$w, [scriptblock]$onClick) {
    $b = New-Object System.Windows.Forms.Button
    $b.Text = $text
    $b.Size = New-Object System.Drawing.Size($w, 32)
    $b.Location = New-Object System.Drawing.Point($x, 11)
    $b.Add_Click($onClick)
    $panel.Controls.Add($b)
    return $b
}

function Refresh-List {
    $form.Text = 'PSP Desk Portal 启动器 — 检查于 ' + (Get-Date -Format 'HH:mm:ss')
    $list.Items.Clear()
    foreach ($it in (Get-Status)) {
        $row = New-Object System.Windows.Forms.ListViewItem($it.Name)
        [void]$row.SubItems.Add($it.Status)
        [void]$row.SubItems.Add($it.Detail)
        switch ($it.Status) {
            'OK'   { $row.ForeColor = [System.Drawing.Color]::FromArgb(0, 120, 0) }
            'WARN' { $row.ForeColor = [System.Drawing.Color]::FromArgb(190, 110, 0) }
            'FAIL' { $row.ForeColor = [System.Drawing.Color]::FromArgb(190, 0, 0) }
        }
        [void]$list.Items.Add($row)
    }
}

[void](New-Btn '重新检查' 10 90 { Refresh-List })
[void](New-Btn '一键修复' 108 100 {
    Invoke-Fix
    Refresh-List
    [System.Windows.Forms.MessageBox]::Show('已应用可自动修复的项目（层注册 / iRacing OpenXR ini）。运行时切换需要 UAC 确认。', 'PSP 启动器')
})
[void](New-Btn '启动 iRacing' 216 110 {
    $exe = Get-IRacingExe
    if ($exe) { Start-CarWatcher; Start-Process -FilePath $exe } else { [System.Windows.Forms.MessageBox]::Show('未找到 iRacing 安装', 'PSP 启动器') }
})
[void](New-Btn '打开层日志' 334 100 {
    if (Test-Path $logDir) { Start-Process explorer.exe $logDir } else { [System.Windows.Forms.MessageBox]::Show('还没有日志目录（先运行一次 iRacing）', 'PSP 启动器') }
})
[void](New-Btn '打开 PICO 日志' 442 112 {
    $p = Join-Path $env:LOCALAPPDATA 'PICO Connect\logs'
    if (Test-Path $p) { Start-Process explorer.exe $p } else { [System.Windows.Forms.MessageBox]::Show('未找到 PICO Connect 日志目录', 'PSP 启动器') }
})
[void](New-Btn '关闭' 562 80 { $form.Close() })

$form.Controls.Add($list)
$form.Controls.Add($panel)
$form.Add_Shown({ Start-CarWatcher; Refresh-List })
[void]$form.ShowDialog()
