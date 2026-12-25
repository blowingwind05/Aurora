# Embedded in Aurora Setup and the portable package's elevated service entry point.
param(
    [Parameter(Mandatory)][ValidateSet('Verify', 'Install', 'Remove')][string] $Mode,
    [string] $Payload,
    [string] $PayloadHash,
    [string] $SourceDirectory,
    [switch] $ReuseInstalled,
    [string] $AppDirectory,
    [switch] $MigratePairs
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PSModuleAutoLoadingPreference = 'None'
$env:PSModulePath = [IO.Path]::Combine($PSHOME, 'Modules')
Microsoft.PowerShell.Core\Import-Module "$PSHOME\Modules\Microsoft.PowerShell.Utility\Microsoft.PowerShell.Utility.psd1"

$service = 'AuroraHostService'
$directoryName = 'Aurora Host Service'
$legacyImage = [IO.Path]::Combine([Environment]::GetFolderPath('ProgramFiles'), $directoryName)
$legacyProfile = [IO.Path]::Combine([Environment]::GetFolderPath('CommonApplicationData'), $directoryName)
$legacyControl = [IO.Path]::Combine([Environment]::GetFolderPath('CommonApplicationData'), 'Aurora Host Control')
# Verify can run before Setup has created the destination. Compiler scratch stays private.
$profile = $legacyProfile
$system = [Security.Principal.SecurityIdentifier]::new('S-1-5-18')
$admins = [Security.Principal.SecurityIdentifier]::new('S-1-5-32-544')
$trustedParents = @($system.Value, $admins.Value, 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
$directoryAcl = 'O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'
$utf8 = [Text.UTF8Encoding]::new($false, $true)
$serviceKey = "SYSTEM\CurrentControlSet\Services\$service"

function Remove-CompilerStage([string] $Path) {
    for ($attempt = 0; $attempt -lt 3; ++$attempt) {
        try {
            if (Get-PlainDirectory $Path) {
                Set-StageOwners $Path
                Remove-PrivateTree $Path
            }
            return
        } catch {
            $cause = $_.Exception.GetBaseException()
            if (($cause -is [IO.FileNotFoundException] -or $cause -is [IO.DirectoryNotFoundException]) -and $attempt -lt 2) {
                # CodeDOM can remove a temporary entry after enumeration.
                continue
            }
            [Console]::WriteLine('Aurora Setup could not remove its protected compiler scratch directory.')
            return
        }
    }
}

function Import-HostSetupType([string] $Source) {
    # CodeDOM loads its compiled assembly. Give each compilation a private
    # directory, separate from the service image and pairing profile.
    Assert-SafeParent $profile
    $privateTemp = New-PrivateStage ($profile + '.compiler')
    $oldTemp = $env:TEMP
    $oldTmp = $env:TMP
    try {
        $env:TEMP = $privateTemp
        $env:TMP = $privateTemp
        Add-Type -TypeDefinition $Source
    } finally {
        $env:TEMP = $oldTemp
        $env:TMP = $oldTmp
        Remove-CompilerStage $privateTemp
    }
}

function Add-ConsoleIdentityReader {
    if ('AuroraConsoleIdentity' -as [type]) { return }
    $source = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Principal;
using Microsoft.Win32.SafeHandles;

public static class AuroraConsoleIdentity {
    const uint QueryToken = 0x0008, QueryProcess = 0x1000;
    const int TokenUser = 1, TokenStatistics = 10, TokenSessionId = 12, TokenElevationType = 18, TokenLinkedToken = 19;
    public const uint FullToken = 2, LimitedToken = 3;

    [DllImport("kernel32.dll")]
    static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern SafeProcessHandle OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")]
    static extern uint WTSGetActiveConsoleSessionId();
    [DllImport("user32.dll")]
    static extern IntPtr GetShellWindow();
    [DllImport("user32.dll", SetLastError = true)]
    static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("advapi32.dll", SetLastError = true)]
    static extern bool OpenProcessToken(IntPtr process, uint access, out SafeAccessTokenHandle token);
    [DllImport("advapi32.dll", SetLastError = true)]
    static extern bool GetTokenInformation(SafeAccessTokenHandle token, int kind, IntPtr buffer, int size, out int returned);

    [StructLayout(LayoutKind.Sequential)]
    struct SecurityAttributes {
        public uint Length;
        public IntPtr Descriptor;
        public bool InheritHandle;
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(
        string sddl, uint revision, out IntPtr descriptor, out uint size);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateDirectory(string path, ref SecurityAttributes attributes);
    [DllImport("kernel32.dll")]
    static extern IntPtr LocalFree(IntPtr value);

    public struct Login {
        public SecurityIdentifier Sid;
        public uint Session, Elevation;
        public long AuthenticationId;
    }

    static Win32Exception WindowsError(string step) {
        int error = Marshal.GetLastWin32Error();
        return new Win32Exception(error, step + " (Windows error " + error + ").");
    }

    public static void CreatePrivateDirectory(string path, string sddl) {
        IntPtr descriptor;
        uint size;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptor(sddl, 1, out descriptor, out size))
            throw WindowsError("Could not prepare the Aurora directory security descriptor");
        try {
            var attributes = new SecurityAttributes {
                Length = (uint)Marshal.SizeOf(typeof(SecurityAttributes)),
                Descriptor = descriptor,
                InheritHandle = false
            };
            // A failure on an existing name must never adopt someone else's directory.
            if (!CreateDirectory(path, ref attributes))
                throw WindowsError("Could not create the protected Aurora directory");
        } finally { LocalFree(descriptor); }
    }

    static SafeAccessTokenHandle OpenToken(IntPtr process) {
        SafeAccessTokenHandle token;
        if (!OpenProcessToken(process, QueryToken, out token)) throw WindowsError("Could not read the Windows process token");
        return token;
    }

    static T TokenInfo<T>(SafeAccessTokenHandle token, int kind, Func<IntPtr, T> read) {
        int size;
        GetTokenInformation(token, kind, IntPtr.Zero, 0, out size);
        if (size <= 0 || size > 4096) throw WindowsError("Could not size Windows token information " + kind);
        IntPtr buffer = Marshal.AllocHGlobal(size);
        try {
            if (!GetTokenInformation(token, kind, buffer, size, out size))
                throw WindowsError("Could not query Windows token information " + kind);
            return read(buffer);
        } finally { Marshal.FreeHGlobal(buffer); }
    }

    static Login ReadLogin(SafeAccessTokenHandle token) {
        return new Login {
            Sid = TokenInfo(token, TokenUser, p => new SecurityIdentifier(Marshal.ReadIntPtr(p))),
            Session = TokenInfo(token, TokenSessionId, p => unchecked((uint)Marshal.ReadInt32(p))),
            Elevation = TokenInfo(token, TokenElevationType, p => unchecked((uint)Marshal.ReadInt32(p))),
            // TOKEN_STATISTICS begins with TokenId and AuthenticationId, two eight-byte LUIDs.
            AuthenticationId = TokenInfo(token, TokenStatistics, p => Marshal.ReadInt64(p, 8))
        };
    }

    public static Login ReadCurrentLogin() {
        using (var token = OpenToken(GetCurrentProcess())) return ReadLogin(token);
    }

    public static Login ReadConsoleLogin(out uint session, out IntPtr window) {
        session = WTSGetActiveConsoleSessionId();
        window = GetShellWindow();
        if (session == 0 || session == uint.MaxValue || window == IntPtr.Zero)
            throw new InvalidOperationException("There is no active Windows console shell to verify.");
        uint pid;
        if (GetWindowThreadProcessId(window, out pid) == 0 || pid == 0)
            throw WindowsError("Could not identify the Windows console shell");
        using (var process = OpenProcess(QueryProcess, false, pid)) {
            if (process.IsInvalid) throw WindowsError("Could not open the Windows console shell");
            using (var token = OpenToken(process.DangerousGetHandle())) return ReadLogin(token);
        }
    }

    public static bool SameConsoleLogin(Login linked, Login shell, uint session) {
        return linked.Session == session && shell.Session == session &&
            linked.Elevation == LimitedToken && shell.Elevation == LimitedToken &&
            linked.Sid.Equals(shell.Sid) && linked.AuthenticationId == shell.AuthenticationId;
    }

    public static string Verify() {
        uint session;
        IntPtr window;
        var shell = ReadConsoleLogin(out session, out window);
        using (var token = OpenToken(GetCurrentProcess())) {
            var elevated = ReadLogin(token);
            if (elevated.Session != session || shell.Session != session || !elevated.Sid.Equals(shell.Sid))
                throw new InvalidOperationException("Setup and the active console belong to different Windows accounts or sessions.");
            if (elevated.Elevation != FullToken || shell.Elevation != LimitedToken)
                throw new InvalidOperationException("Setup requires the active console user's UAC split token.");
            using (var linked = TokenInfo(token, TokenLinkedToken, p => new SafeAccessTokenHandle(Marshal.ReadIntPtr(p)))) {
                if (linked.IsInvalid || !SameConsoleLogin(ReadLogin(linked), shell, session))
                    throw new InvalidOperationException("Setup elevation is not linked to the active console user's sign-in.");
            }
            if (WTSGetActiveConsoleSessionId() != session || GetShellWindow() != window)
                throw new InvalidOperationException("The active Windows console changed during Setup verification.");
            return elevated.Sid.Value;
        }
    }
}
'@
    Import-HostSetupType $source
}

function Confirm-ConsoleUser([Security.Principal.SecurityIdentifier] $Sid) {
    Add-ConsoleIdentityReader
    try { $verified = [AuroraConsoleIdentity]::Verify() }
    catch { throw $_.Exception.GetBaseException().Message }
    if ($verified -cne $Sid.Value) { throw 'The Windows Setup account changed during verification.' }
    [Console]::WriteLine('Verified the UAC-linked sign-in of the active Windows console.')
}

function Get-PlainDirectory([string] $Path) {
    try { $attributes = [IO.File]::GetAttributes($Path) }
    catch [IO.FileNotFoundException], [IO.DirectoryNotFoundException] { return $false }
    if (($attributes -band [IO.FileAttributes]::ReparsePoint) -or
        -not ($attributes -band [IO.FileAttributes]::Directory)) {
        throw 'An Aurora service directory has an unexpected file type.'
    }
    return $true
}

function Assert-SafeAcl([string] $Path, [bool] $Directory, [bool] $Parent = $false,
                         [bool] $Root = $false, [string] $Reader = '') {
    $sections = [Security.AccessControl.AccessControlSections]'Access, Owner'
    $acl = if ($Directory) { [IO.Directory]::GetAccessControl($Path, $sections) }
           else { [IO.File]::GetAccessControl($Path, $sections) }
    $raw = [Security.AccessControl.RawSecurityDescriptor]::new($acl.GetSecurityDescriptorBinaryForm(), 0)
    $owners = if ($Parent) { $trustedParents } else { @($system.Value, $admins.Value) }
    if ($raw.Owner.Value -notin $owners -or $null -eq $raw.DiscretionaryAcl -or
        ($Root -and -not $acl.AreAccessRulesProtected)) {
        throw 'An Aurora service directory has an unexpected security descriptor.'
    }
    foreach ($ace in $raw.DiscretionaryAcl) {
        if ($Parent -and ([int]$ace.AceFlags -band [int][Security.AccessControl.AceFlags]::InheritOnly)) { continue }
        if ($ace -isnot [Security.AccessControl.CommonAce] -or $ace.IsCallback) {
            throw 'An Aurora service path has an unsupported access rule.'
        }
        if ($ace.AceQualifier -ne 'AccessAllowed' -or $ace.SecurityIdentifier.Value -in $owners) { continue }
        if ($Reader -and $ace.SecurityIdentifier.Value -eq $Reader -and -not ($ace.AccessMask -band 0xffedff56)) { continue }
        # A volume root cannot itself be renamed or deleted. DELETE_CHILD still matters.
        $replaceMask = if ($Path -eq [IO.Path]::GetPathRoot($Path)) { 0x500C0040 } else { 0x500D0040 }
        if (-not $Parent -or ($ace.AccessMask -band $replaceMask)) {
            throw 'An Aurora service path allows untrusted access or replacement.'
        }
    }
}

function Assert-SafeParent([string] $Path) {
    if ($Path -notmatch '^[A-Za-z]:\\[^:]+$' -or
        [IO.DriveInfo]::new([IO.Path]::GetPathRoot($Path)).DriveType -ne 'Fixed') {
        throw 'Aurora service directories must be on local fixed drives.'
    }
    for ($parent = [IO.Path]::GetDirectoryName($Path); $parent; $parent = [IO.Path]::GetDirectoryName($parent)) {
        if (-not (Get-PlainDirectory $parent)) { throw 'A parent of an Aurora service directory is missing.' }
        Assert-SafeAcl $parent $true -Parent $true
    }
}

function Assert-PrivateTree([string] $Path, [bool] $Root = $true, [string] $Reader = '') {
    if (-not (Get-PlainDirectory $Path)) { throw 'An Aurora service directory is missing.' }
    Assert-SafeAcl $Path $true -Root $Root -Reader $Reader
    foreach ($entry in [IO.Directory]::EnumerateFileSystemEntries($Path)) {
        $attributes = [IO.File]::GetAttributes($entry)
        if ($attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Links in Aurora service directories are not supported.' }
        if ($attributes -band [IO.FileAttributes]::Directory) { Assert-PrivateTree $entry $false $Reader }
        else { Assert-SafeAcl $entry $false -Reader $Reader }
    }
}

function New-PrivateStage([string] $Target) {
    $stage = $Target + '.stage-' + [Guid]::NewGuid().ToString('N')
    $security = [Security.AccessControl.DirectorySecurity]::new()
    $security.SetSecurityDescriptorSddlForm($directoryAcl)
    [void][IO.Directory]::CreateDirectory($stage, $security)
    Assert-SafeAcl $stage $true -Root $true
    return $stage
}

function New-InstallationDirectory([string] $Destination, [bool] $Fresh) {
    if (-not $Fresh) { return New-PrivateStage $Destination }
    [AuroraConsoleIdentity]::CreatePrivateDirectory($Destination, $directoryAcl)
    return $Destination
}

function Set-StageOwners([string] $Path) {
    foreach ($entry in [IO.Directory]::EnumerateFileSystemEntries($Path)) {
        $attributes = [IO.File]::GetAttributes($entry)
        if ($attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Links in Aurora service staging are not supported.' }
        if ($attributes -band [IO.FileAttributes]::Directory) {
            $acl = [IO.Directory]::GetAccessControl($entry)
            $acl.SetOwner($admins)
            [IO.Directory]::SetAccessControl($entry, $acl)
            Set-StageOwners $entry
        } else {
            $acl = [IO.File]::GetAccessControl($entry)
            $acl.SetOwner($admins)
            [IO.File]::SetAccessControl($entry, $acl)
        }
    }
}

function Remove-PrivateTree([string] $Path, [string] $Reader = '') {
    if ($Path -and (Get-PlainDirectory $Path)) {
        Assert-PrivateTree $Path -Reader $Reader
        [IO.Directory]::Delete($Path, $true)
    }
}

function Invoke-Sc([string] $Command, [string] $Options = '', [int[]] $Allowed = @(0)) {
    $start = [Diagnostics.ProcessStartInfo]::new([IO.Path]::Combine([Environment]::SystemDirectory, 'sc.exe'))
    $start.Arguments = "$Command $service $Options"
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($start)
    try {
        $output = $process.StandardOutput.ReadToEnd()
        $process.WaitForExit()
        if ($process.ExitCode -notin $Allowed) { throw "Windows service operation $Command returned $($process.ExitCode)." }
        return $output
    } finally { $process.Dispose() }
}

function Sync-HostFirewall([bool] $Install) {
    # Use the OS module explicitly, as module auto-loading is disabled in Setup.
    # Companion uses a fixed TCP port. Sunshine offsets from 48989 are
    # -5/0/+21 for HTTPS/HTTP/RTSP and +9/+10/+11 for video/control/audio.
    $ports = [ordered]@{
        TCP = '43827', '48984', '48989', '49010'
        UDP = '48998-49000'
    }
    try {
        Microsoft.PowerShell.Core\Import-Module "$PSHOME\Modules\NetSecurity\NetSecurity.psd1"
        $existing = @(NetSecurity\Get-NetFirewallRule -PolicyStore PersistentStore -Name "$service-*-In")
        foreach ($protocol in $ports.Keys) {
            $name = "$service-$protocol-In"
            foreach ($rule in $existing) {
                if ($rule.Name -eq $name) {
                    NetSecurity\Remove-NetFirewallRule -InputObject $rule
                }
            }
            if ($Install) {
                $null = NetSecurity\New-NetFirewallRule -PolicyStore PersistentStore -Name $name `
                    -DisplayName "$directoryName ($protocol-In)" -Direction Inbound -Action Allow `
                    -Enabled True -Profile Domain,Private -Program ([IO.Path]::Combine($imageRoot, 'AuroraHost.exe')) `
                    -Protocol $protocol -LocalPort $ports[$protocol]
            }
        }
    } catch {
        if (-not $Install) { throw "Could not remove the Aurora host firewall rules. Restore Windows Firewall and retry removal. $($_.Exception.Message)" }
        [Console]::WriteLine("WARNING: Could not configure the Aurora host firewall rules. Restore Windows Firewall and rerun Setup. $($_.Exception.Message)")
    }
}

function Get-AppLayout([string] $Base) {
    if ($Base -notmatch '^[A-Za-z]:\\[^:%"]+$' -or [IO.Path]::GetFullPath($Base) -ne $Base -or
        $Base -match '[. ](\\|$)' -or $Base.EndsWith('\')) {
        throw 'Use an absolute local installation directory without aliases or environment references.'
    }
    $root = [IO.Path]::Combine($Base, 'Service')
    return @{ Root=$root; Bin=[IO.Path]::Combine($root,'Bin'); Profile=[IO.Path]::Combine($root,'Profile')
              Control=[IO.Path]::Combine($root,'Control'); Marker=[IO.Path]::Combine($root,'aurora-service-v1') }
}

function Get-RegisteredLayout([string] $Image) {
    if ($Image -eq [IO.Path]::Combine($legacyImage,"$service.exe")) {
        return @{ Root=''; Bin=$legacyImage; Profile=$legacyProfile; Control=$legacyControl; Marker='' }
    }
    $suffix = "\Service\Bin\$service.exe"
    if (-not $Image.EndsWith($suffix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Unrecognized Aurora service location.'
    }
    return Get-AppLayout $Image.Substring(0,$Image.Length-$suffix.Length)
}

function Assert-Layout($Layout) {
    if ($Layout.Root) {
        Assert-SafeParent $Layout.Root
        if (-not (Get-PlainDirectory $Layout.Root)) { throw 'The installed service directory is missing.' }
        Assert-SafeAcl $Layout.Root $true -Root $true
        if (-not [IO.File]::Exists($Layout.Marker) -or ([IO.File]::GetAttributes($Layout.Marker) -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unrecognized service directory. No files were changed.'
        }
        Assert-SafeAcl $Layout.Marker $false
    }
    foreach ($path in @($Layout.Bin, ($Layout.Bin + '.previous'), $Layout.Profile, $Layout.Control)) {
        Assert-SafeParent $path
    }
}

function Remove-Layout($Layout, [string] $Owner) {
    Assert-Layout $Layout
    foreach ($path in @($Layout.Bin, ($Layout.Bin + '.previous'), $Layout.Control)) {
        Remove-PrivateTree $path $Owner
    }
    Remove-PrivateTree $Layout.Profile
    if ($Layout.Root) {
        [IO.File]::Delete($Layout.Marker)
        if (![IO.Directory]::GetFileSystemEntries($Layout.Root).Length) { [IO.Directory]::Delete($Layout.Root, $false) }
    }
}

function Copy-ProfileTree([string] $From, [string] $To) {
    foreach ($entry in [IO.Directory]::EnumerateFileSystemEntries($From)) {
        $attributes = [IO.File]::GetAttributes($entry)
        if ($attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected link in service profile.' }
        $dest = [IO.Path]::Combine($To,[IO.Path]::GetFileName($entry))
        if ($attributes -band [IO.FileAttributes]::Directory) {
            [void][IO.Directory]::CreateDirectory($dest)
            Copy-ProfileTree $entry $dest
        } else {
            [IO.File]::Copy($entry,$dest,$false)
        }
    }
}

function Get-ServiceRegistration {
    $key = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($serviceKey)
    if ($null -eq $key) { return $null }
    try {
        $command = $key.GetValue('ImagePath', '', 'DoNotExpandEnvironmentNames')
        if ($command -notmatch '^"([A-Za-z]:\\[^"]+\\AuroraHostService\.exe)"$' -or
            $key.GetValue('ObjectName', '') -ne 'LocalSystem' -or $key.GetValue('Type', 0) -ne 16) {
            throw 'The AuroraHostService name is already in use by an unexpected service.'
        }
        $startup = switch ($key.GetValue('Start')) {
            3 { 'demand' }
            4 { 'disabled' }
            default { throw 'AuroraHostService has an unexpected startup mode.' }
        }
        # Setup invokes this program in a child scope. Return both values together.
        return @{ Image = $command.Substring(1, $command.Length - 2); Startup = $startup }
    } finally { $key.Dispose() }
}

function Test-HostRunning {
    $controller = [ServiceProcess.ServiceController]::new($service)
    try { return $controller.Status -in @('Running','StartPending') }
    finally { $controller.Dispose() }
}

function Resume-HostService {
    [void](Invoke-Sc start -Allowed @(0, 1056))
    $controller = [ServiceProcess.ServiceController]::new($service)
    try { $controller.WaitForStatus('Running', [TimeSpan]::FromSeconds(30)) }
    finally { $controller.Dispose() }
}

function Stop-HostService {
    [void](Invoke-Sc config 'start= disabled')
    [void](Invoke-Sc stop -Allowed @(0, 1061, 1062))
    $controller = [ServiceProcess.ServiceController]::new($service)
    try { $controller.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30)) }
    finally { $controller.Dispose() }
}

function Expand-ServicePayload([string] $Destination, [switch] $CheckInstalled) {
    if ($PayloadHash -cnotmatch '^[A-F0-9]{64}$' -or -not $Payload) { throw 'The embedded service payload is missing.' }
    if ($SourceDirectory -notmatch '^[A-Za-z]:\\') { throw 'Expected a local host source directory.' }
    $seen = @{}
    Add-MigrationReader
    # Parse exactly the bytes authenticated by the embedded command.
    $inputFile = [IO.MemoryStream]::new([IO.File]::ReadAllBytes($Payload), $false)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $hash = [BitConverter]::ToString($sha.ComputeHash($inputFile)).Replace('-', '')
        if ($hash -cne $PayloadHash) { throw 'The embedded service payload failed SHA-256 verification.' }
        $inputFile.Position = 0
        $archive = [IO.Compression.ZipArchive]::new($inputFile, 'Read', $true)
        try {
            if ($archive.Entries.Count -ne 1 -or $archive.Entries[0].FullName -cne 'SHA256SUMS.txt') {
                throw 'Unexpected service manifest.'
            }
            $reader = [IO.StreamReader]::new($archive.Entries[0].Open(), $utf8, $false)
            try {
              while ($null -ne ($line = $reader.ReadLine())) {
                if ($line -cnotmatch '\A([A-F0-9]{64}) ([0-9]+) (AuroraHostService\.exe|AuroraHost\.exe|zlib1\.dll|assets/[^:\\]+)\z') {
                    throw 'Invalid service manifest entry.'
                }
                $expected = $Matches[1]
                $length = [int]$Matches[2]
                $name = $Matches[3].Replace('/', '\')
                if (($name.Split('\') -match '^$|[. ]$|^(CON|PRN|AUX|NUL|COM\d|LPT\d)(\.|$)').Count) {
                    throw 'Unsafe service manifest path.'
                }
                $path = [IO.Path]::GetFullPath([IO.Path]::Combine($Destination, $name))
                if (-not $path.StartsWith("$Destination\", [StringComparison]::OrdinalIgnoreCase)) {
                    throw 'Unsafe service manifest path.'
                }
                if ($seen.ContainsKey($name)) { throw 'Duplicate service manifest entry.' }
                $seen[$name] = $true
                if ($CheckInstalled) {
                    # Check the protected live image, never the portable copy or a version stamp.
                    $live = [AuroraMigrationReader]::Open($path, [int]::MaxValue, $true)
                    if (!$live) { return $false }
                    try {
                        if ($live.Length -ne $length -or
                            [BitConverter]::ToString($sha.ComputeHash($live)).Replace('-', '') -cne $expected) {
                            return $false
                        }
                    } finally { $live.Dispose() }
                    continue
                }
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
                # Hold the checked, non-reparse source open through the copy.
                $content = [AuroraMigrationReader]::Open([IO.Path]::Combine($SourceDirectory, $name), $length, $true)
                if (!$content) { throw "Missing host file: $name" }
                try {
                    if ($content.Length -ne $length -or
                        [BitConverter]::ToString($sha.ComputeHash($content)).Replace('-', '') -cne $expected) {
                        throw "Host source failed verification: $name"
                    }
                    $content.Position = 0
                    $output = [IO.File]::Open($path, 'CreateNew', 'ReadWrite', 'None')
                    try {
                        $content.CopyTo($output)
                        $output.Position = 0
                        if ([BitConverter]::ToString($sha.ComputeHash($output)).Replace('-', '') -cne $expected) {
                            throw "Staged host file failed verification: $name"
                        }
                    } finally { $output.Dispose() }
                } finally { $content.Dispose() }
              }
            } finally { $reader.Dispose() }
        } finally { $archive.Dispose() }
    } finally { $sha.Dispose(); $inputFile.Dispose() }
    foreach ($required in @("$service.exe", 'AuroraHost.exe', 'zlib1.dll', 'assets\apps.json', 'assets\box.png')) {
        if (!$seen.ContainsKey($required)) { throw 'The embedded service payload is incomplete.' }
    }
    if ($CheckInstalled) {
        return [IO.Directory]::GetFiles($Destination, '*', 'AllDirectories').Length -eq $seen.Count
    }
}

function Add-MigrationReader {
    if ('AuroraMigrationReader' -as [type]) { return }
    # Every component must resolve without a reparse point. Read only a checked,
    # single-link file handle and keep it open against replacement.
    $source = @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class AuroraMigrationReader {
    [StructLayout(LayoutKind.Sequential)]
    struct UnicodeString { public ushort Length, MaximumLength; public IntPtr Buffer; }
    [StructLayout(LayoutKind.Sequential)]
    struct ObjectAttributes {
        public int Length;
        public IntPtr RootDirectory, Name;
        public uint Attributes;
        public IntPtr SecurityDescriptor, QualityOfService;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct IoStatus { public IntPtr Status, Information; }
    [StructLayout(LayoutKind.Sequential)]
    struct FileInfo {
        public uint Attributes;
        public System.Runtime.InteropServices.ComTypes.FILETIME Created, Accessed, Written;
        public uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
    }
    [DllImport("ntdll.dll")]
    static extern int NtCreateFile(out SafeFileHandle handle, uint access, ref ObjectAttributes attributes,
        out IoStatus status, IntPtr size, uint flags, uint sharing, uint disposition, uint options,
        IntPtr extendedAttributes, uint extendedAttributesLength);
    [DllImport("ntdll.dll")]
    static extern int RtlNtStatusToDosError(int status);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetFileInformationByHandle(SafeFileHandle handle, out FileInfo info);

    public static FileStream Open(string file, int maximumBytes) {
        return Open(file, maximumBytes, false);
    }
    public static FileStream Open(string file, int maximumBytes, bool allowEmpty) {
        string ntPath = @"\??\" + file;
        int length = checked(ntPath.Length * 2);
        IntPtr buffer = Marshal.StringToHGlobalUni(ntPath);
        IntPtr name = IntPtr.Zero;
        SafeFileHandle handle = null;
        try {
            var value = new UnicodeString {
                Length = checked((ushort)length), MaximumLength = checked((ushort)(length + 2)), Buffer = buffer
            };
            name = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(UnicodeString)));
            Marshal.StructureToPtr(value, name, false);
            var attributes = new ObjectAttributes {
                Length = Marshal.SizeOf(typeof(ObjectAttributes)), Name = name,
                Attributes = 0x1040 // OBJ_DONT_REPARSE | OBJ_CASE_INSENSITIVE
            };
            IoStatus status;
            int result = NtCreateFile(out handle, 0x120089, ref attributes, out status, IntPtr.Zero,
                0, 1, 1, 0x60, IntPtr.Zero, 0); // Open existing, share read, synchronous non-directory.
            if (result < 0) {
                int error = RtlNtStatusToDosError(result);
                if (error == 2 || error == 3) return null;
                throw new Win32Exception(error);
            }
            FileInfo info;
            if (!GetFileInformationByHandle(handle, out info)) throw new Win32Exception(Marshal.GetLastWin32Error());
            if ((info.Attributes & 0x410) != 0 || info.Links != 1 ||
                info.SizeHigh != 0 || (!allowEmpty && info.SizeLow == 0) || info.SizeLow > maximumBytes)
                throw new IOException("Invalid input file type or size.");
            var stream = new FileStream(handle, FileAccess.Read);
            handle = null;
            return stream;
        } finally {
            if (handle != null) handle.Dispose();
            Marshal.FreeHGlobal(name);
            Marshal.FreeHGlobal(buffer);
        }
    }
}
'@
    Import-HostSetupType $source
}

function Read-MigrationText([IO.Stream] $Stream) {
    $buffer = [byte[]]::new([int]$Stream.Length)
    $offset = 0
    while ($offset -lt $buffer.Length) {
        $read = $Stream.Read($buffer, $offset, $buffer.Length - $offset)
        if ($read -le 0) { throw 'An existing pairing file changed during migration.' }
        $offset += $read
    }
    return $utf8.GetString($buffer).TrimStart([char]0xfeff)
}

function Test-Pem([string] $Value, [string] $Label) {
    if ($Value -cnotmatch "\A\s*-----BEGIN ($Label)-----\s*([A-Za-z0-9+/=\r\n]+)\s*-----END \1-----\s*\z") {
        throw 'A pairing migration file contains invalid PEM data.'
    }
    $bytes = [Convert]::FromBase64String($Matches[2])
    if ($bytes.Length -lt 16) { throw 'A pairing migration file contains incomplete PEM data.' }
    if ($Label -eq 'CERTIFICATE' -and
        [Security.Cryptography.X509Certificates.X509Certificate2]::GetCertContentType($bytes) -ne 'Cert') {
        throw 'A pairing migration file contains an invalid certificate.'
    }
}

function Read-Flag($Value, [bool] $Default) {
    if ($null -eq $Value) { return $Default }
    if ($Value -is [bool]) { return $Value }
    if ($Value -is [string] -and $Value -in @('true', 'false')) { return [bool]::Parse($Value) }
    throw 'A pairing migration flag is invalid.'
}

function Copy-PairingIdentity([string] $Destination, [string] $Local) {
    if ($local -notmatch '^[A-Za-z]:\\[^:]+$' -or
        [IO.DriveInfo]::new([IO.Path]::GetPathRoot($local)).DriveType -ne 'Fixed') {
        throw 'The original user must have a local Windows application data directory.'
    }
    Add-MigrationReader
    $source = [IO.Path]::Combine($local, 'Aurora\Sunshine\Bundled\config')
    $state = $cert = $key = $null
    try {
        $state = [AuroraMigrationReader]::Open([IO.Path]::Combine($source, 'sunshine_state.json'), 1MB)
        $cert = [AuroraMigrationReader]::Open([IO.Path]::Combine($source, 'credentials\cacert.pem'), 32KB)
        $key = [AuroraMigrationReader]::Open([IO.Path]::Combine($source, 'credentials\cakey.pem'), 32KB)
        if ($null -eq $state -and $null -eq $cert -and $null -eq $key) { return }
        if ($null -eq $state -or $null -eq $cert -or $null -eq $key) { throw 'The existing pairing identity is incomplete.' }

        Add-Type -AssemblyName System.Web.Extensions
        $json = [Web.Script.Serialization.JavaScriptSerializer]::new()
        $json.MaxJsonLength = 1MB
        $json.RecursionLimit = 20
        $parsed = $json.DeserializeObject((Read-MigrationText $state))
        $root = $parsed['root']
        $uuid = [Guid]::Empty
        if ($root -isnot [Collections.IDictionary] -or $root['uniqueid'] -isnot [string] -or
            -not [Guid]::TryParseExact($root['uniqueid'], 'D', [ref]$uuid) -or $uuid -eq [Guid]::Empty) {
            throw 'The existing pairing identity has no valid host UUID.'
        }
        $devices = $root['named_devices']
        # Boost property_tree emits an empty string for an empty array.
        if ($devices -is [string] -and $devices.Length -eq 0) { $devices = $null }
        if ($null -ne $devices -and ($devices -isnot [array] -or $devices.Length -gt 128)) {
            throw 'The existing pairing list is invalid or exceeds the migration limit.'
        }
        $approved = [Collections.Generic.List[object]]::new()
        foreach ($device in $devices) {
            if ($device -isnot [Collections.IDictionary]) { throw 'An existing pairing entry is invalid.' }
            $scope = $device['aurora_tailnet_scope']
            if ($null -ne $scope -and ($scope -isnot [string] -or $scope.Length -gt 256)) {
                throw 'An existing pairing scope is invalid.'
            }
            $id = [Guid]::Empty
            if ($device['name'] -isnot [string] -or $device['name'].Length -gt 512 -or
                $device['cert'] -isnot [string] -or $device['cert'].Length -gt 16KB -or
                $device['uuid'] -isnot [string] -or -not [Guid]::TryParseExact($device['uuid'], 'D', [ref]$id) -or
                $id -eq [Guid]::Empty) { throw 'An existing pairing entry is invalid.' }
            Test-Pem $device['cert'] 'CERTIFICATE'
            $entry = @{ name = $device['name']; cert = $device['cert']; uuid = $device['uuid']
                        enabled = Read-Flag $device['enabled'] $true }
            if ($null -ne $scope) { $entry.aurora_tailnet_scope = $scope }
            if ($device.ContainsKey('aurora_unpaired')) {
                $entry.aurora_unpaired = Read-Flag $device['aurora_unpaired'] $false
            }
            # Retain scope and revocation, and leave the in-memory lease expired.
            $approved.Add($entry)
        }
        $certPem = Read-MigrationText $cert
        $keyPem = Read-MigrationText $key
        Test-Pem $certPem 'CERTIFICATE'
        Test-Pem $keyPem '(?:RSA |EC )?PRIVATE KEY'
        $credentials = [IO.Path]::Combine($Destination, 'credentials')
        [void][IO.Directory]::CreateDirectory($credentials)
        [IO.File]::WriteAllText([IO.Path]::Combine($credentials, 'cacert.pem'), $certPem, $utf8)
        [IO.File]::WriteAllText([IO.Path]::Combine($credentials, 'cakey.pem'), $keyPem, $utf8)
        $sanitized = $json.Serialize(@{ root = @{ uniqueid = $root['uniqueid']; named_devices = $approved.ToArray() } })
        [IO.File]::WriteAllText([IO.Path]::Combine($Destination, 'sunshine_state.json'), $sanitized, $utf8)
    } catch {
        throw 'Could not safely copy the existing Aurora pairing identity. Retry with migration unchecked to start with a fresh identity.'
    } finally {
        foreach ($stream in @($state, $cert, $key)) { if ($null -ne $stream) { $stream.Dispose() } }
    }
}

function Read-ProfileOwner {
    if (-not (Get-PlainDirectory $profile)) { return '' }
    if (-not [IO.File]::Exists($ownerFile) -or [IO.FileInfo]::new($ownerFile).Length -gt 256) {
        throw 'The existing Aurora host service profile has no valid owner.sid.'
    }
    return [Security.Principal.SecurityIdentifier]::new([IO.File]::ReadAllText($ownerFile, $utf8).Trim()).Value
}

function Install-HostService([string] $Sid, [string] $Startup, [string] $PreviousOwner) {
    $resume = $starting = $false
    $imageStage = $profileStage = $controlStage = $oldDacl = $null
    $imagePublished = $profilePublished = $controlPublished = $created = $parked = $disabled = $false
    $profileDirectory = $profile
    $fresh = -not $Startup -and -not $PreviousOwner -and
        -not (Get-PlainDirectory $imageRoot) -and -not (Get-PlainDirectory $previousImage) -and
        -not (Get-PlainDirectory $profile) -and -not (Get-PlainDirectory $controlRoot)
    try {
        if ($PreviousOwner -and $PreviousOwner -cne $Sid) {
            throw 'The existing Aurora host service profile belongs to a different Windows user.'
        }
        # No service can observe a fresh image until all three directories
        # are populated and validated. An upgrade still stages its replacement.
        $imageDirectory = New-InstallationDirectory $imageRoot $fresh
        if ($fresh) { $imagePublished = $true } else { $imageStage = $imageDirectory }
        Assert-PrivateTree $imageDirectory
        Expand-ServicePayload $imageDirectory
        Set-StageOwners $imageDirectory
        $imageAcl = [IO.Directory]::GetAccessControl($imageDirectory)
        $readerSid = [Security.Principal.SecurityIdentifier]::new($Sid)
        $imageAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
            $readerSid, 'ReadAndExecute, Synchronize', 'ContainerInherit, ObjectInherit', 'None', 'Allow'))
        [IO.Directory]::SetAccessControl($imageDirectory, $imageAcl)
        Assert-PrivateTree $imageDirectory -Reader $Sid
        if (-not $PreviousOwner) {
            $profileDirectory = New-InstallationDirectory $profile $fresh
            if ($fresh) { $profilePublished = $true } else { $profileStage = $profileDirectory }
            Assert-PrivateTree $profileDirectory
            [void][IO.Directory]::CreateDirectory([IO.Path]::Combine($profileDirectory, 'credentials'))
            if ($MigratePairs) {
                Copy-PairingIdentity $profileDirectory ([Environment]::GetFolderPath('LocalApplicationData', 'DoNotVerify'))
            }
            [IO.File]::WriteAllText([IO.Path]::Combine($profileDirectory, 'owner.sid'), $Sid + [Environment]::NewLine, $utf8)
            Set-StageOwners $profileDirectory
            Assert-PrivateTree $profileDirectory
        }
        if ($Startup) {
            $descriptor = (Invoke-Sc sdshow).Trim()
            $oldDacl = [Security.AccessControl.RawSecurityDescriptor]::new($descriptor).GetSddlForm('Access')
            $resume = Test-HostRunning
            $disabled = $true
            Stop-HostService
        }
        if ($moving -and $PreviousOwner) {
            # The old worker is stopped. Copy into a private stage on the destination
            # volume. The source stays intact until SCM accepts the replacement.
            Assert-PrivateTree $old.Profile
            $profileStage = New-PrivateStage $profile
            Copy-ProfileTree $old.Profile $profileStage
            Set-StageOwners $profileStage
            Assert-PrivateTree $profileStage
            $profileDirectory = $profileStage
        }
        if (-not (Get-PlainDirectory $controlRoot)) {
            $controlDirectory = New-InstallationDirectory $controlRoot $fresh
            if ($fresh) { $controlPublished = $true } else { $controlStage = $controlDirectory }
            Assert-PrivateTree $controlDirectory
            $publicCredentials = [IO.Path]::Combine($controlDirectory, 'credentials')
            [void][IO.Directory]::CreateDirectory($publicCredentials)
            $certificate = [IO.Path]::Combine($profileDirectory, 'credentials\cacert.pem')
            if ([IO.File]::Exists($certificate)) {
                if ([IO.FileInfo]::new($certificate).Length -gt 32KB) { throw 'The protected host certificate is too large.' }
                $publicPem = [IO.File]::ReadAllText($certificate, $utf8)
                Test-Pem $publicPem 'CERTIFICATE'
                [IO.File]::WriteAllText([IO.Path]::Combine($publicCredentials, 'cacert.pem'), $publicPem, $utf8)
            }
            Set-StageOwners $controlDirectory
            $controlAcl = [IO.Directory]::GetAccessControl($controlDirectory)
            $controlAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
                $readerSid, 'ReadAndExecute, Synchronize', 'ContainerInherit, ObjectInherit', 'None', 'Allow'))
            [IO.Directory]::SetAccessControl($controlDirectory, $controlAcl)
            Assert-PrivateTree $controlDirectory -Reader $Sid
        }
        function Move-StageDirectory([string] $Source, [string] $Destination) {
            # Windows Defender and endpoint scanners can hold a freshly extracted executable open for several seconds.
            for ($attempt = 0; $attempt -lt 30; ++$attempt) {
                try {
                    [IO.Directory]::Move($Source, $Destination)
                    return
                } catch [IO.IOException], [UnauthorizedAccessException] {
                    if ($attempt -ge 29) { throw }
                    [Threading.Thread]::Sleep(500)
                }
            }
        }
        if (-not $fresh) {
            if (Get-PlainDirectory $previousImage) {
                if (Get-PlainDirectory $imageRoot) { Remove-PrivateTree $previousImage $Sid }
                else { Move-StageDirectory $previousImage $imageRoot }
            }
            if (Get-PlainDirectory $imageRoot) {
                Move-StageDirectory $imageRoot $previousImage
                $parked = $true
            }
            Move-StageDirectory $imageStage $imageRoot
            $imagePublished = $true
            if ($profileStage) {
                Move-StageDirectory $profileStage $profile
                $profilePublished = $true
            }
            if ($controlStage) {
                Move-StageDirectory $controlStage $controlRoot
                $controlPublished = $true
            }
        }
        $binPath = 'binPath= "\"' + $image + '\""'
        if ($Startup -and $moving) {
            [void](Invoke-Sc config $binPath)
        } elseif (-not $Startup) {
            [void](Invoke-Sc create "$binPath start= disabled obj= LocalSystem")
            $created = $true
        }
        # OWNER RIGHTS suppresses the object's implicit WRITE_DAC for its owner.
        $dacl = "D:P(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;LC;;;S-1-3-4)(A;;LCRPWP;;;$Sid)"
        [void](Invoke-Sc sdset $dacl)
        [void](Invoke-Sc config 'start= demand')
        if ($resume) {
            $starting = $true
            Resume-HostService
        }
    } catch {
        $failure = $_.Exception.Message
        try {
            if ($starting) { Stop-HostService }
            if ($disabled -and $moving) {
                [void](Invoke-Sc config ('binPath= "\"' + $registeredImage + '\""'))
            }
            if ($created) { [void](Invoke-Sc delete) }
            if ($imagePublished) {
                if ($fresh) { Set-StageOwners $imageRoot }
                Remove-PrivateTree $imageRoot $Sid
            }
            if ($parked) { Move-StageDirectory $previousImage $imageRoot }
            if ($controlPublished) {
                if ($fresh) { Set-StageOwners $controlRoot }
                Remove-PrivateTree $controlRoot $Sid
            }
            if ($profilePublished) {
                if ($fresh) { Set-StageOwners $profile }
                Remove-PrivateTree $profile
            }
            if ($disabled) {
                [void](Invoke-Sc sdset $oldDacl)
                [void](Invoke-Sc config "start= $Startup")
                if ($resume) { Resume-HostService }
            }
        } catch { throw "$failure The service rollback also failed. Retry Setup from the same Windows account." }
        throw
    } finally {
        foreach ($pending in @($imageStage, $profileStage, $controlStage)) {
            if ($pending -and (Get-PlainDirectory $pending)) {
                Set-StageOwners $pending
                $reader = if ($pending -eq $controlStage -or $pending -eq $imageStage) { $Sid } else { '' }
                Remove-PrivateTree $pending $reader
            }
        }
    }
    try { Remove-PrivateTree $previousImage $Sid }
    catch { [Console]::WriteLine('The previous service image will be cleaned up the next time Setup runs.') }
}

$mutex = $null
$locked = $false
try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    try {
        $isAdmin = [Security.Principal.WindowsPrincipal]::new($identity).IsInRole($admins)
        $sid = $identity.User
    } finally { $identity.Dispose() }
    if (-not [Environment]::Is64BitProcess -or -not $isAdmin) { throw 'Aurora host service requires elevated 64-bit Setup.' }
    if ($Mode -eq 'Verify') { Confirm-ConsoleUser $sid; exit 0 }

    Add-Type -AssemblyName System.ServiceProcess, System.IO.Compression
    $mutex = [Threading.Mutex]::new($false, 'Global\Aurora.HostService.Setup')
    try { $locked = $mutex.WaitOne([TimeSpan]::FromSeconds(30)) }
    catch [Threading.AbandonedMutexException] { $locked = $true }
    if (-not $locked) { throw 'Another Aurora installer is configuring the host service.' }
    if ($Mode -eq 'Install') { Confirm-ConsoleUser $sid }

    $registration = Get-ServiceRegistration
    $startup = $registeredImage = $old = $null
    if ($registration) {
        $startup = $registration.Startup
        $registeredImage = $registration.Image
        $old = Get-RegisteredLayout $registeredImage
    } elseif (Get-PlainDirectory $legacyProfile) {
        $old = Get-RegisteredLayout ([IO.Path]::Combine($legacyImage,"$service.exe"))
    }
    if (-not $AppDirectory) {
        # A portable provisioner updates an existing installation in place.
        if ($old -and $old.Root) { $AppDirectory = [IO.Path]::GetDirectoryName($old.Root) }
        else {
            $AppDirectory = [Microsoft.Win32.Registry]::GetValue(
                'HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{2EBC707A-8C2F-45C4-9F9C-BAD150CB483B}_is1',
                'InstallLocation','')
            if (!$AppDirectory) { $AppDirectory = [IO.Path]::Combine([Environment]::GetFolderPath('ProgramFiles'),'Aurora') }
            $AppDirectory = $AppDirectory.TrimEnd('\')
        }
    }
    $target = Get-AppLayout $AppDirectory
    if (-not $old -and (Get-PlainDirectory $target.Root)) { $old = $target }
    $previousOwner = ''
    if ($old) {
        Assert-Layout $old
        $profile = $old.Profile
        $ownerFile = [IO.Path]::Combine($profile, 'owner.sid')
        if (Get-PlainDirectory $profile) { Assert-PrivateTree $profile }
        $previousOwner = Read-ProfileOwner
        foreach ($path in @($old.Bin, ($old.Bin + '.previous'), $old.Control)) {
            if (Get-PlainDirectory $path) { Assert-PrivateTree $path -Reader $previousOwner }
        }
    }
    if ($Mode -eq 'Install') {
        if ($previousOwner -and $previousOwner -ne $sid.Value) { throw 'Different host profile owner.' }
        $moving = $old -and ($old.Bin -ne $target.Bin)
        if ($old -and $old.Root -and $moving -and
            ($target.Root.StartsWith($old.Root + '\',[StringComparison]::OrdinalIgnoreCase) -or
             $old.Root.StartsWith($target.Root + '\',[StringComparison]::OrdinalIgnoreCase))) {
            throw 'Overlapping service directories.'
        }
        $imageRoot = $target.Bin
        $previousImage = "$imageRoot.previous"
        $image = [IO.Path]::Combine($imageRoot, "$service.exe")
        $profile = $target.Profile
        $ownerFile = [IO.Path]::Combine($profile, 'owner.sid')
        $controlRoot = $target.Control
        $newRoot = -not (Get-PlainDirectory $target.Root)
        if ($moving -and !$newRoot) { throw 'The new service location is already occupied.' }
        if ($newRoot) {
            if (-not (Get-PlainDirectory $AppDirectory)) {
                Assert-SafeParent $AppDirectory
                $acl = [Security.AccessControl.DirectorySecurity]::new()
                $acl.SetSecurityDescriptorSddlForm($directoryAcl + '(A;OICI;GRGX;;;BU)')
                [void][IO.Directory]::CreateDirectory($AppDirectory,$acl)
            }
            Assert-SafeParent $target.Root
            [AuroraConsoleIdentity]::CreatePrivateDirectory($target.Root, $directoryAcl)
            [IO.File]::WriteAllText($target.Marker, 'AuroraHostService', $utf8)
            Set-StageOwners $target.Root
        }
        Assert-Layout $target
        # Only silent in-place updates may reuse a healthy installation.
        # Interactive repair, migration and interrupted upgrades still run in full.
        if ($ReuseInstalled -and !$MigratePairs -and !$moving -and $startup -eq 'demand' -and
            $previousOwner -and !$newRoot -and !(Get-PlainDirectory $previousImage) -and
            (Get-PlainDirectory $controlRoot) -and (Get-PlainDirectory $imageRoot) -and
            (Expand-ServicePayload $imageRoot -CheckInstalled)) {
            [Console]::WriteLine('Verified unchanged Aurora host service image.')
            exit 0
        }
        try { Install-HostService $sid.Value $startup $previousOwner }
        catch {
            if ($newRoot -and ![IO.File]::Exists($image) -and ![IO.Directory]::Exists($profile)) {
                [IO.File]::Delete($target.Marker)
                if (![IO.Directory]::GetFileSystemEntries($target.Root).Length) { [IO.Directory]::Delete($target.Root,$false) }
            }
            throw
        }
        Sync-HostFirewall $true
        if ($moving) { Remove-Layout $old $previousOwner }
    } else {
        if (!$old) { Sync-HostFirewall $false; exit 0 }
        if ($old.Root -and $old.Root -ne $target.Root) { throw 'The service belongs to another Aurora installation.' }
        if ($startup) {
            try {
                Stop-HostService
                [void](Invoke-Sc delete -Allowed @(0, 1072))
            } catch {
                [void](Invoke-Sc config "start= $startup")
                throw
            }
        }
        # Keep the installation directories as retry markers until rule removal succeeds.
        Sync-HostFirewall $false
        Remove-Layout $old $previousOwner
    }
    exit 0
} catch {
    $cause = $_.Exception.GetBaseException()
    [Console]::Error.WriteLine("Aurora host setup $Mode failed at line $($_.InvocationInfo.ScriptLineNumber) ($($cause.GetType().Name)).")
    [Console]::Error.WriteLine($cause.Message)
    exit 1
} finally {
    if ($locked) { $mutex.ReleaseMutex() }
    if ($null -ne $mutex) { $mutex.Dispose() }
}
