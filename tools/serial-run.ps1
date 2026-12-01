# Run one shell command on the Lumia's root serial console (COM7) and print the output.
#   serial-run.ps1 'command' [-Port COM7] [-TimeoutSec 30]
param([Parameter(Mandatory)][string]$Command, [string]$Port = 'COM7', [int]$TimeoutSec = 30)
$sp = New-Object System.IO.Ports.SerialPort $Port, 115200, 'None', 8, 'One'
$sp.ReadTimeout = 500; $sp.NewLine = "`n"; $sp.Encoding = [System.Text.Encoding]::UTF8
$sp.Open()
try {
    $sp.DiscardInBuffer()
    $tag = "__END_$(Get-Random)__"
    $sp.Write("$Command; echo $tag`$?`n")
    $buf = ''; $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $buf += $sp.ReadExisting()
        if ($buf -match "$tag(\d+)") { break }
        Start-Sleep -Milliseconds 100
    }
    $clean = $buf -replace "`e\[[0-9;?]*[A-Za-z]", '' -replace "`r", ''
    $lines = $clean -split "`n"
    # drop the echoed command line(s) and the prompt
    $out = $lines | Select-Object -Skip 1 | Where-Object { $_ -notmatch $tag -and $_ -notmatch '^\S+:~# ?$' }
    $out -join "`n"
    if ($clean -match "$tag(\d+)") { "[exit $($Matches[1])]" } else { '[timeout]' }
} finally { $sp.Close() }
