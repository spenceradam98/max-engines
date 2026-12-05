; Inno Setup script: MAX Engines for Windows (36 VST3 instruments + 19 VST3 effects). Built by .github/workflows/release.yml:
;   ISCC.exe /DAppVersion=1.0.0 packaging\windows\installer.iss     (from the repository root, after the build)
#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{6F3B8E2A-4D1C-4A7B-9C55-3E0A1B2C7D90}
AppName=MAX Engines
AppVersion={#AppVersion}
AppPublisher=MAX Audio
DefaultDirName={commonpf64}\MAX Audio\MAX Engines
DisableDirPage=yes
DisableProgramGroupPage=yes
OutputDir=..\..\dist
OutputBaseFilename=MAX-Engines-{#AppVersion}-Windows-Setup
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
Compression=lzma2/max
SolidCompression=yes
UninstallDisplayName=MAX Engines {#AppVersion}
WizardStyle=modern
MinVersion=10.0

[Files]
; every built plugin bundle (the workflow stages them in build\stage\VST3) -> C:\Program Files\Common Files\VST3\MAX Engines\
Source: "..\..\build\stage\VST3\*"; DestDir: "{commoncf64}\VST3\MAX Engines"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "README.txt"; DestDir: "{app}"; Flags: isreadme

[Messages]
FinishedLabel=The 55 MAX Engines VST3 plugins (36 instruments, 19 effects) are installed in Common Files\VST3\MAX Engines. Rescan plugins in your DAW.
