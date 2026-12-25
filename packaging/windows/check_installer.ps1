# SPDX-License-Identifier: GPL-3.0-or-later
# Installs AIO-CAD for this user, starts it, and removes it again.
param([Parameter(Mandatory)] $Setup)
$ErrorActionPreference = "Stop"
$dir = Join-Path $env:LOCALAPPDATA "Programs\AIO-CAD"

$p = Start-Process $Setup "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER" -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "the installer ended with $($p.ExitCode)" }
$exe = Join-Path $dir "aio_cad.exe"
if (-not (Test-Path $exe)) { throw "$exe isn't there" }
$open = (Get-Item "HKCU:\Software\Classes\AIOCAD.Document\shell\open\command").GetValue("")
if ($open -ne "`"$exe`" `"%1`"") { throw ".aiocad files open with: $open" }

# Only what is installed, not what the compiler's shell has in its PATH.
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$app = Start-Process $exe -PassThru
Start-Sleep 15
$app.Refresh()
if ($app.HasExited) { throw "the app ended with $($app.ExitCode)" }
if ($app.MainWindowTitle -notlike "*AIO-CAD*") { throw "its window is called '$($app.MainWindowTitle)'" }
Stop-Process $app; $app.WaitForExit()

$p = Start-Process (Join-Path $dir "unins000.exe") "/VERYSILENT /SUPPRESSMSGBOXES" -Wait -PassThru
Start-Sleep 3
if (Test-Path $exe) { throw "it is still there after removing it" }
if (Test-Path "HKCU:\Software\Classes\AIOCAD.Document") { throw "its file type is still there" }
"Installed, started and removed."
