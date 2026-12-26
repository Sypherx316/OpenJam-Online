# Draws the keyboard-and-mouse versions of the three tabs of Options > Controls
# into res\controls\*.png. Original artwork; nothing is taken from the game.
# Coordinates are those of a 1019 x 573 picture of the screen; the images cover
# its panel (172,130 to 847,485) at twice that size.

Add-Type -AssemblyName System.Drawing
$out = Join-Path $PSScriptRoot '..\res\controls'
New-Item -ItemType Directory -Force $out | Out-Null
$scale = 2.0

function Color($r, $g, $b, $a = 255) { [System.Drawing.Color]::FromArgb($a, $r, $g, $b) }
function Brush($c) { New-Object System.Drawing.SolidBrush $c }
function Pt($x, $y) { New-Object System.Drawing.PointF ([single]$x), ([single]$y) }
function Rect($x, $y, $w, $h) { New-Object System.Drawing.RectangleF ([single]$x), ([single]$y), ([single]$w), ([single]$h) }
function Round($x, $y, $w, $h, $r) {
  $p = New-Object System.Drawing.Drawing2D.GraphicsPath
  $d = [single](2 * $r)
  $p.AddArc([single]$x, [single]$y, $d, $d, 180, 90)
  $p.AddArc([single]($x + $w - $d), [single]$y, $d, $d, 270, 90)
  $p.AddArc([single]($x + $w - $d), [single]($y + $h - $d), $d, $d, 0, 90)
  $p.AddArc([single]$x, [single]($y + $h - $d), $d, $d, 90, 90)
  $p.CloseFigure()
  $p
}
function Fill($path, $brush) { $script:g.FillPath($brush, $path) }
function Gradient($x, $y, $w, $h, $top, $bottom) {
  New-Object System.Drawing.Drawing2D.LinearGradientBrush (Rect $x ($y - 1) $w ($h + 2)), $top, $bottom, ([single]90)
}

$family = 'Bahnschrift SemiBold Condensed'
if ((New-Object System.Drawing.Font $family, 10).Name -ne $family) { $family = 'Bahnschrift' }
function Font($size) { New-Object System.Drawing.Font $family, ([single]$size), ([System.Drawing.FontStyle]::Bold), ([System.Drawing.GraphicsUnit]::Pixel) }
$format = [System.Drawing.StringFormat]::GenericTypographic.Clone()
$format.FormatFlags = $format.FormatFlags -bor [System.Drawing.StringFormatFlags]::MeasureTrailingSpaces

function TextWidth($text, $size) { $script:g.MeasureString($text, (Font $size), 2000, $format).Width }
# Text centred vertically on y. align: 0 starts at x, 1 ends at x, 2 centred on x.
function Text($text, $x, $y, $size, $color, $align = 0) {
  $w = TextWidth $text $size
  if ($align -eq 1) { $x -= $w } elseif ($align -eq 2) { $x -= $w / 2 }
  $at = $y - $size * 0.58
  $script:g.DrawString($text, (Font $size), (Brush (Color 0 0 0 200)), (Pt ($x + 0.8) ($at + 0.9)), $format)
  $script:g.DrawString($text, (Font $size), (Brush $color), (Pt $x $at), $format)
}

$white = Color 244 246 250
# The key colours stand for the controller buttons: A green, B red, X blue, Y yellow.
$colors = @{
  A = @((Color 98 205 90), (Color 40 135 40)); B = @((Color 235 85 75), (Color 165 30 30))
  X = @((Color 85 145 245), (Color 30 70 185)); Y = @((Color 250 205 60), (Color 200 140 5))
  N = @((Color 232 236 242), (Color 165 172 184))
}

function CapWidth($name) { if ($name -eq 'ARROWS') { 34 } else { [Math]::Max(19, (TextWidth $name 12.5) + 10) } }
# A key as an icon, left edge at x, centred on y.
function Cap($x, $y, $name, $kind = 'N') {
  $w = CapWidth $name
  Fill (Round $x ($y - 8) $w 19 4) (Brush (Color 0 0 0 190))
  Fill (Round $x ($y - 10) $w 19 4) (Gradient $x ($y - 10) $w 19 $colors[$kind][0] $colors[$kind][1])
  $ink = if ($kind -eq 'N') { Color 22 25 33 } else { $white }
  if ($name -eq 'ARROWS') {
    $b = Brush $ink
    $cx = $x + 17
    $script:g.FillPolygon($b, [System.Drawing.PointF[]]@((Pt $cx ($y - 8)), (Pt ($cx + 4) ($y - 3)), (Pt ($cx - 4) ($y - 3))))
    $script:g.FillPolygon($b, [System.Drawing.PointF[]]@((Pt $cx ($y + 7)), (Pt ($cx + 4) ($y + 2)), (Pt ($cx - 4) ($y + 2))))
    $script:g.FillPolygon($b, [System.Drawing.PointF[]]@((Pt ($cx - 13) $y), (Pt ($cx - 7) ($y - 4)), (Pt ($cx - 7) ($y + 4))))
    $script:g.FillPolygon($b, [System.Drawing.PointF[]]@((Pt ($cx + 13) $y), (Pt ($cx + 7) ($y - 4)), (Pt ($cx + 7) ($y + 4))))
  } else {
    $tw = TextWidth $name 12.5
    $script:g.DrawString($name, (Font 12.5), (Brush $ink), (Pt ($x + ($w - $tw) / 2) ($y - 8)), $format)
  }
}

