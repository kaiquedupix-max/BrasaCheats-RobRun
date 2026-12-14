# sign_kingteller.ps1 - MUST RUN AS ADMINISTRATOR
# Signs rtcio.sys with the Kingteller code-signing certificate and an RFC3161
# timestamp from the local TSA (fixed genTime 2014-03-01). The certificate
# expired in 2015, so the system clock is backdated while signtool runs and
# restored immediately afterwards.
#
#   powershell -ExecutionPolicy Bypass -File sign_kingteller.ps1
#   powershell -ExecutionPolicy Bypass -File sign_kingteller.ps1 -DriverPath <sys>

param([string]$DriverPath = '')

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$sigDir    = 'C:\Users\hook.sys\Desktop\atualizado\Assinatura Drivers'
$signtool  = "$sigDir\signtool.exe"
$pfx       = "$sigDir\Guangzhou_Kingteller.pfx"
$pfxPass = $env:RTCIO_PFX_PASSWORD; if ([string]::IsNullOrWhiteSpace($pfxPass)) { throw 'Set RTCIO_PFX_PASSWORD before signing.' }
$cross     = "$sigDir\1111222.cer"
$tsaScript = "$sigDir\tsa_server.js"
$tsaCert   = "$sigDir\tsa_new.cer"
$node      = 'C:\Users\hook.sys\AppData\Local\Programs\nodejs\node.exe'
$logPath   = "$env:TEMP\brasa_sign_driver.log"

if (-not $DriverPath) { $DriverPath = "$scriptDir\x64\Release\rtcio.sys" }
$driverDst = "$sigDir\rtcio_tosign.sys"

function Log($m) {
    $line = "[{0}] [SIGN] {1}" -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -Path $logPath -Value $line -Encoding UTF8
}

Remove-Item $logPath -ErrorAction SilentlyContinue
Log "driver=$DriverPath"

foreach ($f in @($signtool, $pfx, $cross, $tsaScript, $node, $DriverPath)) {
    if (-not (Test-Path $f)) { throw "Missing: $f" }
}
if (-not (Test-Path "$sigDir\node_modules\node-forge")) {
    throw "node-forge not installed. Run: cd '$sigDir' && npm install"
}
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) { throw 'Must run as Administrator' }

if (Get-NetTCPConnection -LocalPort 3180 -State Listen -ErrorAction SilentlyContinue) {
    throw 'Port 3180 is already in use; stop the stale TSA server first.'
}

Copy-Item $DriverPath $driverDst -Force
Log "staged $driverDst ($((Get-Item $driverDst).Length) bytes, sha256=$((Get-FileHash $driverDst -Algorithm SHA256).Hash))"

$tsaLog = "$env:TEMP\tsa_sign_out.txt"
$tsaErr = "$env:TEMP\tsa_sign_err.txt"
Remove-Item $tsaLog, $tsaErr, $tsaCert -ErrorAction SilentlyContinue
$tsaProc = Start-Process -FilePath $node -ArgumentList "`"$tsaScript`"" `
    -WorkingDirectory $sigDir -PassThru -WindowStyle Hidden `
    -RedirectStandardOutput $tsaLog -RedirectStandardError $tsaErr

$ready = $false
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 500
    if ((Test-Path $tsaLog) -and ((Get-Content $tsaLog -ErrorAction SilentlyContinue) -match 'ready')) {
        $ready = $true; break
    }
}
if (-not $ready) {
    $err = Get-Content $tsaErr -ErrorAction SilentlyContinue
    if ($tsaProc -and -not $tsaProc.HasExited) { $tsaProc.Kill() }
    throw "TSA did not start. Errors: $err"
}
Log 'TSA ready on http://127.0.0.1:3180/'

for ($i = 0; $i -lt 20; $i++) { if (Test-Path $tsaCert) { break }; Start-Sleep -Milliseconds 250 }
if (-not (Test-Path $tsaCert)) { throw "TSA did not write $tsaCert" }
certutil -addstore -f Root $tsaCert | Out-Null
$tsaSha256 = (Get-FileHash $tsaCert -Algorithm SHA256).Hash
$tsaThumb  = (Get-FileHash $tsaCert -Algorithm SHA1).Hash
Log "TSA cert installed sha256=$tsaSha256 sha1=$tsaThumb"

$origDate = Get-Date
$sw = [Diagnostics.Stopwatch]::StartNew()
$signOK = $false
try {
    Log "backdating clock $origDate -> 2014-03-01 02:00:00"
    Set-Date -Date '2014-03-01 02:00:00' | Out-Null
    $out = & $signtool sign /v /fd sha256 /ph /ac $cross /f $pfx /p $pfxPass `
        /tr http://127.0.0.1:3180/ /td sha256 $driverDst 2>&1
    $out | ForEach-Object { Add-Content -Path $logPath -Value "  $_" -Encoding UTF8 }
    if ($LASTEXITCODE -eq 0) { $signOK = $true; Log 'signed' }
    else { Log "signtool exit=$LASTEXITCODE" }
} finally {
    $restore = $origDate.AddMilliseconds($sw.ElapsedMilliseconds)
    Set-Date -Date $restore | Out-Null
    Log "clock restored to $(Get-Date -Format o)"
    if ($tsaProc -and -not $tsaProc.HasExited) { $tsaProc.Kill(); Log 'TSA stopped' }
}

if (-not $signOK) { throw "Signing failed - see $logPath" }

$verify = & $signtool verify /kp /v $driverDst 2>&1
$verify | ForEach-Object { Add-Content -Path $logPath -Value "  $_" -Encoding UTF8 }
Log "verify /kp exit=$LASTEXITCODE"
$sig = Get-AuthenticodeSignature $driverDst
Log "AuthenticodeSignature=$($sig.Status) signer=$($sig.SignerCertificate.Subject) thumb=$($sig.SignerCertificate.Thumbprint)"

Copy-Item $driverDst $DriverPath -Force
Log "signed driver -> $DriverPath sha256=$((Get-FileHash $DriverPath -Algorithm SHA256).Hash)"

# Signing runs with the clock set to 2014, so every file written in that window
# inherits a 2014 mtime. Git's stat cache keys on size+mtime, so two builds of
# the same size looked "unchanged" and the new image was never staged. Restamp
# both outputs with the restored time so the working tree is actually visible.
$stamp = Get-Date
foreach ($p in @($driverDst, $DriverPath)) {
    if (Test-Path $p) {
        (Get-Item $p).LastWriteTime = $stamp
        (Get-Item $p).CreationTime  = $stamp
    }
}
Log "restamped signed artifacts to $($stamp.ToString('o'))"
Log "TSA_ROOT_SHA256=$tsaSha256"
Log "TSA_ROOT_SHA1=$tsaThumb"
Log 'DONE'
