; Setup for the Jeetbot plugin, for an installed OBS Studio on Windows x64. Unsigned.
; .github/scripts/Package-Windows.ps1 compiles it:
;   ISCC /DAppVersion=<x.y.z> /DSourceDir=<staged plugin folder> /DLicenseFile=<LICENSE> /O<dir> /F<name> installer.iss
; The staged folder holds the DLL twice (<name>.dll for OBS 33, bin\64bit\<name>.dll for OBS 31.1 and 32) and one
; data folder; the comment at the top of Package-Windows.ps1 says why.

#ifndef AppVersion
  #error Define AppVersion: ISCC /DAppVersion=x.y.z
#endif
#ifndef SourceDir
  #error Define SourceDir: ISCC /DSourceDir=<staged plugin folder>
#endif
#ifndef LicenseFile
  #error Define LicenseFile: ISCC /DLicenseFile=<path to LICENSE>
#endif

; Always this folder: every supported OBS version reads it, and the uninstaller removes exactly it.
#define PluginDir "{commonappdata}\obs-studio\plugins\jeetbot"

[Setup]
AppId={{4B74AC76-F436-44EF-B176-7E4B93225113}
AppName=Jeetbot for OBS Studio
AppVersion={#AppVersion}
AppVerName=Jeetbot for OBS Studio {#AppVersion}
AppPublisher=Underlor
AppPublisherURL=https://github.com/Underlor/jeetbot-plugin
AppSupportURL=https://github.com/Underlor/jeetbot-plugin/issues
AppUpdatesURL=https://github.com/Underlor/jeetbot-plugin/releases
VersionInfoVersion={#AppVersion}
VersionInfoProductName=Jeetbot for OBS Studio
VersionInfoDescription=Jeetbot for OBS Studio setup
DefaultDirName={#PluginDir}
UsePreviousAppDir=no
DisableDirPage=yes
AlwaysShowDirOnReadyPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
ShowLanguageDialog=auto
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
SetupLogging=yes
UninstallDisplayName=Jeetbot for OBS Studio

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[Messages]
en.FinishedLabelNoIcons=Setup has finished installing [name].%n%nStart OBS Studio, or restart it if it is open. The plugin's dock is in Tools → "Volume for me (Jeetbot)".
ru.FinishedLabelNoIcons=Установка [name] завершена.%n%nЗапустите OBS Studio или перезапустите её, если она открыта. Док плагина — в меню «Сервис» → «Громкость для меня (Jeetbot)».

[CustomMessages]
en.ObsFound=OBS Studio found: %1
ru.ObsFound=Найдена OBS Studio %1
en.ObsMissing=No installed OBS Studio found.
ru.ObsMissing=Установленная OBS Studio не найдена.
en.ObsTooOld=OBS Studio %1 is installed. The plugin needs OBS Studio 31.1 or newer: update OBS Studio, then run this setup again.
ru.ObsTooOld=Установлена OBS Studio %1, а плагину нужна OBS Studio 31.1 или новее. Обновите OBS Studio и запустите установку снова.
en.ObsNotFound=Setup found no installed OBS Studio.%n%nFor an OBS Studio unpacked from a zip (portable), close this setup and use the file that ends in -portable.zip.%n%nInstall for an installed OBS Studio anyway?
ru.ObsNotFound=Установленная OBS Studio не найдена.%n%nЕсли OBS Studio распакована из архива (портативная), закройте установку и возьмите архив, имя которого заканчивается на -portable.zip.%n%nВсё равно установить для установленной OBS Studio?

[Files]
Source: "{#SourceDir}\*"; DestDir: "{#PluginDir}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#LicenseFile}"; DestDir: "{#PluginDir}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[UninstallDelete]
Type: filesandordirs; Name: "{#PluginDir}"

[Code]
const
  // OBS Studio's own updater writes DisplayVersion here, in the 32-bit view of the registry.
  ObsUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio';
  MinMajor = 31;
  MinMinor = 1;

var
  ObsVersion: String;

// The first two numbers of a version such as "33.0.3" or "32.0.0-rc1"; False when there are none.
function ParseMajorMinor(const S: String; var Major, Minor: Integer): Boolean;
var
  Dot, Last: Integer;
begin
  Result := False;
  Dot := Pos('.', S);
  if Dot < 2 then
    exit;
  Last := Dot + 1;
  while (Last <= Length(S)) and (S[Last] >= '0') and (S[Last] <= '9') do
    Last := Last + 1;
  Major := StrToIntDef(Copy(S, 1, Dot - 1), -1);
  Minor := StrToIntDef(Copy(S, Dot + 1, Last - Dot - 1), -1);
  Result := (Major >= 0) and (Minor >= 0);
end;

function InitializeSetup(): Boolean;
var
  Major, Minor: Integer;
begin
  Result := True;
  if RegQueryStringValue(HKLM32, ObsUninstallKey, 'DisplayVersion', ObsVersion)
    and ParseMajorMinor(ObsVersion, Major, Minor) then
  begin
    Log(Format('OBS Studio %s (DisplayVersion under HKLM32\%s)', [ObsVersion, ObsUninstallKey]));
    if (Major < MinMajor) or ((Major = MinMajor) and (Minor < MinMinor)) then
    begin
      SuppressibleMsgBox(FmtMessage(CustomMessage('ObsTooOld'), [ObsVersion]), mbCriticalError, MB_OK, IDOK);
      Result := False;
    end;
  end
  else
  begin
    Log(Format('OBS Studio: no version found under HKLM32\%s', [ObsUninstallKey]));
    ObsVersion := '';
    Result := SuppressibleMsgBox(CustomMessage('ObsNotFound'), mbConfirmation, MB_YESNO, IDYES) = IDYES;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo,
  MemoGroupInfo, MemoTasksInfo: String): String;
begin
  if ObsVersion <> '' then
    Result := FmtMessage(CustomMessage('ObsFound'), [ObsVersion])
  else
    Result := CustomMessage('ObsMissing');
  Result := Result + NewLine + NewLine + MemoDirInfo;
end;
