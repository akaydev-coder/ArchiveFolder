[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) {
    throw 'Run this test from 64-bit PowerShell for the native x64 extension.'
}

$clsidText = '{7D338E5A-94D8-4B82-A886-5257B5B9D493}'
$browseClsidText = '{64CFE446-4B0E-4CC7-9BE2-D1762C301F91}'
$iconHandlerClsidText = '{92C1B288-B544-49F7-9D08-DAB46AB5A311}'
$progId = 'ArchiveFolder.Namespace'
$archiveProgId = 'ArchiveFolder.Archive'
$browsableCategory = '{00021490-0000-0000-C000-000000000046}'
$clsid = [guid]$clsidText
$base = "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$clsidText"
$inproc = Join-Path $base 'InprocServer32'
$browseBase = "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$browseClsidText"
$browseInproc = Join-Path $browseBase 'InprocServer32'
$iconHandlerBase = "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$iconHandlerClsidText"
$iconHandlerInproc = Join-Path $iconHandlerBase 'InprocServer32'
$shellFolder = Join-Path $base 'ShellFolder'
$category = Join-Path $base "Implemented Categories\$browsableCategory"
$clsidProgId = Join-Path $base 'ProgID'
$progIdKey = "Registry::HKEY_CURRENT_USER\Software\Classes\$progId"
$progIdClsid = Join-Path $progIdKey 'CLSID'
$archiveProgIdKey = "Registry::HKEY_CURRENT_USER\Software\Classes\$archiveProgId"
$archiveCommandKey = Join-Path $archiveProgIdKey 'shell\open\command'
$namespaceKey = "Registry::HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\Desktop\NameSpace\$clsidText"
foreach ($key in @($base, $inproc, $browseBase, $browseInproc, $iconHandlerBase, $iconHandlerInproc, $shellFolder, $category, $clsidProgId,
        $progIdKey, $progIdClsid, $archiveProgIdKey, $archiveCommandKey,
        $namespaceKey)) {
    if (-not (Test-Path -LiteralPath $key)) {
        throw "Registration key is missing: $key"
    }
}

$dll = (Get-Item -LiteralPath $inproc).GetValue('')
$threadingModel = (Get-ItemProperty -LiteralPath $inproc `
    -Name ThreadingModel).ThreadingModel
$attributes = [uint32](Get-ItemProperty -LiteralPath $shellFolder `
    -Name Attributes).Attributes
if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) {
    throw "Registered DLL is missing: $dll"
}
if ($threadingModel -ne 'Apartment') {
    throw "Unexpected COM threading model: $threadingModel"
}
$browseDll = (Get-Item -LiteralPath $browseInproc).GetValue('')
$browseThreading = (Get-ItemProperty -LiteralPath $browseInproc `
    -Name ThreadingModel).ThreadingModel
if ($browseDll -ne $dll -or $browseThreading -ne 'Apartment') {
    throw 'ArchiveFolder browse-command COM registration is invalid.'
}
$iconHandlerDll = (Get-Item -LiteralPath $iconHandlerInproc).GetValue('')
if ($iconHandlerDll -ne $dll) {
    throw 'ArchiveFolder icon-handler COM registration is invalid.'
}
if ($attributes -ne [uint32]3095396352) {
    throw ('Unexpected ShellFolder attributes: 0x{0:X8}' -f $attributes)
}
if ((Get-Item -LiteralPath $clsidProgId).GetValue('') -ne $progId -or
    (Get-Item -LiteralPath $progIdClsid).GetValue('') -ne $clsidText) {
    throw 'The ArchiveFolder ProgID does not map back to its CLSID.'
}
$archiveCommand = (Get-Item -LiteralPath $archiveCommandKey).GetValue('')
$archiveDelegate = (Get-ItemProperty -LiteralPath $archiveCommandKey `
    -Name DelegateExecute).DelegateExecute
