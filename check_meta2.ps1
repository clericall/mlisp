$f = [IO.File]::ReadAllBytes('C:\Users\kolaimn\Desktop\MLESP\dump_input\global-metadata.dat')
$s = [Text.Encoding]::ASCII.GetString($f)

$i = $s.IndexOf('UnityEngine')
Write-Host ('UnityEngine first at offset: 0x{0:X}' -f $i)
if ($i -ge 0) {
    $start = [Math]::Max(0, $i - 32)
    $slice = $f[$start..($start + 160)]
    Write-Host ((($slice | ForEach-Object { $_.ToString('X2') }) -join ' '))
    Write-Host ([Text.Encoding]::ASCII.GetString($slice) -replace '[^\x20-\x7E]', '.')
}

Write-Host ''
Write-Host '=== searchable strings anywhere in file ==='
foreach ($n in 'Assembly-CSharp','BattleManager','ShowEntity','LogicFighter','m_ShowPlayers','get_Position','WorldToScreenPoint') {
    $j = $s.IndexOf($n)
    if ($j -ge 0) { Write-Host ('{0} : 0x{1:X}' -f $n, $j) } else { Write-Host ('{0} : NOT FOUND' -f $n) }
}

Write-Host ''
Write-Host '=== printable-ASCII ratio per 256KB chunk (encryption map) ==='
$chunk = 262144
for ($c = 0; $c -lt [Math]::Min(16, [Math]::Ceiling($f.Length / $chunk)); $c++) {
    $from = $c * $chunk
    $to = [Math]::Min($from + $chunk, $f.Length) - 1
    $printable = 0
    for ($k = $from; $k -le $to; $k += 7) {
        if ($f[$k] -ge 0x20 -and $f[$k] -le 0x7E) { $printable++ }
    }
    $total = [Math]::Ceiling(($to - $from + 1) / 7)
    Write-Host ('0x{0:X8}-01: {2,3}% printable' -f $from, 0, [Math]::Round(100 * $printable / $total))
}
