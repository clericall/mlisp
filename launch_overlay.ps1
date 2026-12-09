param([Parameter(ValueFromRemainingArguments = $true)]$clientArgs)

$ErrorActionPreference = "SilentlyContinue"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$adb = Join-Path $dir "platform-tools\adb.exe"

& $adb disconnect 127.0.0.1:5555 2>$null | Out-Null
if ((& $adb get-state 2>$null) -ne "device") {
    Write-Host "No adb device/emulator connected. Start LDPlayer and retry."
    exit 1
}

$psList = (& $adb shell "su -c 'ps -A'") -join "`n"
if ($psList -notmatch "mdservice") {
    Write-Host "Starting daemon..."
    & $adb push (Join-Path $dir "daemon\mlrd.exe") /data/local/tmp/.mdservice | Out-Null
    & $adb shell "su -c 'chmod 755 /data/local/tmp/.mdservice'" | Out-Null
    $vflag = ""
    $redir = ">/dev/null 2>&1"
    if ($env:MLESP_VERBOSE -eq "1") {
        $vflag = "--v"
        $redir = ">/data/local/tmp/.mdservice.log 2>&1"
        Write-Host "Verbose logging -> /data/local/tmp/.mdservice.log"
    }
    & $adb shell "su -c 'nohup /data/local/tmp/.mdservice --name com.mobile.legends:UnityKillsMe $vflag $redir </dev/null &'" | Out-Null
} else {
    Write-Host "Daemon already running - reusing it."
}

& $adb forward tcp:28960 localabstract:com.android.media.codec2 | Out-Null

function Get-DaemonState {
    try {
        $c = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 28960)
        $s = $c.GetStream()
        $name = [Text.Encoding]::ASCII.GetBytes("com.mobile.legends:UnityKillsMe") + [byte[]](0)
        $hdr = [byte[]](0x4D, 0x4C, 0x52, 0x44, 0x01, 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
        $hdr += [BitConverter]::GetBytes([UInt32]$name.Length)
        $s.Write($hdr, 0, $hdr.Length); $s.Write($name, 0, $name.Length); $s.Flush()
        $r = New-Object byte[] 28; $n = 0
        while ($n -lt 28) { $n += $s.Read($r, $n, 28 - $n) }
        $req = [byte[]](0x4D, 0x4C, 0x52, 0x44, 0x07, 0x00, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
        $s.Write($req, 0, $req.Length); $s.Flush()
        $r2 = New-Object byte[] 28; $n = 0
        while ($n -lt 28) { $n += $s.Read($r2, $n, 28 - $n) }
        $count = [BitConverter]::ToUInt64($r2, 8)
        $state = [BitConverter]::ToUInt64($r2, 16)
        $plen = [BitConverter]::ToUInt32($r2, 24)
        if ($plen -gt 0) {
            $p = New-Object byte[] $plen; $n = 0
            while ($n -lt $plen) { $n += $s.Read($p, $n, $plen - $n) }
        }
        $c.Close()
        return @{ Count = $count; State = $state }
    } catch { return $null }
}

Write-Host -NoNewline "Waiting for daemon discovery (in a match?) "
$deadline = (Get-Date).AddMinutes(10)
$ready = $false
while ((Get-Date) -lt $deadline) {
    $st = Get-DaemonState
    if ($st -and $st.State -eq 0 -and $st.Count -gt 0) {
        Write-Host " ready - $($st.Count) entities."
        $ready = $true
        break
    }
    Write-Host -NoNewline "."
    Start-Sleep -Seconds 2
}
if (-not $ready) { Write-Host "`nTimed out waiting for entities (are you in a match?)." }

Get-Process MLESP | Stop-Process -Force
& (Join-Path $dir "MLESP.exe") --overlay @clientArgs