if ($archiveCommand -ne ('"{0}" /idlist,%I,%L' -f `
        (Join-Path $env:SystemRoot 'explorer.exe')) -or
    $archiveDelegate -ne $browseClsidText) {
    throw 'ArchiveFolder double-click ProgID is invalid.'
}
$markerKey = 'Registry::HKEY_CURRENT_USER\Software\ArchiveFolder'
if (-not (Test-Path -LiteralPath $markerKey)) {
    throw 'ArchiveFolder registration marker is missing.'
}
$binaryRoot = [string](Get-ItemProperty -LiteralPath $markerKey `
    -Name BinaryDirectory).BinaryDirectory
foreach ($frontend in @('ArchiveFolderSettings.exe', 'ArchiveFolder.cpl')) {
    $frontendPath = Join-Path $binaryRoot $frontend
    if (-not (Test-Path -LiteralPath $frontendPath -PathType Leaf)) {
        throw "ArchiveFolder frontend is missing: $frontendPath"
    }
}
$cplKey = 'Registry::HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Control Panel\Cpls'
$registeredCpl = [string](Get-ItemProperty -LiteralPath $cplKey `
    -Name ArchiveFolder).ArchiveFolder
if ($registeredCpl -ne (Join-Path $binaryRoot 'ArchiveFolder.cpl')) {
    throw "ArchiveFolder Control Panel registration is invalid: $registeredCpl"
}
$extensions = @((Get-ItemProperty -LiteralPath $markerKey `
    -Name RegisteredExtensions).RegisteredExtensions)
$expectedCommand = '"{0}" /idlist,%I,%L' -f `
    (Join-Path $env:SystemRoot 'explorer.exe')
$expectedDelegate = $browseClsidText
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
foreach ($extension in $extensions) {
    $associationClsidKey = "Registry::HKEY_CURRENT_USER\Software\Classes\" +
        "SystemFileAssociations\$extension\CLSID"
    if (-not (Test-Path -LiteralPath $associationClsidKey) -or
        (Get-Item -LiteralPath $associationClsidKey).GetValue('') -ne $clsidText) {
        throw "Archive namespace junction is invalid for $extension."
    }
    $commandKey = "Registry::HKEY_CURRENT_USER\Software\Classes\" +
        "SystemFileAssociations\$extension\shell\ArchiveFolder.Browse\command"
    if (-not (Test-Path -LiteralPath $commandKey)) {
        throw "Browse command is missing for $extension."
    }
    $actualCommand = (Get-Item -LiteralPath $commandKey).GetValue('')
    if ($actualCommand -ne $expectedCommand) {
        throw "Unexpected Browse command for $extension`: $actualCommand"
    }
    $actualDelegate = (Get-ItemProperty -LiteralPath $commandKey `
        -Name DelegateExecute -ErrorAction SilentlyContinue).DelegateExecute
    if ($actualDelegate -ne $expectedDelegate) {
        throw "Unexpected delegated handler for $extension`: $actualDelegate"
    }
    $iconKey = "Registry::HKEY_CURRENT_USER\Software\Classes\" +
        "SystemFileAssociations\$extension\DefaultIcon"
    $iconResource = if ($iconResources.ContainsKey($extension)) {
        $iconResources[$extension]
    } else { 1 }
    $expectedIcon = '"{0}",-{1}' -f `
        (Join-Path $binaryRoot 'ArchiveFolderSettings.exe'), $iconResource
    if (-not (Test-Path -LiteralPath $iconKey) -or
        (Get-Item -LiteralPath $iconKey).GetValue('') -ne $expectedIcon) {
        throw "Archive icon registration is invalid for $extension."
    }
    $handlerKey = "Registry::HKEY_CURRENT_USER\Software\Classes\" +
        "SystemFileAssociations\$extension\ShellEx\IconHandler"
    if (-not (Test-Path -LiteralPath $handlerKey) -or
        (Get-Item -LiteralPath $handlerKey).GetValue('') -ne $iconHandlerClsidText) {
        throw "Archive icon handler is invalid for $extension."
    }
}

$type = [type]::GetTypeFromCLSID($clsid)
if ($null -eq $type) {
    throw 'The registered CLSID could not be resolved by COM.'
}
$instance = $null
try {
    $instance = [Activator]::CreateInstance($type)
    if ($null -eq $instance) {
        throw 'COM returned no ArchiveFolder instance.'
    }
} finally {
    if ($null -ne $instance -and [Runtime.InteropServices.Marshal]::IsComObject($instance)) {
        $null = [Runtime.InteropServices.Marshal]::FinalReleaseComObject($instance)
    }
}
$browseType = [type]::GetTypeFromCLSID([guid]$browseClsidText)
$browseInstance = $null
try {
    $browseInstance = [Activator]::CreateInstance($browseType)
    if ($null -eq $browseInstance) {
        throw 'COM returned no ArchiveFolder browse-command instance.'
    }
} finally {
    if ($null -ne $browseInstance -and [Runtime.InteropServices.Marshal]::IsComObject($browseInstance)) {
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($browseInstance)
    }
}

Write-Host "ArchiveFolder namespace registration is valid: $dll"
