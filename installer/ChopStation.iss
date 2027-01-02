#define AppName "Chop Station"
#define AppVersion "0.3.4"
#define AppPublisher "Chop Station"
#define StandaloneDir "build\ChopStation_artefacts\Release\Standalone"
#define VstDir "build\ChopStation_artefacts\Release\VST3\Chop Station.vst3"

[Setup]
AppId={{93D4A3B2-8F24-4DEA-AD0C-B70E902CF4B3}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL=https://github.com/N-Aymane/chop-station
AppSupportURL=https://github.com/N-Aymane/chop-station/issues
AppUpdatesURL=https://github.com/N-Aymane/chop-station/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
SourceDir=..
OutputDir=build\installer
OutputBaseFilename=ChopStation-Windows-x64-Setup
SetupIconFile=assets\chop-station-icon.ico
Compression=lzma2/normal
SolidCompression=yes
MergeDuplicateFiles=yes
WizardStyle=modern
UninstallDisplayIcon={app}\Chop Station.exe
UninstallDisplayName={#AppName}
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
; A complete standalone application and its offline engine assets.
Source: "{#StandaloneDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
; Put the intact VST3 bundle in the standard x64 system directory used by DAWs.
Source: "{#VstDir}\Contents\Resources\*"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\Resources"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#VstDir}\Contents\x86_64-win\Chop Station.vst3"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
; The runtime and model are identical in the two build targets. Reusing the same
; installer source files stores each payload once while installing both copies.
Source: "{#StandaloneDir}\htdemucs.onnx"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\onnxruntime.dll"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\DEMUCS-LICENSE.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\MODEL-NOTICE.md"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\ONNXRuntime-LICENSE.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\ONNXRuntime-ThirdPartyNotices.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\Inter-LICENSE.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\JetBrainsMono-OFL.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
Source: "{#StandaloneDir}\MINIMP3-LICENSE.txt"; DestDir: "{commoncf64}\VST3\Chop Station.vst3\Contents\x86_64-win"; Flags: ignoreversion
; The signed Microsoft runtime prerequisite is extracted only when needed.
Source: "dependencies\vc_redist.x64.exe"; Flags: dontcopy

[Icons]
Name: "{group}\Chop Station"; Filename: "{app}\Chop Station.exe"; WorkingDir: "{app}"
Name: "{commondesktop}\Chop Station"; Filename: "{app}\Chop Station.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\Chop Station.exe"; Description: "Launch Chop Station"; Flags: nowait postinstall skipifsilent

[Code]
function HasRequiredRuntime: Boolean;
var
  Installed, Major, Minor: Cardinal;
  RuntimeKey: String;
begin
  RuntimeKey := 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  Result := RegQueryDWordValue(HKLM64, RuntimeKey, 'Installed', Installed) and
    (Installed = 1) and
    RegQueryDWordValue(HKLM64, RuntimeKey, 'Major', Major) and
    RegQueryDWordValue(HKLM64, RuntimeKey, 'Minor', Minor) and
    ((Major > 14) or ((Major = 14) and (Minor >= 44)));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ExitCode: Integer;
begin
  Result := '';
  if HasRequiredRuntime then
    Exit;

  ExtractTemporaryFile('vc_redist.x64.exe');
  if not Exec(ExpandConstant('{tmp}\vc_redist.x64.exe'), '/install /quiet /norestart', '', SW_HIDE,
              ewWaitUntilTerminated, ExitCode) then
  begin
    Result := 'Unable to start the Microsoft Visual C++ runtime installer.';
    Exit;
  end;

  if ExitCode = 3010 then
    NeedsRestart := True
  else if (ExitCode <> 0) and not HasRequiredRuntime then
    Result := 'The Microsoft Visual C++ runtime installation failed (code ' + IntToStr(ExitCode) + ').';
end;
