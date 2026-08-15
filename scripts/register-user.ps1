[CmdletBinding(SupportsShouldProcess, ConfirmImpact = 'High')]
param(
    [Parameter(Mandatory)]
    [switch] $ConfirmRegistration,

    [string] $BinaryDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) `
        'artifacts\Release'),

    [string[]] $Extensions = @(
        '.7z', '.zip', '.tar', '.gz', '.tgz', '.bz2', '.tbz2', '.tbz', '.br',
        '.ar', '.cab', '.cpio', '.deb', '.xz', '.txz', '.zst', '.tzst', '.001',
        '.rar', '.wim')
)

$ErrorActionPreference = 'Stop'
if (-not $ConfirmRegistration) {
    throw 'Pass -ConfirmRegistration to opt in to per-user shell registration.'
}

$binaryRoot = (Resolve-Path -LiteralPath $BinaryDirectory).Path
$shellDll = Join-Path $binaryRoot 'ArchiveShell.dll'
$hostExe = Join-Path $binaryRoot 'ArchiveHost.exe'
$sevenZip = Join-Path $binaryRoot '7z.dll'
$settingsExe = Join-Path $binaryRoot 'ArchiveFolderSettings.exe'
$controlPanel = Join-Path $binaryRoot 'ArchiveFolder.cpl'
foreach ($requiredFile in @($shellDll, $hostExe, $sevenZip, $settingsExe,
        $controlPanel)) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Required binary is missing: $requiredFile"
    }
}

$normalizedExtensions = foreach ($extension in $Extensions) {
    $value = $extension.ToLowerInvariant()
    if ($value -notmatch '^\.[a-z0-9][a-z0-9._+-]{0,15}$') {
        throw "Unsafe file extension: $extension"
    }
    $value
}
$normalizedExtensions = @($normalizedExtensions | Sort-Object -Unique)
if ($normalizedExtensions.Count -eq 0) {
    throw 'At least one file extension is required.'
}

$clsid = '{7D338E5A-94D8-4B82-A886-5257B5B9D493}'
$browseClsid = '{64CFE446-4B0E-4CC7-9BE2-D1762C301F91}'
$iconHandlerClsid = '{92C1B288-B544-49F7-9D08-DAB46AB5A311}'
$progId = 'ArchiveFolder.Namespace'
$archiveProgId = 'ArchiveFolder.Archive'
$browsableCategory = '{00021490-0000-0000-C000-000000000046}'
$classesRoot = 'HKCU:\Software\Classes'
$clsidKey = Join-Path $classesRoot "CLSID\$clsid"
$progIdKey = Join-Path $classesRoot $progId
$archiveProgIdKey = Join-Path $classesRoot $archiveProgId
$markerKey = 'HKCU:\Software\ArchiveFolder'
$namespaceKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Desktop\NameSpace\$clsid"
$newStartHideKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\NewStartPanel'
$classicHideKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\ClassicStartMenu'
$targetDescription = "ArchiveFolder for $($normalizedExtensions -join ', ')"
$controlPanelKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Control Panel\Cpls'

# Preserve only the per-user CLSID layer that this script is about to replace.
# Machine-wide associations (including Windows' native .zip handler) remain
# untouched and become visible again when our per-user override is removed.
$previousClsidAssociations = @()
$previousIconAssociations = @()
$previousIconHandlerAssociations = @()
$previousDefaultAssociations = @()
if (Test-Path -LiteralPath $markerKey) {
    $stored = (Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousClsidAssociations' -ErrorAction SilentlyContinue).PreviousClsidAssociations
    if ($null -ne $stored) {
        $previousClsidAssociations = @($stored)
    }
    $storedIcons = (Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousIconAssociations' -ErrorAction SilentlyContinue).PreviousIconAssociations
    if ($null -ne $storedIcons) {
        $previousIconAssociations = @($storedIcons)
    }
    $storedIconHandlers = (Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousIconHandlerAssociations' -ErrorAction SilentlyContinue).PreviousIconHandlerAssociations
    if ($null -ne $storedIconHandlers) {
        $previousIconHandlerAssociations = @($storedIconHandlers)
    }
    $storedDefaults = (Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousDefaultAssociations' -ErrorAction SilentlyContinue).PreviousDefaultAssociations
    if ($null -ne $storedDefaults) {
        $previousDefaultAssociations = @($storedDefaults)
    }
}
function Test-StoredExtension([string[]] $Records, [string] $Extension) {
    $prefix = "$Extension`t"
    return $null -ne ($Records | Where-Object { $_.StartsWith($prefix, `
                [StringComparison]::OrdinalIgnoreCase) } | Select-Object -First 1)
}
foreach ($extension in $normalizedExtensions) {
    if (-not (Test-StoredExtension $previousDefaultAssociations $extension)) {
        $extensionKey = Join-Path $classesRoot $extension
        if (Test-Path -LiteralPath $extensionKey) {
            $previousDefaultAssociations += "$extension`t1`t$([string](Get-Item -LiteralPath $extensionKey).GetValue(''))"
        } else {
            $previousDefaultAssociations += "$extension`t0`t"
        }
    }
}
foreach ($extension in $normalizedExtensions) {
    if (-not (Test-StoredExtension $previousIconHandlerAssociations $extension)) {
        $handlerKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\ShellEx\IconHandler"
        if (Test-Path -LiteralPath $handlerKey) {
            $previousIconHandlerAssociations += "$extension`t1`t$([string](Get-Item -LiteralPath $handlerKey).GetValue(''))"
        } else {
            $previousIconHandlerAssociations += "$extension`t0`t"
        }
    }
}
foreach ($extension in $normalizedExtensions) {
    if (-not (Test-StoredExtension $previousIconAssociations $extension)) {
        $iconKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\DefaultIcon"
        if (Test-Path -LiteralPath $iconKey) {
            $previousIconAssociations += "$extension`t1`t$([string](Get-Item -LiteralPath $iconKey).GetValue(''))"
        } else {
            $previousIconAssociations += "$extension`t0`t"
        }
    }
}
foreach ($extension in $normalizedExtensions) {
    if (-not (Test-StoredExtension $previousClsidAssociations $extension)) {
        $associationClsidKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\CLSID"
        if (Test-Path -LiteralPath $associationClsidKey) {
            $previousValue = [string](Get-Item -LiteralPath `
                $associationClsidKey).GetValue('')
            $previousClsidAssociations += "$extension`t1`t$previousValue"
        } else {
            $previousClsidAssociations += "$extension`t0`t"
        }
    }
}

