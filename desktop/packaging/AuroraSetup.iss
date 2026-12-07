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
#else
[Setup]
AppId={{2EBC707A-8C2F-45C4-9F9C-BAD150CB483B}
AppName=Aurora
AppVersion={#AuroraVersion}
VersionInfoVersion={#AuroraVersion}
DefaultDirName={autopf}\Aurora
DisableDirPage=no
DisableProgramGroupPage=yes
UninstallFilesDir={code:UninstallDirectory}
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
OutputBaseFilename=AuroraSetup
WizardStyle=modern
Compression=lzma2/fast
SolidCompression=yes

[Files]
Source: "{#AuroraPrivacyOverlay}"; Flags: dontcopy
#ifdef AuroraVirtualDisplay
Source: "{#AuroraSourceDir}\Install Virtual Display.exe"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.inf"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.cat"; Flags: dontcopy
Source: "{#AuroraSourceDir}\Components\VirtualDisplay\MttVDD.dll"; Flags: dontcopy
#endif
Source: "{#AuroraSourceDir}\Components\ViGEmBus\{#ViGEmBusInstaller}"; DestDir: "{app}\Components\ViGEmBus"; Flags: ignoreversion
Source: "{#AuroraSourceDir}\*"; DestDir: "{app}"; Excludes: "\Components\ViGEmBus\{#ViGEmBusInstaller},\Components\Host\portable-host-setup"; Flags: ignoreversion recursesubdirs createallsubdirs

[InstallDelete]
Type: files; Name: "{app}\Components\Host\portable-host-setup"

[Dirs]
Name: "{commonpf64}\Aurora Installer"; Check: HasProtectedUninstaller; Flags: uninsalwaysuninstall

[Tasks]
#ifdef AuroraVirtualDisplay
Name: virtualdisplay; Description: "Install virtual display driver (MttVDD 26.12.3, required for blank-screen privacy and extra virtual displays)"; Flags: unchecked
#endif
Name: privacyoverlay; Description: "Enable enhanced privacy (UIAccess, installs a local signing certificate)"; Flags: unchecked
#ifdef AuroraHostServicePayload
Name: hostservice; Description: "Enable hosting while Windows is locked"
Name: hostservice\migratepairs; Description: "Authorize copying this Windows user's paired controllers and host certificate and key into the protected service"; Flags: unchecked
#endif

[Icons]
Name: "{autoprograms}\Aurora"; Filename: "{app}\Aurora.exe"; WorkingDir: "{app}"
#endif

#ifdef AuroraHostServicePayload
[Files]
Source: "{#AuroraHostServicePayload}"; Flags: dontcopy
#endif

[Code]
const
  HostServiceTask = 'hostservice';
  HostMigrationTask = 'hostservice\migratepairs';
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
  Payload, Consent: String;
begin
  Result := False;
  try
    Payload := '';
    Consent := '';
    if Migrate then Consent := '1';
    if Mode = 'Install' then
    begin
      ExtractTemporaryFile(HostPayloadName);
      Payload := ExpandConstant('{tmp}\' + HostPayloadName);
    end;
    if not SetHostSetupEnvironment('AURORA_HOST_SETUP_MODE', Mode) or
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
  SetHostSetupEnvironment('AURORA_HOST_SETUP_MODE', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_PAYLOAD', '');
  SetHostSetupEnvironment('AURORA_HOST_SETUP_MIGRATE', '');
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
  EnableHost, RemoveHost, MigrateHost, OfferMigration: Boolean;

function InitializeSetup: Boolean;
var
  I: Integer;
begin
  for I := 1 to ParamCount do
  begin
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
  end
  else ApplyHostSetup('Remove', False);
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
  VirtualDisplayTask = 'virtualdisplay';
  VirtualDisplayHelper = 'Install Virtual Display.exe';
  VirtualDisplayHash = '{#GetSHA256OfFile(AuroraSourceDir + "\Install Virtual Display.exe")}';
#endif
  PrivacyTask = 'privacyoverlay';
  PrivacyHelper = 'AuroraPrivacyOverlay.exe';
  PrivacyDirectory = '{commonpf64}\Aurora Privacy';
  PrivacyAddOnDirectory = '{commonpf64}\Aurora Privacy Add-on';
  ProtectedInstallerDirectory = '{commonpf64}\Aurora Installer';
  ProtectedUninstallerSetting = 'ProtectedPrivacyUninstaller';

var
  GamepadRestartPending: Boolean;
  PrivacyWarning: String;
  ProtectedUninstaller: Boolean;
  FoundInstalledPrivacyOverlay: Boolean;
  HostServiceDeferred: Boolean;
#ifdef AuroraVirtualDisplay
  FoundInstalledVirtualDisplay, FoundOtherVirtualDisplay: Boolean;
  VirtualDisplayHelperPath: String;
  DisplayDriverRestartPending: Boolean;
  DisplayDriverError: String;
#endif

function HasProtectedUninstaller: Boolean;
begin
  Result := ProtectedUninstaller;
end;

function UninstallDirectory(Param: String): String;
begin
  if ProtectedUninstaller then
    Result := ExpandConstant(ProtectedInstallerDirectory)
  else
    Result := ExpandConstant('{app}');
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  if ProtectedUninstaller then
    SetPreviousData(PreviousDataKey, ProtectedUninstallerSetting, '1');
end;

#include "PrivacyOverlaySetup.issinc"

function HasExplicitTaskOptions: Boolean;
var
  I: Integer;
  Argument: String;
begin
  Result := True;
  for I := 1 to ParamCount do
  begin
    Argument := Lowercase(ParamStr(I));
    if (Pos('/tasks=', Argument) = 1) or (Pos('/mergetasks=', Argument) = 1) or
       (Pos('/loadinf=', Argument) = 1) then Exit;
  end;
  Result := False;
end;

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
#ifdef AuroraVirtualDisplay
  try
    FoundInstalledVirtualDisplay := ProbeVirtualDisplay(ExtractVirtualDisplayHelper, '/probe-owned');
    FoundOtherVirtualDisplay := ProbeVirtualDisplay(ExtractVirtualDisplayHelper, '/probe-conflicts');
  except
    FoundInstalledVirtualDisplay := False;
    FoundOtherVirtualDisplay := False;
    Log('Virtual display probe skipped during wizard initialization: ' + GetExceptionMessage);
  end;
  if not HasExplicitTaskOptions then
  begin
    if FoundInstalledVirtualDisplay then WizardSelectTasks(VirtualDisplayTask)
    else WizardSelectTasks('!' + VirtualDisplayTask);
  end;
#endif
  { Inno restores remembered tasks. Also resume an already provisioned overlay. }
  FoundInstalledPrivacyOverlay := FileExists(ExpandConstant(PrivacyDirectory + '\' + PrivacyHelper)) and
    RunPrivacyProvisioning('Probe', '');
  if FoundInstalledPrivacyOverlay and not HasExplicitTaskOptions and not WizardIsTaskSelected(PrivacyTask) then
    WizardSelectTasks(PrivacyTask);
#ifdef AuroraHostServicePayload
  if not HasExplicitTaskOptions then
  begin
    if RegKeyExists(HKLM, HostServiceKey) then WizardSelectTasks(HostServiceTask);
    WizardSelectTasks('!' + HostMigrationTask);
  end;
#endif
end;

function UpdateReadyMemo(const Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine +
    'ViGEmBus virtual gamepad driver will be installed if it is missing.';
#ifdef AuroraVirtualDisplay
  if WizardIsTaskSelected(VirtualDisplayTask) then
  begin
    Result := Result + NewLine + NewLine + 'Virtual display driver (MttVDD 26.12.3)' + NewLine +
      Space + 'Setup will install or upgrade the driver and restore your display layout and HDR settings.';
    if FoundOtherVirtualDisplay then
      Result := Result + NewLine + Space + 'Another virtual display driver was detected. ' +
        'Sibling UMDF display drivers will briefly restart and remote sessions may be interrupted.';
  end
  else if FoundInstalledVirtualDisplay then
    Result := Result + NewLine + 'Setup will remove the Aurora virtual display driver.';
#endif
  if WizardIsTaskSelected(PrivacyTask) then
    Result := Result + NewLine + NewLine + 'Enhanced privacy overlay (UIAccess)' + NewLine +
      Space + 'Setup will install a local, public code-signing certificate for this Windows PC.';
#ifdef AuroraHostServicePayload
  if WizardIsTaskSelected(HostServiceTask) then
  begin
    Result := Result + NewLine + NewLine + 'Aurora host service' + NewLine +
      Space + 'Setup will register the service for manual startup and leave it stopped.';
    if WizardIsTaskSelected(HostMigrationTask) then
      Result := Result + NewLine + Space +
        'During first setup, copy this Windows user''s paired controllers and host certificate and key.';
  end
  else if RegKeyExists(HKLM, HostServiceKey) then
    Result := Result + NewLine + NewLine + 'Setup will remove the lock-screen service and its separate profile.';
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

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Installer: String;
  ExistingProtectedInstall: Boolean;
  ServiceNeedsProtectedUninstaller: Boolean;
  AppPath: String;
begin
  Result := '';
  PrivacyWarning := '';
  ProtectedUninstaller := False;
  HostServiceDeferred := False;
  AppPath := Lowercase(AddBackslash(WizardDirValue));
  if AppPathOverlaps(AppPath, HostServiceDirectory) or AppPathOverlaps(AppPath, HostServiceDirectory + '.previous') or
     AppPathOverlaps(AppPath, HostProfileDirectory) or AppPathOverlaps(AppPath, HostControlDirectory) then
  begin
    Result := 'Choose an application folder outside the protected Aurora host service directories.';
    Exit;
  end;
  if (Pos(Lowercase(AddBackslash(ExpandConstant(ProtectedInstallerDirectory))), AppPath) = 1) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyDirectory))), AppPath) = 1) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyAddOnDirectory))), AppPath) = 1) then
  begin
    Result := 'Choose an application folder outside the protected Aurora installer and privacy overlay directories.';
    Exit;
  end;
  ExistingProtectedInstall := FoundInstalledPrivacyOverlay or (GetPreviousData(ProtectedUninstallerSetting, '') = '1');
  ServiceNeedsProtectedUninstaller := RegKeyExists(HKLM, HostServiceKey);
