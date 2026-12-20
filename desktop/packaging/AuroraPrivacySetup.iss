#define PrivacyAddOnDir "{commonpf64}\Aurora\Privacy Add-on"

[Setup]
AppId={{5A7E5000-F0B2-44B3-99F4-668312C9E129}
AppName=Aurora Enhanced Privacy
AppPublisher=Aurora Project
AppVersion={#AuroraVersion}
VersionInfoVersion={#AuroraVersion}
DefaultDirName={#PrivacyAddOnDir}
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
SetupIconFile={#AuroraIcon}
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.19041
PrivilegesRequired=admin
SetupLogging=yes
UninstallLogging=yes
OutputBaseFilename=AuroraPrivacySetup
WizardStyle=modern
Compression=lzma2/fast

[Files]
Source: "{#AuroraPrivacyOverlay}"; Flags: dontcopy

[Dirs]
Name: "{commonpf64}\Aurora"; Flags: uninsalwaysuninstall
Name: "{app}"; Flags: uninsalwaysuninstall

[Code]
const
  PrivacyHelper = 'AuroraPrivacyOverlay.exe';
  PrivacyDirectory = '{#PrivacyAddOnDir}';
  InstallError = 'Windows could not enable enhanced privacy. See the setup log for details.';

var
  ProvisioningFailed: Boolean;

#include "PrivacyOverlaySetup.issinc"

function UpdateReadyMemo(const Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := 'Setup will install the enhanced privacy overlay and a local public code-signing certificate on this PC.' +
    NewLine + NewLine + 'Aurora can use the overlay from the control center after installation.';
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  RememberUninstaller;
  if not RunPrivacyProvisioning('Prepare', '') then
    Result := 'Setup could not prepare the protected privacy overlay directory. See the setup log.';
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssDone then FinishUninstallerMigration;
  if CurStep = ssPostInstall then
    ProvisioningFailed := not InstallPrivacyOverlay;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and ProvisioningFailed then
  begin
    WizardForm.FinishedHeadingLabel.Caption := 'Enhanced privacy setup failed';
    WizardForm.FinishedLabel.Caption := InstallError;
  end;
end;

function GetCustomSetupExitCode: Integer;
begin
  if ProvisioningFailed then Result := 1 else Result := 0;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep = usUninstall) and
     (CompareText(ExtractFileDir(ExpandConstant('{uninstallexe}')), ExpandConstant(PrivacyDirectory)) = 0) and
     DirExists(ExpandConstant(PrivacyDirectory)) then
    if not RunPrivacyProvisioning('Remove', '') then
      RaiseException('Could not remove the enhanced privacy overlay. Close any active Aurora host session and retry uninstalling.');
end;
