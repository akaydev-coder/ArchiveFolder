[CmdletBinding()]
param(
    [string] $BinaryDirectory,
    [switch] $SkipBuild
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $SkipBuild) {
    & (Join-Path $projectRoot 'scripts\build.ps1') -Configuration Release
}
if ([string]::IsNullOrWhiteSpace($BinaryDirectory)) {
    $BinaryDirectory = Join-Path $projectRoot 'artifacts\Release'
} else {
    $BinaryDirectory = (Resolve-Path -LiteralPath $BinaryDirectory).Path
}

$executable = Join-Path $BinaryDirectory 'ArchiveHost.exe'
$library = Join-Path $BinaryDirectory '7z.dll'
$quotedLibrary = '"' + $library + '"'
$shellTest = Join-Path $BinaryDirectory 'ShellSmokeTest.exe'
$shellLibrary = Join-Path $BinaryDirectory 'ArchiveShell.dll'
$archives = Join-Path $PSScriptRoot 'fixtures\archives'

$null = & (Join-Path $projectRoot 'scripts\register-user.ps1') `
    -ConfirmRegistration -BinaryDirectory $BinaryDirectory -WhatIf 2>&1
$registrationSucceeded = $?
if (-not $registrationSucceeded) {
    throw 'Per-user registration script failed its WhatIf validation.'
}
$null = & (Join-Path $projectRoot 'scripts\unregister-user.ps1') `
    -ConfirmRemoval -WhatIf 2>&1
$unregistrationSucceeded = $?
if (-not $unregistrationSucceeded) {
    throw 'Per-user unregistration script failed its WhatIf validation.'
}

$reportedFormats = (& $executable --formats $library 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0) {
    throw "Backend format discovery failed: $reportedFormats"
}
foreach ($format in @('Iso', 'Udf', 'VHD', 'VHDX', 'VMDK', 'VDI', 'QCOW',
        'Dmg', 'APFS', 'Ext', 'FAT', 'HFS', 'NTFS', 'SquashFS', 'Xar', 'Rpm')) {
    if ($reportedFormats -notmatch "(?m)^sevenzip`t$([regex]::Escape($format))`t") {
        throw "Backend format discovery does not report $format."
    }
}

$null = & $shellTest $shellLibrary 2>&1
if ($LASTEXITCODE -ne 0) {
    throw 'ArchiveShell COM smoke test failed.'
}

function Assert-Listing {
    param(
        [Parameter(Mandatory)] [string] $Archive,
        [Parameter(Mandatory)] [string[]] $Expected
    )
    $output = (& $executable --list $library (Join-Path $archives $Archive) 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0) {
        throw "$Archive failed with exit code $LASTEXITCODE`: $output"
    }
    foreach ($text in $Expected) {
        if (-not $output.Contains($text)) {
            throw "$Archive output does not contain '$text': $output"
        }
    }
}

