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
#ifdef TargetArm64
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
OutputBaseFilename=BrokenLiquid-arm64-Setup
#else
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=BrokenLiquid-Setup
#endif
; Windows 10 1809: what Qt needs
MinVersion=10.0.17763
; Asks to close the app first: it may have unsaved work, so it is never closed for the user.
AppMutex=BrokenLiquid.Running
CloseApplications=no
ChangesAssociations=yes
Compression=lzma2/max
SolidCompression=yes
SetupIconFile=..\resources\app\BrokenLiquid.ico
UninstallDisplayIcon={app}\BrokenLiquid.exe
UninstallDisplayName=BrokenLiquid
WizardStyle=modern dynamic
WizardSmallImageFile=..\resources\app\BrokenLiquid-256.png
WizardSmallImageFileDynamicDark=..\resources\app\BrokenLiquid-256.png
; The picture of the last page, for 100 %, 150 % and 250 % display scaling (scripts/wizard-images.ps1)
WizardImageFile=wizard-164x314.png,wizard-246x459.png,wizard-410x797.png
WizardImageFileDynamicDark=wizard-164x314.png,wizard-246x459.png,wizard-410x797.png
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

[UninstallDelete]
Type: files; Name: "{app}\BrokenLiquidThumbnails.dll.*.old"

[InstallDelete]
; An update may bring another Python: nothing of the old one stays.
Type: filesandordirs; Name: "{app}\python"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Excludes: "BrokenLiquidThumbnails.dll"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Source}\BrokenLiquidThumbnails.dll"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete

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

; Explorer's thumbnails: the picture each file keeps of itself, read by BrokenLiquidThumbnails.dll.
Root: HKA; Subkey: "Software\Classes\CLSID\{{2B3D2684-8275-4D90-BB6D-3B479934CE60}"; ValueType: string; ValueData: "BrokenLiquid thumbnails"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\CLSID\{{2B3D2684-8275-4D90-BB6D-3B479934CE60}\InprocServer32"; ValueType: string; ValueData: "{app}\BrokenLiquidThumbnails.dll"
Root: HKA; Subkey: "Software\Classes\CLSID\{{2B3D2684-8275-4D90-BB6D-3B479934CE60}\InprocServer32"; ValueType: string; ValueName: "ThreadingModel"; ValueData: "Apartment"
; Windows' isolated thumbnail process does not see classes registered for one user, as BrokenLiquid
; is by default: Explorer loads it itself.
Root: HKA; Subkey: "Software\Classes\CLSID\{{2B3D2684-8275-4D90-BB6D-3B479934CE60}"; ValueType: dword; ValueName: "DisableProcessIsolation"; ValueData: 1
Root: HKA; Subkey: "Software\Classes\.blpart\ShellEx"; Flags: uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.blpart\ShellEx\{{E357FCCD-A995-4576-B01F-234630154E96}"; ValueType: string; ValueData: "{{2B3D2684-8275-4D90-BB6D-3B479934CE60}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\.blasm\ShellEx"; Flags: uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.blasm\ShellEx\{{E357FCCD-A995-4576-B01F-234630154E96}"; ValueType: string; ValueData: "{{2B3D2684-8275-4D90-BB6D-3B479934CE60}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\.bldraw\ShellEx"; Flags: uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\.bldraw\ShellEx\{{E357FCCD-A995-4576-B01F-234630154E96}"; ValueType: string; ValueData: "{{2B3D2684-8275-4D90-BB6D-3B479934CE60}"; Flags: uninsdeletekey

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
; An update the app started (Help > Check for Updates) starts it again.
Filename: "{app}\BrokenLiquid.exe"; Flags: nowait; Check: Relaunch

[Code]
const
  SYNCHRONIZE = $00100000;

function OpenProcess(Access: Cardinal; Inherit: Cardinal; ProcessId: Cardinal): THandle;
  external 'OpenProcess@kernel32.dll stdcall';
function WaitForSingleObject(Handle: THandle; Milliseconds: Cardinal): Cardinal;
  external 'WaitForSingleObject@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): Cardinal;
  external 'CloseHandle@kernel32.dll stdcall';

// The app starts its update as it closes, with /WAITPID=<its process>: the files are replaced once it
// has ended (a minute at most).
function InitializeSetup(): Boolean;
var
  Pid: Cardinal;
  Process: THandle;
begin
  Pid := StrToIntDef(ExpandConstant('{param:WAITPID|0}'), 0);
  if Pid <> 0 then
  begin
    Process := OpenProcess(SYNCHRONIZE, 0, Pid);
    if Process <> 0 then
    begin
      WaitForSingleObject(Process, 60000);
      CloseHandle(Process);
    end;
  end;
  Result := True;
end;

function Relaunch(): Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

// Explorer loads the thumbnail DLL and may hold it for a long time. A file in use cannot be deleted or
// replaced, but it can be renamed, or moved within its drive. Deletes the file, or else moves it to
// <Folder>\<Prefix><n>.old; false if neither works.
function PutAside(const FileName, Folder, Prefix: String): Boolean;
var
  N: Integer;
begin
  Result := (not FileExists(FileName)) or DeleteFile(FileName);
  N := 1;
  while (not Result) and (N < 100) do
  begin
    if not FileExists(Folder + '\' + Prefix + IntToStr(N) + '.old') then
      Result := RenameFile(FileName, Folder + '\' + Prefix + IntToStr(N) + '.old');
    N := N + 1;
  end;
end;

// An update puts the new DLL in place of one that is in use; the old one goes at the next update or
// at the uninstall.
procedure CurStepChanged(CurStep: TSetupStep);
var
  Dll: String;
begin
  if CurStep = ssInstall then
  begin
    Dll := ExpandConstant('{app}\BrokenLiquidThumbnails.dll');
    DelTree(Dll + '.*.old', False, True, False); // those Explorer has let go of
    PutAside(Dll, ExpandConstant('{app}'), 'BrokenLiquidThumbnails.dll.');
  end;
end;

// There is no Ready page: the page of choices starts the installation, and its button says so.
procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpSelectTasks then
    WizardForm.NextButton.Caption := SetupMessage(msgButtonInstall);
end;

// Parts, assemblies and drawings are never touched. Settings stay unless the user says otherwise.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Found: TFindRec;
  Stamp: String;
begin
  // The thumbnail DLL and its old copies leave the program folder, so that the folder goes: into the
  // temporary folder, where Windows' disk cleanup finds them, when Explorer still holds them.
  if CurUninstallStep = usUninstall then
  begin
    Stamp := 'BrokenLiquidThumbnails-' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '-';
    if FindFirst(ExpandConstant('{app}\BrokenLiquidThumbnails.dll*'), Found) then
      try
        repeat
          PutAside(ExpandConstant('{app}\') + Found.Name, RemoveBackslash(GetTempDir), Stamp);
        until not FindNext(Found);
      finally
        FindClose(Found);
      end;
  end;
  if (CurUninstallStep = usPostUninstall) and not UninstallSilent then
    if MsgBox('Also remove your BrokenLiquid settings, plugins, logs and recovery files?' + #13#10 + #13#10 +
              'Your parts, assemblies and drawings stay where they are.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
    begin
      DelTree(ExpandConstant('{userappdata}\BrokenLiquid'), True, True, True);
      DelTree(ExpandConstant('{localappdata}\BrokenLiquid'), True, True, True);
    end;
end;
