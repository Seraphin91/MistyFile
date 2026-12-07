# Fabrique toutes les images du logo de MistyFile à partir de tools/logo.png (carré) :
#   pc/gui/mistyfile.ico  (barre des tâches, fenêtre, MistyFile.exe ; coins arrondis)
#   switch/icon.jpg        (icône du .nro dans le menu homebrew ; 256 x 256)
#   ui/logo_rgba.inc       (logo dessiné dans les deux apps : en-tête, image par défaut des jeux)
# Usage : powershell -ExecutionPolicy Bypass -File tools\make_icons.ps1
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent $PSScriptRoot
$logo = [System.Drawing.Bitmap]::FromFile((Join-Path $PSScriptRoot "logo.png"))

function New-LogoBitmap([int]$size, [bool]$rounded) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)
    # Réduction de qualité dans une image intermédiaire carrée pleine.
    $full = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $gf = [System.Drawing.Graphics]::FromImage($full)
    $gf.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $gf.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $gf.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $attr = New-Object System.Drawing.Imaging.ImageAttributes
    $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)  # bords nets
    $dest = New-Object System.Drawing.Rectangle 0, 0, $size, $size
    $gf.DrawImage($logo, $dest, 0, 0, $logo.Width, $logo.Height, [System.Drawing.GraphicsUnit]::Pixel, $attr)
    $gf.Dispose()
    if ($rounded) {
        $r = [single]($size * 0.18)
        $path = New-Object System.Drawing.Drawing2D.GraphicsPath
        $path.AddArc(0, 0, 2 * $r, 2 * $r, 180, 90)
        $path.AddArc($size - 2 * $r, 0, 2 * $r, 2 * $r, 270, 90)
        $path.AddArc($size - 2 * $r, $size - 2 * $r, 2 * $r, 2 * $r, 0, 90)
        $path.AddArc(0, $size - 2 * $r, 2 * $r, 2 * $r, 90, 90)
        $path.CloseFigure()
        $brush = New-Object System.Drawing.TextureBrush $full
        $g.FillPath($brush, $path)
        $brush.Dispose()
    } else {
        $g.DrawImageUnscaled($full, 0, 0)
    }
    $full.Dispose()
    $g.Dispose()
    return $bmp
}

# --- .ico avec des images PNG (Windows Vista et plus)
$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$pngs = @()
foreach ($s in $sizes) {
    $bmp = New-LogoBitmap $s $true
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += , $ms.ToArray()
    $bmp.Dispose()
}
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter $out
$w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]
    $b = if ($s -ge 256) { 0 } else { $s }
    $w.Write([Byte]$b); $w.Write([Byte]$b); $w.Write([Byte]0); $w.Write([Byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32)
    $w.Write([UInt32]$pngs[$i].Length); $w.Write([UInt32]$offset)
    $offset += $pngs[$i].Length
}
foreach ($p in $pngs) { $w.Write($p) }
$w.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $root "pc\gui\mistyfile.ico"), $out.ToArray())

# --- Icône de l'app Switch : JPEG 256 x 256, carré plein
$bmp = New-LogoBitmap 256 $false
$codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq "image/jpeg" }
$params = New-Object System.Drawing.Imaging.EncoderParameters 1
$params.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality), 92L
$bmp.Save((Join-Path $root "switch\icon.jpg"), $codec, $params)
$bmp.Dispose()

# --- Logo dans les apps : pixels RGBA, en deux tailles (petite pour l'en-tête, grande pour les jeux)
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine("// Généré par tools/make_icons.ps1 à partir de tools/logo.png : ne pas modifier à la main.")
[void]$sb.AppendLine("// Logo de MistyFile en pixels RGBA (carré plein ; les coins sont arrondis au dessin).")
foreach ($pair in @(@("Small", 64), @("Large", 192))) {
    $name = $pair[0]; $s = $pair[1]
    $bmp = New-LogoBitmap $s $false
    $rect = New-Object System.Drawing.Rectangle 0, 0, $s, $s
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $bytes = New-Object byte[] ($data.Stride * $s)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
    $bmp.UnlockBits($data)
    $bmp.Dispose()
    [void]$sb.AppendLine("constexpr int kLogo${name}Size = $s;")
    [void]$sb.Append("const unsigned char kLogo${name}[] = {")
    for ($y = 0; $y -lt $s; $y++) {
        [void]$sb.Append("`n")
        for ($x = 0; $x -lt $s; $x++) {
            $i = $y * $data.Stride + $x * 4  # en mémoire : B, G, R, A
            [void]$sb.Append("$($bytes[$i + 2]),$($bytes[$i + 1]),$($bytes[$i]),$($bytes[$i + 3]),")
        }
    }
    [void]$sb.AppendLine("`n};")
}
[System.IO.File]::WriteAllText((Join-Path $root "ui\logo_rgba.inc"), $sb.ToString(), (New-Object System.Text.UTF8Encoding $false))
$logo.Dispose()
Write-Output "Images du logo ecrites."
