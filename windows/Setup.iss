; Inno Setup 6.7.3. Package only reviewed source files and the freshly built tray.
#define Tray "..\build\NP Virtual Monitor.exe"
#define Version GetStringFileInfo(Tray, "ProductVersion")
#define Profile "{localappdata}\NoPassthroughVirtualMonitor"

[Setup]
AppId=NoPassthroughVirtualMonitor
AppName=NP Virtual Monitor
AppVersion={#Version}
AppPublisher={#GetStringFileInfo(Tray, "CompanyName")}
AppPublisherURL=https://sorek.uk/
AppCopyright={#GetStringFileInfo(Tray, "LegalCopyright")}
VersionInfoVersion={#Version}.0
VersionInfoDescription=NP Virtual Monitor Setup
DefaultDirName={#Profile}
UsePreviousAppDir=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableWelcomePage=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
CloseApplications=no
RestartApplications=no
UninstallFilesDir={app}\bin
UninstallDisplayIcon={app}\bin\NP Virtual Monitor.exe
OutputDir=..\dist
OutputBaseFilename=NP-Virtual-Monitor-Setup-{#Version}-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern dynamic
SetupIconFile=artwork\monitor.ico
WizardImageFile=artwork\welcome.png
WizardImageFileDynamicDark=artwork\welcome.png
WizardSmallImageFile=artwork\monitor.png
WizardSmallImageFileDynamicDark=artwork\monitor.png

[Messages]
WelcomeLabel1=Set up NP Virtual Monitor
WelcomeLabel2=No Passthrough Virtual Monitor extends your Windows desktop to a TV connected to Linux. Keep your existing monitors and choose which apps send sound to the TV.%n%nSetup installs the native Windows tray for your account. You will need the Parsec display driver, portable Sunshine and a Linux receiver. Separate audio also requires a dedicated playback device.
WizardSelectTasks=Shortcuts and sign-in
SelectTasksDesc=Choose how you want to use NP Virtual Monitor.
SelectTasksLabel2=The tray starts disconnected. Left-click or right-click its icon to open the menu, then choose Connect TV or Disconnect TV.
FinishedHeadingLabel=NP Virtual Monitor is installed
FinishedLabel=Follow the setup guide to select your virtual display, configure the firewall and pair the receiver. You can reopen the guide from About NP Virtual Monitor.

[Tasks]
Name: "startup"; Description: "Start with Windows"
Name: "desktop"; Description: "Put a connect / disconnect shortcut on my desktop"

[Files]
Source: "{#Tray}"; DestDir: "{app}\bin"; Flags: ignoreversion
Source: "sunshine.conf"; DestDir: "{app}\bin\templates"; Flags: ignoreversion
Source: "apps.json"; DestDir: "{app}\bin\templates"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}\bin"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\SETUP.md"; DestDir: "{app}\bin"; DestName: "SETUP.txt"; Flags: ignoreversion
; Settings and portable host configuration belong to the user, even after removal.
Source: "settings.example.json"; DestDir: "{app}"; DestName: "settings.json"; Flags: onlyifdoesntexist uninsneveruninstall; Check: NewProfile; AfterInstall: SetReceiver
Source: "sunshine.conf"; DestDir: "{app}\host\config"; Flags: onlyifdoesntexist uninsneveruninstall; Check: NewProfile
Source: "apps.json"; DestDir: "{app}\host\config"; Flags: onlyifdoesntexist uninsneveruninstall; Check: NewProfile

[InstallDelete]
Type: files; Name: "{userstartup}\NP Virtual Monitor.lnk"; Tasks: not startup
Type: files; Name: "{userdesktop}\NP Virtual Monitor.lnk"; Tasks: not desktop
Type: files; Name: "{userstartup}\TV Monitor.lnk"; Check: LegacyShortcut('{userstartup}', '--tray')
Type: files; Name: "{userprograms}\TV Monitor.lnk"; Check: LegacyShortcut('{userprograms}', '--tray')
Type: files; Name: "{userdesktop}\TV Monitor.lnk"; Check: LegacyShortcut('{userdesktop}', '')
Type: files; Name: "{app}\bin\Stream.ps1"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Settings.ps1"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Receiver.cs"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Stats.cs"; Check: LegacyInstall
Type: files; Name: "{app}\bin\TVAudio.cs"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Allow-TVStream.ps1"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Import-Receiver.ps1"; Check: LegacyInstall
Type: files; Name: "{app}\bin\Test-Receiver.ps1"; Check: LegacyInstall
Type: files; Name: "{app}\bin\TV Monitor.exe"; Check: LegacyInstall

[Icons]
Name: "{userprograms}\NP Virtual Monitor"; Filename: "{app}\bin\NP Virtual Monitor.exe"; Parameters: "--tray"; Comment: "Start NP Virtual Monitor disconnected"
Name: "{userstartup}\NP Virtual Monitor"; Filename: "{app}\bin\NP Virtual Monitor.exe"; Parameters: "--tray"; Tasks: startup; Flags: uninsneveruninstall
Name: "{userdesktop}\NP Virtual Monitor"; Filename: "{app}\bin\NP Virtual Monitor.exe"; Comment: "Connect or disconnect NP Virtual Monitor"; Tasks: desktop

[Run]
Filename: "{app}\bin\NP Virtual Monitor.exe"; Parameters: "--tray"; Description: "Start NP Virtual Monitor disconnected"; Flags: nowait postinstall skipifsilent
Filename: "{app}\bin\SETUP.txt"; Description: "Read the setup guide"; Flags: shellexec nowait postinstall skipifsilent; Check: NewProfile

[UninstallRun]
Filename: "{app}\bin\NP Virtual Monitor.exe"; Parameters: "--release-audio"; RunOnceId: "RestorePlayback"; Flags: skipifdoesntexist waituntilterminated

[UninstallDelete]
; The tray can create a sign-in link even when Setup did not.
Type: files; Name: "{userstartup}\NP Virtual Monitor.lnk"; Check: OwnShortcut('{userstartup}')

[Code]
var
  ReceiverPage: TInputQueryWizardPage;
  InitializedTasks: Boolean;

function NewProfile: Boolean;
begin
  Result := Assigned(ReceiverPage);
end;

function LegacyInstall: Boolean;
begin
  Result := FileExists(ExpandConstant('{#Profile}\bin\TV Monitor.exe'));
end;

function LegacyShortcut(Folder, Arguments: String): Boolean;
var
  Link: String;
  Shell, Shortcut: Variant;
begin
  Result := False;
  Link := ExpandConstant(Folder + '\TV Monitor.lnk');
  if LegacyInstall and FileExists(Link) then begin
    Shell := CreateOleObject('WScript.Shell');
    Shortcut := Shell.CreateShortcut(Link);
    Result := (CompareText(Shortcut.TargetPath, ExpandConstant('{#Profile}\bin\TV Monitor.exe')) = 0)
              and (String(Shortcut.Arguments) = Arguments);
  end;
end;

procedure InitializeWizard;
begin
  if FileExists(ExpandConstant('{#Profile}\settings.json')) then begin
    WizardForm.WelcomeLabel1.Caption := 'Update NP Virtual Monitor';
    WizardForm.WelcomeLabel2.Caption :=
      'Setup will update NP Virtual Monitor, keeping your settings, pairing and portable Sunshine installation.' + #13#10#13#10 +
      'Before installing, right-click the tray icon and choose Exit.';
    WizardForm.FinishedLabel.Caption :=
      'Your settings and pairing are in place. Open the tray menu and choose Connect TV.';
  end else begin
    ReceiverPage := CreateInputQueryPage(wpWelcome, 'Linux receiver',
      'Where is the TV connected?',
      'Enter the address of the receiver on your local network, or leave it blank to configure later. Pairing is a separate step in the setup guide.');
    ReceiverPage.Add('Receiver &IPv4 address', False);
    ReceiverPage.Add('Control &port', False);
    ReceiverPage.Values[1] := '47992';
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
var
  I: Integer;
begin
  { The tasks list is populated after InitializeWizard. Read the current
    shortcut once, after Inno has restored its older task selection. }
  if (CurPageID <> wpSelectTasks) or InitializedTasks then exit;
  InitializedTasks := True;
  if LegacyInstall or FileExists(ExpandConstant('{#Profile}\bin\NP Virtual Monitor.exe')) then begin
    for I := 1 to ParamCount do
      if (Pos('/TASKS=', Uppercase(ParamStr(I))) = 1) or
         (Pos('/MERGETASKS=', Uppercase(ParamStr(I))) = 1) then exit;
    if FileExists(ExpandConstant('{userstartup}\NP Virtual Monitor.lnk')) or LegacyShortcut('{userstartup}', '--tray') then
      WizardSelectTasks('startup')
    else
      WizardSelectTasks('!startup');
  end;
end;

function ValidAddress(Address: String): Boolean;
var
  I, Dot, Octet: Integer;
  Part: String;
begin
  Result := False;
  Address := Address + '.';
  for I := 1 to 4 do begin
    Dot := Pos('.', Address);
    if Dot = 0 then exit;
    Part := Copy(Address, 1, Dot - 1);
    Delete(Address, 1, Dot);
    Octet := StrToIntDef(Part, -1);
    if (Octet < 0) or (Octet > 255) or (Part <> IntToStr(Octet)) then exit;
    if (I = 1) and ((Octet = 0) or (Octet = 127) or (Octet >= 224)) then exit;
  end;
  Result := Address = '';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Port: Integer;
begin
  Result := True;
  if not NewProfile then exit;
  if CurPageID <> ReceiverPage.ID then exit;
  ReceiverPage.Values[0] := Trim(ReceiverPage.Values[0]);
  Port := StrToIntDef(ReceiverPage.Values[1], 0);
  Result := ((ReceiverPage.Values[0] = '') or ValidAddress(ReceiverPage.Values[0])) and
            (Port >= 1024) and (Port <= 65535);
  if Result then
    ReceiverPage.Values[1] := IntToStr(Port)
  else
    MsgBox('Use an IPv4 address and a port from 1024 to 65535.', mbError, MB_OK);
end;

procedure SetReceiver;
var
  Template: AnsiString;
  FileName, Settings: String;
begin
  FileName := ExpandConstant(CurrentFileName);
  if not LoadStringFromFile(FileName, Template) then RaiseException('Could not read the settings template.');
  Settings := String(Template);
  if ReceiverPage.Values[0] <> '' then
    StringChangeEx(Settings, '192.0.2.20', ReceiverPage.Values[0], True);
  StringChangeEx(Settings, '"ReceiverPort": 47992', '"ReceiverPort": ' + ReceiverPage.Values[1], True);
  if not SaveStringToFile(FileName, AnsiString(Settings), False) then RaiseException('Could not save the settings.');
end;

function OwnShortcut(Folder: String): Boolean;
var
  Link: String;
  Shell: Variant;
begin
  Link := ExpandConstant(Folder + '\NP Virtual Monitor.lnk');
  Result := not FileExists(Link);
  if not Result then begin
    Shell := CreateOleObject('WScript.Shell');
    Result := CompareText(Shell.CreateShortcut(Link).TargetPath, ExpandConstant('{app}\bin\NP Virtual Monitor.exe')) = 0;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if CompareText(ExpandConstant('{app}'), ExpandConstant('{#Profile}')) <> 0 then
    Result := 'NP Virtual Monitor uses a fixed per-user installation folder.'
  else if FindWindowByClassName('NPVMTray') <> 0 then
    Result := 'Right-click the tray icon and choose Exit before installing NP Virtual Monitor.'
  else if not (OwnShortcut('{userstartup}') and OwnShortcut('{userdesktop}') and OwnShortcut('{userprograms}')) then
    Result := 'An existing NP Virtual Monitor shortcut belongs to another application. Rename it before installing.';
end;

function InitializeUninstall: Boolean;
begin
  Result := FindWindowByClassName('NPVMTray') = 0;
  if not Result then
    SuppressibleMsgBox('Choose Exit NP Virtual Monitor in the tray before uninstalling.', mbError, MB_OK, IDOK);
end;
