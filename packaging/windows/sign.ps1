# SPDX-License-Identifier: GPL-3.0-or-later
# Signs a file with the certificate the release workflow has put into $RUNNER_TEMP/key.pfx.
param([Parameter(Mandatory)] $File)
$ErrorActionPreference = "Stop"
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}/Windows Kits/10/bin/10.*/x64/signtool.exe" |
  Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
& $signtool.FullName sign /fd SHA256 /td SHA256 /tr http://timestamp.digicert.com /f "$env:RUNNER_TEMP/key.pfx" /p $env:PASSWORD $File
if ($LASTEXITCODE -ne 0) { throw "signtool failed" }
