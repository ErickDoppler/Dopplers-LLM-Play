# Draws the app's icons and writes them as multi-size .ico files into src\icons.
#   powershell -ExecutionPolicy Bypass -File tools\makeicons.ps1 [-Preview preview.png]
# The mark: a "play" triangle sending Doppler waves - close together ahead of it, wide apart behind.
param([string]$Preview = "")
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root "src\icons"
New-Item -ItemType Directory -Force $out | Out-Null

function Color($a, $r, $g, $b) { [Drawing.Color]::FromArgb($a, $r, $g, $b) }

# one picture of size $s; $badge: "" none, "busy" green, "ask" amber, "error" red
function Draw-Icon([int]$s, [string]$badge) {
    $k = 4                                              # drawn four times larger, then scaled down
    $big = New-Object Drawing.Bitmap ($s * $k), ($s * $k)
    $g = [Drawing.Graphics]::FromImage($big)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.ScaleTransform($s * $k / 256.0, $s * $k / 256.0)

    # rounded tile: deep indigo to electric blue to magenta
    $tile = New-Object Drawing.Drawing2D.GraphicsPath
    $m = 6; $d = 112; $w = 256 - 2 * $m
    $tile.AddArc($m, $m, $d, $d, 180, 90); $tile.AddArc($m + $w - $d, $m, $d, $d, 270, 90)
    $tile.AddArc($m + $w - $d, $m + $w - $d, $d, $d, 0, 90); $tile.AddArc($m, $m + $w - $d, $d, $d, 90, 90); $tile.CloseFigure()
    $fill = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.PointF 0, 256), (New-Object Drawing.PointF 256, 0), (Color 255 36 22 94), (Color 255 214 52 160)
    $blend = New-Object Drawing.Drawing2D.ColorBlend 3
    $blend.Colors = [Drawing.Color[]]@((Color 255 28 20 82), (Color 255 46 104 240), (Color 255 214 58 168))
    $blend.Positions = [single[]]@(0.0, 0.55, 1.0)
    $fill.InterpolationColors = $blend
    $g.FillPath($fill, $tile)
    $g.SetClip($tile)
    # a soft light from the top
    $light = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.PointF 0, 0), (New-Object Drawing.PointF 0, 150), (Color 70 255 255 255), (Color 0 255 255 255)
    $g.FillRectangle($light, 0, 0, 256, 150)

    # the waves: circles whose centres move forward, so they bunch up ahead and spread out behind
    $small = $s -le 24
    if ($small) { $waves = , @(128, 96, 150) } else { $waves = @(150, 66, 190), @(132, 92, 130), @(108, 124, 75) }
    foreach ($v in $waves) {
        $cx = $v[0]; $r = $v[1]
        $pen = New-Object Drawing.Pen (Color $v[2] 190 244 255), $(if ($small) { 17 } else { 9 })
        $pen.StartCap = 'Round'; $pen.EndCap = 'Round'
        $g.DrawArc($pen, ($cx - $r), (128 - $r), (2 * $r), (2 * $r), -52, 104)        # ahead (right)
        if (-not $small) { $g.DrawArc($pen, ($cx - $r), (128 - $r), (2 * $r), (2 * $r), 140, 80) }   # behind (left)
        $pen.Dispose()
    }

    # the play triangle with rounded corners
    $t = if ($small) { [Drawing.PointF[]]@((New-Object Drawing.PointF 62, 58), (New-Object Drawing.PointF 184, 128), (New-Object Drawing.PointF 62, 198)) }
         else        { [Drawing.PointF[]]@((New-Object Drawing.PointF 82, 76), (New-Object Drawing.PointF 172, 128), (New-Object Drawing.PointF 82, 180)) }
    $t = [Drawing.PointF[]]$t
    $join = New-Object Drawing.Pen (Color 90 10 8 40), 30
    $join.LineJoin = 'Round'
    $g.TranslateTransform(3, 6); $g.DrawPolygon($join, $t); $g.TranslateTransform(-3, -6)     # shadow
    $white = New-Object Drawing.Pen ([Drawing.Color]::White), 20
    $white.LineJoin = 'Round'
    $g.DrawPolygon($white, $t)
    $g.FillPolygon([Drawing.Brushes]::White, $t)
    $g.ResetClip()

    if ($badge) {
        $c = switch ($badge) { "busy" { Color 255 52 214 124 } "ask" { Color 255 255 190 40 } default { Color 255 240 70 70 } }
        $bs = if ($small) { 140 } else { 112 }
        $p = 256 - $bs
        $g.FillEllipse((New-Object Drawing.SolidBrush (Color 255 20 16 44)), $p, $p, $bs, $bs)
        $g.FillEllipse((New-Object Drawing.SolidBrush $c), ($p + 14), ($p + 14), ($bs - 28), ($bs - 28))
    }
    $g.Dispose()

    $final = New-Object Drawing.Bitmap $s, $s
    $f = [Drawing.Graphics]::FromImage($final)
    $f.InterpolationMode = 'HighQualityBicubic'; $f.PixelOffsetMode = 'HighQuality'
    $f.DrawImage($big, 0, 0, $s, $s)
    $f.Dispose(); $big.Dispose()
    return $final
}

