<#
Deploy the T10 LVGL port from the Windows shared-folder handoff to the pen.

Build in Ubuntu, run pack-for-host.sh, then run this script on Windows.
Pass the absolute path of a working adb.exe with -Adb. No PATH or other
environment changes are required.

Example:
  powershell -ExecutionPolicy Bypass -File .\host\deploy.ps1 `
      -Adb 'D:\tools\adb.exe' -ReleaseDir 'D:\share\lvgl-port-release'
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)]
    [string]$Adb,
    [Parameter(Mandatory=$true)]
    [string]$ReleaseDir,
    [string]$DeviceDir = '/mnt/app/lvgl-port',
    [ValidateSet('main', 'demo', 'calculator', 'files', 'bird', 'ftp')]
    [string]$Page = 'main',
    [switch]$NoStart
)

# Windows PowerShell 5.1 turns native adb stderr (for example "daemon not
# running; starting now") into error records. Keep native calls non-terminating
# and check $LASTEXITCODE explicitly instead.
$ErrorActionPreference = 'Continue'

if (-not (Test-Path -LiteralPath $Adb -PathType Leaf)) {
    throw "adb.exe not found: $Adb"
}
$required = @(
    'demo',
    'run-demo.sh',
    'res\font.ttf',
    'lib\libavcodec.so.58',
    'lib\libfreetype.so.6'
)
foreach ($rel in $required) {
    $p = Join-Path $ReleaseDir $rel
    if (-not (Test-Path -LiteralPath $p)) {
        throw "Release is incomplete, missing: $p"
    }
}

function Get-OnlineDevice {
    param([string]$AdbExe)
    $lines = @(& $AdbExe devices 2>$null)
    return @($lines | Where-Object { $_ -match '^\S+\s+device(\s|$)' })
}

$online = Get-OnlineDevice $Adb
if ($online.Count -eq 0) {
    # After a reboot the Windows adb server can be stale; retry the same exe.
    & $Adb kill-server 2>$null | Out-Null
    Start-Sleep -Seconds 1
    $online = Get-OnlineDevice $Adb
}
if ($online.Count -eq 0) {
    throw "No authorized adb device is visible to $Adb. Check USB / power; do not flash anything."
}

Write-Host "[1/4] Create device directory $DeviceDir"
& $Adb shell "mkdir -p $DeviceDir/bin $DeviceDir/lib $DeviceDir/res $DeviceDir/log"
if ($LASTEXITCODE -ne 0) { throw 'adb shell mkdir failed' }

Write-Host '[2/4] Push runtime libraries and resources'
& $Adb push (Join-Path $ReleaseDir 'lib\.') "$DeviceDir/lib/" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'adb push lib failed' }
& $Adb push (Join-Path $ReleaseDir 'res\.') "$DeviceDir/res/" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'adb push res failed' }

Write-Host '[3/4] Push executable and device launcher'
& $Adb push (Join-Path $ReleaseDir 'demo') "$DeviceDir/bin/demo" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'adb push demo failed' }
& $Adb push (Join-Path $ReleaseDir 'run-demo.sh') "$DeviceDir/run-demo.sh" | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'adb push launcher failed' }
& $Adb shell "chmod 755 $DeviceDir/bin/demo $DeviceDir/run-demo.sh"
if ($LASTEXITCODE -ne 0) { throw 'adb shell chmod failed' }

if ($NoStart) {
    Write-Host 'Files deployed; -NoStart was specified.'
    exit 0
}

Write-Host "[4/4] Start page '$Page' (stock robotd/robot_run stopped only in RAM)"
$pageArg = if ($Page -eq 'main') { '' } else { "--page=$Page" }
& $Adb shell "sh $DeviceDir/run-demo.sh $pageArg"
if ($LASTEXITCODE -ne 0) { throw 'On-device launcher failed' }
Write-Host 'Done. Restore stock firmware with restore-stock.ps1 or: adb reboot'
