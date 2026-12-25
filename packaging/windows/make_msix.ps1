# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the MSIX for the Microsoft Store from a built bundle. It is not signed: the Store does that, and Windows
# refuses to install an unsigned one by itself, so it isn't something to hand out.
#
#   packaging/windows/make_msix.ps1 -Bundle app/build/windows/x64/runner/Release -Out dist -Version 1.0.0
#
# The identity comes from Partner Center, through the environment: MSIX_IDENTITY, MSIX_PUBLISHER ("CN=…") and
# MSIX_PUBLISHER_NAME. Without them it is made with a name of its own, to see that it can be made.
param([Parameter(Mandatory)] $Bundle, [Parameter(Mandatory)] $Out, [Parameter(Mandatory)] $Version)
$ErrorActionPreference = "Stop"

function Or($value, $other) { if ($value) { $value } else { $other } }
$words = @{
  "@IDENTITY@" = Or $env:MSIX_IDENTITY "AIO-CAD.Test"
  "@PUBLISHER@" = Or $env:MSIX_PUBLISHER "CN=AIO-CAD test"
  "@PUBLISHER_NAME@" = Or $env:MSIX_PUBLISHER_NAME "AIO-CAD contributors"
  "@VERSION@" = $Version
}

$dir = Join-Path ([IO.Path]::GetTempPath()) ("msix-" + [guid]::NewGuid())
New-Item -ItemType Directory "$dir/Assets" | Out-Null
Copy-Item "$Bundle/*" $dir -Recurse -Exclude *.pdb, *.lib, *.exp
Copy-Item "$PSScriptRoot/../../LICENSE" "$dir/LICENSE.txt"
Copy-Item "$PSScriptRoot/assets/*.png" "$dir/Assets"

$manifest = Get-Content "$PSScriptRoot/AppxManifest.xml" -Raw -Encoding utf8
foreach ($w in $words.Keys) { $manifest = $manifest.Replace($w, [Security.SecurityElement]::Escape($words[$w])) }
[IO.File]::WriteAllText("$dir/AppxManifest.xml", $manifest, [Text.UTF8Encoding]::new($false))

$makeappx = Get-ChildItem "${env:ProgramFiles(x86)}/Windows Kits/10/bin/10.*/x64/makeappx.exe" |
  Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $makeappx) { throw "makeappx.exe wasn't found: install the Windows SDK" }
New-Item -ItemType Directory -Force $Out | Out-Null
& $makeappx.FullName pack /o /d $dir /p (Join-Path $Out "aio-cad-$Version-windows-x64-store.msix")
if ($LASTEXITCODE -ne 0) { throw "makeappx failed" }
