$ErrorActionPreference = 'Stop'
$client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 28960)
$stream = $client.GetStream()

function Send-Req([byte[]]$req) {
    $stream.Write($req, 0, $req.Length)
    $stream.Flush()
}
function Read-Resp {
    $hdr = New-Object byte[] 28
    $read = 0
    while ($read -lt 28) { $read += $stream.Read($hdr, $read, 28 - $read) }
    return $hdr
}

# --- 1. OP_ATTACH with process name payload ---
$name = "com.mobile.legends:UnityKillsMe"
$nameBytes = [System.Text.Encoding]::ASCII.GetBytes($name) + [byte[]](0)
$hdrBytes = [byte[]](0x4D,0x4C,0x52,0x44, 0x01,0x00, 0x00,0x00, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0)
[BitConverter]::GetBytes([UInt32]$nameBytes.Length) | ForEach-Object { $hdrBytes += $_ }
$req = $hdrBytes + $nameBytes
Send-Req $req
$resp = Read-Resp
$gamePid = [BitConverter]::ToUInt64($resp, 8)
Write-Host ("ATTACH status={0} pid={1}" -f [BitConverter]::ToUInt16($resp, 4), $gamePid)

# --- 2. OP_ESP_FRAME ---
$req = [byte[]](0x4D,0x4C,0x52,0x44, 0x07,0x00, 0x00,0x00, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0)
Send-Req $req
$resp = Read-Resp
$status = [BitConverter]::ToUInt16($resp, 4)
$count = [BitConverter]::ToUInt64($resp, 8)
$plen = [BitConverter]::ToUInt32($resp, 24)
Write-Host ("ESP_FRAME status={0} count={1} plen={2}" -f $status, $count, $plen)

if ($plen -gt 0) {
    $payload = New-Object byte[] $plen
    $read = 0
    while ($read -lt $plen) { $read += $stream.Read($payload, $read, $plen - $read) }
    for ($i = 0; $i -lt [Math]::Min($count, 12); $i++) {
        $off = $i * 68
        $tag = [BitConverter]::ToUInt32($payload, $off)
        $idx = [BitConverter]::ToUInt32($payload, $off + 4)
        $se  = [BitConverter]::ToUInt64($payload, $off + 8)
        $x   = [BitConverter]::ToSingle($payload, $off + 16)
        $y   = [BitConverter]::ToSingle($payload, $off + 20)
        $z   = [BitConverter]::ToSingle($payload, $off + 24)
        $camp  = [BitConverter]::ToUInt32($payload, $off + 28)
        $hp    = [BitConverter]::ToUInt32($payload, $off + 32)
        $hpMax = [BitConverter]::ToUInt32($payload, $off + 36)
        $flags = [BitConverter]::ToUInt32($payload, $off + 40)
        $nx    = [BitConverter]::ToSingle($payload, $off + 48)
        $ny    = [BitConverter]::ToSingle($payload, $off + 52)
        $onsc  = [BitConverter]::ToUInt32($payload, $off + 56)
        $hid   = [BitConverter]::ToUInt32($payload, $off + 64)
        $sx = [int]((($nx * 0.5) + 0.5) * 1920)
        $sy = [int]((1.0 - (($ny * 0.5) + 0.5)) * 1080)
Write-Host ("idx={0,2} tag={14} camp={1} hero={12} hp={2}/{3} flags=0x{4:X} world=({5,7:F1},{6,7:F1}) ndc=({7,6:F3},{8,6:F3}) screen=({9},{10}) on={11} se=0x{13:X}" -f $idx,$camp,$hp,$hpMax,$flags,$x,$z,$nx,$ny,$sx,$sy,$onsc,$hid,$se,$tag)
    }
}
$client.Close()
