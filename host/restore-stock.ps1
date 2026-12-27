<#
Return the T10 to the stock UI immediately and disable persistent autostart.
No rootfs or stock binary is restored/flashed: ymd only ever used RAM signals
and our own files under /mnt/app.  The stock robot_run is SIGCONTinued and the
saved stock framebuffer is restored by ymd itself.
#>
[CmdletBinding()]
param(
    [string]$Adb = 'D:\cm\词典笔\adb1.0.41\adb.exe',
    [string]$DeviceDir = '/mnt/app/lvgl-port',
    [string]$Serial = '',
    [switch]$Reboot
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Adb -PathType Leaf)) { throw "adb.exe not found: $Adb" }

$devices = @()
for ($attempt = 0; $attempt -lt 2; $attempt++) {
    $out = & $Adb devices 2>$null
    $devices = @()
    foreach ($line in $out) {
        if ($line -match '^(\S+)\s+device(?:\s|$)') { $devices += $Matches[1] }
    }
    if ($Serial) { $devices = @($devices | Where-Object { $_ -eq $Serial }) }
    if ($devices.Count -eq 1) { break }
    if ($devices.Count -gt 1) { throw "Multiple ADB devices online. Pass -Serial from: $($devices -join ', ')" }
    & $Adb kill-server 2>$null | Out-Null
    Start-Sleep -Seconds 1
}
if ($devices.Count -ne 1) { throw 'Target T10 is not visible to adb.' }
$Target = $devices[0]
Write-Host "Target: $Target"

# Move our hook out of the path robotd calls. Keep it inside our own directory
# so the change is easy to reverse and no unknown vendor file can be lost.
& $Adb -s $Target shell "if [ -f /mnt/app/run_before.sh ]; then mv -f /mnt/app/run_before.sh $DeviceDir/run_before.sh.disabled; fi; rm -f $DeviceDir/autostart.enabled"
if ($LASTEXITCODE -ne 0) { throw 'Could not disable the boot hook' }

# Stop ymd gracefully. Its SIGTERM path kills only its launcher child, restores
# the stock framebuffer, SIGCONTs robot_run, disarms the watchdog and exits.
& $Adb -s $Target shell "if [ -x $DeviceDir/ctl.sh ]; then sh $DeviceDir/ctl.sh stop; fi"
if ($LASTEXITCODE -ne 0) { throw 'ymd did not stop; do not reboot, reconnect ADB and retry' }
& $Adb -s $Target shell "$DeviceDir/ctl.sh status | sed -n '1,4p'"
if ($Reboot) {
    & $Adb -s $Target reboot
    Write-Host 'Autostart disabled and reboot requested. Stock UI will be shown on next boot.'
} else {
    Write-Host 'Autostart disabled and ymd stopped. Stock UI is active now; no reboot is required.'
}