# A small mouse with one button lit: L, R or M.
function MouseIcon($x, $y, $button) {
  Fill (Round $x ($y - 10) 14 20 6.5) (Gradient $x ($y - 10) 14 20 (Color 232 236 242) (Color 150 158 172))
  if ($button -eq 'L') { Fill (Round ($x + 1) ($y - 9) 5.5 8 2.5) (Brush (Color 35 95 215)) }
  if ($button -eq 'R') { Fill (Round ($x + 7.5) ($y - 9) 5.5 8 2.5) (Brush (Color 45 150 45)) }
  Fill (Round ($x + 5.8) ($y - 7) 2.4 6 1.1) (Brush (Color 40 44 55))
}

# The glowing leader line from a label to its key.
function Leader($points) {
  $p = [System.Drawing.PointF[]]@($points | ForEach-Object { Pt $_[0] $_[1] })
  foreach ($pass in @(@(7.0, 35), @(4.0, 80), @(1.5, 255))) {
    $c = if ($pass[1] -eq 255) { Color 215 235 255 } else { Color 70 140 255 $pass[1] }
    $pen = New-Object System.Drawing.Pen $c, ([single]$pass[0])
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $script:g.DrawLines($pen, $p)
  }
  $end = $points[0]
  $script:g.FillEllipse((Brush (Color 120 180 255 110)), [single]($end[0] - 5), [single]($end[1] - 5), [single]10, [single]10)
  $script:g.FillEllipse((Brush (Color 240 248 255)), [single]($end[0] - 2.5), [single]($end[1] - 2.5), [single]5, [single]5)
}

$kx = 374.0; $ky = 232.0; $u = 17.0; $row = 18.0
function Keyboard($lit) {
  # shadow, then the white body
  for ($i = 8; $i -ge 1; $i--) {
    Fill (Round (362 - $i) (224 - $i + 6) (279 + 2 * $i) (106 + 2 * $i) (12 + $i)) (Brush (Color 0 0 0 22))
  }
  Fill (Round 362 224 279 106 12) (Gradient 362 224 279 106 (Color 252 253 255) (Color 160 166 178))
  Fill (Round 367 228 269 96 8) (Gradient 367 228 269 96 (Color 188 193 204) (Color 214 218 226))
  $rows = @(
    @('Esc:1', '1:1', '2:1', '3:1', '4:1', '5:1', '6:1', '7:1', '8:1', '9:1', '0:1', '-:1', '=:1', 'Back:2'),
    @('Tab:1.5', 'Q:1', 'W:1', 'E:1', 'R:1', 'T:1', 'Y:1', 'U:1', 'I:1', 'O:1', 'P:1', '[:1', ']:1', '\:1.5'),
    @('Caps:1.75', 'A:1', 'S:1', 'D:1', 'F:1', 'G:1', 'H:1', 'J:1', 'K:1', 'L:1', ';:1', "':1", 'Enter:2.25'),
    @('Shift:2.25', 'Z:1', 'X:1', 'C:1', 'V:1', 'B:1', 'N:1', 'M:1', ',:1', '.:1', '/:1', ':0.75', 'UP:1', ':1'),
    @('Ctrl:1.25', ':1.25', 'Alt:1.25', 'SPACE:6.25', 'Alt:1', 'Ctrl:1', 'LEFT:1', 'DOWN:1', 'RIGHT:1')
  )
  for ($r = 0; $r -lt $rows.Count; $r++) {
    $col = 0.0
    foreach ($entry in $rows[$r]) {
      $cut = $entry.LastIndexOf(':')
      $name = $entry.Substring(0, $cut)
      $span = [double]::Parse($entry.Substring($cut + 1), [Globalization.CultureInfo]::InvariantCulture)
      $x = $kx + $col * $u; $y = $ky + $r * $row; $w = $span * $u - 2
      $col += $span
      $kind = $lit[$name]
      Fill (Round $x ($y + 2) $w 15 3) (Brush (Color 70 76 90 170))
      if ($kind -eq 'glow') {
        Fill (Round ($x - 1.5) ($y - 1.5) ($w + 3) 19 4) (Brush (Color 90 165 255 150))
        Fill (Round $x $y $w 15 3) (Gradient $x $y $w 15 (Color 110 185 255) (Color 35 105 215))
      } elseif ($kind) {
        Fill (Round ($x - 1.5) ($y - 1.5) ($w + 3) 19 4) (Brush (Color 255 255 255 170))
        Fill (Round $x $y $w 15 3) (Gradient $x $y $w 15 $colors[$kind][0] $colors[$kind][1])
      } else {
        Fill (Round $x $y $w 15 3) (Gradient $x $y $w 15 (Color 68 73 86) (Color 34 37 46))
      }
      $ink = if (!$kind) { Color 190 196 210 } elseif ($kind -eq 'N') { Color 22 25 33 } else { $white }
      $arrow = @{ UP = @(0, -4, 4, 3, -4, 3); DOWN = @(0, 4, 4, -3, -4, -3); LEFT = @(-4, 0, 3, -4, 3, 4); RIGHT = @(4, 0, -3, -4, -3, 4) }[$name]
      $cx = $x + $w / 2; $cy = $y + 7.5
      if ($arrow) {
        $script:g.FillPolygon((Brush $ink), [System.Drawing.PointF[]]@((Pt ($cx + $arrow[0]) ($cy + $arrow[1])), (Pt ($cx + $arrow[2]) ($cy + $arrow[3])), (Pt ($cx + $arrow[4]) ($cy + $arrow[5]))))
      } else {
        $size = if ($name.Length -gt 1) { 8.5 } else { 11 }
        $label = if ($name -eq 'SPACE') { 'SPACE' } else { $name }
        $tw = TextWidth $label $size
        $script:g.DrawString($label, (Font $size), (Brush $ink), (Pt ($cx - $tw / 2) ($cy - $size * 0.6)), $format)
      }
    }
  }
}

