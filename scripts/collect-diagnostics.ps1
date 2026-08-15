[CmdletBinding()]
param(
    [string]$OutputPath = (Join-Path (Get-Location) 'diagnostic-full.log')
)

$ErrorActionPreference = 'Stop'
$log = Join-Path $env:LOCALAPPDATA 'ArchiveFolder\diagnostic.log'
Write-Host "ArchiveFolder diagnostic log: $log"
if (-not (Test-Path -LiteralPath $log -PathType Leaf)) {
    Write-Host 'No diagnostic log exists. Explorer has not reached DllGetClassObject.'
    return
}

$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath(
    $OutputPath)
Copy-Item -LiteralPath $log -Destination $destination -Force
Write-Host "Complete diagnostic log copied to: $destination"
Write-Host 'Last 40 lines:'
Get-Content -LiteralPath $log -Tail 40
