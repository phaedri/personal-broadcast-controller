#ifndef AppVersion
  #error AppVersion must be supplied by build-installer.ps1
#endif
#ifndef AppExe
  #error AppExe must be supplied by build-installer.ps1
#endif
#ifndef OutputPath
  #define OutputPath "..\dist"
#endif
#ifdef InstallerTest
  #define ProductId "PBC-Installer-Isolated-Test"
  #define DisplayName "PBC Installer Test"
  #define InstallDir TestRoot + "\install"
  #define SettingsDir TestRoot + "\preferences"
  #define RunKey "Software\PersonalBroadcastController\InstallerTests"
  #define RunName "Startup"
  #define MutexName "Local\PersonalBroadcastController.InstallerTest"
  #define PackageName "PBC-Test-" + AppVersion
#else
  #define ProductId "{{C1A417B2-6C5D-4F27-B7EA-1F304B22718B}"
  #define DisplayName "Personal Broadcast Controller"
  #define InstallDir "{localappdata}\Programs\PersonalBroadcastController"
  #define SettingsDir "{localappdata}\PersonalBroadcastController"
  #define RunKey "Software\Microsoft\Windows\CurrentVersion\Run"
  #define RunName "PersonalBroadcastController"
  #define MutexName "Local\PersonalBroadcastController.Preferences"
  #define PackageName "PersonalBroadcastController-" + AppVersion + "-Setup-x64"
#endif

[Setup]
AppId={#ProductId}
AppName={#DisplayName}
AppVersion={#AppVersion}
AppVerName={#DisplayName} {#AppVersion}
VersionInfoVersion={#AppVersion}.0
DefaultDirName={#InstallDir}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
OutputDir={#OutputPath}
OutputBaseFilename={#PackageName}
SetupIconFile=..\assets\app.ico
UninstallDisplayIcon={app}\PersonalBroadcastController.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
AppMutex={#MutexName}
CloseApplications=no
RestartApplications=no
Uninstallable=yes
UninstallDisplayName={#DisplayName}
DisableWelcomePage=no
SetupLogging=yes

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; Flags: unchecked

[Files]
Source: "{#AppExe}"; DestDir: "{app}"; DestName: "PersonalBroadcastController.exe"; Flags: ignoreversion
Source: "START-HERE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\{#DisplayName}"; Filename: "{app}\PersonalBroadcastController.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\{#DisplayName}"; Filename: "{app}\PersonalBroadcastController.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
#ifdef InstallerTest
Filename: "{app}\PersonalBroadcastController.exe"; Parameters: "--self-test"; WorkingDir: "{app}"; Flags: runhidden waituntilterminated; Check: RelaunchUpdate
#else
Filename: "{app}\PersonalBroadcastController.exe"; Parameters: "--updated"; WorkingDir: "{app}"; Flags: nowait; Check: RelaunchUpdate
#endif
Filename: "{app}\PersonalBroadcastController.exe"; Description: "Open {#DisplayName}"; Flags: nowait postinstall skipifsilent unchecked

[Code]
var
  RemovePreferences, Updating: Boolean;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and Updating then begin
    WizardForm.FinishedHeadingLabel.Caption := 'PBC updated successfully';
    WizardForm.FinishedLabel.Caption := 'Personal Broadcast Controller {#AppVersion} is installed and ready to use.';
  end;
end;

function InstalledStartupCommand: String;
begin
  Result := '"' + ExpandConstant('{app}\PersonalBroadcastController.exe') + '" --windows-startup';
end;

function IsPBCStartupCommand(Value: String): Boolean;
var
  EndQuote: Integer;
  Executable: String;
begin
  Result := False;
  if Copy(Value, 1, 1) <> '"' then Exit;
  Delete(Value, 1, 1);
  EndQuote := Pos('"', Value);
  if EndQuote = 0 then Exit;
  Executable := Copy(Value, 1, EndQuote - 1);
  Result := (CompareText(ExtractFileName(Executable), 'PersonalBroadcastController.exe') = 0) and
    (Copy(Value, EndQuote + 1, Length(Value)) = ' --windows-startup');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Command: String;
begin
  if CurStep = ssInstall then
    Updating := FileExists(ExpandConstant('{app}\PersonalBroadcastController.exe'));
  if CurStep = ssPostInstall then begin
    { Preserve an existing opt-in, including migration from a portable build.
      Never enable Windows startup if no PBC startup command exists. }
    if RegQueryStringValue(HKCU, '{#RunKey}', '{#RunName}', Command) and IsPBCStartupCommand(Command) then
      if not RegWriteStringValue(HKCU, '{#RunKey}', '{#RunName}', InstalledStartupCommand) then
        MsgBox('The application was installed, but the Windows startup entry could not be updated. Toggle Launch with Windows off and on in PBC.', mbInformation, MB_OK);
  end;
end;

function HasParameter(const Value: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Value) = 0 then begin
      Result := True;
      Exit;
    end;
end;

function RelaunchUpdate: Boolean;
begin
  Result := Updating and WizardSilent and HasParameter('/PBCUPDATE=1');
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Command, Settings: String;
begin
  if CurUninstallStep = usUninstall then begin
    RemovePreferences := HasParameter('/REMOVEPREFERENCES=1');
    if not UninstallSilent then
      RemovePreferences := MsgBox('Also remove your saved PBC preferences?' + #13#10 + #13#10 +
        'Choose No to keep them for a later reinstall. Your holding images will not be deleted.',
        mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
    { Do not remove a startup entry that the user redirected elsewhere. }
    if RegQueryStringValue(HKCU, '{#RunKey}', '{#RunName}', Command) and
       (CompareText(Command, InstalledStartupCommand) = 0) then
      RegDeleteValue(HKCU, '{#RunKey}', '{#RunName}');
  end;
  if (CurUninstallStep = usPostUninstall) and RemovePreferences then begin
    Settings := ExpandConstant('{#SettingsDir}');
    { Delete only our known settings files, never arbitrary directory contents. }
    DeleteFile(Settings + '\settings.json');
    DeleteFile(Settings + '\settings.json.bak');
    DeleteFile(Settings + '\settings.json.tmp');
    RemoveDir(Settings);
  end;
end;
