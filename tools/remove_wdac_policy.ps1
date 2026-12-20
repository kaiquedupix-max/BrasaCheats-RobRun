#Requires -RunAsAdministrator

$ErrorActionPreference = 'Stop'

Write-Host "[*] Scanning CodeIntegrity event log for blocking policies..."

$guids = @()
try {
    $events = Get-WinEvent -LogName "Microsoft-Windows-CodeIntegrity/Operational" -MaxEvents 50 -ErrorAction Stop |
              Where-Object { $_.Id -eq 3077 }
    foreach ($ev in $events) {
        $msg = $ev.Message
        $matches = [regex]::Matches($msg, '\{[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\}')
        foreach ($m in $matches) {
            if ($guids -notcontains $m.Value) {
                $guids += $m.Value
            }
        }
    }
} catch {
    Write-Host "[-] Could not read event log: $_"
}

if ($guids.Count -eq 0) {
    Write-Host "[!] No blocking policy GUIDs found in event log. Nothing to remove."
    pause
    exit 1
}

$ciTool = "$env:SystemRoot\System32\CiTool.exe"
if (-not (Test-Path $ciTool)) {
    Write-Host "[-] CiTool.exe not found (Windows 10 or older build). Cannot remove policy."
    pause
    exit 1
}

$removed = 0
foreach ($guid in $guids) {
    Write-Host "[*] Removing policy $guid ..."
    $p = Start-Process -FilePath $ciTool -ArgumentList "--remove-policy", $guid -Wait -PassThru -NoNewWindow
    if ($p.ExitCode -eq 0) {
        Write-Host "[+] Removed: $guid"
        $removed++
    } else {
        Write-Host "[-] Failed to remove $guid (exit $($p.ExitCode))"
    }
}

if ($removed -eq 0) {
    Write-Host "[-] No policies were removed. Try running again or reboot manually."
    pause
    exit 1
}

Write-Host ""
Write-Host "[+] Done. Rebooting in 5 seconds..."
Start-Sleep -Seconds 5
Restart-Computer -Force