#ifdef AuroraHostServicePayload
  { The installed app includes the same opt-in entry point for users who defer Setup. }
  ServiceNeedsProtectedUninstaller := True;
  if WizardIsTaskSelected(HostServiceTask) then
  begin
    HostServiceDeferred := not VerifyHostSetupUser;
    if HostServiceDeferred then
      Log('The original and elevated Windows identities could not be matched. Continuing with the standard Aurora installation.');
  end;
#endif
  if ExistingProtectedInstall or ServiceNeedsProtectedUninstaller or WizardIsTaskSelected(PrivacyTask) then
  begin
    ProtectedUninstaller := RunPrivacyProvisioning('Prepare', '');
    if not ProtectedUninstaller then
    begin
      if ExistingProtectedInstall or ServiceNeedsProtectedUninstaller then
      begin
        Result := 'Could not verify the protected Aurora uninstaller for this upgrade. See the setup log.';
        Exit;
      end;
      PrivacyWarning := 'Setup could not enable the enhanced privacy overlay. Standard privacy mode is available.';
    end;
  end;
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
end;

#ifdef AuroraVirtualDisplay
procedure ConfigureVirtualDisplay(const Command, Operation: String);
var
  Code: Integer;
  Arguments: String;
begin
  try
    Arguments := Command;
    if WizardSilent then Arguments := Arguments + '-silent';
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

