# Packs the two pictures in icon\ into src\app.ico. The pictures come from icon\make_icon_blender.py.
# Sizes up to 32 use the simplified drawing, so the curve stays readable on the taskbar.
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot
function Get-Scaled([string]$file, [int]$size) {
    $cur = New-Object Drawing.Bitmap $file
    while ($true) {                                  # halve step by step, one big jump would look jagged
        $n = if ($cur.Width / 2 -gt $size) { [int]($cur.Width / 2) } else { $size }
        $o = New-Object Drawing.Bitmap $n, $n, ([Drawing.Imaging.PixelFormat]::Format32bppArgb); $g = [Drawing.Graphics]::FromImage($o); $a = New-Object Drawing.Imaging.ImageAttributes
        $a.SetWrapMode('TileFlipXY'); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'; $g.CompositingMode = 'SourceCopy'
        $g.DrawImage($cur, (New-Object Drawing.Rectangle 0, 0, $n, $n), 0, 0, $cur.Width, $cur.Height, 'Pixel', $a); $g.Dispose(); $cur.Dispose(); $cur = $o
        if ($n -eq $size) { return , $cur }
    }
}
$imgs = foreach ($s in 16, 20, 24, 32, 40, 48, 64, 128, 256) {
    $b = Get-Scaled (Join-Path $root $(if ($s -le 32) { 'icon\icon_small_256.png' } else { 'icon\icon_1024.png' })) $s
    $m = New-Object IO.MemoryStream; $b.Save($m, 'Png'); $b.Dispose(); , @($s, $m.ToArray())
}
$f = New-Object IO.BinaryWriter ([IO.File]::Create((Join-Path $root 'src\app.ico'))); $f.Write([uint16]0); $f.Write([uint16]1); $f.Write([uint16]$imgs.Count); $o = 6 + 16 * $imgs.Count
foreach ($i in $imgs) { $z = [byte]($i[0] % 256); $f.Write($z); $f.Write($z); $f.Write([uint16]0); $f.Write([uint16]1); $f.Write([uint16]32); $f.Write([uint32]$i[1].Length); $f.Write([uint32]$o); $o += $i[1].Length }
foreach ($i in $imgs) { $f.Write([byte[]]$i[1]) }; $f.Close()
