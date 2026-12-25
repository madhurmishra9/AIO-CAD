; SPDX-License-Identifier: GPL-3.0-or-later
; The installer for Windows (Inno Setup 6.3 or later):
;   iscc /DVersion=1.0.0 /DBundle=..\..\app\build\windows\x64\runner\Release /DOut=..\..\dist packaging\windows\aio-cad.iss
; It installs for one user without administrator rights, or for all users if the person chooses that.

#ifndef Version
  #error Say which version: /DVersion=1.0.0
#endif
#ifndef Bundle
  #define Bundle "..\..\app\build\windows\x64\runner\Release"
#endif
#ifndef Out
  #define Out "..\..\dist"
#endif

[Setup]
; Never change the AppId: updates are recognised by it.
AppId={{6E0B7B0A-6C53-4B0E-9C1B-5A7F2D0C41AE}
AppName=AIO-CAD
AppVersion={#Version}
AppVerName=AIO-CAD {#Version}
AppPublisher=AIO-CAD contributors
AppPublisherURL=https://github.com/madhurmishra9/aio-cad
AppSupportURL=https://github.com/madhurmishra9/aio-cad/issues
AppUpdatesURL=https://github.com/madhurmishra9/aio-cad/releases
VersionInfoVersion={#Version}
DefaultDirName={autopf}\AIO-CAD
DisableProgramGroupPage=yes
LicenseFile=..\..\LICENSE
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#Out}
OutputBaseFilename=aio-cad-{#Version}-windows-x64-setup
SetupIconFile=..\..\app\windows\runner\resources\app_icon.ico
UninstallDisplayIcon={app}\aio_cad.exe
UninstallDisplayName=AIO-CAD
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[InstallDelete]
; Files of an earlier version that this one doesn't have any more.
Type: filesandordirs; Name: "{app}\data"
Type: files; Name: "{app}\*.dll"

[Files]
Source: "{#Bundle}\*"; DestDir: "{app}"; Excludes: "*.pdb,*.lib,*.exp,*.msix"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "..\..\third_party\LICENSES.md"; DestDir: "{app}"; DestName: "THIRD_PARTY.md"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\AIO-CAD"; Filename: "{app}\aio_cad.exe"
Name: "{autodesktop}\AIO-CAD"; Filename: "{app}\aio_cad.exe"; Tasks: desktopicon

[Registry]
; .aiocad files belong to AIO-CAD.
Root: HKA; Subkey: "Software\Classes\.aiocad"; ValueType: string; ValueData: "AIOCAD.Document"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.aiocad\OpenWithProgids"; ValueType: string; ValueName: "AIOCAD.Document"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\AIOCAD.Document"; ValueType: string; ValueData: "AIO-CAD document"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\AIOCAD.Document\DefaultIcon"; ValueType: string; ValueData: "{app}\aio_cad.exe,0"
Root: HKA; Subkey: "Software\Classes\AIOCAD.Document\shell\open\command"; ValueType: string; ValueData: """{app}\aio_cad.exe"" ""%1"""
; The others are only offered under "Open with"; what opens them now stays as it is.
Root: HKA; Subkey: "Software\Classes\Applications\aio_cad.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "AIO-CAD"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\aio_cad.exe\shell\open\command"; ValueType: string; ValueData: """{app}\aio_cad.exe"" ""%1"""
#define Offer(str Ext) 'Root: HKA; Subkey: "Software\Classes\Applications\aio_cad.exe\SupportedTypes"; ValueType: string; ValueName: "' + Ext + '"; ValueData: ""'
#emit Offer(".aiocad")
#emit Offer(".dxf")
#emit Offer(".dwg")
#emit Offer(".step")
#emit Offer(".stp")
#emit Offer(".iges")
#emit Offer(".igs")
#emit Offer(".stl")
#emit Offer(".obj")

[Run]
Filename: "{app}\aio_cad.exe"; Description: "{cm:LaunchProgram,AIO-CAD}"; Flags: nowait postinstall skipifsilent
