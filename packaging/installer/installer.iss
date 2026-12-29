; =============================================================================
; EisbarTools Windows Installer Script (Inno Setup 6)
; - 完全独立品牌 (AppId = EisbarTools)，与开发环境及其他工具 100% 隔离
; - 支持安装前自动关闭运行中实例、静默自升级 (/AUTOUPDATE)、卸载保留配置
; =============================================================================

[Defines]
#ifndef EisbarVersion
  #ifdef Tools3000Version
    #define EisbarVersion Tools3000Version
  #else
    #define EisbarVersion "1.0.0"
  #endif
#endif
#ifndef Tools3000Architecture
  #define Tools3000Architecture "x64"
#endif
#ifndef Tools3000SetupBaseFilename
  #define Tools3000SetupBaseFilename "EisbarTools-v" + EisbarVersion + "-Setup"
#endif
#ifndef DeployDir
  #define DeployDir "deploy_dist"
#endif

[Setup]
SourceDir=..\..
OutputDir=Output
AppId=EisbarTools
AppName=EisbarTools
AppVersion={#EisbarVersion}
AppVerName=EisbarTools v{#EisbarVersion}
UninstallDisplayName=EisbarTools
AppPublisher=liu200833099
AppPublisherURL=https://github.com/liu200833099/EisbarTools
AppCopyright=Copyright (c) 2026 liu200833099 & EisbarTools Contributors
AppSupportURL=https://github.com/liu200833099/EisbarTools/issues
AppUpdatesURL=https://github.com/liu200833099/EisbarTools/releases
DefaultDirName={autopf}\EisbarTools
DefaultGroupName=EisbarTools
DisableProgramGroupPage=yes
OutputBaseFilename={#Tools3000SetupBaseFilename}
#ifndef CompressionLevel
  #define CompressionLevel "lzma2/max"
#endif
#ifndef LZMABlockThreads
  #define LZMABlockThreads "4"
#endif
#ifndef LZMABlockSizeKB
  #define LZMABlockSizeKB "16384"
#endif
Compression={#CompressionLevel}
SolidCompression=yes
LZMANumBlockThreads={#LZMABlockThreads}
LZMABlockSize={#LZMABlockSizeKB}
#if Tools3000Architecture == "arm64"
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
#else
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#endif
SetupIconFile=resources\app.ico
UninstallDisplayIcon={app}\EisbarTools.exe
PrivilegesRequired=admin
; 进程停止与自升级无缝重启由 [Code] 精准控制，避免 Windows Restart Manager 弹窗干扰
CloseApplications=no
RestartApplications=no
ShowLanguageDialog=no
LanguageDetectionMethod=uilanguage
ChangesAssociations=yes
WizardStyle=modern

[Languages]
Name: "chinesesimplified"; MessagesFile: "resources\installer\ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesetraditional"; MessagesFile: "resources\installer\ChineseTraditional.isl"

[CustomMessages]
chinesesimplified.CreateDesktopIcon=创建桌面快捷方式
english.CreateDesktopIcon=Create a desktop shortcut
chinesetraditional.CreateDesktopIcon=建立桌面捷徑

chinesesimplified.AutoStartProgram=开机自动启动 EisbarTools
english.AutoStartProgram=Start EisbarTools automatically on Windows startup
chinesetraditional.AutoStartProgram=開機自動啟動 EisbarTools

chinesesimplified.AppRunningPrompt=安装程序检测到 EisbarTools 正在运行。%n%n是否自动关闭正在运行的实例并继续安装？
english.AppRunningPrompt=Setup detected that EisbarTools is currently running.%n%nClose running instances automatically and continue?
chinesetraditional.AppRunningPrompt=安裝程式偵測到 EisbarTools 正在執行。%n%n是否自動關閉正在執行的執行個體並繼續安裝？

chinesesimplified.UninstallKeepDataPrompt=卸载完成后，是否删除个人配置与数据目录（%LOCALAPPDATA%\EisbarTools）？%n%n选择「否」将保留您的快捷键、老板键列表与屏幕拓扑快照（推荐）。
english.UninstallKeepDataPrompt=Remove personal settings and data folder (%LOCALAPPDATA%\EisbarTools)?%n%nChoose No to keep your hotkeys, QuickHide lists, and display snapshots (Recommended).
chinesetraditional.UninstallKeepDataPrompt=解除安裝完成後，是否刪除個人設定與資料資料夾（%LOCALAPPDATA%\EisbarTools）？%n%n選擇「否」將保留您的快捷鍵、老闆鍵清單與螢幕快照（建議）。

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "autostart"; Description: "{cm:AutoStartProgram}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; 核心主程序与共享运行库（排除测试库与调试符号）
Source: "{#DeployDir}\EisbarTools.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\*.dll"; DestDir: "{app}"; Excludes: "*gtest*.dll,*gmock*.dll,Plugin_*.dll"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\plugins\Plugin_*.dll"; DestDir: "{app}\plugins"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\plugins\*.plugin.json"; DestDir: "{app}\plugins"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\Tools3000_Service.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\Tools3000_Picasa_Viewer.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\Tools3000_WindowKit.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
Source: "{#DeployDir}\tools3000-cli.exe"; DestDir: "{app}"; Flags: ignoreversion uninsrestartdelete
; 其余全部资源与前端产物（排除便携标记 *.flag 与运行期垃圾）
Source: "{#DeployDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs uninsrestartdelete; Excludes: "*.pdb,*.ilk,*.lib,*.exp,*.flag,*.log,Tools3000Tests*.*,*.dll,*.plugin.json,EisbarTools.exe,Tools3000.exe,Tools3000_Service.exe,Tools3000_Picasa_Viewer.exe,Tools3000_WindowKit.exe,tools3000-cli.exe"

[InstallDelete]
; 覆盖升级时清理旧哈希前端资源与遗留测试文件
Type: filesandordirs; Name: "{app}\ui\assets"
Type: files; Name: "{app}\*gtest*.dll"
Type: files; Name: "{app}\*gmock*.dll"
Type: files; Name: "{app}\portable.flag"

[UninstallDelete]
Type: files; Name: "{autodesktop}\EisbarTools.lnk"
Type: files; Name: "{userdesktop}\EisbarTools.lnk"
Type: files; Name: "{commondesktop}\EisbarTools.lnk"
Type: filesandordirs; Name: "{autoprograms}\EisbarTools"
Type: files; Name: "{app}\*.log"
Type: dirifempty; Name: "{app}\plugins"
Type: dirifempty; Name: "{app}\resources"
Type: dirifempty; Name: "{app}\ui"
Type: dirifempty; Name: "{app}"

[Icons]
Name: "{group}\EisbarTools"; Filename: "{app}\EisbarTools.exe"; AppUserModelID: "EisbarTools.Desktop"
Name: "{group}\{cm:UninstallProgram,EisbarTools}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\EisbarTools"; Filename: "{app}\EisbarTools.exe"; Tasks: desktopicon; AppUserModelID: "EisbarTools.Desktop"

[Run]
; 交互式安装完成后提供勾选启动（默认勾选）
Filename: "{app}\EisbarTools.exe"; Description: "{cm:LaunchProgram,EisbarTools}"; Flags: nowait postinstall skipifsilent runasoriginaluser
; 应用内一键自动更新 (/AUTOUPDATE) 完成后自动无缝重启新版 EisbarTools
Filename: "{app}\EisbarTools.exe"; Flags: nowait postinstall runasoriginaluser; Check: ShouldAutoLaunchAfterSilentUpgrade

[Code]
function HasCmdLineSwitch(const SwitchName: String): Boolean;
var
  I: Integer;
  Arg: String;
begin
  Result := False;
  for I := 1 to ParamCount do
  begin
    Arg := UpperCase(ParamStr(I));
    if (Arg = UpperCase(SwitchName)) or (Arg = '/' + UpperCase(SwitchName)) then
    begin
      Result := True;
      Exit;
    end;
  end;
end;

function ShouldAutoLaunchAfterSilentUpgrade(): Boolean;
begin
  Result := WizardSilent() and HasCmdLineSwitch('/AUTOUPDATE');
end;

function IsEisbarToolsRunning(): Boolean;
begin
  Result :=
    CheckForMutexes('Local\Tools3000_SingleInstance_Mutex') or
    CheckForMutexes('Local\EisbarTools_SingleInstance_Mutex') or
    CheckForMutexes('Global\EisbarTools_SingleInstance_Mutex') or
    CheckForMutexes('EisbarTools_SingleInstance_Mutex');
end;

procedure StopRunningInstances();
var
  ResultCode: Integer;
  Retry: Integer;
begin
  // 严禁对 EisbarTools.exe 使用 /t（进程树强杀），防止应用内静默升级时误杀自身 Setup 进程
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/im EisbarTools.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  for Retry := 1 to 10 do
  begin
    if not IsEisbarToolsRunning() then Break;
    Sleep(200);
  end;
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/f /im EisbarTools.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/f /im Tools3000_Service.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/f /im Tools3000_WindowKit.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(350);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Btn: Integer;
begin
  Result := '';
  if IsEisbarToolsRunning() then
  begin
    if WizardSilent() then
    begin
      StopRunningInstances();
    end
    else
    begin
      Btn := MsgBox(CustomMessage('AppRunningPrompt'), mbConfirmation, MB_YESNO);
      if Btn = IDYES then
      begin
        StopRunningInstances();
      end
      else
      begin
        Result := CustomMessage('AppRunningPrompt');
      end;
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
  ExePath: String;
begin
  if CurStep = ssPostInstall then
  begin
    ExePath := ExpandConstant('{app}\EisbarTools.exe');
    if WizardIsTaskSelected('autostart') and FileExists(ExePath) then
    begin
      Exec(ExePath, '--register-autostart', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end;
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  if IsEisbarToolsRunning() then
  begin
    StopRunningInstances();
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ResultCode: Integer;
  ExePath: String;
  DataDir: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    ExePath := ExpandConstant('{app}\EisbarTools.exe');
    if FileExists(ExePath) then
    begin
      Exec(ExePath, '--unregister-autostart', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    DataDir := ExpandConstant('{localappdata}\EisbarTools');
    if DirExists(DataDir) and (not UninstallSilent()) then
    begin
      if MsgBox(CustomMessage('UninstallKeepDataPrompt'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        DelTree(DataDir, True, True, True);
      end;
    end;
  end;
end;
