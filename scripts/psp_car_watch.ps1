# PSP Desk Portal - iRacing car watcher (read-only)
#
# Reads iRacing's shared memory (irsdk: Local\IRSDKMemMapFileName - the same read-only telemetry
# block used by SimHub / CrewChief) and writes the current car / track to
#   %LOCALAPPDATA%\PSPDeskPortal\current_car.txt
# which the PSP layer reads at session start to pick a per-car profile slot (car_map.txt).
# Diagnostics go to %LOCALAPPDATA%\PSPDeskPortal\car_watch.log
#
#   psp_car_watch.ps1            stay running in the background (started hidden by psp_launcher;
#                                keeps polling every second, picks up iRacing whenever it starts)
#   psp_car_watch.ps1 -Once      one attempt: print diagnostics, write the files if possible, exit
#
# Nothing is injected into iRacing; only the documented shared memory block is opened read-only.

param([switch]$Once)

$ErrorActionPreference = 'SilentlyContinue'
$outDir = Join-Path $env:LOCALAPPDATA 'PSPDeskPortal'
$outFile = Join-Path $outDir 'current_car.txt'
$logFile = Join-Path $outDir 'car_watch.log'

$cs = @'
using System;
using System.IO.MemoryMappedFiles;
using System.Text;

public static class PspIrsdk {
    public static string LastError = "";

    static string TryRead(string name, bool readOnlyRights) {
        MemoryMappedFile mmf;
        if (readOnlyRights) mmf = MemoryMappedFile.OpenExisting(name, MemoryMappedFileRights.Read);
        else mmf = MemoryMappedFile.OpenExisting(name);
        using (mmf)
        using (var acc = mmf.CreateViewAccessor(0, 0, MemoryMappedFileAccess.Read)) {
            byte[] hdr = new byte[112];
            acc.ReadArray(0, hdr, 0, 112);
            int status = BitConverter.ToInt32(hdr, 4);
            int sessionInfoLen = BitConverter.ToInt32(hdr, 16);
            int sessionInfoOffset = BitConverter.ToInt32(hdr, 20);
            int bufOffset = BitConverter.ToInt32(hdr, 52);   // varBuf[0].bufOffset (varBuf starts at 48)
            if ((status & 1) == 0 || sessionInfoLen <= 0 || sessionInfoLen > 4000000) return null;
            // sessionInfoOffset is documented relative to the data buffer, but some builds/readers use the
            // mapping base; try both and validate the YAML content.
            long[] offsets = new long[] { (long)bufOffset + sessionInfoOffset, (long)sessionInfoOffset };
            foreach (long off in offsets) {
                if (off <= 0) continue;
                try {
                    byte[] buf = new byte[sessionInfoLen];
                    acc.ReadArray(off, buf, 0, sessionInfoLen);
                    string s = Encoding.Default.GetString(buf);
                    int z = s.IndexOf('\0');
                    if (z >= 0) s = s.Substring(0, z);
                    if (s.Contains("WeekendInfo:") || s.TrimStart().StartsWith("---")) return s;
                } catch (Exception) { }
            }
            return null;
        }
    }

    // Returns the SessionInfo YAML string, or null (see LastError for the reason).
    public static string ReadSessionInfo() {
        LastError = "";
        string[] names = { "Local\\IRSDKMemMapFileName", "IRSDKMemMapFileName", "Global\\IRSDKMemMapFileName" };
        foreach (var name in names) {
            for (int mode = 0; mode < 2; mode++) {
                try {
                    string s = TryRead(name, mode == 0);
                    if (s != null) return s;
                    if (LastError.IndexOf("status=0") < 0) LastError += (LastError.Length > 0 ? " | " : "") + name + ": header not ready (status=0 / empty)";
                } catch (Exception ex) {
                    string msg = name + ": " + ex.GetType().Name + ": " + ex.Message;
                    if (LastError.IndexOf(msg) < 0) LastError += (LastError.Length > 0 ? " | " : "") + msg;
                }
            }
        }
        return null;
    }
}
'@

if (-not ('PspIrsdk' -as [type])) {
    Add-Type -TypeDefinition $cs -Language CSharp
}

if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }

function Log([string]$msg) {
    $line = '[' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + '] ' + $msg
    Add-Content -Path $logFile -Value $line -Encoding ASCII
}