if (-not $PSCmdlet.ShouldProcess($targetDescription,
        'Register the unprivileged per-user Explorer browse verb')) {
    return
}

New-Item -Path $clsidKey -Force | Out-Null
Set-Item -Path $clsidKey -Value 'ArchiveFolder'
New-ItemProperty -Path $clsidKey -Name 'InfoTip' -Value `
    'Browse archive contents without loading codecs into Explorer.' `
    -PropertyType String -Force | Out-Null

$inprocKey = Join-Path $clsidKey 'InprocServer32'
New-Item -Path $inprocKey -Force | Out-Null
Set-Item -Path $inprocKey -Value $shellDll
New-ItemProperty -Path $inprocKey -Name 'ThreadingModel' -Value 'Apartment' `
    -PropertyType String -Force | Out-Null

$browseClsidKey = Join-Path $classesRoot "CLSID\$browseClsid"
New-Item -Path $browseClsidKey -Force | Out-Null
Set-Item -Path $browseClsidKey -Value 'ArchiveFolder Browse Command'
$browseInprocKey = Join-Path $browseClsidKey 'InprocServer32'
New-Item -Path $browseInprocKey -Force | Out-Null
Set-Item -Path $browseInprocKey -Value $shellDll
New-ItemProperty -Path $browseInprocKey -Name 'ThreadingModel' -Value 'Apartment' `
    -PropertyType String -Force | Out-Null
