param([string]$LogPath = (Join-Path $PSScriptRoot 'usb-monitor.log'), [int]$Minutes = 90)
# Logs every arrival/removal of Nokia/Microsoft/Qualcomm USB devices, polling twice per second.
$pattern = '^USB\\'
function Get-Snapshot {
  $d = @{}
  Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match $pattern } | ForEach-Object { $d[$_.InstanceId] = $_ }
  $d
}
function Write-Line($t) { $l = "{0:yyyy-MM-dd HH:mm:ss.fff}  {1}" -f (Get-Date), $t; Add-Content -Path $LogPath -Value $l -Encoding utf8 }
Write-Line "=== USB-övervakning startad ==="
$prev = Get-Snapshot
foreach ($k in $prev.Keys) { Write-Line ("FINNS   {0} | {1} | {2}" -f $prev[$k].FriendlyName, $prev[$k].Status, $k) }
$end = (Get-Date).AddMinutes($Minutes)
while ((Get-Date) -lt $end) {
  Start-Sleep -Milliseconds 500
  $cur = Get-Snapshot
  foreach ($k in $cur.Keys) { if (-not $prev.ContainsKey($k)) {
    $bus = (Get-PnpDeviceProperty -InstanceId $k -KeyName DEVPKEY_Device_BusReportedDeviceDesc -ErrorAction SilentlyContinue).Data
    $inf = (Get-PnpDeviceProperty -InstanceId $k -KeyName DEVPKEY_Device_DriverInfPath -ErrorAction SilentlyContinue).Data
    Write-Line ("ANSLÖT  {0} | status={1} | bus='{2}' | inf={3} | {4}" -f $cur[$k].FriendlyName, $cur[$k].Status, $bus, $inf, $k) } }
  foreach ($k in $prev.Keys) { if (-not $cur.ContainsKey($k)) { Write-Line ("KOPPLADES BORT  {0} | {1}" -f $prev[$k].FriendlyName, $k) } }
  $prev = $cur
}
Write-Line "=== USB-övervakning slut ==="
