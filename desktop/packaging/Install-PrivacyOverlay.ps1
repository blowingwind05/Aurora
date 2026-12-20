# Embedded in the installer and uninstaller. Only the installer can supply a payload.
param(
    [Parameter(Mandatory)][ValidateSet('Prepare', 'Probe', 'Install', 'Remove')][string] $Mode,
    [ValidateSet('Application', 'AddOn')][string] $Scope = 'Application',
    [string] $PayloadDirectory,
    [ValidatePattern('^[0-9A-F]{64}$')][string] $PayloadHash
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PSModuleAutoLoadingPreference = 'None'
$env:PSModulePath = [IO.Path]::Combine($PSHOME, 'Modules')

$administrators = 'S-1-5-32-544'
$system = 'S-1-5-18'
$trustedOwners = @($administrators, $system, 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
$privateAcl = 'O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'
$publicAcl = "$privateAcl(A;OICI;GRGX;;;BU)"
$privateFileAcl = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)'
$programFiles = [Environment]::GetFolderPath([Environment+SpecialFolder]::ProgramFiles)
$container = [IO.Path]::Combine($programFiles,'Aurora')
$applicationDirectory = [IO.Path]::Combine($container, 'Privacy')
$addOnDirectory = [IO.Path]::Combine($container, 'Privacy Add-on')
$legacyApp = [IO.Path]::Combine($programFiles,'Aurora Privacy')
$legacyAddOn = [IO.Path]::Combine($programFiles,'Aurora Privacy Add-on')
$legacyInstaller = [IO.Path]::Combine($programFiles,'Aurora Installer')
$helperName = 'AuroraPrivacyOverlay.exe'
$recordPattern = '^signer-([0-9A-F]{40})\.txt$'
$stagePattern = '^\.stage-([0-9a-f]{32})$'
$subjectPrefix = if ($Scope -eq 'AddOn') { 'CN=Aurora Privacy Add-on ' } else { 'CN=Aurora Privacy Overlay ' }
$keyPrefix = if ($Scope -eq 'AddOn') { 'Aurora-Privacy-AddOn-' } else { 'Aurora-Privacy-Overlay-' }
$codeSigningOid = '1.3.6.1.5.5.7.3.3'
$keyProvider = [Security.Cryptography.CngProvider]::MicrosoftSoftwareKeyStorageProvider
$machineKey = [Security.Cryptography.CngKeyOpenOptions]::MachineKey

function Get-PlainPath([string] $Path, [bool] $Directory) {
    try { $attributes = [IO.File]::GetAttributes($Path) }
    catch [IO.FileNotFoundException], [IO.DirectoryNotFoundException] { return $false }
    if (([int]$attributes -band [int][IO.FileAttributes]::ReparsePoint) -ne 0 -or
        (([int]$attributes -band [int][IO.FileAttributes]::Directory) -ne 0) -ne $Directory) {
        throw "Unexpected file type at $Path."
    }
    return $true
}

function Assert-ProtectedPath([string] $Path, [bool] $Directory, [bool] $Ancestor = $false) {
    $sections = [Security.AccessControl.AccessControlSections]'Access, Owner'
    $acl = if ($Directory) { [IO.Directory]::GetAccessControl($Path, $sections) }
           else { [IO.File]::GetAccessControl($Path, $sections) }
    $descriptor = [Security.AccessControl.RawSecurityDescriptor]::new($acl.GetSecurityDescriptorBinaryForm(), 0)
    if ($descriptor.Owner.Value -notin $trustedOwners -or $null -eq $descriptor.DiscretionaryAcl) {
        throw "Unexpected owner or missing access restrictions at $Path."
    }
    # Ancestors can allow creation of siblings, but only trusted principals can replace a descendant.
    $writeMask = if (!$Ancestor) { 0x500D0156 }
                 elseif ($Path -eq [IO.Path]::GetPathRoot($Path)) { 0x500C0040 }
                 else { 0x500D0040 }
    foreach ($ace in $descriptor.DiscretionaryAcl) {
        if ($Directory -and
            ([int]$ace.AceFlags -band [int][Security.AccessControl.AceFlags]::InheritOnly) -ne 0) { continue }
        if ($ace -isnot [Security.AccessControl.CommonAce] -or $ace.IsCallback) {
            throw "Unsupported access rule at $Path."
        }
        if ($ace.AceQualifier -eq 'AccessAllowed' -and $ace.SecurityIdentifier.Value -notin $trustedOwners -and
            ($ace.AccessMask -band $writeMask)) {
            throw "Unprivileged write access at $Path."
        }
    }
}

function Assert-ProgramFiles {
    $root = [IO.Path]::GetPathRoot($programFiles)
    if ($programFiles -notmatch '^[A-Za-z]:\\[^:]+$' -or [IO.DriveInfo]::new($root).DriveType -ne 'Fixed') {
        throw 'Program Files must be on a local fixed drive.'
    }
    for ($path = $programFiles; $path; $path = [IO.Path]::GetDirectoryName($path)) {
        if (-not (Get-PlainPath $path $true)) { throw "Missing directory $path." }
        Assert-ProtectedPath $path $true ($path -ne $programFiles)
    }
}

function New-ProtectedDirectory([string] $Path, [string] $Descriptor) {
    $security = [Security.AccessControl.DirectorySecurity]::new()
    $security.SetSecurityDescriptorSddlForm($Descriptor)
    [void][IO.Directory]::CreateDirectory($Path, $security)
    if (-not (Get-PlainPath $Path $true)) { throw "Could not create $Path." }
    Assert-ProtectedPath $Path $true
}

function Set-ProtectedFile([string] $Path, [string] $Descriptor) {
    $security = [Security.AccessControl.FileSecurity]::new()
    $security.SetSecurityDescriptorSddlForm($Descriptor)
    [IO.File]::SetAccessControl($Path, $security)
    Assert-ProtectedPath $Path $false
}

function Get-Digest([byte[]] $Bytes) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($Bytes)).Replace('-', '') }
    finally { $sha.Dispose() }
}

