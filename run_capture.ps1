$dir = "C:\Users\kolaimn\Desktop\MLESP"
$out = Join-Path $dir "_client_out.txt"
if (Test-Path $out) { Remove-Item $out -Force }
Get-Process MLESP -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2
$p = Start-Process cmd -ArgumentList "/c","MLESP.exe --overlay --radar 260 --stream > `"_client_out.txt`" 2>&1" -WorkingDirectory $dir -PassThru -WindowStyle Hidden
Start-Sleep -Seconds 30
Get-Process MLESP -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
Get-Content $out
