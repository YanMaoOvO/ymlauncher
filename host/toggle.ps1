# Maintenance toggle for testing/remote recovery. The physical T key does the
# same thing through ymd's exclusive /dev/input/event2 grab.
[CmdletBinding()]
param(
    [string]$Adb = 'D:\cm\词典笔\adb1.0.41\adb.exe',
    [string]$Serial = ''
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Adb -PathType Leaf)) { throw "adb.exe not found: $Adb" }
$out = & $Adb devices 2>$null
$devs = @()
foreach ($line in $out) { if ($line -match '^(\S+)\s+device(?:\s|$)') { $devs += $Matches[1] } }
if ($Serial) { $devs = @($devs | Where-Object { $_ -eq $Serial }) }
if ($devs.Count -ne 1) { throw "Need exactly one online T10; found $($devs -join ', ')" }
& $Adb -s $devs[0] shell '/mnt/app/lvgl-port/ctl.sh toggle; sleep 2; /mnt/app/lvgl-port/ctl.sh status | sed -n "1,4p"'
