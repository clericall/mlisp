@echo off
powershell -NoProfile -Command ^
 "$f=[IO.File]::ReadAllBytes('C:\Users\kolaimn\Desktop\MLESP\dump_input\global-metadata.dat');" ^
 "$s=[Text.Encoding]::ASCII.GetString($f);" ^
 "$i=$s.IndexOf('UnityEngine');" ^
 "Write-Host ('UnityEngine at offset: 0x{0:X}' -f $i);" ^
 "$start=[Math]::Max(0,$i-32); $len=128;" ^
 "$slice=$f[$start..($start+$len)];" ^
 "Write-Host ((($slice ^| ForEach-Object { $_.ToString('X2') }) -join ' '));" ^
 "Write-Host ([Text.Encoding]::ASCII.GetString($slice) -replace '[^\x20-\x7E]','.');" ^
 "$s2=$s.Substring(2000000);" ^
 "foreach($n in 'Assembly-CSharp','Battle','m_ShowPlayers','LogicFighter','ShowEntity','BattleManager'){" ^
 "  $j=$s2.IndexOf($n); if($j -ge 0){ Write-Host ('{0} found at 0x{1:X}' -f $n, (2000000+$j)) } else { Write-Host ('{0} : not found in body' -f $n) }" ^
 "}"
