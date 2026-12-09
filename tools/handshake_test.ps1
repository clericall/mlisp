# Verifies the MLESP launcher<->client handshake without needing the game,
# an emulator or adb. Stands in for the launcher: creates the named pipe,
# accepts the client's hello, validates the token and replies with the ack.
#
# The client is expected to KEEP RUNNING once the gate passes, so its output
# goes to files rather than pipes and we stop it ourselves - otherwise this
# script would block on a healthy client.
$ErrorActionPreference = "Stop"

$root  = "C:\Users\kolaimn\Desktop\MLESP"
$ini   = Join-Path $root "mlesp_auth.ini"
$exe   = Join-Path $root "MLESP.exe"
$pipeName = "MLESP-selftest-" + [Guid]::NewGuid().ToString("N").Substring(0, 10)
$token    = "0123456789abcdef0123456789abcdef"
$outFile  = Join-Path $env:TEMP "mlesp_selftest_out.txt"
$errFile  = Join-Path $env:TEMP "mlesp_selftest_err.txt"

$backup = if (Test-Path $ini) { Get-Content $ini -Raw } else { $null }
try {
    if (Test-Path $ini) {
        (Get-Content $ini) -replace '^require_auth=.*$', 'require_auth=1' | Set-Content $ini
    }
    Remove-Item $outFile, $errFile -Force -ErrorAction SilentlyContinue

    $server = New-Object System.IO.Pipes.NamedPipeServerStream(
        $pipeName,
        [System.IO.Pipes.PipeDirection]::InOut,
        1,
        [System.IO.Pipes.PipeTransmissionMode]::Byte,
        [System.IO.Pipes.PipeOptions]::None)

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName               = $exe
    $psi.Arguments              = "--overlay"
    $psi.UseShellExecute        = $false
    $psi.RedirectStandardError  = $true
    $psi.RedirectStandardOutput = $true
    $psi.CreateNoWindow          = $true
    $psi.EnvironmentVariables["MLESP_LAUNCH_PIPE"]  = '\\.\pipe\' + $pipeName
    $psi.EnvironmentVariables["MLESP_LAUNCH_TOKEN"] = $token

    $proc = [System.Diagnostics.Process]::Start($psi)
    # Drain the child's output into files so nothing blocks on a live client.
    $null = Register-ObjectEvent -InputObject $proc -EventName OutputDataReceived -Action {
        if ($EventArgs.Data) { Add-Content -Path $using:outFile -Value $EventArgs.Data } }
    $null = Register-ObjectEvent -InputObject $proc -EventName ErrorDataReceived -Action {
        if ($EventArgs.Data) { Add-Content -Path $using:errFile -Value $EventArgs.Data } }
    $proc.BeginOutputReadLine()
    $proc.BeginErrorReadLine()

    "client pid      : $($proc.Id)"
    $connected = $server.WaitForConnectionAsync().Wait(20000)
    if (-not $connected) {
        "RESULT          : FAIL - client never connected"
        try { $proc.Kill() } catch {}
        exit 1
    }
    "connected       : yes"

    $br = New-Object System.IO.BinaryReader($server)
    $magic = $br.ReadUInt32()
    $ver   = $br.ReadUInt32()
    $tlen  = $br.ReadUInt32()
    $tok   = $br.ReadBytes($tlen)
    $match = ([System.Text.Encoding]::ASCII.GetString($tok) -eq $token)

    "hello magic     : 0x{0:X} (expected 0x4C41554D)" -f $magic
    "hello version   : $ver"
    "token matches   : $match"

    $bw = New-Object System.IO.BinaryWriter($server)
    $bw.Write([uint32]0x4C41554D)
    $bw.Flush()
    "ack sent        : yes"

    # A healthy client stays alive; give it a moment then stop it.
    Start-Sleep -Seconds 8
    $stillAlive = -not $proc.HasExited
    "still running   : $stillAlive" + $(if ($stillAlive) { " (expected)" } else { " (exited early!)" })

    if (-not $proc.HasExited) { try { $proc.Kill(); $proc.WaitForExit(5000) } catch {} }
    Start-Sleep -Milliseconds 800
    Get-EventSubscriber | Unregister-Event -ErrorAction SilentlyContinue

    "client exit code: $($proc.ExitCode)"
    "--- client stderr ---"
    if (Test-Path $errFile) { (Get-Content $errFile -Raw).Trim() } else { "(none)" }

    ""
    if ($match -and $stillAlive) {
        "RESULT          : PASS - handshake OK and the client stayed running."
    } else {
        "RESULT          : FAIL"
    }
}
finally {
    if ($backup -ne $null) { Set-Content $ini $backup -NoNewline }
}