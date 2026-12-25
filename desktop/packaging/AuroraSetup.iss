#ifdef AuroraPatchFrom
#include AuroraPatchDir + "\AuroraPatchComponents.iss"
#else
#define AuroraPatchHost
#define AuroraPatchPrivacy
#define AuroraPatchDisplay
#define AuroraPatchGamepad
#endif

#define ViGEmBusInstaller "ViGEmBus_1.22.0_x64_x86_arm64.exe"
#define ViGEmBusSha256 "89220A7865076B342892F98865F3499FB7C4CFD673159E89D352C360FD014C6A"

#ifdef AuroraPortableHostProvisioner
[Setup]
AppName=Aurora Host Service
AppVersion={#AuroraVersion}
VersionInfoVersion={#AuroraVersion}
SetupIconFile={#AuroraIcon}
CreateAppDir=no
Uninstallable=no
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableFinishedPage=yes
UsePreviousAppDir=no
UsePreviousTasks=no
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0
PrivilegesRequired=admin
SetupLogging=yes
OutputBaseFilename=AuroraHostServiceProvisioner
Compression=lzma2/fast
[Files]
Source: "{#AuroraHostServicePayload}"; Flags: dontcopy
#else
[Setup]
AppId={{2EBC707A-8C2F-45C4-9F9C-BAD150CB483B}
AppName=Aurora
AppVersion={#AuroraVersion}
VersionInfoVersion={#AuroraVersion}
DefaultDirName={autopf}\Aurora
UsePreviousAppDir=yes
#ifdef AuroraPatchFrom
DisableDirPage=yes
DisableReadyPage=yes
DisableFinishedPage=yes
Uninstallable=PatchAccepted
CreateUninstallRegKey=PatchAccepted
CloseApplications=no
RestartApplications=no
#else
DisableDirPage=no
#endif
DisableProgramGroupPage=yes
UninstallFilesDir={app}\Installer
UninstallDisplayIcon={app}\Aurora.exe
SetupIconFile={#AuroraIcon}
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0
PrivilegesRequired=admin
AlwaysRestart=no
RestartIfNeededByRun=no
SetupLogging=yes
UninstallLogging=yes
#ifdef AuroraPatchFrom
OutputBaseFilename=Aurora-{#AuroraPatchFrom}-to-{#AuroraVersion}-Patch
#else
OutputBaseFilename=Aurora-{#AuroraVersion}-Setup
#endif
WizardStyle=modern
Compression=lzma2/fast
#ifdef AuroraPatchFrom
; Temporary delta frames must be independently accessible before [Files].
SolidCompression=no
#else
SolidCompression=yes
#endif

[Files]
; Extract the host manifest without replaying the entire solid archive.
#if defined(AuroraPatchHost) && defined(AuroraHostServicePayload)
Source: "{#AuroraHostServicePayload}"; Flags: dontcopy
#endif
#ifdef AuroraPatchFrom
Source: "{#AuroraPatchDir}\AuroraBase.txt"; Flags: dontcopy
#endif
#ifdef AuroraPatchPrivacy
Source: "{#AuroraPrivacyOverlay}"; Flags: dontcopy
#endif
#if defined(AuroraVirtualDisplay) && defined(AuroraPatchDisplay)
Source: "{#AuroraSourceDir}\Install Virtual Display.exe"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.inf"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.cat"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.dll"; Flags: dontcopy
#endif
#ifdef AuroraPatchFrom
#include AuroraPatchDir + "\AuroraDelta.iss"
#else
Source: "{#AuroraSourceDir}\Components\ViGEmBus\{#ViGEmBusInstaller}"; DestDir: "{app}\Components\ViGEmBus"; Flags: ignoreversion
Source: "{#AuroraSourceDir}\*"; DestDir: "{app}"; Excludes: "\Components\ViGEmBus\{#ViGEmBusInstaller},\Components\Host\portable-host-setup"; Flags: ignoreversion recursesubdirs createallsubdirs

[InstallDelete]
#if FileExists(AuroraSourceDir + "\Components\Stream\avcodec-63.dll")
Type: files; Name: "{app}\avcodec-61.dll"
Type: files; Name: "{app}\avutil-59.dll"
Type: files; Name: "{app}\Components\Stream\avcodec-61.dll"
Type: files; Name: "{app}\Components\Stream\avutil-59.dll"
#endif
Type: files; Name: "{app}\Components\Host\portable-host-setup"

[Dirs]
Name: "{app}"; Flags: uninsalwaysuninstall
Name: "{app}\Installer"; Flags: uninsalwaysuninstall
Name: "{commonpf64}\Aurora"; Flags: uninsalwaysuninstall

[Icons]
Name: "{autoprograms}\Aurora"; Filename: "{app}\Aurora.exe"; WorkingDir: "{app}"
#endif
#endif

[Code]
const
  HostServiceKey = 'SYSTEM\CurrentControlSet\Services\AuroraHostService';
  HostServiceDirectory = '{commonpf64}\Aurora Host Service';
  HostProfileDirectory = '{commonappdata}\Aurora Host Service';
  HostControlDirectory = '{commonappdata}\Aurora Host Control';
  HostPayloadName = 'AuroraHostServicePayload.zip';

var
  HostServiceError: Boolean;

function SetHostSetupEnvironment(Name, Value: String): Boolean;
  external 'SetEnvironmentVariableW@kernel32.dll stdcall';

function HostSetupCommand: String;
begin
#include AuroraHostServiceCommandInclude
end;

function PowershellPath: String;
begin
  Result := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
end;

function RunHostSetup(const Mode: String; Migrate: Boolean): Boolean;
var
  Code: Integer;
  Payload, Consent, AppDirectory, HostSource, Reuse: String;
begin
  Result := False;
  try
    Payload := '';
    HostSource := '';
    Reuse := '';
    Consent := '';
    AppDirectory := '';
#ifndef AuroraPortableHostProvisioner
    if Mode <> 'Verify' then AppDirectory := ExpandConstant('{app}');
#endif
    if Migrate then Consent := '1';
    if Mode = 'Install' then
    begin
#ifdef AuroraPortableHostProvisioner
      HostSource := ExpandConstant('{src}');
#else
      HostSource := ExpandConstant('{app}\Components\Host');
      if WizardSilent then Reuse := '1';
#endif
      ExtractTemporaryFile(HostPayloadName);
      Payload := ExpandConstant('{tmp}\' + HostPayloadName);
    end;
    if not SetHostSetupEnvironment('AURORA_HOST_SETUP_APP', AppDirectory) or
       not SetHostSetupEnvironment('AURORA_HOST_SETUP_MODE', Mode) or
       not SetHostSetupEnvironment('AURORA_HOST_SETUP_SOURCE', HostSource) or
       not SetHostSetupEnvironment('AURORA_HOST_SETUP_REUSE', Reuse) or
       not SetHostSetupEnvironment('AURORA_HOST_SETUP_PAYLOAD', Payload) or
       not SetHostSetupEnvironment('AURORA_HOST_SETUP_MIGRATE', Consent) then
      RaiseException('Could not prepare the Aurora host service installer environment.');
    if ExecAndLogOutput(PowershellPath, '-NoLogo -NoProfile -NonInteractive -Command "' + HostSetupCommand + '"',
      ExpandConstant('{sys}'), SW_HIDE, ewWaitUntilTerminated, Code, nil) then
    begin
      Result := Code = 0;
      Log(Format('Aurora host service %s returned %d.', [Mode, Code]));
    end
    else
      Log('Could not start the Aurora host service installer: ' + SysErrorMessage(Code));
  except
    Log('Aurora host service installer: ' + GetExceptionMessage);
  end;
  SetHostSetupEnvironment('AURORA_HOST_SETUP_APP', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_MODE', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_SOURCE', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_REUSE', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_PAYLOAD', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_MIGRATE', '');
end;

{ Machine-wide Windows policy. Only the elevated local installer may
  request consent, never a remote session or an unattended update. }
const
  SasPolicyKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System';
  SasPolicyName = 'SoftwareSASGeneration';
  SasOwnerKey = 'SOFTWARE\Aurora\Installer';
  SasOwnerName = 'ServiceSasConsent';

function SasUnconfigured: Boolean;
var
  Names: TArrayOfString;
  I: Integer;
begin
  Result := False;
  if not RegGetValueNames(HKLM64, SasPolicyKey, Names) then Exit;
  for I := 0 to GetArrayLength(Names) - 1 do
    if CompareText(Names[I], SasPolicyName) = 0 then Exit;
  Result := True;
end;

procedure OfferServiceSas;
var
  Choice: Integer;
  Prompt: String;
begin
  if HostServiceError or not IsAdminInstallMode or
     RegValueExists(HKLM64, SasOwnerKey, SasOwnerName) or not SasUnconfigured then Exit;
  Prompt := 'Allow Windows services to send Ctrl+Alt+Del on this PC?' + #13#10#13#10 +
    'This lets an authorized Aurora controller open Windows Security. The setting applies to ALL Windows services, including other software.' + #13#10#13#10 +
    'It stays enabled until changed in Windows or removed by Aurora Setup during uninstall. Choose No to keep the current Windows policy.';
  if (GetUILanguage and $3FF) = 4 then
    Prompt := '允许 Windows 服务发送 Ctrl+Alt+Del 吗？' + #13#10#13#10 +
      '授权后，已获控制权限的 Aurora 设备可以打开这台电脑的 Windows 安全选项。' + #13#10#13#10 +
      '此设置对本机所有 Windows 服务生效，包括其他软件的服务。授权持续有效，可在 Windows 中撤销。卸载时将清理 Aurora 设置的授权。' + #13#10#13#10 +
      '选择“否”可继续安装并保留当前策略。';
  Choice := MsgBox(Prompt, mbConfirmation, MB_YESNO or MB_DEFBUTTON2);
  if Choice <> IDYES then begin
    RegWriteDWordValue(HKLM64, SasOwnerKey, SasOwnerName, 0);
    Exit;
  end;
  if not SasUnconfigured then begin
    MsgBox('The Windows policy changed during setup. The current setting was preserved.', mbInformation, MB_OK);
    Exit;
  end;
  if not RegWriteDWordValue(HKLM64, SasOwnerKey, SasOwnerName, 1) then begin
    MsgBox('Could not record consent. The Windows policy was preserved.', mbError, MB_OK);
    Exit;
  end;
  if not SasUnconfigured or not RegWriteDWordValue(HKLM64, SasPolicyKey, SasPolicyName, 1) then begin
    RegDeleteValue(HKLM64, SasOwnerKey, SasOwnerName);
    MsgBox('Could not enable Ctrl+Alt+Del. Check the Windows policy with your administrator.', mbError, MB_OK);
    Exit;
  end;
  Log('Local administrator approved Windows service SAS during setup.');
end;

procedure RestoreServiceSas;
var
  Owned, Current: Cardinal;
begin
  if not RegQueryDWordValue(HKLM64, SasOwnerKey, SasOwnerName, Owned) then Exit;
  if (Owned = 1) and RegQueryDWordValue(HKLM64, SasPolicyKey, SasPolicyName, Current) and (Current = 1) then
    if not RegDeleteValue(HKLM64, SasPolicyKey, SasPolicyName) then
      RaiseException('Unable to restore the Windows Ctrl+Alt+Del policy. Retry uninstall as administrator.');
  RegDeleteValue(HKLM64, SasOwnerKey, SasOwnerName);
  RegDeleteKeyIfEmpty(HKLM64, SasOwnerKey);
end;

function VerifyHostSetupUser: Boolean;
begin
  Result := RunHostSetup('Verify', False);
end;

procedure ApplyHostSetup(const Mode: String; Migrate: Boolean);
begin
  if RunHostSetup(Mode, Migrate) then Exit;
  HostServiceError := True;
  SuppressibleMsgBox('Could not configure the Aurora host service. See the Setup log for details.',
    mbError, MB_OK, IDOK);
end;

#ifdef AuroraPortableHostProvisioner
var
  EnableHost, RemoveHost, MigrateHost, OfferMigration, AskServiceSas: Boolean;

function InitializeSetup: Boolean;
var
  I: Integer;
begin
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), '/AuroraPromptServiceSas') = 0 then AskServiceSas := True;
    if CompareText(ParamStr(I), '/AuroraHostEnable') = 0 then EnableHost := True;
    if CompareText(ParamStr(I), '/AuroraHostRemove') = 0 then RemoveHost := True;
    if CompareText(ParamStr(I), '/AuroraMigratePairs') = 0 then MigrateHost := True;
    if CompareText(ParamStr(I), '/AuroraOfferPairMigration') = 0 then OfferMigration := True;
  end;
  Result := (EnableHost <> RemoveHost) and (not (MigrateHost or OfferMigration) or EnableHost) and
    not (MigrateHost and OfferMigration) and WizardSilent;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if EnableHost and not VerifyHostSetupUser then
    Result := 'Open Aurora on the active Windows console and approve elevation for the same Windows sign-in.';
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then Exit;
  if EnableHost then
  begin
    if OfferMigration then
      MigrateHost := MsgBox('Keep the existing Aurora remote-control pairings for the Windows lock-screen service?',
        mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
    ApplyHostSetup('Install', MigrateHost);
    if AskServiceSas then OfferServiceSas;
  end
  else begin
    ApplyHostSetup('Remove', False);
    if not HostServiceError then RestoreServiceSas;
  end;
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if HostServiceError then Result := 1;
end;
#else
const
  ServiceNotFound = 1060;
  RestartRequired = 3010;
#ifdef AuroraVirtualDisplay
  VirtualDisplayHelper = 'Install Virtual Display.exe';
  VirtualDisplayHash = '{#GetSHA256OfFile(AuroraSourceDir + "\Install Virtual Display.exe")}';
#endif
  PrivacyHelper = 'AuroraPrivacyOverlay.exe';
  PrivacyDirectory = '{commonpf64}\Aurora\Privacy';
  LegacyPrivacyDirectory = '{commonpf64}\Aurora Privacy';
  PrivacyAddOnDirectory = '{commonpf64}\Aurora\Privacy Add-on';
  LegacyPrivacyAddOnDirectory = '{commonpf64}\Aurora Privacy Add-on';
  ProtectedInstallerDirectory = '{commonpf64}\Aurora Installer';
  { Pinned ViGEmBus 1.22.0 bootstrapper DefaultProdCode. }
  GamepadProduct = '{966606F3-2745-49E9-BF15-5C3EAA4E9077}';
  DriverOwnerKey = 'SOFTWARE\Aurora\InstalledDrivers';

var
  GamepadRestartPending: Boolean;
  PrivacyWarning: String;
  HostServiceDeferred: Boolean;
#ifdef AuroraVirtualDisplay
  FoundOtherVirtualDisplay: Boolean;
  VirtualDisplayHelperPath: String;
  DisplayDriverRestartPending: Boolean;
  DisplayDriverError: String;
#endif

#include "PrivacyOverlaySetup.issinc"
#ifdef AuroraPatchFrom
#include "WindowsPatch.issinc"
#endif

#ifdef AuroraVirtualDisplay
function ExtractVirtualDisplayHelper: String;
begin
  if VirtualDisplayHelperPath = '' then
  begin
    ExtractTemporaryFile(VirtualDisplayHelper);
    VirtualDisplayHelperPath := ExpandConstant('{tmp}\' + VirtualDisplayHelper);
  end;
  Result := VirtualDisplayHelperPath;
end;

function ProbeVirtualDisplay(const Helper, Command: String): Boolean;
var
  Code: Integer;
begin
  if not Exec(Helper, Command, ExtractFileDir(Helper), SW_HIDE, ewWaitUntilTerminated, Code) then
    RaiseException('Could not start the virtual display probe: ' + SysErrorMessage(Code));
  if (Code <> 0) and (Code <> 1) then
    RaiseException(Format('Virtual display %s failed (Windows error %d).', [Command, Code]));
  Result := Code = 0;
end;
#endif

procedure InitializeWizard;
begin
  { Conflict notices are only displayed on the interactive Ready page. }
  if WizardSilent then Exit;
#ifdef AuroraPatchFrom
  Exit;
#endif
#ifdef AuroraVirtualDisplay
  try
    FoundOtherVirtualDisplay := ProbeVirtualDisplay(ExtractVirtualDisplayHelper, '/probe-conflicts');
  except
    Log('Virtual display probe skipped: ' + GetExceptionMessage);
  end;
#endif
end;

function UpdateReadyMemo(const Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine +
    'Aurora will configure remote hosting, drivers and enhanced privacy (including a local signing certificate).';
#ifdef AuroraVirtualDisplay
  if FoundOtherVirtualDisplay then
    Result := Result + NewLine + 'Display drivers may briefly restart and interrupt remote sessions.';
#endif
end;

function AppPathOverlaps(const AppPath, Reserved: String): Boolean;
var
  FullReserved, ShortReserved: String;
begin
  FullReserved := Lowercase(AddBackslash(ExpandConstant(Reserved)));
  ShortReserved := Lowercase(AddBackslash(GetShortName(ExpandConstant(Reserved))));
  Result := (Pos(FullReserved, AppPath) = 1) or (Pos(AppPath, FullReserved) = 1) or
    ((ShortReserved <> '\') and ((Pos(ShortReserved, AppPath) = 1) or (Pos(AppPath, ShortReserved) = 1)));
end;

function QueryGamepadDriver(var Code: Integer): Boolean;
begin
  Result := Exec(ExpandConstant('{sys}\sc.exe'), 'query ViGEmBus', '',
    SW_HIDE, ewWaitUntilTerminated, Code);
end;

function MsiQueryProductState(Product: String): Integer;
  external 'MsiQueryProductStateW@msi.dll stdcall';
function MsiGetProductInfo(Product, PropertyName, Buffer: String; var Count: Cardinal): Integer;
  external 'MsiGetProductInfoW@msi.dll stdcall';

function GamepadStamp: String;
var
  Cached: String;
  Count: Cardinal;
begin
  Result := '';
  if MsiQueryProductState(GamepadProduct) <> 5 then Exit;
  Count := 1024;
  SetLength(Cached, Count);
  if MsiGetProductInfo(GamepadProduct, 'LocalPackage', Cached, Count) <> 0 then Exit;
  SetLength(Cached, Count);
  if not FileExists(Cached) then Exit;
  try
    Result := Cached + '|' + GetSHA256OfFile(Cached);
  except
    Log('Could not verify the cached ViGEmBus package.');
  end;
end;

procedure RemoveOwnedGamepad;
var
  Stamp: String;
  Code: Integer;
begin
  if not RegQueryStringValue(HKLM64, DriverOwnerKey, 'ViGEmBus', Stamp) then Exit;
  if (Stamp <> '') and (CompareText(Stamp, GamepadStamp) = 0) then
  begin
    { Never execute a command or use a product code supplied by the registry marker. }
    if not Exec(ExpandConstant('{sys}\msiexec.exe'), '/x ' + GamepadProduct + ' /qn /norestart',
        ExpandConstant('{sys}'), SW_HIDE, ewWaitUntilTerminated, Code) then
      RaiseException('Could not start ViGEmBus removal: ' + SysErrorMessage(Code));
    if (Code <> 0) and (Code <> 1605) and (Code <> RestartRequired) then
      RaiseException(Format('Could not remove ViGEmBus (error %d). Retry uninstalling Aurora.', [Code]));
    GamepadRestartPending := Code = RestartRequired;
  end
  else Log('ViGEmBus ownership changed or cannot be verified. Leaving the driver installed.');
  RegDeleteValue(HKLM64, DriverOwnerKey, 'ViGEmBus');
  RegDeleteKeyIfEmpty(HKLM64, DriverOwnerKey);
  RegDeleteKeyIfEmpty(HKLM64, 'SOFTWARE\Aurora');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Installer, Stamp: String;
  AlreadyRegistered: Boolean;
  AppPath: String;
begin
  Result := '';
#ifdef AuroraPatchFrom
  VerifiedBase := False;
  try
    VerifiedBase := VerifyBase;
    if VerifiedBase then RestoreUpdates;
  except
    VerifiedBase := False;
    Log('Patch verification failed: ' + GetExceptionMessage);
  end;
  if not VerifiedBase then
  begin
    Log('Patch base mismatch. Full Setup required.');
    { Inno otherwise creates even a rejected /DIR during the empty run. }
    WizardForm.DirEdit.Text := ExpandConstant('{tmp}');
    Exit;
  end;
#else
  { A silent fallback must not convert a portable copy or move the
    registered install to a different copy of Aurora. }
  if WizardSilent and
     (FileExists(AddBackslash(WizardDirValue) + 'Components\Host\portable-host-setup') or
      ((RegisteredUninstaller <> '') and
       (CompareText(ExtractFileDir(RegisteredUninstaller), AddBackslash(WizardDirValue) + 'Installer') <> 0))) then
  begin
    Result := 'Run full Setup interactively to change the Aurora installation directory.';
    Exit;
  end;
  PrivacyWarning := '';
  HostServiceDeferred := False;
  AppPath := Lowercase(AddBackslash(WizardDirValue));
  if AppPathOverlaps(AppPath, HostServiceDirectory) or AppPathOverlaps(AppPath, HostServiceDirectory + '.previous') or
     AppPathOverlaps(AppPath, HostProfileDirectory) or AppPathOverlaps(AppPath, HostControlDirectory) then
  begin
    Result := 'Choose an application folder outside the protected Aurora host service directories.';
    Exit;
  end;
  if AppPathOverlaps(AppPath, ProtectedInstallerDirectory) or
     AppPathOverlaps(AppPath, LegacyPrivacyDirectory) or AppPathOverlaps(AppPath, LegacyPrivacyAddOnDirectory) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyDirectory))), AppPath) = 1) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyAddOnDirectory))), AppPath) = 1) then
  begin
    Result := 'Choose an application folder outside the protected Aurora installer and privacy overlay directories.';
    Exit;
  end;
  RememberUninstaller;
  if not RunPrivacyProvisioning('Prepare', '') then
  begin
    Result := 'Choose a local installation folder protected against replacement by other users. See the setup log.';
    Exit;
  end;
#endif
#if defined(AuroraHostServicePayload) && defined(AuroraPatchHost)
  HostServiceDeferred := not VerifyHostSetupUser;
  if HostServiceDeferred then Log('Could not verify the console user. Host setup deferred.');
#endif
#ifndef AuroraPatchGamepad
  Exit;
#endif
  if not QueryGamepadDriver(Code) then
  begin
    Result := 'Could not check the ViGEmBus driver: ' + SysErrorMessage(Code);
    Exit;
  end;
  if Code = 0 then
  begin
    Log('ViGEmBus is already installed.');
    Exit;
  end;
  if Code <> ServiceNotFound then
  begin
    Result := Format('Could not determine whether ViGEmBus is installed (Windows error %d).', [Code]);
    Exit;
  end;

  try
    ExtractTemporaryFile('{#ViGEmBusInstaller}');
    Installer := ExpandConstant('{tmp}\{#ViGEmBusInstaller}');
    if CompareText(GetSHA256OfFile(Installer), '{#ViGEmBusSha256}') <> 0 then
    begin
      Result := 'The ViGEmBus installer failed SHA-256 verification.';
      Exit;
    end;
  except
    Result := 'Could not prepare the ViGEmBus installer: ' + GetExceptionMessage;
    Exit;
  end;

  AlreadyRegistered := MsiQueryProductState(GamepadProduct) <> -1;
  Log('Installing the bundled ViGEmBus driver.');
  if not Exec(Installer, '/exenoui /qn /norestart', ExpandConstant('{tmp}'),
    SW_HIDE, ewWaitUntilTerminated, Code) then
    Result := 'Could not start the ViGEmBus installer: ' + SysErrorMessage(Code)
  else if Code = RestartRequired then
  begin
    GamepadRestartPending := True;
    Log('ViGEmBus requires a Windows restart before it can be used.');
  end
  else if Code <> 0 then
    Result := Format('ViGEmBus installation failed (exit code %d).', [Code])
  else if not QueryGamepadDriver(Code) or (Code <> 0) then
    Result := Format('The ViGEmBus installer finished, but Windows could not confirm the driver (error %d).', [Code]);

  if (Result = '') and not AlreadyRegistered then
  begin
    Stamp := GamepadStamp;
    if (Stamp = '') or not RegWriteStringValue(HKLM64, DriverOwnerKey, 'ViGEmBus', Stamp) then
      Log('ViGEmBus ownership could not be recorded. Uninstall will preserve it.');
  end;
end;

#ifdef AuroraVirtualDisplay
procedure ConfigureVirtualDisplay(const Command, Operation: String);
var
  Code: Integer;
  Arguments: String;
begin
  try
    Arguments := Command + '-silent';
    if not Exec(ExtractVirtualDisplayHelper, Arguments, ExpandConstant('{tmp}'),
      SW_HIDE, ewWaitUntilTerminated, Code) then
      DisplayDriverError := 'Could not start virtual display driver ' + Operation + ': ' + SysErrorMessage(Code)
    else if Code = RestartRequired then
      DisplayDriverRestartPending := True
    else if Code = 170 then
      DisplayDriverError := 'End active virtual display sessions before retrying driver ' + Operation + '.'
    else if Code <> 0 then
      DisplayDriverError := Format('Virtual display driver %s failed (Windows error %d).', [Operation, Code]);
  except
    DisplayDriverError := 'Could not run virtual display driver ' + Operation + ': ' + GetExceptionMessage;
  end;
  if DisplayDriverError <> '' then Log(DisplayDriverError);
end;

procedure InstallVirtualDisplay;
begin
  try
    ExtractTemporaryFile('MttVDD.inf');
    ExtractTemporaryFile('MttVDD.cat');
    ExtractTemporaryFile('MttVDD.dll');
    ConfigureVirtualDisplay('/setup', 'installation');
  except
    DisplayDriverError := 'Could not prepare the virtual display driver: ' + GetExceptionMessage;
    Log(DisplayDriverError);
  end;
end;

#endif

procedure CurStepChanged(CurStep: TSetupStep);
begin
#ifdef AuroraPatchFrom
  if not VerifiedBase then Exit;
  if CurStep = ssPostInstall then
  begin
#include AuroraPatchDir + "\AuroraRemoved.iss"
  end;
#else
  if CurStep = ssDone then
    FinishUninstallerMigration;
#endif
  if CurStep <> ssPostInstall then Exit;
#if defined(AuroraVirtualDisplay) && defined(AuroraPatchDisplay)
  InstallVirtualDisplay;
#endif
#ifdef AuroraPatchPrivacy
  if not InstallPrivacyOverlay then
  begin
    PrivacyWarning := 'Setup could not enable enhanced privacy. Standard privacy mode is available.';
    Log(PrivacyWarning);
  end;
#endif
#if defined(AuroraHostServicePayload) && defined(AuroraPatchHost)
  { Never import a user's pairing keys implicitly during a new service install. }
  if not HostServiceDeferred then
    begin
      HostServiceError := not RunHostSetup('Install', False);
#ifndef AuroraPatchFrom
      if not WizardSilent then OfferServiceSas;
#endif
    end;
#endif
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
  begin
    if GamepadRestartPending then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'Restart Windows when convenient to use the virtual gamepad.';
    if PrivacyWarning <> '' then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 + PrivacyWarning;
    if HostServiceError then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'The Aurora host service could not be configured. See the Setup log.';
    if HostServiceDeferred then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'Aurora is installed. To enable lock-screen hosting, open Aurora as the user who will host and retry from the app.';
#ifdef AuroraVirtualDisplay
    if DisplayDriverRestartPending then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'Restart Windows to finish configuring the virtual display driver.';
    if DisplayDriverError <> '' then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        DisplayDriverError + ' Run Setup again to retry.';
#endif
  end;
end;

#ifdef AuroraVirtualDisplay
procedure UninstallVirtualDisplay;
var
  Installed, Helper: String;
  Code: Integer;
begin
  Installed := ExpandConstant('{app}\' + VirtualDisplayHelper);
  if not FileExists(Installed) then Exit;
  { A custom app folder can be user-writable. Verify and run a private copy. }
  Helper := ExpandConstant('{tmp}\' + VirtualDisplayHelper);
  if not CopyFile(Installed, Helper, True) or
     (CompareText(GetSHA256OfFile(Helper), VirtualDisplayHash) <> 0) then
    RaiseException('Could not verify the installed virtual display helper. Repair Aurora and retry uninstalling.');
  if not ProbeVirtualDisplay(Helper, '/probe-owned') then Exit;
  if not Exec(Helper, '/remove-silent', ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, Code) then
    RaiseException('Could not start virtual display removal: ' + SysErrorMessage(Code))
  else if Code = 170 then
    RaiseException('End active virtual display sessions, then retry uninstalling Aurora.')
  else if Code = RestartRequired then
    DisplayDriverRestartPending := True
  else if Code <> 0 then
    RaiseException(Format('Virtual display removal returned Windows error %d: %s', [Code, SysErrorMessage(Code)]));
end;
#endif

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep <> usUninstall then Exit;
  if CompareText(ExtractFileDir(ExpandConstant('{uninstallexe}')), ExpandConstant('{app}\Installer')) <> 0 then
    RaiseException('Run the registered Aurora uninstaller.');
  if (RegKeyExists(HKLM, HostServiceKey) or DirExists(ExpandConstant('{app}\Service')) or
      DirExists(ExpandConstant(HostProfileDirectory))) and not RunHostSetup('Remove', False) then
    RaiseException('Could not remove the Aurora host service. See the uninstall log and retry uninstalling.');
  RestoreServiceSas;
#ifdef AuroraVirtualDisplay
  UninstallVirtualDisplay;
#endif
  if DirExists(ExpandConstant(PrivacyDirectory)) or DirExists(ExpandConstant(LegacyPrivacyDirectory)) then
    if not RunPrivacyProvisioning('Remove', '') then
      RaiseException('Could not remove the enhanced privacy overlay. Close any active Aurora host session and retry uninstalling.');
  RemoveOwnedGamepad;
end;

function UninstallNeedRestart: Boolean;
begin
  Result := GamepadRestartPending;
#ifdef AuroraVirtualDisplay
  Result := Result or DisplayDriverRestartPending;
#endif
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
#ifdef AuroraPatchFrom
  if not VerifiedBase then
  begin
    Result := 42;
    Exit;
  end;
#endif
  if GamepadRestartPending then
    Result := RestartRequired;
#ifdef AuroraVirtualDisplay
  if DisplayDriverRestartPending then
    Result := RestartRequired;
  if (DisplayDriverError <> '') and WizardSilent then
    Result := 1;
#endif
  if WizardSilent and (HostServiceError or HostServiceDeferred or (PrivacyWarning <> '')) then Result := 1;
end;
#endif
