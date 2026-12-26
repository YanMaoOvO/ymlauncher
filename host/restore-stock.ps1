[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)]
    [string]$Adb
)
$ErrorActionPreference = 'Continue'
if (-not (Test-Path -LiteralPath $Adb -PathType Leaf)) { throw "adb.exe not found: $Adb" }

function Get-OnlineDevice {
    param([string]$AdbExe)
    $lines = @(& $AdbExe devices 2>$null)
    return @($lines | Where-Object { $_ -match '^\S+\s+device(\s|$)' })
}
$online = Get-OnlineDevice $Adb
if ($online.Count -eq 0) {
    & $Adb kill-server 2>$null | Out-Null
    Start-Sleep -Seconds 1
    $online = Get-OnlineDevice $Adb
}
if ($online.Count -eq 0) { throw 'No authorized adb device is visible.' }

& $Adb reboot
Write-Host 'Reboot requested. Stock firmware starts again; no partition was modified.'
