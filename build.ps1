# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Radio VI contributors
#
# Builds Radio VI: compiles the mod and puts together the folder and the zip of a release.
#
#   powershell -ExecutionPolicy Bypass -File build.ps1            everything goes to .\build
#   powershell -ExecutionPolicy Bypass -File build.ps1 -NoZip     stops before the zip
#
# What it needs: Zig 0.17.1 for Windows, extracted inside .\tools, or -Zig <path of zig.exe>
param(
    [string]$Zig,
    [string]$Out,
    [switch]$NoZip
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $Zig) { # inside .\tools the folder can have any name
    $Zig = Get-ChildItem "$root\tools" -Filter zig.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Zig -or -not (Test-Path $Zig)) { throw 'Zig not found. Extract it inside the tools folder, or use -Zig.' }
if (-not $Out) { $Out = Join-Path $root 'build' }
$version = [regex]::Match([IO.File]::ReadAllText("$root\src\radiovi.c"), '#define RV_VERSION "([\d.]+)"').Groups[1].Value
if (-not $version) { throw 'Version not found in src\radiovi.c.' }

$obj = Join-Path $Out 'obj'
$mod = Join-Path $Out 'Radio-VI'
foreach ($p in $obj, $mod) { if (Test-Path $p) { Remove-Item -Recurse -Force $p } }
New-Item -ItemType Directory -Force -Path $obj, "$mod\RadioVI" | Out-Null

Write-Host "== RadioVI.dll $version"
& $Zig cc -target x86_64-windows-gnu -O2 -fms-extensions -shared -s -Wall -o "$obj\RadioVI.dll" "$root\src\radiovi.c" -lkernel32 -luser32 -lgdi32
if ($LASTEXITCODE -ne 0) { throw 'The DLL did not compile.' }

# everything that goes in the zip (place in the zip = where it comes from)
$files = [ordered]@{
    'READ ME.txt'             = "$root\package\READ ME.txt"
    'LICENSE.txt'             = "$root\LICENSE"
    'RadioVI.dll'             = "$obj\RadioVI.dll"
    'RadioVI\RadioVI.ini'     = "$root\package\RadioVI\RadioVI.ini"
    'RadioVI\host.rvp'        = "$root\package\RadioVI\host.rvp"
    'RadioVI\THIRD-PARTY.txt' = "$root\THIRD-PARTY.txt"
}
foreach ($name in $files.Keys) {
    $to = Join-Path $mod $name
    if ($name -like '*.txt' -or $name -like '*.ini') { # Windows line ends, UTF-8
        [IO.File]::WriteAllText($to, ([IO.File]::ReadAllText($files[$name]) -replace "`r?`n", "`r`n"), (New-Object Text.UTF8Encoding($true)))
    }
    else { Copy-Item -LiteralPath $files[$name] $to }
}
Write-Host "== folder: $mod"
if ($NoZip) { return }

$zip = Join-Path $Out "Radio-VI-v$version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$z = [IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    foreach ($name in $files.Keys) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, (Join-Path $mod $name), $name.Replace('\', '/'), 'Optimal')
    }
}
finally { $z.Dispose() }
Write-Host ("== zip: {0} ({1:n0} KB)" -f $zip, ((Get-Item $zip).Length / 1KB))
