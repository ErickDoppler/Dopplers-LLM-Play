# Draws the app's icons and writes them as multi-size .ico files into src\icons.
#   powershell -ExecutionPolicy Bypass -File tools\makeicons.ps1 [-Preview preview.png]
# The mark: a chat bubble holding a small neural network, with an AI spark.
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

    # the mark: a chat bubble (a model you talk to) holding a small neural network, with the spark used for AI
    $small = $s -le 24
    function P($x, $y) { New-Object Drawing.PointF $x, $y }
    # four-point star with curved sides
    function Spark([float]$x, [float]$y, [float]$r) {
        $p = New-Object Drawing.Drawing2D.GraphicsPath
        $i = $r * 0.16
        $p.AddBezier((P $x ($y - $r)), (P ($x + $i) ($y - $i)), (P ($x + $i) ($y - $i)), (P ($x + $r) $y))
        $p.AddBezier((P ($x + $r) $y), (P ($x + $i) ($y + $i)), (P ($x + $i) ($y + $i)), (P $x ($y + $r)))
        $p.AddBezier((P $x ($y + $r)), (P ($x - $i) ($y + $i)), (P ($x - $i) ($y + $i)), (P ($x - $r) $y))
        $p.AddBezier((P ($x - $r) $y), (P ($x - $i) ($y - $i)), (P ($x - $i) ($y - $i)), (P $x ($y - $r)))
        $p.CloseFigure()
        return $p
    }
    if ($small) { $left = 26; $top = 38; $right = 230; $bottom = 188; $r = 44; $tail = (P 58 180), (P 48 232), (P 122 184) }
    else        { $left = 32; $top = 56; $right = 212; $bottom = 190; $r = 42; $tail = (P 62 182), (P 50 226), (P 112 186) }
    $bubble = New-Object Drawing.Drawing2D.GraphicsPath
    $bubble.FillMode = 'Winding'
    $bubble.AddArc($left, $top, (2 * $r), (2 * $r), 180, 90); $bubble.AddArc(($right - 2 * $r), $top, (2 * $r), (2 * $r), 270, 90)
    $bubble.AddArc(($right - 2 * $r), ($bottom - 2 * $r), (2 * $r), (2 * $r), 0, 90); $bubble.AddArc($left, ($bottom - 2 * $r), (2 * $r), (2 * $r), 90, 90)
    $bubble.CloseFigure()
    $beak = New-Object Drawing.Drawing2D.GraphicsPath
    $beak.AddPolygon([Drawing.PointF[]]$tail)
    $shade = New-Object Drawing.SolidBrush (Color 80 10 8 40)
    $g.TranslateTransform(3, 7); $g.FillPath($shade, $bubble); $g.FillPath($shade, $beak); $g.TranslateTransform(-3, -7)
    $g.FillPath([Drawing.Brushes]::White, $bubble); $g.FillPath([Drawing.Brushes]::White, $beak)

    $ink = Color 255 44 38 120
    if ($small) {
        # too small for a network: one large spark in the bubble
        $star = Spark 128 113 66
        $g.FillPath((New-Object Drawing.SolidBrush $ink), $star)
    } else {
        $layers = @( @(@(64, 100), @(64, 146)), @(@(116, 84), @(116, 123), @(116, 162)), @(@(172, 104), @(172, 144)) )
        $wire = New-Object Drawing.Pen (Color 255 126 134 200), 5
        for ($l = 0; $l -lt 2; $l++) { foreach ($a in $layers[$l]) { foreach ($b in $layers[$l + 1]) { $g.DrawLine($wire, [float]$a[0], [float]$a[1], [float]$b[0], [float]$b[1]) } } }
        $colors = $ink, (Color 255 46 104 240), (Color 255 200 48 160)
        for ($l = 0; $l -lt 3; $l++) {
            $dot = New-Object Drawing.SolidBrush $colors[$l]
            foreach ($a in $layers[$l]) { $g.FillEllipse($dot, ($a[0] - 13), ($a[1] - 13), 26, 26) }
        }
        # the spark sits on the corner of the bubble, with a dark rim to set it apart
        $star = Spark 205 59 46
        $rim = New-Object Drawing.Pen (Color 255 40 48 140), 12
        $rim.LineJoin = 'Round'
        $g.DrawPath($rim, $star)
        $g.FillPath((New-Object Drawing.SolidBrush (Color 255 150 240 255)), $star)
    }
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