$iconHandlerKey = Join-Path $classesRoot "CLSID\$iconHandlerClsid"
New-Item -Path $iconHandlerKey -Force | Out-Null
Set-Item -Path $iconHandlerKey -Value 'ArchiveFolder Icon Handler'
$iconHandlerInprocKey = Join-Path $iconHandlerKey 'InprocServer32'
New-Item -Path $iconHandlerInprocKey -Force | Out-Null
Set-Item -Path $iconHandlerInprocKey -Value $shellDll
New-ItemProperty -Path $iconHandlerInprocKey -Name 'ThreadingModel' `
    -Value 'Apartment' -PropertyType String -Force | Out-Null

$shellFolderKey = Join-Path $clsidKey 'ShellFolder'
New-Item -Path $shellFolderKey -Force | Out-Null
New-ItemProperty -Path $shellFolderKey -Name 'Attributes' -Value `
    ([uint32]3095396352) -PropertyType DWord -Force | Out-Null

# Explorer only treats registered folder objects in this component category as
# browsable namespace extensions.  This is separate from the SFGAO_BROWSABLE
# capability advertised by the ShellFolder Attributes value above.
$categoryKey = Join-Path $clsidKey "Implemented Categories\$browsableCategory"
New-Item -Path $categoryKey -Force | Out-Null
Set-Item -Path $categoryKey -Value 'Browsable Shell Extension'

$clsidProgIdKey = Join-Path $clsidKey 'ProgID'
New-Item -Path $clsidProgIdKey -Force | Out-Null
Set-Item -Path $clsidProgIdKey -Value $progId
New-Item -Path $progIdKey -Force | Out-Null
Set-Item -Path $progIdKey -Value 'ArchiveFolder Namespace'
$progIdClsidKey = Join-Path $progIdKey 'CLSID'
New-Item -Path $progIdClsidKey -Force | Out-Null
Set-Item -Path $progIdClsidKey -Value $clsid

New-Item -Path $archiveProgIdKey -Force | Out-Null
Set-Item -Path $archiveProgIdKey -Value 'ArchiveFolder archive'
$archiveDefaultIconKey = Join-Path $archiveProgIdKey 'DefaultIcon'
New-Item -Path $archiveDefaultIconKey -Force | Out-Null
Set-Item -Path $archiveDefaultIconKey -Value ('"{0}",-1' -f $settingsExe)
$archiveShellKey = Join-Path $archiveProgIdKey 'shell'
New-Item -Path $archiveShellKey -Force | Out-Null
Set-Item -Path $archiveShellKey -Value 'open'
$archiveOpenKey = Join-Path $archiveShellKey 'open'
New-Item -Path $archiveOpenKey -Force | Out-Null
Set-Item -Path $archiveOpenKey -Value 'Open with ArchiveFolder'
$archiveCommandKey = Join-Path $archiveOpenKey 'command'
New-Item -Path $archiveCommandKey -Force | Out-Null
Set-Item -Path $archiveCommandKey -Value `
    ('"{0}" /idlist,%I,%L' -f (Join-Path $env:SystemRoot 'explorer.exe'))
New-ItemProperty -Path $archiveCommandKey -Name 'DelegateExecute' `
    -Value $browseClsid -PropertyType String -Force | Out-Null

