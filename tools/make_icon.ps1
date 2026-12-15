<#
 Draws the mod's own icon (no Valve artwork) and writes src\res\hlmod.ico with
 16, 24, 32, 48, 64 (32-bit DIB with alpha) and 256 px (PNG) images.
 Design: dark rounded square, orange ring, "HL" in white. Run once; the .ico
 is committed, so builds do not need this script.
#>
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$out  = Join-Path $root 'src\res\hlmod.ico'
$sizes = 16, 24, 32, 48, 64, 256

function New-Png([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.TextRenderingHint = 'AntiAliasGridFit'
    $g.Clear([System.Drawing.Color]::Transparent)
    # rounded square background
    $r = [Math]::Max(2, [int]($s * 0.18))
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r; $w = $s - 1
    $path.AddArc(0, 0, $d, $d, 180, 90); $path.AddArc($w - $d, 0, $d, $d, 270, 90)
    $path.AddArc($w - $d, $w - $d, $d, $d, 0, 90); $path.AddArc(0, $w - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.Point 0, 0), (New-Object System.Drawing.Point 0, $s), ([System.Drawing.Color]::FromArgb(255, 48, 44, 40)), ([System.Drawing.Color]::FromArgb(255, 18, 17, 16))
    $g.FillPath($bg, $path)
    # orange ring
    $pw = [Math]::Max(1.5, $s * 0.075)
    $m = $s * 0.12
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 140, 0)), $pw
    $g.DrawEllipse($pen, [float]$m, [float]$m, [float]($s - 2 * $m - 1), [float]($s - 2 * $m - 1))
    # "HL"
    $fs = $s * 0.36
    if ($s -le 16) { $fs = $s * 0.5 }
    $font = New-Object System.Drawing.Font 'Arial', ([float]$fs), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel)
    $sf = New-Object System.Drawing.StringFormat
    $sf.Alignment = 'Center'; $sf.LineAlignment = 'Center'
    $rect = New-Object System.Drawing.RectangleF 0, ([float]($s * 0.02)), $s, $s
    $g.DrawString('HL', $font, [System.Drawing.Brushes]::White, $rect, $sf)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    if ($s -ge 256) {
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    } else {
        # classic ICO entry: BITMAPINFOHEADER (height x2), BGRA rows bottom-up, 1-bit AND mask
        $bw = New-Object IO.BinaryWriter $ms
        $maskRow = [int]([Math]::Ceiling($s / 32.0) * 4)
        $bw.Write([UInt32]40); $bw.Write([Int32]$s); $bw.Write([Int32]($s * 2))
        $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]0)
        $bw.Write([UInt32]($s * $s * 4 + $maskRow * $s)); $bw.Write([Int32]0); $bw.Write([Int32]0)
        $bw.Write([UInt32]0); $bw.Write([UInt32]0)
        for ($y = $s - 1; $y -ge 0; $y--) {
            for ($x = 0; $x -lt $s; $x++) {
                $c = $bmp.GetPixel($x, $y)
                $bw.Write([byte]$c.B); $bw.Write([byte]$c.G); $bw.Write([byte]$c.R); $bw.Write([byte]$c.A)
            }
        }
        for ($y = $s - 1; $y -ge 0; $y--) {
            $row = New-Object byte[] $maskRow
            for ($x = 0; $x -lt $s; $x++) { if ($bmp.GetPixel($x, $y).A -eq 0) { $row[$x -shr 3] = $row[$x -shr 3] -bor (0x80 -shr ($x -band 7)) } }
            $bw.Write($row)
        }
        $bw.Flush()
    }
    $bmp.Dispose()
    return ,$ms.ToArray()
}

$imgs = foreach ($s in $sizes) { ,(New-Png $s) }
$fs = [IO.File]::Create($out)
$bw = New-Object IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $b = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$b); $bw.Write([byte]$b); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$imgs[$i].Length); $bw.Write([UInt32]$off)
    $off += $imgs[$i].Length
}
foreach ($img in $imgs) { $bw.Write($img) }
$bw.Close()
Write-Host "wrote $out ($((Get-Item $out).Length) bytes, sizes $($sizes -join '/'))"