procedure RemoveVirtualDisplay;
begin
  ConfigureVirtualDisplay('/remove', 'removal');
end;
#endif

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then Exit;
#ifdef AuroraVirtualDisplay
  if WizardIsTaskSelected(VirtualDisplayTask) then InstallVirtualDisplay
  else if FoundInstalledVirtualDisplay then RemoveVirtualDisplay;
#endif
  if PrivacyWarning <> '' then Log(PrivacyWarning);
  if not ProtectedUninstaller then Exit;
  if WizardIsTaskSelected(PrivacyTask) then
  begin
    if not InstallPrivacyOverlay then
      PrivacyWarning := 'Setup could not enable the enhanced privacy overlay. Standard privacy mode is available.';
  end
  else if DirExists(ExpandConstant(PrivacyDirectory)) then
  begin
    if not RunPrivacyProvisioning('Remove', '') then
      PrivacyWarning := 'Setup could not remove the previous enhanced privacy overlay. See the setup log.';
  end;

  if PrivacyWarning <> '' then Log(PrivacyWarning);
#ifdef AuroraHostServicePayload
  if WizardIsTaskSelected(HostServiceTask) then
  begin
    if not HostServiceDeferred then
      HostServiceError := not RunHostSetup('Install', WizardIsTaskSelected(HostMigrationTask));
  end
  else if RegKeyExists(HKLM, HostServiceKey) or DirExists(ExpandConstant(HostProfileDirectory)) or
     DirExists(ExpandConstant(HostServiceDirectory)) or DirExists(ExpandConstant(HostControlDirectory)) or
     DirExists(ExpandConstant(HostServiceDirectory + '.previous')) then
    ApplyHostSetup('Remove', False);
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
    Log('Could not start virtual display removal: ' + SysErrorMessage(Code))
  else if Code = 170 then
    RaiseException('End active virtual display sessions, then retry uninstalling Aurora.')
  else if Code = RestartRequired then
    Log('Virtual display removal requires a Windows restart to complete cleanup.')
  else if Code <> 0 then
    Log(Format('Virtual display removal returned Windows error %d: %s', [Code, SysErrorMessage(Code)]));
end;
#endif

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  { Called after confirmation, before Inno removes its uninstall entry. }
  if CurUninstallStep <> usUninstall then Exit;
#ifdef AuroraVirtualDisplay
  UninstallVirtualDisplay;
#endif
  if CompareText(ExtractFileDir(ExpandConstant('{uninstallexe}')),
       ExpandConstant(ProtectedInstallerDirectory)) <> 0 then Exit;
  if (RegKeyExists(HKLM, HostServiceKey) or DirExists(ExpandConstant(HostProfileDirectory)) or
     DirExists(ExpandConstant(HostServiceDirectory)) or DirExists(ExpandConstant(HostControlDirectory)) or
     DirExists(ExpandConstant(HostServiceDirectory + '.previous'))) and not RunHostSetup('Remove', False) then
    RaiseException('Could not remove the Aurora host service. See the uninstall log and retry uninstalling.');
  if DirExists(ExpandConstant(PrivacyDirectory)) then
    if not RunPrivacyProvisioning('Remove', '') then
      RaiseException('Could not remove the enhanced privacy overlay. Close any active Aurora host session and retry uninstalling.');
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if GamepadRestartPending then
    Result := RestartRequired;
#ifdef AuroraVirtualDisplay
  if DisplayDriverRestartPending then
    Result := RestartRequired;
  if (DisplayDriverError <> '') and WizardSilent then
    Result := 1;
#endif
  { Service provisioning failures do not prevent use of the desktop app. }
end;
#endif