# Windows 7 resolves an absolute ::{CLSID} parsing name only for a registered
# Desktop namespace root. Keep that root hidden; archive files remain the only
# user-facing entry points.
New-Item -Path $namespaceKey -Force | Out-Null
Set-Item -Path $namespaceKey -Value 'ArchiveFolder'
foreach ($hideKey in @($newStartHideKey, $classicHideKey)) {
    New-Item -Path $hideKey -Force | Out-Null
    New-ItemProperty -Path $hideKey -Name $clsid -Value ([uint32]1) `
        -PropertyType DWord -Force | Out-Null
}

$command = '"{0}" /idlist,%I,%L' -f (Join-Path $env:SystemRoot 'explorer.exe')
$delegateExecute = $browseClsid
$iconResources = @{
    '.001'=101; '.7z'=102; '.ar'=1; '.br'=1; '.bz2'=103; '.cab'=104
    '.cpio'=105; '.deb'=106; '.gz'=107; '.rar'=108; '.tar'=109
    '.tbz'=103; '.tbz2'=103; '.tgz'=107; '.txz'=111; '.tzst'=113
    '.wim'=110; '.xz'=111; '.zip'=112; '.zst'=113
    '.apfs'=114; '.apm'=115; '.arj'=116; '.dmg'=117; '.fat'=118
    '.hfs'=119; '.hfsx'=119; '.iso'=120; '.img'=120; '.udf'=120
    '.lha'=121; '.lzh'=122; '.ntfs'=123; '.rpm'=124
    '.cramfs'=125; '.ext'=125; '.ext2'=125; '.ext3'=125; '.ext4'=125
    '.squashfs'=125; '.vhd'=126; '.vhdx'=126; '.avhdx'=126; '.vmdk'=126
    '.vdi'=126; '.qcow'=126; '.qcow2'=126; '.qcow2c'=126; '.gpt'=126
    '.mbr'=126; '.lpimg'=126; '.simg'=126; '.xar'=127; '.xip'=127
    '.pkg'=127; '.z'=128; '.taz'=128
}
$assignedIconAssociations = @()
foreach ($extension in $normalizedExtensions) {
    $associationClsidKey = Join-Path $classesRoot `
        "SystemFileAssociations\$extension\CLSID"
    New-Item -Path $associationClsidKey -Force | Out-Null
    Set-Item -Path $associationClsidKey -Value $clsid

    $verbKey = Join-Path $classesRoot `
        "SystemFileAssociations\$extension\shell\ArchiveFolder.Browse"
    New-Item -Path $verbKey -Force | Out-Null
    Set-Item -Path $verbKey -Value 'Browse with ArchiveFolder'
    New-ItemProperty -Path $verbKey -Name 'MultiSelectModel' -Value 'Single' `
        -PropertyType String -Force | Out-Null
    $commandKey = Join-Path $verbKey 'command'
    New-Item -Path $commandKey -Force | Out-Null
    Set-Item -Path $commandKey -Value $command
    New-ItemProperty -Path $commandKey -Name 'DelegateExecute' `
        -Value $delegateExecute -PropertyType String -Force | Out-Null
    $iconResource = if ($iconResources.ContainsKey($extension)) {
        $iconResources[$extension]
    } else { 1 }
    $iconLocation = '"{0}",-{1}' -f $settingsExe, $iconResource
    $iconKey = Join-Path $classesRoot `
        "SystemFileAssociations\$extension\DefaultIcon"
    New-Item -Path $iconKey -Force | Out-Null
    Set-Item -Path $iconKey -Value $iconLocation
    $assignedIconAssociations += "$extension`t$iconLocation"
    $handlerKey = Join-Path $classesRoot `
        "SystemFileAssociations\$extension\ShellEx\IconHandler"
    New-Item -Path $handlerKey -Force | Out-Null
    Set-Item -Path $handlerKey -Value $iconHandlerClsid
}

New-Item -Path $markerKey -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'BinaryDirectory' -Value $binaryRoot `
    -PropertyType String -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'RegisteredExtensions' `
    -Value ([string[]]$normalizedExtensions) -PropertyType MultiString -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'ProgID' -Value $progId `
    -PropertyType String -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'SevenZipVersion' -Value '26.02' `
    -PropertyType String -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'BrotliVersion' -Value '1.2.0' `
    -PropertyType String -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'PreviousClsidAssociations' `
    -Value ([string[]]$previousClsidAssociations) -PropertyType MultiString `
    -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'PreviousIconAssociations' `
    -Value ([string[]]$previousIconAssociations) -PropertyType MultiString `
    -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'AssignedIconAssociations' `
    -Value ([string[]]$assignedIconAssociations) -PropertyType MultiString `
    -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'PreviousIconHandlerAssociations' `
    -Value ([string[]]$previousIconHandlerAssociations) `
    -PropertyType MultiString -Force | Out-Null
New-ItemProperty -Path $markerKey -Name 'PreviousDefaultAssociations' `
    -Value ([string[]]$previousDefaultAssociations) `
    -PropertyType MultiString -Force | Out-Null

New-Item -Path $controlPanelKey -Force | Out-Null
New-ItemProperty -Path $controlPanelKey -Name 'ArchiveFolder' `
    -Value $controlPanel -PropertyType String -Force | Out-Null

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ArchiveFolderShellNotify {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(long eventId, uint flags,
                                              IntPtr item1, IntPtr item2);
}
'@
[ArchiveFolderShellNotify]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero,
                                           [IntPtr]::Zero)

Write-Host "ArchiveFolder registered for the current user: $binaryRoot"
Write-Host 'No default application or file association was replaced.'
