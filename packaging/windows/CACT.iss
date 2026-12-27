; Compiled with the staged runtime and the short Git revision supplied by CI.
[Setup]
AppId=CodexAnimaChatTranslator
AppName=Codex Anima Chat Translator
AppVersion={#Revision}
VersionInfoVersion={#ProductVersion}
VersionInfoProductVersion={#ProductVersion}
VersionInfoProductName=Codex Anima Chat Translator
VersionInfoDescription=Codex Anima Chat Translator
InfoBeforeFile=privacy.txt
LicenseFile={#Payload}\INSTALL-LICENSES.txt
#ifdef SignedUninstallerCache
SignedUninstaller=yes
SignedUninstallerDir={#SignedUninstallerCache}
#endif
AppVerName=Codex Anima Chat Translator ({#Revision})
DefaultDirName={localappdata}\Programs\CACT
DefaultGroupName=CACT
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
OutputBaseFilename=CACT-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\CACT-Windows-Prototype.exe

[Languages]
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Tasks]
Name: "desktopicon"; Description: "デスクトップに CACT のショートカットを作成する"; Flags: unchecked

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\CACT"; Filename: "{app}\CACT-Windows-Prototype.exe"; WorkingDir: "{app}"
Name: "{group}\CACT デモ"; Filename: "{app}\CACT-Windows-Prototype.exe"; Parameters: "--demo"; WorkingDir: "{app}"
Name: "{group}\CACT 使い方"; Filename: "{app}\doc\index.html"
Name: "{group}\CACT ローカルAI起動"; Filename: "{app}\CACT-Local-LLM.cmd"; WorkingDir: "{app}"
Name: "{userdesktop}\CACT"; Filename: "{app}\CACT-Windows-Prototype.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\doc\index.html"; Description: "使い方をブラウザーで開く"; Flags: postinstall shellexec skipifsilent nowait
