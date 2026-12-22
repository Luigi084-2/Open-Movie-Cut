; Inno Setup script. ISCC /DVersion=0.1.0 /DSource=<folder> /DOut=<folder> installer.iss
; Per-user install: no administrator prompt, so updates are silent.
[Setup]
AppId={{6E0C52B1-5B0E-4E43-9C1E-0A6B7E5D1F20}
AppName=Open-Movie-Cut
AppVersion={#Version}
AppPublisher=Luigi Laplace
DefaultDirName={autopf}\Open-Movie-Cut
DefaultGroupName=Open-Movie-Cut
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#Out}
OutputBaseFilename=Open-Movie-Cut-{#Version}-win64-setup
SetupIconFile=open-movie-cut.ico
UninstallDisplayIcon={app}\open-movie-cut.exe
LicenseFile=..\..\LICENSE
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes
DisableProgramGroupPage=yes

[Languages]
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"

[InstallDelete]
Type: filesandordirs; Name: "{app}\plugins"
Type: files; Name: "{app}\*.dll"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{autoprograms}\Open-Movie-Cut"; Filename: "{app}\open-movie-cut.exe"
Name: "{autodesktop}\Open-Movie-Cut"; Filename: "{app}\open-movie-cut.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.omc"; ValueType: string; ValueData: "OpenMovieCut.Project"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\OpenMovieCut.Project"; ValueType: string; ValueData: "Open-Movie-Cut"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\OpenMovieCut.Project\DefaultIcon"; ValueType: string; ValueData: "{app}\open-movie-cut.exe,0"
Root: HKA; Subkey: "Software\Classes\OpenMovieCut.Project\shell\open\command"; ValueType: string; ValueData: """{app}\open-movie-cut.exe"" ""%1"""

[Run]
Filename: "{app}\open-movie-cut.exe"; Description: "{cm:LaunchProgram,Open-Movie-Cut}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\open-movie-cut.exe"; Flags: nowait; Check: IsUpdate

[Code]
function IsUpdate: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:UPDATE|0}') = '1');
end;
