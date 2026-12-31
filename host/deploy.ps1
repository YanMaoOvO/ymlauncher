<#
Install or update the T10 LVGL Launcher + ymd boot supervisor from the Windows
shared-folder handoff.  The target rootfs is never written.

The supervisor uses the ORIGINAL /etc/init.d/robotd's existing call to
/mnt/app/run_before.sh.  On the next boot it lets the stock boot chain finish
its UVC setup asynchronously while the stock UI stays in front. USB/ADB
maintenance runs only when a cable is connected and never gates local UI switching.
In STOCK, five T presses on /dev/input/event2 within 3 seconds enter the
Launcher; one T press in the Launcher restores the frozen stock robot_run.
#>
[CmdletBinding()]
param(
    [string]$Adb = 'D:\cm\词典笔\adb1.0.41\adb.exe',
    [string]$ReleaseDir = 'D:\ubuntu_share\lvgl-port-release',
    [string]$DeviceDir = '/mnt/app/lvgl-port',
    [string]$Serial = '',
    [switch]$NoAutostart,
    [switch]$Reboot
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Adb -PathType Leaf)) { throw "adb.exe not found: $Adb" }
foreach ($rel in @('demo', 'ymd', 'runtime\ctl.sh', 'runtime\run_before.sh', 'res\font.ttf', 'lib\libavcodec.so.58', 'lib\libfreetype.so.6')) {
    $p = Join-Path $ReleaseDir $rel
    if (-not (Test-Path -LiteralPath $p)) { throw "Release is incomplete, missing: $p" }
}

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
if ($devices.Count -ne 1) { throw 'Target T10 is not visible to adb. Do not flash anything; reconnect USB and retry.' }
$Target = $devices[0]
Write-Host "Target: $Target"

# Stop only our own supervisor cleanly; it restores the stock screen/process.
& $Adb -s $Target shell "if [ -x $DeviceDir/ctl.sh ]; then sh $DeviceDir/ctl.sh stop; fi"
if ($LASTEXITCODE -ne 0) { throw 'Could not stop previous ymd instance' }

Write-Host '[1/5] Create target directories'
& $Adb -s $Target shell "mkdir -p $DeviceDir/bin $DeviceDir/lib $DeviceDir/res $DeviceDir/log $DeviceDir/run"
if ($LASTEXITCODE -ne 0) { throw 'adb mkdir failed' }

Write-Host '[2/5] Push runtime libraries and resources'
& $Adb -s $Target push (Join-Path $ReleaseDir 'lib\.') "$DeviceDir/lib/" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'lib push failed' }
& $Adb -s $Target push (Join-Path $ReleaseDir 'res\.') "$DeviceDir/res/" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'res push failed' }

Write-Host '[3/5] Stage demo, supervisor, and scripts (atomic rename on device)'
$pushes = @(
    @((Join-Path $ReleaseDir 'demo'), "$DeviceDir/bin/demo.new"),
    @((Join-Path $ReleaseDir 'ymd'), "$DeviceDir/bin/ymd.new"),
    @((Join-Path $ReleaseDir 'runtime\ctl.sh'), "$DeviceDir/ctl.sh.new"),
    @((Join-Path $ReleaseDir 'run-demo.sh'), "$DeviceDir/run-demo.sh.new")
)
foreach ($p in $pushes) {
    & $Adb -s $Target push $p[0] $p[1] | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "push failed: $($p[0])" }
}
$sw = "cd $DeviceDir && chmod 755 bin/demo.new bin/ymd.new ctl.sh.new run-demo.sh.new && mv -f bin/demo.new bin/demo && mv -f bin/ymd.new bin/ymd && mv -f ctl.sh.new ctl.sh && mv -f run-demo.sh.new run-demo.sh && ./bin/ymd --version"
& $Adb -s $Target shell $sw
if ($LASTEXITCODE -ne 0) { throw 'Could not activate staged files' }

if ($NoAutostart) {
    Write-Host '[4/5] Disabling boot hook (-NoAutostart)'
    & $Adb -s $Target shell "rm -f /mnt/app/run_before.sh $DeviceDir/autostart.enabled"
    if ($LASTEXITCODE -ne 0) { throw 'Could not disable boot hook' }
} else {
    Write-Host '[4/5] Install /mnt/app/run_before.sh and enable autostart'
    & $Adb -s $Target push (Join-Path $ReleaseDir 'runtime\run_before.sh') '/mnt/app/run_before.sh.new' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'run_before push failed' }
    & $Adb -s $Target shell "chmod 755 /mnt/app/run_before.sh.new && mv -f /mnt/app/run_before.sh.new /mnt/app/run_before.sh && echo enabled > $DeviceDir/autostart.enabled && chmod 644 $DeviceDir/autostart.enabled && /bin/sh -n /mnt/app/run_before.sh"
    if ($LASTEXITCODE -ne 0) { throw 'Could not enable autostart hook' }
}

Write-Host '[5/5] Verify'
& $Adb -s $Target shell "$DeviceDir/ctl.sh status | sed -n '1,4p'"
if ($Reboot) {
    & $Adb -s $Target reboot
    Write-Host 'Reboot requested. Cold boot keeps stock UI in front; with a cable, ADB is restored asynchronously. Press T five times within 3 seconds to enter LVGL Launcher.'
} else {
    Write-Host 'Installed. Reboot the pen to activate the boot entry; current stock UI was left running.'
    Write-Host 'Persistent rollback: powershell -ExecutionPolicy Bypass -File .\host\restore-stock.ps1'
}
