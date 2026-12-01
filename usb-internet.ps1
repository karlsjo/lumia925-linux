# Shares the PC's internet connection (Wi-Fi) with the phone's USB network (Remote NDIS, "Ethernet 3")
# using Windows Internet Connection Sharing, with the ICS address set to 192.168.42.2 (the phone's gateway).
# Run as administrator.   -Undo   turns sharing off and restores the ICS address.
param([switch]$Undo, [string]$Public = 'Wi-Fi', [string]$Private = 'Ethernet 3')
$ErrorActionPreference = 'Stop'
$log = "C:\Users\karls\Lumia925\usb-internet.log"
Start-Transcript -Path $log -Append | Out-Null
try {
    $admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (-not $admin) { throw "Skriptet måste köras som administratör." }
    $reg = 'HKLM:\SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters'
    $hn = New-Object -ComObject HNetCfg.HNetShare
    $conns = @($hn.EnumEveryConnection | ForEach-Object { [pscustomobject]@{ Name = $hn.NetConnectionProps.Invoke($_).Name; Cfg = $hn.INetSharingConfigurationForINetConnection.Invoke($_) } })
    $pub = $conns | Where-Object Name -eq $Public; $priv = $conns | Where-Object Name -eq $Private
    if (-not $pub) { throw "Hittar inte nätverksanslutningen '$Public'" }
    if (-not $priv) { throw "Hittar inte nätverksanslutningen '$Private' (är telefonen ansluten och kör Linux?)" }

    if ($Undo) {
        $priv.Cfg.DisableSharing(); $pub.Cfg.DisableSharing()
        Set-ItemProperty $reg ScopeAddress '192.168.137.1'
        Write-Host "Delning avstängd, ICS-adress återställd till 192.168.137.1"
    } else {
        Write-Host ("Före: ScopeAddress = " + (Get-ItemProperty $reg).ScopeAddress)
        foreach ($c in $conns) { if ($c.Cfg.SharingEnabled) { Write-Host "Stänger av befintlig delning på $($c.Name)"; $c.Cfg.DisableSharing() } }
        Set-ItemProperty $reg ScopeAddress '192.168.42.2'
        $pub.Cfg.EnableSharing(0)   # 0 = public (internet side)
        $priv.Cfg.EnableSharing(1)  # 1 = private (phone side)
        Start-Sleep -Seconds 3
        Write-Host "Delning påslagen: $Public -> $Private"
    }
    Get-NetIPAddress -InterfaceAlias $Private -AddressFamily IPv4 | Format-Table IPAddress, PrefixLength, PrefixOrigin -AutoSize | Out-String | Write-Host
    Write-Host "KLART"
} catch {
    Write-Host "`nFEL: $($_.Exception.Message)" -ForegroundColor Red
} finally {
    Stop-Transcript | Out-Null
    Read-Host "Tryck Enter för att stänga"
}