# classic 32-bit bitmap entry (large sizes are stored as PNG)
function Entry([Drawing.Bitmap]$b) {
    $ms = New-Object IO.MemoryStream
    if ($b.Width -ge 256) { $b.Save($ms, [Drawing.Imaging.ImageFormat]::Png); return , $ms.ToArray() }
    $wr = New-Object IO.BinaryWriter $ms
    $s = $b.Width
    $wr.Write([int]40); $wr.Write([int]$s); $wr.Write([int](2 * $s)); $wr.Write([int16]1); $wr.Write([int16]32)
    $wr.Write([int]0); $wr.Write([int]0); $wr.Write([int]0); $wr.Write([int]0); $wr.Write([int]0); $wr.Write([int]0)
    for ($y = $s - 1; $y -ge 0; $y--) { for ($x = 0; $x -lt $s; $x++) { $p = $b.GetPixel($x, $y); $wr.Write([byte]$p.B); $wr.Write([byte]$p.G); $wr.Write([byte]$p.R); $wr.Write([byte]$p.A) } }
    $row = [int]([math]::Ceiling($s / 32.0)) * 4                      # the 1-bit mask, unused with alpha
    $wr.Write((New-Object byte[] ($row * $s)))
    $wr.Flush()
    return , $ms.ToArray()
}

function Save-Ico([string]$file, [int[]]$sizes, [string]$badge) {
    $data = @(); foreach ($s in $sizes) { $b = Draw-Icon $s $badge; $data += , (Entry $b); $b.Dispose() }
    $ms = New-Object IO.MemoryStream; $wr = New-Object IO.BinaryWriter $ms
    $wr.Write([int16]0); $wr.Write([int16]1); $wr.Write([int16]$sizes.Count)
    $offset = 6 + 16 * $sizes.Count
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $s = $sizes[$i]; $side = [byte]($s % 256)
        $wr.Write($side); $wr.Write($side); $wr.Write([byte]0); $wr.Write([byte]0); $wr.Write([int16]1); $wr.Write([int16]32)
        $wr.Write([int]$data[$i].Length); $wr.Write([int]$offset); $offset += $data[$i].Length
    }
    foreach ($d in $data) { $wr.Write([byte[]]$d) }
    $wr.Flush()
    [IO.File]::WriteAllBytes($file, $ms.ToArray())
    Write-Output "$file  $($ms.Length) bytes"
}

Save-Ico (Join-Path $out "app.ico") @(16, 20, 24, 32, 40, 48, 64, 128, 256) ""
foreach ($b in "busy", "ask", "error") { Save-Ico (Join-Path $out "tray_$b.ico") @(16, 20, 24, 32, 40, 48) $b }
$fav = Draw-Icon 64 ""; $fav.Save((Join-Path $out "favicon.png"), [Drawing.Imaging.ImageFormat]::Png); $fav.Dispose()

if ($Preview) {
    $sheet = New-Object Drawing.Bitmap 760, 400
    $g = [Drawing.Graphics]::FromImage($sheet)
    $g.Clear((Color 255 40 42 48)); $g.FillRectangle((New-Object Drawing.SolidBrush (Color 255 236 238 242)), 0, 300, 760, 100)
    $g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
    $g.DrawImage((Draw-Icon 256 ""), 10, 10)
    $x = 290; foreach ($s in 128, 64, 48, 32) { $g.DrawImage((Draw-Icon $s ""), $x, 20, $s, $s); $x += $s + 16 }
    $x = 290; foreach ($b in "", "busy", "ask", "error") { $g.DrawImage((Draw-Icon 32 $b), $x, 180, 64, 64); $g.DrawImage((Draw-Icon 16 $b), $x + 24, 255, 16, 16); $x += 90 }
    $x = 20; foreach ($b in "", "busy", "ask", "error") { foreach ($s in 16, 24) { $g.DrawImage((Draw-Icon $s $b), $x, 320, $s, $s); $x += $s + 16 } }
    $x = 340; foreach ($s in 16, 24) { $g.DrawImage((Draw-Icon $s ""), $x, 305, $s * 4, $s * 4); $x += $s * 4 + 30 }
    $g.Dispose(); $sheet.Save($Preview); $sheet.Dispose()
}
