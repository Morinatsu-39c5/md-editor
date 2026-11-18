# make_ico.ps1 — resources/AppIcon.ico for the Windows app, from the PNGs that
# `make icon` renders into build/AppIcon.iconset (16–64 px use the simplified
# design). 24 and 48 px are scaled from the next larger image.
#   powershell -ExecutionPolicy Bypass -File tools\make_ico.ps1 [iconset-dir] [out.ico]
param(
    [string]$IconSet = (Join-Path $PSScriptRoot "..\build\AppIcon.iconset"),
    [string]$Out = (Join-Path $PSScriptRoot "..\resources\AppIcon.ico")
)
Add-Type -AssemblyName System.Drawing
$ErrorActionPreference = "Stop"

function Png-Bytes([string]$file, [int]$size) {
    $src = [System.Drawing.Image]::FromFile((Resolve-Path $file))
    try {
        if ($src.Width -eq $size) { return ,[System.IO.File]::ReadAllBytes((Resolve-Path $file)) }
        $bmp = New-Object System.Drawing.Bitmap $size, $size
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.DrawImage($src, 0, 0, $size, $size)
        $g.Dispose()
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $bmp.Dispose()
        return ,$ms.ToArray()
    } finally { $src.Dispose() }
}

$entries = @(
    @{ Size = 16;  File = "icon_16x16.png" },
    @{ Size = 24;  File = "icon_16x16@2x.png" },
    @{ Size = 32;  File = "icon_32x32.png" },
    @{ Size = 48;  File = "icon_32x32@2x.png" },
    @{ Size = 64;  File = "icon_32x32@2x.png" },
    @{ Size = 128; File = "icon_128x128.png" },
    @{ Size = 256; File = "icon_256x256.png" }
)
$images = @()
foreach ($e in $entries) { $images += ,(Png-Bytes (Join-Path $IconSet $e.File) $e.Size) }

$fs = [System.IO.File]::Create($Out)
$w = New-Object System.IO.BinaryWriter $fs
$w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$entries.Count)
$offset = 6 + 16 * $entries.Count
for ($i = 0; $i -lt $entries.Count; $i++) {
    $s = $entries[$i].Size
    $w.Write([byte]($(if ($s -ge 256) { 0 } else { $s }))); $w.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))
    $w.Write([byte]0); $w.Write([byte]0); $w.Write([UInt16]1); $w.Write([UInt16]32)
    $w.Write([UInt32]$images[$i].Length); $w.Write([UInt32]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $w.Write($img) }
$w.Close()
Write-Host "Wrote $Out"
