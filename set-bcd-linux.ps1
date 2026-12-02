# Points the phone's "Reset My Phone" boot entry (Volume Down at power-on) at \LL11.efi (Linux loader).
# Run as administrator, with the phone in mass storage mode and EFIESP visible as F:\EFIESP.
#   -Undo   restores the original path (\windows\system32\boot\resetphone.efi) and turns the flags off.
param([switch]$Undo, [string]$Store = "F:\EFIESP\efi\Microsoft\Boot\BCD")
$ErrorActionPreference = 'Stop'
$log = Join-Path $PSScriptRoot 'set-bcd-linux.log'
Start-Transcript -Path $log -Append | Out-Null
try {
    $admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (-not $admin) { throw "Skriptet måste köras som administratör." }
    if (-not (Test-Path $Store)) { throw "Hittar inte BCD på $Store. Är telefonen i masslagringsläge?" }

    $entry = '{bd8951c4-eabd-4c6f-aafb-4ddb4eb0469b}'
    $bkDir = Join-Path $PSScriptRoot 'backup'
    New-Item -ItemType Directory -Force $bkDir | Out-Null
    $bk = Join-Path $bkDir ('BCD-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    Copy-Item $Store $bk
    Write-Host "Säkerhetskopia av BCD: $bk"

    Write-Host "`n=== Före ==="
    & bcdedit.exe /store $Store /enum $entry
    if ($LASTEXITCODE -ne 0) { throw "bcdedit kunde inte läsa posten $entry" }

    if ($Undo) {
        & bcdedit.exe /store $Store /set $entry path '\windows\system32\boot\resetphone.efi'; if ($LASTEXITCODE) { throw "set path misslyckades" }
        & bcdedit.exe /store $Store /deletevalue $entry testsigning
        & bcdedit.exe /store $Store /deletevalue $entry nointegritychecks
    } else {
        & bcdedit.exe /store $Store /set $entry testsigning on;       if ($LASTEXITCODE) { throw "testsigning misslyckades" }
        & bcdedit.exe /store $Store /set $entry nointegritychecks on; if ($LASTEXITCODE) { throw "nointegritychecks misslyckades" }
        & bcdedit.exe /store $Store /set $entry path '\LL11.efi';      if ($LASTEXITCODE) { throw "set path misslyckades" }
    }

    Write-Host "`n=== Efter ==="
    & bcdedit.exe /store $Store /enum $entry
    Write-Host "`nKLART"
} catch {
    Write-Host "`nFEL: $($_.Exception.Message)" -ForegroundColor Red
} finally {
    Stop-Transcript | Out-Null
    Read-Host "Tryck Enter för att stänga"
}
