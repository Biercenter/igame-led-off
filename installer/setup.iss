; ============================================================
;  iGame 灯效开机自动关闭 - Inno Setup 安装脚本
;
;  由 build.ps1 -Installer 调用，不建议直接跑：
;  它依赖仓库根目录的 stage\ 里同时存在 GpuLedOff.exe、
;  LightSettings.exe 和厂商 DLL（DLL 不在仓库里）。
;
;  手工编译：ISCC.exe installer\setup.iss
; ============================================================
#define AppVer "1.3.0"
#define AppNameCN "iGame 灯效开机自动关闭"

[Setup]
AppId={{9E4A1C2B-7F3D-4A85-B6C9-1D0E5F2A8B47}
AppName={#AppNameCN}
AppVersion={#AppVer}
AppPublisher=Biercenter
AppVerName={#AppNameCN} {#AppVer}
DefaultDirName={commonappdata}\GpuLedOff
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyMemo=no
PrivilegesRequired=admin
OutputDir=..\dist
OutputBaseFilename=iGameLedOff_Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
WizardSizePercent=110
UninstallDisplayIcon={app}\LightSettings.exe
UninstallDisplayName={#AppNameCN}
AllowNoIcons=yes
SetupLogging=no
ShowLanguageDialog=no
UsePreviousAppDir=yes
CloseApplications=no
RestartApplications=no

[Languages]
Name: "cn"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[Files]
Source: "..\stage\GpuLedOff.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\stage\LightSettings.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\stage\*.dll"; DestDir: "{app}\iGameAPI"; Flags: ignoreversion
Source: "task.ps1"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\灯光设置（iGame）"; Filename: "{app}\LightSettings.exe"; Comment: "选择开机时关闭哪些灯光"

[Run]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""{app}\task.ps1"" install"; StatusMsg: "正在注册开机任务..."; Flags: runhidden waituntilterminated
Filename: "{app}\GpuLedOff.exe"; Parameters: """{app}"""; StatusMsg: "正在关闭灯效，约 5 秒..."; Flags: runhidden waituntilterminated

[UninstallRun]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""{app}\task.ps1"" uninstall"; Flags: runhidden waituntilterminated; RunOnceId: "UnregTask"

[UninstallDelete]
Type: filesandordirs; Name: "{app}"

[Code]
procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
  begin
    if WizardSilent then Exit;
    WizardForm.FinishedHeadingLabel.Caption := '安装完成';
    WizardForm.FinishedLabel.Caption :=
      '开机任务已注册：用户登录后 2 秒自动关闭显卡 LED 与主板 ARGB。' + #13#10 + #13#10 +
      '程序位置：' + ExpandConstant('{app}') + #13#10 + #13#10 +
      '想改成只关其中一种：开始菜单 →「灯光设置（iGame）」，勾选后保存即可立即生效。' + #13#10 + #13#10 +
      '不需要它的时候：设置 → 应用 → 已安装的应用 → 找到「{#AppNameCN}」卸载。' + #13#10 + #13#10 +
      '本版不写任何日志文件。' + #13#10 + #13#10 +
      '提示：主板 ARGB 关闭后，想恢复只能彻底断电（关电源开关）再开机；单纯重启无效。';
  end;
end;
