[CmdletBinding()]
param(
    [Parameter(Mandatory)][uri]$DeviceUrl,
    [Parameter(Mandatory)][string]$Firmware,
    [string]$KeyFile,
    [Security.SecureString]$UpdateKey,
    [string]$EntryKeyFile
)
$ErrorActionPreference='Stop'
$base=$DeviceUrl.GetLeftPart([UriPartial]::Authority)
$image=(Resolve-Path -LiteralPath $Firmware).Path
if($KeyFile -and $UpdateKey) { throw 'Specify either -KeyFile or -UpdateKey.' }

function Read-KeyFile([string]$Path) {
    $source=Get-Content -LiteralPath $Path -Raw
    if($source -notmatch '(?m)^[ \t]*#[ \t]*define[ \t]+NABOOTLOADER_ACCESS_KEY[ \t]+"((?:\\["\\]|[^"\\\r\n])*)"[ \t]*\r?$') {
        throw 'Expected a private bootloader_key.h with a quoted NABOOTLOADER_ACCESS_KEY.'
    }
    return ($Matches[1] -replace '\\(["\\])', '$1')
}

function Key-Headers([string]$Key) {
    if($Key -notmatch '^[!-~]{0,63}$') { throw 'The update key must contain at most 63 visible ASCII characters.' }
    if($Key) { return @{'X-Update-Key'=$Key} }
    return @{}
}

$key=''
if($UpdateKey) {
    $key=[Net.NetworkCredential]::new('', $UpdateKey).Password
} elseif($KeyFile) {
    $key=Read-KeyFile $KeyFile
}
$headers=Key-Headers $key

function Wait-Response([string]$Path, [scriptblock]$Accept) {
    $deadline=[DateTime]::UtcNow.AddSeconds(180)
    do {
        try {
            $reply=Invoke-WebRequest ($base+$Path) -TimeoutSec 2
            if(& $Accept $reply) { return }
        } catch {}
        Start-Sleep -Milliseconds 600
    } while([DateTime]::UtcNow -lt $deadline)
    throw "Pico did not respond at $base$Path."
}

$alreadyInService=$false
try {
    $reply=Invoke-WebRequest "$base/api/bootloader/status" -TimeoutSec 3
    $alreadyInService=$reply.StatusCode -eq 200 -and $reply.Content -eq 'NaBootloader'
} catch {}
if(-not $alreadyInService) {
    $entryHeaders=$headers
    if($EntryKeyFile) { $entryHeaders=Key-Headers (Read-KeyFile $EntryKeyFile) }
    $reply=Invoke-WebRequest "$base/api/bootloader/enter" -Method Post -Headers $entryHeaders -TimeoutSec 6
    if($reply.StatusCode -ne 202) { throw 'Application refused the bootloader request.' }
    Wait-Response '/api/bootloader/status' {param($r) $r.Content -eq 'NaBootloader'}
}
# Fail on a rejected key before opening a streaming request with the full image.
try {
    Invoke-RestMethod "$base/api/bootloader/partitions" -Headers $headers -TimeoutSec 6 | Out-Null
} catch {
    if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 403) {
        throw 'NaBootloader rejected the update key. Use the key for the installed loader.'
    }
    throw
}
$headers['X-Firmware-SHA256']=(Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$reply=Invoke-WebRequest "$base/api/bootloader/firmware" -Method Post -Headers $headers  -InFile $image -ContentType 'application/octet-stream' -TimeoutSec 180
if($reply.StatusCode -ne 202) { throw 'The service did not confirm the image.' }
Wait-Response '/health' {param($r) $r.StatusCode -eq 200}
Write-Output "Pico booted the application at $base/."
