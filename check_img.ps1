Add-Type -AssemblyName System.Drawing
$path = 'C:\Users\kolaimn\Desktop\MLESP\minimap.jpg'
$img = [System.Drawing.Bitmap]::FromFile($path)
Write-Host ("size={0}x{1} format={2}" -f $img.Width, $img.Height, $img.PixelFormat)
$hist = @{}
for ($x = 0; $x -lt $img.Width; $x += 5) {
    for ($y = 0; $y -lt $img.Height; $y += 5) {
        $c = $img.GetPixel($x, $y)
        $k = "{0},{1},{2}" -f $c.R, $c.G, $c.B
        if ($hist.ContainsKey($k)) { $hist[$k]++ } else { $hist[$k] = 1 }
    }
}
Write-Host "top colors:"
$hist.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 12 | ForEach-Object { Write-Host ("  {0}  x{1}" -f $_.Key, $_.Value) }
$img.Dispose()
