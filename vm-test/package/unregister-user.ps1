[CmdletBinding(SupportsShouldProcess, ConfirmImpact = 'High')]
param(
    [Parameter(Mandatory)]
    [switch] $ConfirmRemoval
)

$ErrorActionPreference = 'Stop'
if (-not $ConfirmRemoval) {
    throw 'Pass -ConfirmRemoval to remove the per-user shell registration.'
}

$classesRoot = 'HKCU:\Software\Classes'
$clsid = '{7D338E5A-94D8-4B82-A886-5257B5B9D493}'
$browseClsid = '{64CFE446-4B0E-4CC7-9BE2-D1762C301F91}'
$iconHandlerClsid = '{92C1B288-B544-49F7-9D08-DAB46AB5A311}'
$progId = 'ArchiveFolder.Namespace'
$archiveProgId = 'ArchiveFolder.Archive'
$clsidKey = Join-Path $classesRoot "CLSID\$clsid"
$browseClsidKey = Join-Path $classesRoot "CLSID\$browseClsid"
$iconHandlerClsidKey = Join-Path $classesRoot "CLSID\$iconHandlerClsid"
$progIdKey = Join-Path $classesRoot $progId
$archiveProgIdKey = Join-Path $classesRoot $archiveProgId
$markerKey = 'HKCU:\Software\ArchiveFolder'
$namespaceKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Desktop\NameSpace\$clsid"
$newStartHideKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\NewStartPanel'
$classicHideKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\ClassicStartMenu'
$controlPanelKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Control Panel\Cpls'
$extensions = @()
$previousClsidAssociations = @()
$previousIconAssociations = @()
$assignedIconAssociations = @()
$previousIconHandlerAssociations = @()
$previousDefaultAssociations = @()
if (Test-Path -LiteralPath $markerKey) {
    $extensions = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'RegisteredExtensions' -ErrorAction SilentlyContinue).RegisteredExtensions)
    $previousClsidAssociations = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousClsidAssociations' -ErrorAction SilentlyContinue).PreviousClsidAssociations)
    $previousIconAssociations = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousIconAssociations' -ErrorAction SilentlyContinue).PreviousIconAssociations)
    $assignedIconAssociations = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'AssignedIconAssociations' -ErrorAction SilentlyContinue).AssignedIconAssociations)
    $previousIconHandlerAssociations = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousIconHandlerAssociations' -ErrorAction SilentlyContinue).PreviousIconHandlerAssociations)
    $previousDefaultAssociations = @((Get-ItemProperty -LiteralPath $markerKey `
        -Name 'PreviousDefaultAssociations' -ErrorAction SilentlyContinue).PreviousDefaultAssociations)
}
if ($extensions.Count -eq 0) {
    $extensions = @('.001', '.7z', '.a', '.ar', '.arj', '.br', '.bz2',
        '.bzip2', '.cab', '.cpio', '.gz', '.gzip', '.lha', '.lzh', '.lib',
        '.lzma', '.rar', '.tar', '.taz', '.tbz', '.tbz2', '.tgz', '.tpz',
        '.txz', '.tzst', '.xz', '.z', '.zip', '.zipx', '.zst', '.apk',
        '.appx', '.chm', '.deb', '.epub', '.esd', '.ipa', '.jar', '.msi',
        '.msp', '.msm', '.nsis', '.pkg', '.ppkg', '.rpm', '.swm', '.udeb',
        '.wim', '.xar', '.xip', '.xpi', '.dmg', '.img', '.iso', '.ova',
        '.qcow', '.qcow2', '.qcow2c', '.vdi', '.vhd', '.vhdx', '.avhdx',
        '.vmdk', '.apfs', '.apm', '.cramfs', '.ext', '.ext2', '.ext3',
        '.ext4', '.fat', '.gpt', '.hfs', '.hfsx', '.lpimg', '.mbr', '.ntfs',
        '.simg', '.squashfs', '.udf')
}

if (-not $PSCmdlet.ShouldProcess('ArchiveFolder per-user registry keys',
        'Remove Explorer browse verbs and COM registration')) {
    return
}

foreach ($extension in $extensions) {
    if ($extension -match '^\.[a-z0-9][a-z0-9._+-]{0,15}$') {
        $verbKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\shell\ArchiveFolder.Browse"
        if (Test-Path -LiteralPath $verbKey) {
            Remove-Item -LiteralPath $verbKey -Recurse -Force
        }
        $associationClsidKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\CLSID"
        if (Test-Path -LiteralPath $associationClsidKey) {
            $currentValue = [string](Get-Item -LiteralPath `
                $associationClsidKey).GetValue('')
            if ($currentValue -eq $clsid) {
                $previousRecord = @($previousClsidAssociations | Where-Object {
                    $_.StartsWith("$extension`t", `
                        [StringComparison]::OrdinalIgnoreCase)
                } | Select-Object -First 1)
                $fields = if ($previousRecord.Count -eq 1) {
                    @($previousRecord[0] -split "`t", 3)
                } else { @() }
                if ($fields.Count -eq 3 -and $fields[1] -eq '1') {
                    Set-Item -Path $associationClsidKey -Value $fields[2]
                } else {
                    Remove-Item -LiteralPath $associationClsidKey -Recurse -Force
                }
            }
        }
        $iconKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\DefaultIcon"
        if (Test-Path -LiteralPath $iconKey) {
            $currentIcon = [string](Get-Item -LiteralPath $iconKey).GetValue('')
            $assignedRecord = @($assignedIconAssociations | Where-Object {
                $_.StartsWith("$extension`t", [StringComparison]::OrdinalIgnoreCase)
            } | Select-Object -First 1)
            if ($assignedRecord.Count -eq 1 -and
                $currentIcon -eq ($assignedRecord[0] -split "`t", 2)[1]) {
                $previousRecord = @($previousIconAssociations | Where-Object {
                    $_.StartsWith("$extension`t", [StringComparison]::OrdinalIgnoreCase)
                } | Select-Object -First 1)
                $fields = if ($previousRecord.Count -eq 1) {
                    @($previousRecord[0] -split "`t", 3)
                } else { @() }
                if ($fields.Count -eq 3 -and $fields[1] -eq '1') {
                    Set-Item -Path $iconKey -Value $fields[2]
                } else {
                    Remove-Item -LiteralPath $iconKey -Recurse -Force
                }
            }
        }
        $handlerKey = Join-Path $classesRoot `
            "SystemFileAssociations\$extension\ShellEx\IconHandler"
        if ((Test-Path -LiteralPath $handlerKey) -and
            [string](Get-Item -LiteralPath $handlerKey).GetValue('') -eq $iconHandlerClsid) {
            $previousRecord = @($previousIconHandlerAssociations | Where-Object {
                $_.StartsWith("$extension`t", [StringComparison]::OrdinalIgnoreCase)
            } | Select-Object -First 1)
            $fields = if ($previousRecord.Count -eq 1) {
                @($previousRecord[0] -split "`t", 3)
            } else { @() }
            if ($fields.Count -eq 3 -and $fields[1] -eq '1') {
                Set-Item -Path $handlerKey -Value $fields[2]
            } else {
                Remove-Item -LiteralPath $handlerKey -Recurse -Force
            }
        }
        $extensionKey = Join-Path $classesRoot $extension
        if (Test-Path -LiteralPath $extensionKey) {
            $currentDefault = [string](Get-Item -LiteralPath $extensionKey).GetValue('')
            if ($currentDefault -eq $archiveProgId) {
                $previousRecord = @($previousDefaultAssociations | Where-Object {
                    $_.StartsWith("$extension`t", [StringComparison]::OrdinalIgnoreCase)
                } | Select-Object -First 1)
                $fields = if ($previousRecord.Count -eq 1) {
                    @($previousRecord[0] -split "`t", 3)
                } else { @() }
                if ($fields.Count -eq 3 -and $fields[1] -eq '1') {
                    Set-Item -Path $extensionKey -Value $fields[2]
                } else {
                    Remove-Item -LiteralPath $extensionKey -Recurse -Force
                }
            }
        }
    }
}
if (Test-Path -LiteralPath $namespaceKey) {
    Remove-Item -LiteralPath $namespaceKey -Recurse -Force
}
foreach ($hideKey in @($newStartHideKey, $classicHideKey)) {
    if (Test-Path -LiteralPath $hideKey) {
        Remove-ItemProperty -LiteralPath $hideKey -Name $clsid `
            -ErrorAction SilentlyContinue
    }
}
if (Test-Path -LiteralPath $clsidKey) {
    Remove-Item -LiteralPath $clsidKey -Recurse -Force
}
if (Test-Path -LiteralPath $browseClsidKey) {
    Remove-Item -LiteralPath $browseClsidKey -Recurse -Force
}
if (Test-Path -LiteralPath $iconHandlerClsidKey) {
    Remove-Item -LiteralPath $iconHandlerClsidKey -Recurse -Force
}
if (Test-Path -LiteralPath $progIdKey) {
    Remove-Item -LiteralPath $progIdKey -Recurse -Force
}
if (Test-Path -LiteralPath $archiveProgIdKey) {
    Remove-Item -LiteralPath $archiveProgIdKey -Recurse -Force
}
if (Test-Path -LiteralPath $markerKey) {
    Remove-Item -LiteralPath $markerKey -Recurse -Force
}
if (Test-Path -LiteralPath $controlPanelKey) {
    Remove-ItemProperty -LiteralPath $controlPanelKey -Name 'ArchiveFolder' `
        -ErrorAction SilentlyContinue
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ArchiveFolderShellNotifyRemoval {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(long eventId, uint flags,
                                              IntPtr item1, IntPtr item2);
}
'@
[ArchiveFolderShellNotifyRemoval]::SHChangeNotify(
    0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host 'ArchiveFolder per-user registration removed.'