# A label on the right of the keyboard: key icon (and mouse icon), then text.
function RightLabel($y, $lines, $name, $kind, $mouse, $path) {
  Leader $path
  Cap 646 $y $name $kind
  $x = 646 + (CapWidth $name) + 5
  if ($mouse) { MouseIcon $x $y $mouse; $x += 19 }
  $at = $y
  foreach ($line in $lines) { Text $line $x $at 15.5 $white; $at += 18 }
}
# A label on the left: text, then the key icon.
function LeftLabel($y, $text, $name, $kind, $path) {
  Leader $path
  $x = 352 - (CapWidth $name)
  Cap $x $y $name $kind
  Text $text ($x - 7) $y 15.5 $white 1
}

# A run of key icons joined by + or /, for the special moves.
function Moves($x, $y, $title, $parts) {
  Text $title ($x - 6) $y 15 $white 1
  foreach ($part in $parts) {
    if ($part -eq '+' -or $part -eq '/') { Text $part ($x + 2) $y 15 $white; $x += 12; continue }
    $kind = @{ J = 'A'; L = 'B'; K = 'X'; I = 'Y' }[$part]
    if (!$kind) { $kind = 'N' }
    Cap $x $y $part $kind
    $x += (CapWidth $part) + 2
  }
}

function Sheet($file, $tab) {
  $bitmap = New-Object System.Drawing.Bitmap ([int](675 * $scale)), ([int](355 * $scale)), ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $script:g = [System.Drawing.Graphics]::FromImage($bitmap)
  $g.SmoothingMode = 'AntiAlias'
  $g.TextRenderingHint = 'AntiAliasGridFit'
  $g.PixelOffsetMode = 'HighQuality'
  $g.ScaleTransform($scale, $scale)
  $g.TranslateTransform(-172, -130)
  $g.FillRectangle((Gradient 172 130 675 355 (Color 7 9 13) (Color 12 15 22)), (Rect 172 130 675 355))

  $lit = @{ Esc = 'N'; W = 'glow'; A = 'glow'; S = 'glow'; D = 'glow'; UP = 'glow'; DOWN = 'glow'; LEFT = 'glow'; RIGHT = 'glow'; SPACE = 'N'; U = 'N' }
  if ($tab.q) { $lit.Q = 'N' }
  if ($tab.e) { $lit.E = 'N' }
  if ($tab.i) { $lit.I = 'Y' }
  if ($tab.j) { $lit.J = 'A' }
  if ($tab.k) { $lit.K = 'X' }
  if ($tab.l) { $lit.L = 'B' }
  Keyboard $lit

  RightLabel 146 @('Pause Game') 'ESC' 'N' $null @(@(382, 232), @(382, 146), @(640, 146))
  if ($tab.e) { RightLabel 171 @($tab.e) 'E' 'N' $null @(@(442, 250), @(442, 171), @(640, 171)) }
  if ($tab.i) { RightLabel 196 @($tab.i) 'I' 'Y' $null @(@(527, 250), @(527, 196), @(640, 196)) }
  if ($tab.l) { RightLabel 221 @($tab.l) 'L' 'B' $null @(@(548, 268), @(548, 221), @(640, 221)) }
  RightLabel 313 @('Move') 'ARROWS' 'N' $null @(@(627, 313), @(634, 313), @(640, 313))
  if ($tab.k) { RightLabel 343 $tab.k 'K' 'X' 'L' @(@(531, 283), @(531, 343), @(640, 343)) }
  if ($tab.j) { RightLabel 382 @($tab.j) 'J' 'A' 'R' @(@(514, 283), @(514, 382), @(640, 382)) }

  if ($tab.q) { LeftLabel 221 $tab.q 'Q' 'N' @(@(408, 250), @(408, 221), @(358, 221)) }
  LeftLabel 277 'Move' 'WASD' 'N' @(@(404, 276), @(380, 277), @(358, 277))
  LeftLabel 358 'Turbo' 'SPACE' 'N' @(@(470, 320), @(470, 358), @(358, 358))
  Text 'or' 304 382 14 (Color 170 178 195) 1
  Cap 310 382 'U' 'N'

  # the mouse, and what its buttons do
  Fill (Round 190 142 34 50 16) (Gradient 190 142 34 50 (Color 250 252 255) (Color 150 157 170))
  Fill (Round 192 144 14.5 19 6) (Gradient 192 144 14.5 19 $colors.X[0] $colors.X[1])
  Fill (Round 207.5 144 14.5 19 6) (Gradient 207.5 144 14.5 19 $colors.A[0] $colors.A[1])
  Fill (Round 204.5 147 5 12 2.4) (Brush (Color 35 39 50))
  Text ('Left Click:  ' + $tab.left) 232 150 14 $white
  Text ('Right Click:  ' + $tab.right) 232 167 14 $white
  Text 'Wheel Click:  Turbo' 232 184 14 $white

  # special moves
  $g.FillRectangle((Brush (Color 0 0 0 150)), (Rect 172 420 675 65))
  $banner = [System.Drawing.PointF[]]@((Pt 172 395), (Pt 338 395), (Pt 352 420), (Pt 172 420))
  $g.FillPolygon((Brush (Color 0 0 0 235)), $banner)
  $flame = [System.Drawing.PointF[]]@((Pt 187 396), (Pt 190 402), (Pt 194 400), (Pt 196 409), (Pt 192 416), (Pt 184 416), (Pt 178 410), (Pt 180 403), (Pt 183 406))
  $g.FillClosedCurve((Gradient 178 396 18 20 (Color 255 215 70) (Color 230 70 10)), $flame, [System.Drawing.Drawing2D.FillMode]::Winding, [single]0.3)
  Text 'SPECIAL MOVES' 201 408 17 (Color 245 185 40)
  $i = 0
  foreach ($move in $tab.moves) {
    $x = if ($tab.moves.Count -eq 2) { @(318, 640)[$i] } else { @(332, 640, 332, 640)[$i] }
    $y = if ($tab.moves.Count -eq 2) { 451 } else { @(438, 438, 465, 465)[$i] }
    Moves $x $y $move[0] $move[1]
    $i++
  }

  $g.Dispose()
  $bitmap.Save((Join-Path $out $file), [System.Drawing.Imaging.ImageFormat]::Png)
  $bitmap.Dispose()
}