Assert-Listing 'sample.zip' @('format=zip', 'entries=2', 'hello.txt', 'Deflate')
Assert-Listing 'sample.7z' @('format=7z', 'entries=3', 'LZMA2')
Assert-Listing 'sample-multi.zip' @('format=zip', 'entries=5', 'second.txt', 'zsubdir\nested.txt', 'zsubdir\empty')
Assert-Listing 'sample-bulk.zip' @('format=zip', 'entries=32', 'bulk\file-32.txt')
Assert-Listing 'sample.tar.gz' @('format=gzip -> tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.tgz' @('format=gzip -> tar', 'entries=4', '.\subdir')
Assert-Listing 'sample.tar' @('format=tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.tar.xz' @('format=xz -> tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.txz' @('format=xz -> tar', 'entries=4', '.\subdir')
Assert-Listing 'sample.tar.zst' @('format=zstd -> tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.tzst' @('format=zstd -> tar', 'entries=4', '.\subdir')
Assert-Listing 'sample.tar.bz2' @('format=bzip2 -> tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.tbz2' @('format=bzip2 -> tar', 'entries=4', '.\subdir')
Assert-Listing 'sample.tbz' @('format=bzip2 -> tar', 'entries=4', '.\subdir')
Assert-Listing 'sample.tar.br' @('format=brotli -> tar', 'entries=4', '.\hello.txt')
Assert-Listing 'sample.cpio' @('format=Cpio', 'entries=3', 'zsubdir\nested.txt')
Assert-Listing 'sample.ar' @('format=Ar', 'entries=2', 'hello.txt', 'second.txt')
Assert-Listing 'sample.deb' @('format=Ar', 'entries=2', 'hello.txt', 'second.txt')
Assert-Listing 'sample.cab' @('format=Cab', 'entries=1', 'hello.txt', 'LZX:21')
Assert-Listing 'sample-password-files.zip' @('format=zip', 'entries=2',
    'encrypted', 'yes', 'AES-256', 'hello.txt', 'second.txt')
Assert-Listing 'sample-volume.7z.001' @('format=split volumes -> 7z',
    'entries=6', 'hello.txt', 'zsubdir\nested.txt')
Assert-Listing 'sample-volume.zip.001' @('format=split volumes -> zip',
    'entries=6', 'hello.txt', 'zsubdir\nested.txt')

$ipcRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'ArchiveFolderIpc-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $ipcRoot | Out-Null
$server = $null
$shellServer = $null
$errorServer = $null
$oversizeServer = $null
$streamServers = @()
try {
    $invalidBrotli = Join-Path $ipcRoot 'invalid.tar.br'
    [IO.File]::WriteAllBytes($invalidBrotli, [byte[]](0xCE, 0xFA, 0xED, 0xFE))
    $null = & $executable --list $library $invalidBrotli 2>&1
    if ($LASTEXITCODE -eq 0) {
        throw 'A malformed Brotli stream was accepted unexpectedly.'
    }

    foreach ($validName in @('sample.zip', 'sample.7z', 'sample.tar.gz')) {
        $validPath = Join-Path $archives $validName
        $bytes = [IO.File]::ReadAllBytes($validPath)
        $corruptPath = Join-Path $ipcRoot ("corrupt-$validName")
        [IO.File]::WriteAllBytes($corruptPath,
            $bytes[0..([Math]::Max(0, [int]($bytes.Length / 2) - 1))])
        $null = & $executable --list $library $corruptPath 2>&1
        if ($LASTEXITCODE -eq 0) {
            throw "$validName remained listable after deterministic truncation."
        }
    }

    $missingVolumeRoot = Join-Path $ipcRoot 'missing-volume'
    New-Item -ItemType Directory -Path $missingVolumeRoot | Out-Null
    foreach ($number in @('001', '002', '004')) {
        Copy-Item -LiteralPath (Join-Path $archives "sample-volume.7z.$number") `
            -Destination $missingVolumeRoot
    }
    $null = & $executable --list $library (
        Join-Path $missingVolumeRoot 'sample-volume.7z.001') 2>&1
    if ($LASTEXITCODE -eq 0) {
        throw 'A split 7z archive with a missing middle volume was accepted.'
    }

    $missingZipRoot = Join-Path $ipcRoot 'missing-zip-volume'
    New-Item -ItemType Directory -Path $missingZipRoot | Out-Null
    foreach ($number in @('001', '002', '003', '005', '006', '007',
            '008', '009', '010', '011')) {
        Copy-Item -LiteralPath (Join-Path $archives "sample-volume.zip.$number") `
            -Destination $missingZipRoot
    }
    $null = & $executable --list $library (
        Join-Path $missingZipRoot 'sample-volume.zip.001') 2>&1
    if ($LASTEXITCODE -eq 0) {
        throw 'A split ZIP archive with a missing middle volume was accepted.'
    }

    $volumeExtract = Join-Path $ipcRoot 'volume-hello.txt'
    $volumeOutput = (& $executable --extract $library (
        Join-Path $archives 'sample-volume.7z.001') 'hello.txt' `
        $volumeExtract 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $volumeExtract) -or
        (Get-Content -LiteralPath $volumeExtract -Raw) -ne
            (Get-Content -LiteralPath (
                Join-Path $PSScriptRoot 'fixtures\source\hello.txt') -Raw)) {
        throw "Split-volume extraction failed: $volumeOutput"
    }

    $zipVolumeExtract = Join-Path $ipcRoot 'zip-volume-hello.txt'
    $zipVolumeOutput = (& $executable --extract $library (
        Join-Path $archives 'sample-volume.zip.001') 'hello.txt' `
        $zipVolumeExtract 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        (Get-Content -LiteralPath $zipVolumeExtract -Raw) -ne
            (Get-Content -LiteralPath (
                Join-Path $PSScriptRoot 'fixtures\source\hello.txt') -Raw)) {
        throw "Split ZIP extraction failed: $zipVolumeOutput"
    }

    $batchDirectory = Join-Path $ipcRoot 'batch'
    New-Item -ItemType Directory -Path $batchDirectory | Out-Null
    $batchArguments = @(
        '--extract-many', $library, (Join-Path $archives 'sample-bulk.zip'))
    for ($index = 1; $index -le 32; $index++) {
        $batchArguments += ('bulk\file-{0:D2}.txt' -f $index)
        $batchArguments += (Join-Path $batchDirectory ('file-{0:D2}.txt' -f $index))
    }
    $batchOutput = (& $executable @batchArguments 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $batchOutput.Contains('batch-extracted=32') -or
        (Get-ChildItem -LiteralPath $batchDirectory -File).Count -ne 32) {
        throw "Bounded 32-file host batch failed: $batchOutput"
    }

    $rollbackDirectory = Join-Path $ipcRoot 'rollback'
    New-Item -ItemType Directory -Path $rollbackDirectory | Out-Null
    $rollbackFirst = Join-Path $rollbackDirectory 'first.txt'
    $rollbackMissing = Join-Path $rollbackDirectory 'missing.txt'
    $null = & $executable --extract-many $library (
        Join-Path $archives 'sample.zip') 'hello.txt' $rollbackFirst `
        'missing.txt' $rollbackMissing 2>&1
    if ($LASTEXITCODE -eq 0 -or (Test-Path -LiteralPath $rollbackFirst) -or
        (Test-Path -LiteralPath $rollbackMissing)) {
        throw 'Failed host batch did not roll back all committed outputs.'
    }

    $token = [guid]::NewGuid().ToString('N')
    $serverOut = Join-Path $ipcRoot 'valid.out'
    $serverError = Join-Path $ipcRoot 'valid.err'
    $server = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $token) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput $serverOut -RedirectStandardError $serverError
    $ipcOutput = (& $executable --ipc-list $token (
        Join-Path $archives 'sample.tar.gz') 2>&1) -join "`n"
    $ipcExit = $LASTEXITCODE
    if (-not $server.WaitForExit(10000)) {
        Stop-Process -Id $server.Id -Force
        throw 'IPC server did not terminate after a valid request.'
    }
    if ($ipcExit -ne 0 -or $server.ExitCode -ne 0 -or
        -not $ipcOutput.Contains('format=gzip -> tar') -or
        -not $ipcOutput.Contains('entries=4')) {
        throw "Valid IPC listing failed: $ipcOutput"
    }

    $sessionToken = [guid]::NewGuid().ToString('N')
    $sessionRoot = Join-Path $ipcRoot 'reusable-session'
    New-Item -ItemType Directory -Path $sessionRoot | Out-Null
    $sessionServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-session', $quotedLibrary, $sessionToken) -PassThru `
        -WindowStyle Hidden -RedirectStandardOutput (
            Join-Path $ipcRoot 'session.out') -RedirectStandardError (
            Join-Path $ipcRoot 'session.err')
    $sessionOutput = (& $executable --ipc-session-extract $sessionToken (
        Join-Path $archives 'sample.7z') 'hello.txt' (
        Join-Path $sessionRoot 'hello.txt') 'subdir\unicode-äöü.txt' (
        Join-Path $sessionRoot 'unicode.txt') 2>&1) -join "`n"
    $sessionExit = $LASTEXITCODE
    if (-not $sessionServer.WaitForExit(10000)) {
        Stop-Process -Id $sessionServer.Id -Force
        throw 'Reusable IPC server did not terminate after client disconnect.'
    }
    if ($sessionExit -ne 0 -or $sessionServer.ExitCode -ne 0 -or
        -not $sessionOutput.Contains('session-extracted=2') -or
        (Get-ChildItem -LiteralPath $sessionRoot -File).Count -ne 2) {
        throw "Reusable IPC extraction failed: $sessionOutput"
    }

    # Explorer's initial namespace activation must never display credential UI.
    # Header-encrypted 7z archives instead return a stable status that the shell
    # turns into an explicit Unlock action.
    $passwordToken = [guid]::NewGuid().ToString('N')
    $passwordServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $passwordToken) -PassThru `
        -WindowStyle Hidden -RedirectStandardOutput (
            Join-Path $ipcRoot 'password-noninteractive.out') `
        -RedirectStandardError (
            Join-Path $ipcRoot 'password-noninteractive.err')
    $passwordOutput = (& $executable --ipc-list $passwordToken (
        Join-Path $archives 'sample-password-files.7z') 2>&1) -join "`n"
    $passwordExit = $LASTEXITCODE
    if (-not $passwordServer.WaitForExit(10000)) {
        Stop-Process -Id $passwordServer.Id -Force
        throw 'Noninteractive encrypted-archive listing did not terminate.'
    }
    if ($passwordExit -eq 0 -or $passwordServer.ExitCode -eq 0 -or
        -not $passwordOutput.Contains('password required')) {
        throw "Encrypted listing did not publish password-required status: $passwordOutput"
    }

    $volumePasswordToken = [guid]::NewGuid().ToString('N')
    $volumePasswordServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $volumePasswordToken) -PassThru `
        -WindowStyle Hidden -RedirectStandardOutput (
            Join-Path $ipcRoot 'volume-password.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'volume-password.err')
    $volumePasswordOutput = (& $executable --ipc-list $volumePasswordToken (
        Join-Path $archives 'sample-volume-password.7z.001') 2>&1) -join "`n"
    $volumePasswordExit = $LASTEXITCODE
    if (-not $volumePasswordServer.WaitForExit(10000)) {
        Stop-Process -Id $volumePasswordServer.Id -Force
        throw 'Encrypted split-volume listing did not terminate.'
    }
    if ($volumePasswordExit -eq 0 -or $volumePasswordServer.ExitCode -eq 0 -or
        -not $volumePasswordOutput.Contains('password required')) {
        throw "Encrypted split archive bypassed explicit unlock: $volumePasswordOutput"
    }

    $shellToken = [guid]::NewGuid().ToString('N')
    $shellServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $shellToken) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $ipcRoot 'shell.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'shell.err')
    $shellOutput = (& $shellTest $shellLibrary --ipc $shellToken (
        Join-Path $archives 'sample.7z') 42 5000 2>&1) -join "`n"
    $shellExit = $LASTEXITCODE
    if (-not $shellServer.WaitForExit(10000)) {
        Stop-Process -Id $shellServer.Id -Force
        throw 'IPC-backed shell host did not terminate.'
    }
    if ($shellExit -ne 0 -or $shellServer.ExitCode -ne 0 -or
        -not $shellOutput.Contains('IPC COM smoke test passed')) {
        throw "IPC-backed shell smoke test failed: $shellOutput"
    }

    $timeoutToken = [guid]::NewGuid().ToString('N')
    $timeoutOutput = (& $shellTest $shellLibrary --expect-timeout $timeoutToken (
        Join-Path $archives 'sample.7z') 200 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $timeoutOutput.Contains('timeout smoke test passed')) {
        throw "IPC shell timeout test failed: $timeoutOutput"
    }

    $launcherOutput = (& $shellTest $shellLibrary --launch $executable $library (
        Join-Path $archives 'sample.7z') 5000 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $launcherOutput.Contains('launcher COM smoke test passed')) {
        throw "Controlled host launcher smoke test failed: $launcherOutput"
    }

    $asyncOutput = (& $shellTest $shellLibrary --async $executable $library (
        Join-Path $archives 'sample-multi.zip') 5000 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $asyncOutput.Contains('async activation smoke test passed')) {
        throw "Asynchronous shell activation test failed: $asyncOutput"
    }

    $tarAsyncOutput = (& $shellTest $shellLibrary --async-basic $executable `
        $library (Join-Path $archives 'sample.tar.gz') 5000 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $tarAsyncOutput.Contains('async activation smoke test passed')) {
        throw "Layered tar.gz shell activation test failed: $tarAsyncOutput"
    }
    foreach ($layeredArchive in @('sample.tar.xz', 'sample.tar.zst',
            'sample.tar.bz2', 'sample.tar.br')) {
        $layeredAsyncOutput = (& $shellTest $shellLibrary --async-basic `
            $executable $library (Join-Path $archives $layeredArchive) 5000 `
            2>&1) -join "`n"
        if ($LASTEXITCODE -ne 0 -or
            -not $layeredAsyncOutput.Contains(
                'async activation smoke test passed')) {
            throw "$layeredArchive shell activation test failed: $layeredAsyncOutput"
        }
    }

    $launcherFailureOutput = (& $shellTest $shellLibrary `
        --expect-launch-failure $executable $library (
        Join-Path $PSScriptRoot 'fixtures\source\hello.txt') 5000 2>&1) -join "`n"
    if ($LASTEXITCODE -ne 0 -or
        -not $launcherFailureOutput.Contains('launcher failure smoke test passed')) {
        throw "Controlled host launcher failure test failed: $launcherFailureOutput"
    }

    $ipcExpectedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath (
        Join-Path $PSScriptRoot 'fixtures\source\hello.txt')).Hash
    foreach ($archiveName in @('sample.zip', 'sample.7z', 'sample.tar.gz',
            'sample.tar.xz', 'sample.tar.zst', 'sample.tar.bz2',
            'sample.tar.br', 'sample.cpio', 'sample.ar', 'sample.deb',
            'sample.cab')) {
        $streamToken = [guid]::NewGuid().ToString('N')
        $streamServer = Start-Process -FilePath $executable -ArgumentList @(
            '--serve-once', $quotedLibrary, $streamToken) -PassThru -WindowStyle Hidden `
            -RedirectStandardOutput (Join-Path $ipcRoot "$archiveName.out") `
            -RedirectStandardError (Join-Path $ipcRoot "$archiveName.err")
        $streamServers += $streamServer
        $streamDestination = Join-Path $ipcRoot "$archiveName.txt"
        $null = & $executable --ipc-extract $streamToken (
            Join-Path $archives $archiveName) 'hello.txt' $streamDestination 2>&1
        $streamClientExit = $LASTEXITCODE
        if (-not $streamServer.WaitForExit(10000)) {
            Stop-Process -Id $streamServer.Id -Force
            throw "$archiveName IPC stream server timed out."
        }
        $streamHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $streamDestination).Hash
        if ($streamClientExit -ne 0 -or $streamServer.ExitCode -ne 0 -or
            $streamHash -ne $ipcExpectedHash) {
            throw "$archiveName IPC stream returned incorrect data."
        }
    }

    $largeSource = Join-Path $ipcRoot 'large-source.bin'
    $largeBytes = [byte[]]::new(200000)
    [Random]::new(12345).NextBytes($largeBytes)
    [IO.File]::WriteAllBytes($largeSource, $largeBytes)
    $largeArchive = Join-Path $ipcRoot 'large.zip'
    Compress-Archive -LiteralPath $largeSource -DestinationPath $largeArchive
    $largeToken = [guid]::NewGuid().ToString('N')
    $largeServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $largeToken) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $ipcRoot 'large.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'large.err')
    $streamServers += $largeServer
    $largeDestination = Join-Path $ipcRoot 'large-result.bin'
    $null = & $executable --ipc-extract $largeToken $largeArchive `
        'large-source.bin' $largeDestination 2>&1
    $largeClientExit = $LASTEXITCODE
    if (-not $largeServer.WaitForExit(10000)) {
        Stop-Process -Id $largeServer.Id -Force
        throw 'Multi-chunk IPC stream server timed out.'
    }
    if ($largeClientExit -ne 0 -or $largeServer.ExitCode -ne 0 -or
        (Get-FileHash $largeSource).Hash -ne (Get-FileHash $largeDestination).Hash) {
        throw 'Multi-chunk IPC stream returned incorrect data.'
    }

    $missingToken = [guid]::NewGuid().ToString('N')
    $missingServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $missingToken) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $ipcRoot 'missing-stream.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'missing-stream.err')
    $streamServers += $missingServer
    $missingDestination = Join-Path $ipcRoot 'must-not-exist.txt'
    $null = & $executable --ipc-extract $missingToken (
        Join-Path $archives 'sample.zip') 'missing.txt' $missingDestination 2>&1
    $missingClientExit = $LASTEXITCODE
    if (-not $missingServer.WaitForExit(10000)) {
        Stop-Process -Id $missingServer.Id -Force
        throw 'Missing-entry IPC stream server timed out.'
    }
    if ($missingClientExit -eq 0 -or $missingServer.ExitCode -eq 0 -or
        (Test-Path -LiteralPath $missingDestination)) {
        throw 'Failed IPC stream left an output file or reported success.'
    }

    $errorToken = [guid]::NewGuid().ToString('N')
    $errorServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $errorToken) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $ipcRoot 'error.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'error.err')
    $null = & $executable --ipc-list $errorToken (
        Join-Path $ipcRoot 'corrupt-sample.zip') 2>&1
    $errorClientExit = $LASTEXITCODE
    if (-not $errorServer.WaitForExit(10000)) {
        Stop-Process -Id $errorServer.Id -Force
        throw 'IPC server did not terminate after an error response.'
    }
    if ($errorClientExit -eq 0 -or $errorServer.ExitCode -eq 0) {
        throw 'IPC server error was not propagated to the client.'
    }

    $oversizeToken = [guid]::NewGuid().ToString('N')
    $oversizeServer = Start-Process -FilePath $executable -ArgumentList @(
        '--serve-once', $quotedLibrary, $oversizeToken) -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $ipcRoot 'oversize.out') `
        -RedirectStandardError (Join-Path $ipcRoot 'oversize.err')
    $pipe = [IO.Pipes.NamedPipeClientStream]::new(
        '.', "ArchiveFolder.$oversizeToken", [IO.Pipes.PipeDirection]::InOut)
    try {
        $pipe.Connect(5000)
        $writer = [IO.BinaryWriter]::new($pipe)
        $writer.Write([uint32]0x50494641)
        $writer.Write([uint16]1)
        $writer.Write([uint16]1)
        $writer.Write([uint64]1)
        $writer.Write([uint32]((8MB) + 1))
        $writer.Flush()
    } finally {
        $pipe.Dispose()
    }
    if (-not $oversizeServer.WaitForExit(10000)) {
        Stop-Process -Id $oversizeServer.Id -Force
        throw 'IPC server did not reject an oversized frame.'
    }
    if ($oversizeServer.ExitCode -eq 0) {
        throw 'IPC server accepted an oversized frame.'
    }
} finally {
    foreach ($serverProcess in @($server, $shellServer, $errorServer, $oversizeServer) +
        $streamServers) {
        if ($null -ne $serverProcess -and -not $serverProcess.HasExited) {
            Stop-Process -Id $serverProcess.Id -Force
        }
    }
    Remove-Item -LiteralPath $ipcRoot -Recurse -Force
}

$expectedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath (
    Join-Path $PSScriptRoot 'fixtures\source\hello.txt')).Hash
$extractRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'ArchiveFolder-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $extractRoot | Out-Null
try {
    foreach ($archiveName in @('sample.zip', 'sample.7z', 'sample.tar.gz')) {
        $destination = Join-Path $extractRoot "$archiveName.txt"
        $null = & $executable --extract $library (
            Join-Path $archives $archiveName) 'hello.txt' $destination 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw "$archiveName entry extraction failed with exit code $LASTEXITCODE."
        }
        $actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $destination).Hash
        if ($actualHash -ne $expectedHash) {
            throw "$archiveName extracted bytes differ from the source fixture."
        }
    }

    $unicodeDestination = Join-Path $extractRoot 'unicode.txt'
    $unicodeEntry = 'subdir\unicode-äöü.txt'
    $null = & $executable --extract $library (
        Join-Path $archives 'sample.7z') $unicodeEntry $unicodeDestination 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw 'Unicode entry extraction failed.'
    }
    $unicodeExpected = (Get-FileHash -Algorithm SHA256 -LiteralPath (
        Join-Path $PSScriptRoot 'fixtures\source\subdir\unicode-äöü.txt')).Hash
    $unicodeActual = (Get-FileHash -Algorithm SHA256 -LiteralPath $unicodeDestination).Hash
    if ($unicodeActual -ne $unicodeExpected) {
        throw 'Unicode entry extraction returned different bytes.'
    }

    $existing = Join-Path $extractRoot 'sample.zip.txt'
    $null = & $executable --extract $library (
        Join-Path $archives 'sample.zip') 'hello.txt' $existing 2>&1
    if ($LASTEXITCODE -eq 0) {
        throw 'An existing destination file was overwritten.'
    }

    $missing = Join-Path $extractRoot 'missing.txt'
    $null = & $executable --extract $library (
        Join-Path $archives 'sample.zip') 'missing.txt' $missing 2>&1
    if ($LASTEXITCODE -eq 0 -or (Test-Path -LiteralPath $missing)) {
        throw 'A missing entry produced an output file.'
    }

    $staging = Get-ChildItem -LiteralPath $extractRoot -Filter '.archivefolder-*.tmp'
    if ($staging) {
        throw 'An extraction staging file was left behind.'
    }
} finally {
    Remove-Item -LiteralPath $extractRoot -Recurse -Force
}

$invalid = Join-Path $PSScriptRoot 'fixtures\source\hello.txt'
$null = & $executable --list $library $invalid 2>&1
if ($LASTEXITCODE -eq 0) {
    throw 'A non-archive input was accepted.'
}

Write-Host 'ArchiveFolder integration tests passed.'