function Parse-CarInfo([string]$si) {
    if (-not $si) { return $null }
    $car = ''; $carName = ''; $track = ''
    $m = [regex]::Match($si, '(?m)^\s*TrackName:\s*(.+?)\s*$')
    if ($m.Success) { $track = $m.Groups[1].Value.Trim().Trim('"') }
    $idx = -1
    $m = [regex]::Match($si, '(?m)^\s*DriverCarIdx:\s*(\d+)')
    if ($m.Success) { $idx = [int]$m.Groups[1].Value }
    $blocks = [regex]::Matches($si, '(?ms)^\s*-\s*CarIdx:\s*(\d+)(.*?)(?=^\s*-\s*CarIdx:|\z)')
    foreach ($b in $blocks) {
        if ([int]$b.Groups[1].Value -ne $idx) { continue }
        $body = $b.Groups[2].Value
        $mm = [regex]::Match($body, '(?m)^\s*CarPath:\s*(.+?)\s*$')
        if ($mm.Success) { $car = $mm.Groups[1].Value.Trim().Trim('"') }
        $mm = [regex]::Match($body, '(?m)^\s*CarScreenName:\s*(.+?)\s*$')
        if ($mm.Success) { $carName = $mm.Groups[1].Value.Trim().Trim('"') }
        break
    }
    if (-not $car -and -not $carName) { return $null }
    return [pscustomobject]@{ Car = $car; CarName = $carName; Track = $track }
}

function Write-CarFile($info) {
    $tmp = $outFile + '.tmp'
    # NB: use "(...)" subexpressions - in PowerShell the comma operator binds tighter than '+',
    # so "'car=' + $x," would build one space-joined string instead of separate lines.
    $lines = @(
        "car=$($info.Car)",
        "carName=$($info.CarName)",
        "track=$($info.Track)",
        "updated=$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())"
    )
    [IO.File]::WriteAllLines($tmp, [string[]]$lines, (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -Path $tmp -Destination $outFile -Force
}

if ($Once) {
    $proc = Get-Process -Name 'iRacingSim64DX11' -ErrorAction SilentlyContinue
    Write-Host ("iRacingSim64DX11 running: " + [bool]$proc)
    $si = [PspIrsdk]::ReadSessionInfo()
    if (-not $si) {
        Write-Host ("read failed: " + [PspIrsdk]::LastError)
        Log ("once: read failed: " + [PspIrsdk]::LastError)
        exit 1
    }
    Write-Host ("session info length: " + $si.Length)
    $info = Parse-CarInfo $si
    if (-not $info) {
        Write-Host 'parsed session info, but no car found'
        Log 'once: session info read but no car parsed'
        exit 2
    }
    Write-CarFile $info
    Write-Host ("car={0} carName={1} track={2}" -f $info.Car, $info.CarName, $info.Track)
    Log ("once: car={0} carName={1} track={2}" -f $info.Car, $info.CarName, $info.Track)
    exit 0
}

# background loop: stay alive; poll once a second. Only touches iRacing memory while the sim runs.
Log 'watcher started'
$lastKey = ''
$lastErr = ''
$sawSim = $false
while ($true) {
    $sim = Get-Process -Name 'iRacingSim64DX11' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($sim) {
        if (-not $sawSim) { $sawSim = $true; $lastKey = ''; Log ("iRacingSim64DX11 detected (pid " + $sim.Id + "), reading shared memory") }
        $si = [PspIrsdk]::ReadSessionInfo()
        if ($si) {
            $lastErr = ''
            $info = Parse-CarInfo $si
            if ($info) {
                $key = $info.Car + '|' + $info.CarName + '|' + $info.Track
                if ($key -ne $lastKey -or -not (Test-Path $outFile)) {
                    Write-CarFile $info
                    $lastKey = $key
                    Log ("car={0} carName={1} track={2}" -f $info.Car, $info.CarName, $info.Track)
                }
            }
        } else {
            $err = [PspIrsdk]::LastError
            if ($err -and $err -ne $lastErr) { $lastErr = $err; Log ("read failed: " + $err) }
        }
    } else {
        if ($sawSim) { $sawSim = $false; Log 'iRacingSim64DX11 exited (keeping watcher alive)' }
    }
    Start-Sleep -Milliseconds 1000
}