$turbo = @('SPACE', '/', 'U')
$shove = @(@('Shove', ($turbo + @('+', 'L'))), @('Dazzle Shove', @('SPACE', '+', 'U', '+', 'L')))

Sheet 'onball.png' @{
  q = 'Call for Shove'; e = 'Call for Alley Oop'; i = $null; l = 'Spin Move'; j = 'Pass'
  k = @('Shoot / Dunk /', 'Pump Fake'); left = 'Shoot'; right = 'Pass'
  moves = @(
    @('Elbows', ($turbo + @('+', 'I'))), @('Crossover', ($turbo + @('+', 'L'))),
    @('Razzle Dazzle', @('SPACE', '+', 'U', '+', 'L')), @('Dazzle Shot', @('SPACE', '+', 'U', '+', 'K')))
}
Sheet 'defense.png' @{
  q = 'Call for Shove'; e = $null; i = 'Block / Rebound'; l = 'Steal'; j = 'Switch Player'
  k = @('Block / Rebound'); left = 'Block'; right = 'Switch Player'; moves = $shove
}
Sheet 'offball.png' @{
  q = $null; e = $null; i = 'Alley Oop / Rebound'; l = $null; j = 'Call for Pass'
  k = @('Call for Shot /', 'Rebound'); left = 'Call for Shot'; right = 'Call for Pass'; moves = $shove
}
Get-ChildItem $out | Select-Object Name, Length