function Get-FileDigest([string] $Path) {
    $stream = [IO.File]::OpenRead($Path)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
    finally { $sha.Dispose(); $stream.Dispose() }
}

function Read-Payload {
    $path = [IO.Path]::Combine($PayloadDirectory, $helperName)
    if ([IO.Path]::GetFileName($PayloadDirectory.TrimEnd('\')) -notmatch '^is-[a-z0-9]+\.tmp$' -or
        $PayloadDirectory -notmatch '^[A-Za-z]:\\[^:]+$' -or -not (Get-PlainPath $path $false)) {
        throw 'The fixed installer payload is missing or its path is unsafe.'
    }
    # A redirected or changing extraction directory cannot change the bytes that are signed.
    $inputFile = [IO.File]::OpenRead($path)
    try {
        if ($inputFile.Length -lt 64 -or $inputFile.Length -gt 16MB) { throw 'Invalid overlay payload size.' }
        $reader = [IO.BinaryReader]::new($inputFile)
        $bytes = $reader.ReadBytes([int]$inputFile.Length)
    } finally { $inputFile.Dispose() }
    if ((Get-Digest $bytes) -cne $PayloadHash) { throw 'The overlay payload failed SHA-256 verification.' }
    $pe = [BitConverter]::ToInt32($bytes, 0x3c)
    if ($pe -lt 64 -or $pe -gt $bytes.Length - 26 -or [BitConverter]::ToUInt16($bytes, 0) -ne 0x5a4d -or
        [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or [BitConverter]::ToUInt16($bytes, $pe + 4) -ne 0x8664 -or
        [BitConverter]::ToUInt16($bytes, $pe + 24) -ne 0x20b) {
        throw 'The overlay payload is not a native x64 executable.'
    }
    return ,$bytes
}

function Test-Signer($Certificate) {
    if ($Certificate.Subject -cnotmatch "^$subjectPrefix[0-9a-f]{32}$" -or
        $Certificate.Issuer -cne $Certificate.Subject) { return $false }
    $constraints = $Certificate.Extensions['2.5.29.19']
    $usage = $Certificate.Extensions['2.5.29.15']
    $purposes = $Certificate.Extensions['2.5.29.37']
    return $null -ne $constraints -and $constraints.Critical -and -not $constraints.CertificateAuthority -and
        $null -ne $usage -and $usage.KeyUsages -eq 'DigitalSignature' -and
        $null -ne $purposes -and $purposes.EnhancedKeyUsages.Count -eq 1 -and
        $purposes.EnhancedKeyUsages[0].Value -eq $codeSigningOid
}

function Read-SignerRecords {
    foreach ($path in [IO.Directory]::EnumerateFiles($directory, 'signer-*.txt')) {
        if ([IO.Path]::GetFileName($path) -cnotmatch $recordPattern) { continue }
        $thumbprint = $Matches[1]
        if (-not (Get-PlainPath $path $false)) { throw "Missing signer record at $path." }
        Assert-ProtectedPath $path $false
        if ([IO.FileInfo]::new($path).Length -gt 8192) { throw "Invalid signer record at $path." }
        $lines = [IO.File]::ReadAllLines($path)
        if ($lines.Length -ne 3 -or $lines[0] -cnotmatch '^[0-9A-F]{64}$' -or
            $lines[1] -cnotmatch '^[0-9A-F]{64}$') { throw "Invalid signer record at $path." }
        $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new([Convert]::FromBase64String($lines[2]))
        if ($cert.Thumbprint -cne $thumbprint -or $cert.HasPrivateKey -or -not (Test-Signer $cert)) {
            $cert.Dispose()
            throw "Unrecognized signer certificate at $path."
        }
        [pscustomobject]@{ Path = $path; Certificate = $cert; PayloadHash = $lines[0]; SignedHash = $lines[1] }
    }
}

function Open-MachineStore([string] $Name, [bool] $Writable) {
    $store = [Security.Cryptography.X509Certificates.X509Store]::new($Name, 'LocalMachine')
    $access = if ($Writable) { 'ReadWrite, OpenExistingOnly' } else { 'ReadOnly, OpenExistingOnly' }
    $store.Open([Security.Cryptography.X509Certificates.OpenFlags]$access)
    return $store
}

function Find-Certificate($Store, $Certificate) {
    $matchesByHash = $Store.Certificates.Find('FindByThumbprint', $Certificate.Thumbprint, $false)
    foreach ($match in $matchesByHash) {
        if ([Convert]::ToBase64String($match.RawData) -cne [Convert]::ToBase64String($Certificate.RawData) -or
            $match.HasPrivateKey) { throw 'Unexpected certificate at the recorded thumbprint.' }
        $match
    }
}

function Remove-SignerRecord($Root, $Record) {
    foreach ($match in @(Find-Certificate $Root $Record.Certificate)) {
        try { $Root.Remove($match) } finally { $match.Dispose() }
    }
    if (@(Find-Certificate $Root $Record.Certificate).Count) { throw 'Windows retained the recorded signer certificate.' }
    [IO.File]::Delete($Record.Path)
}

function Clear-SigningKey([string] $Id) {
    $name = "$keyPrefix$Id"
    if ([Security.Cryptography.CngKey]::Exists($name, $keyProvider, $machineKey)) {
        $key = [Security.Cryptography.CngKey]::Open($name, $keyProvider, $machineKey)
        try { $key.Delete() } finally { $key.Dispose() }
    }
    $my = Open-MachineStore 'My' $true
    try {
        foreach ($cert in $my.Certificates.Find('FindBySubjectDistinguishedName', "$subjectPrefix$Id", $false)) {
            try { if (Test-Signer $cert) { $my.Remove($cert) } } finally { $cert.Dispose() }
        }
    } finally { $my.Dispose() }
}

function Clear-Stage([string] $Stage, [string] $Id) {
    Clear-SigningKey $Id
    foreach ($name in @($helperName, 'previous.exe', 'signer.txt')) {
        $path = [IO.Path]::Combine($Stage, $name)
        if (Get-PlainPath $path $false) { [IO.File]::Delete($path) }
    }
    [IO.Directory]::Delete($Stage, $false)
}

function Publish-Overlay([byte[]] $Bytes, $Root, $Prior) {
    $id = [Guid]::NewGuid().ToString('N')
    $stage = [IO.Path]::Combine($directory, ".stage-$id")
    New-ProtectedDirectory $stage $privateAcl
    $image = [IO.Path]::Combine($stage, $helperName)
    $backup = [IO.Path]::Combine($stage, 'previous.exe')
    $record = $null
    $committed = $false
    $restorePending = $false
    try {
        $file = [IO.File]::Open($image, 'CreateNew', 'Write', 'None')
        try { $file.Write($Bytes, 0, $Bytes.Length) } finally { $file.Dispose() }

        $purposes = [Security.Cryptography.OidCollection]::new()
        [void]$purposes.Add([Security.Cryptography.Oid]::new($codeSigningOid))
        $keyAcl = [Security.AccessControl.FileSecurity]::new()
        $keyAcl.SetSecurityDescriptorSddlForm($privateFileAcl)
        $certificateArgs = @{
            Type = 'Custom'
            Subject = "$subjectPrefix$id"
            FriendlyName = 'Aurora Privacy Overlay'
            CertStoreLocation = 'Cert:\LocalMachine\My'
            Provider = $keyProvider.Provider
            Container = "$keyPrefix$id"
            SecurityDescriptor = $keyAcl
            KeyAlgorithm = 'RSA'
            KeyLength = 3072
            KeyExportPolicy = 'NonExportable'
            KeyUsage = 'DigitalSignature'
            KeyUsageProperty = 'Sign'
            HashAlgorithm = 'SHA256'
            NotAfter = [DateTime]::Now.AddYears(2)
            Extension = @(
                [Security.Cryptography.X509Certificates.X509BasicConstraintsExtension]::new($false, $false, 0, $true)
                [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($purposes, $true)
            )
        }
        Microsoft.PowerShell.Core\Import-Module "$PSHOME\Modules\PKI\pki.psd1"
        $certificate = New-SelfSignedCertificate @certificateArgs
        try {
            if (-not (Test-Signer $certificate) -or -not $certificate.HasPrivateKey) {
                throw 'Windows generated an unexpected signing certificate.'
            }
            $public = [Security.Cryptography.X509Certificates.X509Certificate2]::new($certificate.RawData)
            try {
                # Verification follows below, after deleting the private key and adding public trust.
                $null = Set-AuthenticodeSignature -LiteralPath $image -Certificate $certificate `
                    -HashAlgorithm SHA256 -IncludeChain Signer
            } finally { $certificate.Dispose() }
        } finally {
            Clear-SigningKey $id
        }

        if (@(Find-Certificate $Root $public).Count) { throw 'The new signer is already present in the trust store.' }
        $recordPath = [IO.Path]::Combine($directory, "signer-$($public.Thumbprint).txt")
        $tempRecord = [IO.Path]::Combine($stage, 'signer.txt')
        $signedHash = Get-FileDigest $image
        [IO.File]::WriteAllLines($tempRecord, [string[]]@($PayloadHash, $signedHash, [Convert]::ToBase64String($public.RawData)))
        Set-ProtectedFile $tempRecord $privateFileAcl
        [IO.File]::Move($tempRecord, $recordPath)
        $record = [pscustomobject]@{ Path = $recordPath; Certificate = $public }
        $Root.Add($public)
        $signature = Get-AuthenticodeSignature -LiteralPath $image
        if ($signature.Status -ne 'Valid' -or $signature.SignatureType -ne 'Authenticode' -or
            $signature.SignerCertificate.Thumbprint -cne $public.Thumbprint) {
            throw "Windows rejected the overlay signature ($($signature.Status))."
        }

        Set-ProtectedFile $image "$privateFileAcl(A;;GRGX;;;BU)"
        if ($null -ne $Prior) {
            $restorePending = $true
            [IO.File]::Replace($image, $helper, $backup, $false)
        } else {
            [IO.File]::Move($image, $helper)
        }
        $committed = $true
        return $recordPath
    } finally {
        try {
            if (-not $committed) {
                try {
                    if ($restorePending -and (Get-PlainPath $backup $false)) {
                        if (-not (Get-PlainPath $helper $false)) {
                            [IO.File]::Move($backup, $helper)
                        } elseif ((Get-FileDigest $helper) -ceq $signedHash) {
                            [IO.File]::Replace($backup, $helper, [NullString]::Value, $false)
                        }
                    }
                    $restorePending = $false
                } finally {
                    if ($null -ne $record) { Remove-SignerRecord $Root $record }
                }
            }
        } finally {
            if ($committed -or -not $restorePending) { Clear-Stage $stage $id }
            if ($null -ne $record) { $record.Certificate.Dispose() }
        }
    }
}

function Protect-InstallationDirectory([string] $Path) {
    if ($Path -notmatch '^[A-Za-z]:\\[^:%"]+$' -or [IO.Path]::GetFullPath($Path) -ne $Path -or
        $Path -match '[. ](\\|$)' -or [IO.DriveInfo]::new([IO.Path]::GetPathRoot($Path)).DriveType -ne 'Fixed') {
        throw 'Choose a local fixed drive for Aurora.'
    }
    $missing = [Collections.Generic.Stack[string]]::new()
    for ($part = $Path; $part; $part = [IO.Path]::GetDirectoryName($part)) {
        if (Get-PlainPath $part $true) { Assert-ProtectedPath $part $true ($part -ne $Path) }
        else { $missing.Push($part) }
    }
    while ($missing.Count) { New-ProtectedDirectory $missing.Pop() $publicAcl }
}

function Prepare-Uninstaller {
    $appPath = [IO.Path]::GetFullPath($env:AURORA_PRIVACY_SETUP_APP).TrimEnd('\')
    if ($Scope -eq 'AddOn') {
        if ($appPath -ne $addOnDirectory) { throw 'The privacy add-on requires its fixed Program Files directory.' }
        $uninstaller = $addOnDirectory
    } else {
        foreach ($reserved in @($legacyInstaller, $legacyApp, $legacyAddOn, $applicationDirectory, $addOnDirectory)) {
            if ($appPath -eq $reserved -or $appPath.StartsWith("$reserved\", [StringComparison]::OrdinalIgnoreCase)) {
                throw 'Choose a directory outside the protected installer and overlay directories.'
            }
        }
        $uninstaller = [IO.Path]::Combine($appPath, 'Installer')
        Protect-InstallationDirectory $appPath
    }
    Protect-InstallationDirectory $uninstaller
    foreach ($file in [IO.Directory]::EnumerateFileSystemEntries($uninstaller, 'unins*')) {
        if (-not (Get-PlainPath $file $false)) { throw "Missing uninstaller file at $file." }
        Assert-ProtectedPath $file $false
    }
    # Let Inno append to its own log after the location changes. Never run the
    # previous uninstaller, which would revoke the host profile during upgrade.
    $old = $env:AURORA_PREVIOUS_UNINSTALLER
    if (!$old -or ![IO.File]::Exists($old)) { return 0 }
    $parent = [IO.Path]::GetDirectoryName($old)
    if ($parent -eq $uninstaller) { return 0 }
    if ([IO.Path]::GetFileName($old) -notmatch '^unins[0-9]{3}\.exe$') { return 0 }
    if ($Scope -eq 'AddOn') {
        if ($parent -ne $legacyAddOn) { return 0 }
    } elseif ($parent -ne $legacyInstaller -and [IO.Path]::GetFileName($parent) -ne 'Installer') {
        return 0
    }
    Protect-InstallationDirectory $parent
    foreach ($ext in @('.dat','.msg','.exe')) {
        $from = [IO.Path]::ChangeExtension($old,$ext)
        if (-not (Get-PlainPath $from $false)) {
            if ($ext -eq '.msg') { continue }
            throw 'Missing previous Aurora uninstall log.'
        }
        Assert-ProtectedPath $from $false
        $to = [IO.Path]::Combine($uninstaller,[IO.Path]::GetFileName($from))
        if (Get-PlainPath $to $false) {
            if ((Get-FileDigest $from) -ne (Get-FileDigest $to)) { throw 'Unrelated uninstall log in the destination.' }
        } else {
            [IO.File]::Copy($from,$to,$false)
            Set-ProtectedFile $to $publicAcl.Replace('OICI','')
        }
    }
    return 10
}

function Invoke-PrivacySetup {
    Assert-ProgramFiles
    if ($Mode -ne 'Remove' -and $Mode -ne 'Probe') { Protect-InstallationDirectory $container }
    elseif (Get-PlainPath $container $true) { Assert-ProtectedPath $container $true }
    if ($Mode -eq 'Prepare') { return Prepare-Uninstaller }
    $dest = if ($Scope -eq 'AddOn') { $addOnDirectory } else { $applicationDirectory }
    $previous = if ($Scope -eq 'AddOn') { $legacyAddOn } else { $legacyApp }
    $result = Invoke-OverlayAt $Mode $dest
    if ($result -eq 0 -and $Mode -in @('Install','Remove') -and (Get-PlainPath $previous $true)) {
        # Each scope removes only its own recorded helper and public signer.
        [void](Invoke-OverlayAt 'Remove' $previous)
    }
    return $result
}

function Invoke-OverlayAt([string] $Mode, [string] $directory) {
    $helper = [IO.Path]::Combine($directory, $helperName)
    $directoryExists = Get-PlainPath $directory $true
    if (-not $directoryExists -and $Mode -ne 'Install') {
        if ($Mode -eq 'Probe') { return 2 }
        return 0
    }

    if ($Mode -eq 'Install') { $bytes = Read-Payload }
    if (-not $directoryExists) { New-ProtectedDirectory $directory $publicAcl }
    Assert-ProtectedPath $directory $true
    $records = @()
    $root = $null
    try {
        $records = @(Read-SignerRecords)
        if ($Mode -ne 'Probe') {
            foreach ($stage in [IO.Directory]::EnumerateDirectories($directory, '.stage-*')) {
                if ([IO.Path]::GetFileName($stage) -cnotmatch $stagePattern) { continue }
                $id = $Matches[1]
                if (-not (Get-PlainPath $stage $true)) { continue }
                Assert-ProtectedPath $stage $true
                $backup = [IO.Path]::Combine($stage, 'previous.exe')
                if ($Mode -eq 'Install' -and -not (Get-PlainPath $helper $false) -and (Get-PlainPath $backup $false)) {
                    Assert-ProtectedPath $backup $false
                    $hash = Get-FileDigest $backup
                    if (@($records | Microsoft.PowerShell.Core\Where-Object SignedHash -CEQ $hash).Count -ne 1) {
                        throw 'The interrupted upgrade has an unrecognized backup.'
                    }
                    [IO.File]::Move($backup, $helper)
                }
                Clear-Stage $stage $id
            }
        }
        $current = $null
        if (Get-PlainPath $helper $false) {
            Assert-ProtectedPath $helper $false
            $hash = Get-FileDigest $helper
            $current = $records | Microsoft.PowerShell.Core\Where-Object SignedHash -CEQ $hash
            if (@($current).Count -ne 1) { $current = $null }
        }
        if ($Mode -eq 'Probe') {
            if ($null -eq $current) { return 2 }
            return 0
        }

        $root = Open-MachineStore 'Root' $true
        if ($Mode -eq 'Remove') {
            # If the helper is in use, keep the uninstaller available for a retry.
            if ($null -ne $current) { [IO.File]::Delete($helper) }
            foreach ($record in $records) { Remove-SignerRecord $root $record }
            return 0
        }

        $keep = $null
        Microsoft.PowerShell.Core\Import-Module "$PSHOME\Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1"
        if ($null -ne $current -and $current.PayloadHash -ceq $PayloadHash -and
            $current.Certificate.NotAfter -gt [DateTime]::Now.AddDays(30) -and
            @(Find-Certificate $root $current.Certificate).Count -eq 1) {
            $signature = Get-AuthenticodeSignature -LiteralPath $helper
            if ($signature.Status -eq 'Valid' -and $signature.SignatureType -eq 'Authenticode' -and
                $signature.SignerCertificate.Thumbprint -ceq $current.Certificate.Thumbprint) {
                $keep = $current.Path
            }
        }
        if ($null -eq $keep) {
            if ($null -eq $current -and (Get-PlainPath $helper $false)) {
                throw 'The existing overlay could not be identified as an installer-owned file.'
            }
            $keep = Publish-Overlay $bytes $root $current
        }
        foreach ($record in $records) {
            if ($record.Path -cne $keep) { Remove-SignerRecord $root $record }
        }
        return 0
    } finally {
        if ($null -ne $root) { $root.Dispose() }
        foreach ($record in $records) { $record.Certificate.Dispose() }
        if (($Mode -eq 'Remove' -or -not $directoryExists) -and
            [IO.Directory]::GetFileSystemEntries($directory).Length -eq 0) {
            [IO.Directory]::Delete($directory, $false)
        }
    }
}

$mutex = $null
$locked = $false
try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    try {
        $admin = [Security.Principal.WindowsPrincipal]::new($identity).IsInRole(
            [Security.Principal.WindowsBuiltInRole]::Administrator)
    }
    finally { $identity.Dispose() }
    if (-not [Environment]::Is64BitProcess -or -not $admin) { throw 'Windows x64 and installer elevation are required.' }
    # An upgrade and an uninstall may otherwise overlap while changing the same store.
    $mutex = [Threading.Mutex]::new($false, 'Global\Aurora.PrivacyOverlay.Setup')
    try { $locked = $mutex.WaitOne([TimeSpan]::FromSeconds(30)) }
    catch [Threading.AbandonedMutexException] { $locked = $true }
    if (-not $locked) { throw 'Another Aurora installer is using the privacy overlay.' }
    exit (Invoke-PrivacySetup)
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
} finally {
    if ($locked) { $mutex.ReleaseMutex() }
    if ($null -ne $mutex) { $mutex.Dispose() }
}
