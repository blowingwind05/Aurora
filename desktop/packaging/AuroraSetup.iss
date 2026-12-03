#define ViGEmBusInstaller "ViGEmBus_1.22.0_x64_x86_arm64.exe"
#define ViGEmBusSha256 "89220A7865076B342892F98865F3499FB7C4CFD673159E89D352C360FD014C6A"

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
Source: "{#AuroraSourceDir}\*"; DestDir: "{app}"; Excludes: "\Components\ViGEmBus\{#ViGEmBusInstaller}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Dirs]
Name: "{commonpf64}\Aurora Installer"; Check: HasProtectedUninstaller; Flags: uninsalwaysuninstall

[Tasks]
Name: privacyoverlay; Description: "Enable enhanced privacy (UIAccess, installs a local signing certificate)"; Flags: unchecked

[Icons]
Name: "{autoprograms}\Aurora"; Filename: "{app}\Aurora.exe"; WorkingDir: "{app}"

[Code]
const
  ServiceNotFound = 1060;
  RestartRequired = 3010;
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
#ifdef AuroraVirtualDisplay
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

procedure InitializeWizard;
begin
  { Inno restores remembered tasks. Also resume an already provisioned overlay. }
  FoundInstalledPrivacyOverlay := FileExists(ExpandConstant(PrivacyDirectory + '\' + PrivacyHelper)) and
    RunPrivacyProvisioning('Probe', '');
  if FoundInstalledPrivacyOverlay and not HasExplicitTaskOptions and not WizardIsTaskSelected(PrivacyTask) then
    WizardSelectTasks(PrivacyTask);
end;

function UpdateReadyMemo(const Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := MemoDirInfo + NewLine + NewLine +
    'ViGEmBus virtual gamepad driver will be installed if it is missing.';
#ifdef AuroraVirtualDisplay
  Result := Result + NewLine + 'The virtual display driver will be installed if it is missing.';
#endif
  if WizardIsTaskSelected(PrivacyTask) then
    Result := Result + NewLine + NewLine + 'Enhanced privacy overlay (UIAccess)' + NewLine +
      Space + 'Setup will install a local, public code-signing certificate for this Windows PC.';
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
  AppPath: String;
begin
  Result := '';
  PrivacyWarning := '';
  ProtectedUninstaller := False;
  AppPath := Lowercase(AddBackslash(WizardDirValue));
  if (Pos(Lowercase(AddBackslash(ExpandConstant(ProtectedInstallerDirectory))), AppPath) = 1) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyDirectory))), AppPath) = 1) or
     (Pos(Lowercase(AddBackslash(ExpandConstant(PrivacyAddOnDirectory))), AppPath) = 1) then
  begin
    Result := 'Choose an application folder outside the protected Aurora installer and privacy overlay directories.';
    Exit;
  end;
  ExistingProtectedInstall := FoundInstalledPrivacyOverlay or (GetPreviousData(ProtectedUninstallerSetting, '') = '1');
  if ExistingProtectedInstall or WizardIsTaskSelected(PrivacyTask) then
  begin
    ProtectedUninstaller := RunPrivacyProvisioning('Prepare', '');
    if not ProtectedUninstaller then
    begin
      if ExistingProtectedInstall then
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
procedure InstallVirtualDisplay;
var
  Code: Integer;
  Command: String;
begin
  try
    { Execute the helper extracted privately by Setup, even for a custom app directory. }
    ExtractTemporaryFile('Install Virtual Display.exe');
    ExtractTemporaryFile('MttVDD.inf');
    ExtractTemporaryFile('MttVDD.cat');
    ExtractTemporaryFile('MttVDD.dll');
    if WizardSilent then Command := '/setup-silent' else Command := '/setup';
    if not Exec(ExpandConstant('{tmp}\Install Virtual Display.exe'), Command,
      ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, Code) then
      DisplayDriverError := 'Could not start the virtual display installer: ' + SysErrorMessage(Code)
    else if Code = RestartRequired then
      DisplayDriverRestartPending := True
    else if Code <> 0 then
      DisplayDriverError := Format('Virtual display driver installation failed (Windows error %d).', [Code]);
  except
    DisplayDriverError := 'Could not prepare the virtual display driver: ' + GetExceptionMessage;
  end;
  if DisplayDriverError <> '' then Log(DisplayDriverError);
end;
#endif

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssPostInstall then Exit;
#ifdef AuroraVirtualDisplay
  InstallVirtualDisplay;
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
#ifdef AuroraVirtualDisplay
    if DisplayDriverRestartPending then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'Restart Windows when convenient to use virtual displays.';
    if DisplayDriverError <> '' then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        DisplayDriverError + ' You can retry with Install Virtual Display.exe in the Aurora folder.';
#endif
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  { Called after confirmation, before Inno removes its uninstall entry. }
  if (CurUninstallStep = usUninstall) and
     (CompareText(ExtractFileDir(ExpandConstant('{uninstallexe}')),
       ExpandConstant(ProtectedInstallerDirectory)) = 0) and DirExists(ExpandConstant(PrivacyDirectory)) then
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
end;
