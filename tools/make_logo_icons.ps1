# Builds the XP-friendly Windows logo icons in res\logos from the winlogos icon set.
#
# Each source .ico has 4/8/32-bit frames up to 64 px plus a 256 px PNG frame (which XP
# can't decode). The output keeps only the 32-bit BMP frames (16-64 px) and adds an
# 80 px frame scaled down from the 256 px PNG, which is what the About tab draws.
# Works on PowerShell 2.0.
#
#   powershell -File tools\make_logo_icons.ps1 -Source <folder with the extracted .ico files>

param([Parameter(Mandatory = $true)][string]$Source)

Add-Type -AssemblyName System.Drawing
$outDir = Join-Path (Split-Path $MyInvocation.MyCommand.Path) '..\res\logos'
$map = @{ 'Windows XP.ico' = 'winxp.ico'; 'Windows Vista.ico' = 'winvista.ico';
          'Windows 7.ico' = 'win7.ico'; 'Windows 8-10.ico' = 'win8-10.ico' }
$bigSize = 80

function New-BmpFrame([System.Drawing.Bitmap]$bmp) {
    $s = $bmp.Width
    $ms = New-Object System.IO.MemoryStream
    $w = New-Object System.IO.BinaryWriter($ms)
    $maskStride = [int]([Math]::Ceiling($s / 32.0) * 4)
    $w.Write([int]40); $w.Write([int]$s); $w.Write([int]($s * 2)); $w.Write([int16]1); $w.Write([int16]32)
    $w.Write([int]0); $w.Write([int]($s * $s * 4 + $maskStride * $s)); $w.Write([int]0); $w.Write([int]0)
    $w.Write([int]0); $w.Write([int]0)
    $mask = New-Object 'byte[]' ($maskStride * $s)
    for ($y = $s - 1; $y -ge 0; $y--) {
        for ($x = 0; $x -lt $s; $x++) {
            $c = $bmp.GetPixel($x, $y)
            $w.Write([byte]$c.B); $w.Write([byte]$c.G); $w.Write([byte]$c.R); $w.Write([byte]$c.A)
            if ($c.A -eq 0) {
                $i = ($s - 1 - $y) * $maskStride + [int][Math]::Floor($x / 8)
                $mask[$i] = $mask[$i] -bor [int][Math]::Pow(2, 7 - ($x % 8))
            }
        }
    }
    $w.Write($mask); $w.Flush()
    return ,$ms.ToArray()
}

foreach ($name in $map.Keys) {
    $b = [IO.File]::ReadAllBytes((Join-Path $Source $name))
    $count = [BitConverter]::ToUInt16($b, 4)
    $frames = @()      # each: @(size, bytes)
    $png = $null
    for ($i = 0; $i -lt $count; $i++) {
        $o = 6 + 16 * $i
        $size = [int]$b[$o]; if ($size -eq 0) { $size = 256 }
        $bpp = [BitConverter]::ToUInt16($b, $o + 6)
        $len = [BitConverter]::ToUInt32($b, $o + 8)
        $off = [BitConverter]::ToUInt32($b, $o + 12)
        if ($bpp -ne 32) { continue }
        $data = New-Object 'byte[]' $len
        [Array]::Copy($b, $off, $data, 0, $len)
        if ($data[0] -eq 0x89) { $png = $data } else { $frames += ,@($size, $data) }
    }
    if (-not $png) { throw "$name has no 32-bit PNG frame" }

    # Scale the 256 px PNG down to the banner size.
    $src = [System.Drawing.Image]::FromStream((New-Object System.IO.MemoryStream(,$png)))
    $dst = New-Object System.Drawing.Bitmap($bigSize, $bigSize, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($dst)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $attr = New-Object System.Drawing.Imaging.ImageAttributes
    $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $g.DrawImage($src, (New-Object System.Drawing.Rectangle(0, 0, $bigSize, $bigSize)), 0, 0, $src.Width, $src.Height,
                 [System.Drawing.GraphicsUnit]::Pixel, $attr)
    $g.Dispose()
    $frames += ,@($bigSize, (New-BmpFrame $dst))

    $out = Join-Path $outDir $map[$name]
    $fs = [IO.File]::Create($out)
    $w = New-Object System.IO.BinaryWriter($fs)
    $w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$frames.Count)
    $offset = 6 + 16 * $frames.Count
    foreach ($f in $frames) {
        $w.Write([byte]$f[0]); $w.Write([byte]$f[0]); $w.Write([byte]0); $w.Write([byte]0)
        $w.Write([int16]1); $w.Write([int16]32); $w.Write([int]$f[1].Length); $w.Write([int]$offset)
        $offset += $f[1].Length
    }
    foreach ($f in $frames) { $w.Write([byte[]]$f[1]) }
    $w.Close()
    "Wrote $out ($($frames.Count) frames)"
}
