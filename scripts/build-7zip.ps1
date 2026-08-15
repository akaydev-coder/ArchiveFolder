[CmdletBinding()]
param(
    [string] $SourceDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'work\7zip')
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$versionFile = Join-Path $projectRoot 'third_party\7zip.version'
$version = ConvertFrom-StringData (Get-Content -LiteralPath $versionFile -Raw)

if (-not (Test-Path -LiteralPath (Join-Path $SourceDirectory '.git'))) {
    git clone $version.repository $SourceDirectory
    if ($LASTEXITCODE -ne 0) { throw 'Unable to clone 7-Zip.' }
}

git -C $SourceDirectory fetch --depth 1 origin $version.commit
if ($LASTEXITCODE -ne 0) { throw 'Unable to fetch the pinned 7-Zip commit.' }
git -C $SourceDirectory checkout --detach $version.commit
if ($LASTEXITCODE -ne 0) { throw 'Unable to check out the pinned 7-Zip commit.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) { throw 'Visual Studio 2022 C++ Build Tools were not found.' }

$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$bundle = Join-Path $SourceDirectory $version.bundle
$command = "call `"$vcvars`" >nul && nmake PLATFORM=x64"
Push-Location $bundle
try {
    & cmd.exe /d /s /c $command
    if ($LASTEXITCODE -ne 0) { throw "7-Zip build failed with exit code $LASTEXITCODE." }
} finally {
    Pop-Location
}

$destination = Join-Path $projectRoot 'artifacts\Release\7z.dll'
New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $bundle 'x64\7z.dll') -Destination $destination -Force

