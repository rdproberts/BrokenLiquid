; The installer (PLAN.md 10.3, ADR 0009). Built by scripts/package.ps1 with Inno Setup 6.6 or newer:
;   ISCC /DVersion=1.0.0 /DSource=<program folder> /O<output folder> BrokenLiquid.iss

#ifndef Version
  #error Run scripts/package.ps1
#endif

[Setup]
; What tells an update from a new installation. Never changes.
AppId={{4A5A20D7-A300-4045-A109-1498EC712D57}
AppName=BrokenLiquid
AppVersion={#Version}
AppVerName=BrokenLiquid {#Version}
AppPublisher=BrokenLiquid
AppPublisherURL=https://github.com/rdproberts/BrokenLiquid
AppSupportURL=https://github.com/rdproberts/BrokenLiquid/issues
VersionInfoVersion={#Version}
VersionInfoDescription=BrokenLiquid Setup
; For this user, without a question about administrator rights. "/ALLUSERS" on the command line
; installs into Program Files for everyone.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=commandline
DefaultDirName={autopf}\BrokenLiquid
DefaultGroupName=BrokenLiquid
DisableProgramGroupPage=yes
DisableWelcomePage=yes
DisableReadyPage=yes
UsePreviousTasks=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 1809: what Qt needs
MinVersion=10.0.17763
; Asks to close the app first: it may have unsaved work, so it is never closed for the user.
AppMutex=BrokenLiquid.Running
CloseApplications=no
ChangesAssociations=yes
Compression=lzma2/max
SolidCompression=yes
OutputBaseFilename=BrokenLiquid-Setup
SetupIconFile=..\resources\app\BrokenLiquid.ico
UninstallDisplayIcon={app}\BrokenLiquid.exe
UninstallDisplayName=BrokenLiquid
WizardStyle=modern dynamic
WizardSmallImageFile=..\resources\app\BrokenLiquid-256.png
WizardSmallImageFileDynamicDark=..\resources\app\BrokenLiquid-256.png
#ifdef Signed
SignTool=signer
SignedUninstaller=yes
#endif

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Messages]
SelectTasksLabel2=Choose what you would like, then click Install.

[Tasks]
Name: "desktop"; Description: "Put a BrokenLiquid icon on the desktop"
Name: "step"; Description: "Offer BrokenLiquid in ""Open with"" for STEP and IGES files"

[InstallDelete]
; An update may bring another Python: nothing of the old one stays.
Type: filesandordirs; Name: "{app}\python"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\BrokenLiquid"; Filename: "{app}\BrokenLiquid.exe"; Comment: "Free parametric 3D CAD"
Name: "{autodesktop}\BrokenLiquid"; Filename: "{app}\BrokenLiquid.exe"; Tasks: desktop

[Registry]
Root: HKA; Subkey: "Software\Classes\.blpart"; ValueType: string; ValueData: "BrokenLiquid.Part"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.blpart\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Part"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Part"; ValueType: string; ValueData: "BrokenLiquid Part"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Part\DefaultIcon"; ValueType: string; ValueData: "{app}\BrokenLiquid.exe,1"
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Part\shell\open\command"; ValueType: string; ValueData: """{app}\BrokenLiquid.exe"" ""%1"""
Root: HKA; Subkey: "Software\BrokenLiquid\Capabilities\FileAssociations"; ValueType: string; ValueName: ".blpart"; ValueData: "BrokenLiquid.Part"

Root: HKA; Subkey: "Software\Classes\.blasm"; ValueType: string; ValueData: "BrokenLiquid.Assembly"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.blasm\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Assembly"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Assembly"; ValueType: string; ValueData: "BrokenLiquid Assembly"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Assembly\DefaultIcon"; ValueType: string; ValueData: "{app}\BrokenLiquid.exe,2"
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Assembly\shell\open\command"; ValueType: string; ValueData: """{app}\BrokenLiquid.exe"" ""%1"""
Root: HKA; Subkey: "Software\BrokenLiquid\Capabilities\FileAssociations"; ValueType: string; ValueName: ".blasm"; ValueData: "BrokenLiquid.Assembly"

Root: HKA; Subkey: "Software\Classes\.bldraw"; ValueType: string; ValueData: "BrokenLiquid.Drawing"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.bldraw\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Drawing"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Drawing"; ValueType: string; ValueData: "BrokenLiquid Drawing"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Drawing\DefaultIcon"; ValueType: string; ValueData: "{app}\BrokenLiquid.exe,3"
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Drawing\shell\open\command"; ValueType: string; ValueData: """{app}\BrokenLiquid.exe"" ""%1"""
Root: HKA; Subkey: "Software\BrokenLiquid\Capabilities\FileAssociations"; ValueType: string; ValueName: ".bldraw"; ValueData: "BrokenLiquid.Drawing"

Root: HKA; Subkey: "Software\BrokenLiquid"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\BrokenLiquid\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "BrokenLiquid"
Root: HKA; Subkey: "Software\BrokenLiquid\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Free parametric 3D CAD"
Root: HKA; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "BrokenLiquid"; ValueData: "Software\BrokenLiquid\Capabilities"; Flags: uninsdeletevalue

; STEP and IGES stay with what opens them now; BrokenLiquid is one of the choices.
Root: HKA; Subkey: "Software\Classes\.step"; Flags: uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.stp"; Flags: uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.iges"; Flags: uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.igs"; Flags: uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Exchange"; ValueType: string; ValueData: "3D model"; Flags: uninsdeletekey; Tasks: step
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Exchange\DefaultIcon"; ValueType: string; ValueData: "{app}\BrokenLiquid.exe,1"; Tasks: step
Root: HKA; Subkey: "Software\Classes\BrokenLiquid.Exchange\shell\open\command"; ValueType: string; ValueData: """{app}\BrokenLiquid.exe"" ""%1"""; Tasks: step
Root: HKA; Subkey: "Software\Classes\.step\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Exchange"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.stp\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Exchange"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.iges\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Exchange"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: step
Root: HKA; Subkey: "Software\Classes\.igs\OpenWithProgids"; ValueType: string; ValueName: "BrokenLiquid.Exchange"; ValueData: ""; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: step

[Run]
Filename: "{app}\BrokenLiquid.exe"; Description: "Start BrokenLiquid"; Flags: nowait postinstall skipifsilent

[Code]
// Parts, assemblies and drawings are never touched. Settings stay unless the user says otherwise.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep = usPostUninstall) and not UninstallSilent then
    if MsgBox('Also remove your BrokenLiquid settings, plugins, logs and recovery files?' + #13#10 + #13#10 +
              'Your parts, assemblies and drawings stay where they are.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DelTree(ExpandConstant('{userappdata}\BrokenLiquid'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\BrokenLiquid'), True, True, True);
    end;
end;
