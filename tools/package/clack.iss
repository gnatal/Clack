; Inno Setup script for the Windows installer (Part 17).
; Built by tools/package/windows.sh, which passes AppVersion, SourceDir and
; OutputDir on the command line.
;
; Installs per user (no admin rights) and registers the clack:// scheme
; under HKCU\Software\Classes, the same keys `clack --register-url-handler`
; writes. The command passes exactly one quoted link after --url-handler;
; Clack refuses the launch if anything else comes with it.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
AppId={{6F1C2A0E-4E57-4C3B-9C8A-17C1AC000017}
AppName=Clack
AppVersion={#AppVersion}
AppPublisher=Clack
DefaultDirName={localappdata}\Programs\Clack
DefaultGroupName=Clack
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename=Clack-{#AppVersion}-windows-x86_64-setup
Compression=lzma2
SolidCompression=yes
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\clack.exe

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{userprograms}\Clack"; Filename: "{app}\clack.exe"
Name: "{userdesktop}\Clack"; Filename: "{app}\clack.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Registry]
Root: HKCU; Subkey: "Software\Classes\clack"; ValueType: string; ValueName: ""; ValueData: "URL:Clack link"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\clack"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\clack\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\clack.exe"",0"
Root: HKCU; Subkey: "Software\Classes\clack\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\clack.exe"" --url-handler ""%1"""
; Clack writes this key when it starts (src/platform/plat_toast_win.c).
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\Clack.Client"; Flags: dontcreatekey uninsdeletekey

[Run]
Filename: "{app}\clack.exe"; Description: "Start Clack"; Flags: nowait postinstall skipifsilent
