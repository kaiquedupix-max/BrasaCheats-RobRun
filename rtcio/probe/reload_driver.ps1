# reload_driver.ps1 - MUST RUN AS ADMINISTRATOR
# Closes the cheat clients, stops the nvvhci service, swaps in the signed
# driver image and starts the service again. The game is left running.
$ErrorActionPreference = 'Stop'
$log = "$env:TEMP\brasa_reload_driver.log"
function Log($m) {
    $line = "[{0}] [RELOAD] {1}" -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -Path $log -Value $line -Encoding UTF8
}
Remove-Item $log -ErrorAction SilentlyContinue

$src = 'C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun\rtcio\x64\Release\rtcio.sys'
$dst = 'C:\Windows\System32\drivers\nvvhci.sys'

foreach ($n in @('BrasaCheats_Loader_v1.0.36', 'brasamain')) {
    Get-Process -Name $n -ErrorAction SilentlyContinue | ForEach-Object {
        Log "stopping $($_.ProcessName) pid=$($_.Id)"
        try { $_.Kill() } catch { Log "kill failed: $($_.Exception.Message)" }
    }
}
Start-Sleep -Seconds 2

function SvcState {
    try { return [string](Get-Service -Name 'nvvhci' -ErrorAction Stop).Status }
    catch { return 'Unknown' }
}

$state = SvcState
Log "service state before stop: $state"
if ($state -eq 'Running') {
    & sc.exe stop nvvhci | Out-Null
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        if ((SvcState) -eq 'Stopped') { break }
    }
}
$state = SvcState
Log "service state after stop: $state"
if ($state -ne 'Stopped') { throw "service did not stop (state=$state)" }

$before = (Get-FileHash $dst -Algorithm SHA256).Hash
Copy-Item $src $dst -Force
$after = (Get-FileHash $dst -Algorithm SHA256).Hash
Log "image before=$before"
Log "image after =$after"
$sig = Get-AuthenticodeSignature $dst
Log "signature=$($sig.Status) signer=$($sig.SignerCertificate.Subject)"

& sc.exe start nvvhci | Out-Null
Start-Sleep -Seconds 2
$state = SvcState
Log "service state after start: $state"
Log "DONE"
