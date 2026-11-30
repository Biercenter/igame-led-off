# iGame 灯效开机自动关闭

*Turn off the LED on a Colorful iGame graphics card and the motherboard ARGB (incl. CPU fan light) automatically at logon — a tiny Win32 replacement for the always-running iGame Center. See [docs/TECHNICAL.md](docs/TECHNICAL.md) for the reverse-engineering notes.*

开机登录后自动关闭**七彩虹 iGame 显卡 LED** 与**主板 ARGB（含 CPU 风扇灯）**的小工具，不依赖 iGame Center。

完全离线、无后台常驻、不写日志、不留进程。执行约 1~2 秒后自行退出。

> 开发与验证环境：iGame GeForce RTX 5060 Ti（BATTLE-AX，CUDA 4608 / 8G）+ BATTLE-AX B760M-F，Windows 11。
> 其他型号理论上通用（走的是厂商自己的 DLL 接口），但未实测，见「兼容性」。

---

## 它解决什么问题

主板灯简单，问题出在显卡上：

- 显卡 LED 直连 PCB 针脚，**不经过 USB**，只能走 GPU 的 I2C 通道；
- 每次开机 VBIOS 会把灯重置回默认亮，所以必须**每次开机都关一遍**；
- 官方的关闭方式只有 iGame Center 那个常驻软件。

本项目把 iGame Center 内部的那几个 API 调用序列提取出来，做成一个一次性执行的小程序。

---

## 原理（关键发现）

厂商 DLL 把「设置状态」和「发送数据」拆成了两半，这是整件事最容易踩的坑：

```
iGameMBoard_Set_EasyCalc      只把 28 KB 状态 memcpy 进 DLL 内存 → return true
RGBDevice::setEasyCalcData    把状态算成颜色数据          ← 不调它，灯纹丝不动
B760W4::getMessageList        打包成 65 字节 HID 报文      ← 命令码 0x88
B760W4::writeData             hid_write 真正写给设备
```

**只调第一行，所有函数都返回成功，灯却一动不动**——因为它确实没做错什么，它只是根本没往硬件写东西。

显卡那条路更直接：`Set_DeviceCalc` 在这张卡上是空壳，真正生效的只有 `Set_RGBList`（传一份全零的 RGB 列表，走 NVAPI → nvapi64 → GPU I2C）。

细节（结构体偏移、报文格式、反汇编结论）在 [docs/TECHNICAL.md](docs/TECHNICAL.md)。

---

## 目录结构

```
src/ledoff.c            主程序：关灯逻辑 + 父子进程重试
src/settings.c          设置窗口：选择关哪些灯
installer/setup.iss     Inno Setup 安装脚本
installer/task.ps1      注册/删除开机任务（安装器调用，无窗口）
docs/TECHNICAL.md       逆向分析与实现细节
build.ps1               一键编译
```

---

## 编译

### 需要什么

| 工具 | 用途 | 是否必需 |
|---|---|---|
| MinGW-w64（gcc） | 编译两个 exe | 必需 |
| Inno Setup 6 或 7 | 打安装包 | 可选 |

推荐 [w64devkit](https://github.com/skeeto/w64devkit/releases)：单个 zip，解压即用，无需安装。

把它解压到任意位置，确保 `gcc.exe` 在 PATH 里：

```powershell
gcc --version
```

### 编译

```powershell
# 在仓库根目录
.\build.ps1
```

如果提示「在此系统上禁止运行脚本」，用这个绕过（不改系统设置）：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

产物在 `dist\`：

```
dist\GpuLedOff.exe       约 22 KB
dist\LightSettings.exe   约 50 KB
```

也可以手工编译：

```bash
gcc -O2 -s -mwindows            -o GpuLedOff.exe     src/ledoff.c
gcc -O2 -s -municode -mwindows  -o LightSettings.exe src/settings.c
```

`-mwindows` 让程序不弹控制台窗口；`-municode` 是设置窗口用 `wWinMain` 所必需。

调试版（会把每一步写进 `C:\Users\Public\ledoff_trace.txt`）：

```bash
gcc -O2 -g -mwindows -DLEDOFF_DEBUG -o GpuLedOff.exe src/ledoff.c
```

正式版里跟踪代码被 `#ifdef` 编译掉，二进制中不存在写文件的路径。

### 打安装包（可选）

```powershell
.\build.ps1 -Installer
```

需要 Inno Setup 的 `ISCC.exe`（默认找 `C:\Program Files\Inno Setup 7\ISCC.exe`，可用 `-Iscc <路径>` 指定）。

---

## 组装运行环境

**仓库里没有厂商 DLL**，需要你自己准备。安装 iGame Center 后，全盘搜索 `iGameGCard.dll`，把同目录下的这些文件复制出来：

```
iGameGCard.dll
iGameMBoard.dll
iGameRGBDevice.dll
iGameEasyCalc.dll
iGameUSBHID.dll
iGameAPI.NVAPI.dll
（以及同目录的 msvcp140.dll / vcruntime140.dll / vcruntime140_1.dll，若存在）
```

最终目录结构必须是：

```
GpuLedOff.exe
LightSettings.exe
iGameAPI\
    iGameGCard.dll
    iGameMBoard.dll
    ...
```

`iGameAPI\` 这个子目录名是程序里写死的（见 `resolve_api_dir`）。

准备完成后，双击 `GpuLedOff.exe` 就应当当场关灯。

---

## 使用

### 安装版

运行 `dist\iGameLedOff_Setup.exe`（由 `build.ps1 -Installer` 生成），会：

- 复制程序到 `C:\ProgramData\GpuLedOff\`
- 注册开机任务 `GpuLedOff_Boot`：**用户登录后 2 秒**执行，当前用户身份 + 最高权限，完全隐藏
- 开始菜单添加「灯光设置（iGame）」

卸载走「设置 → 应用 → 已安装的应用」。

### 手动版

不用安装器也能用，自己建一个计划任务即可：

```powershell
$d = 'C:\ProgramData\GpuLedOff'
$act = New-ScheduledTaskAction -Execute "$d\GpuLedOff.exe" -WorkingDirectory $d
$trg = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$trg.Delay = 'PT2S'
$prn = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Highest
$set = New-ScheduledTaskSettingsSet -MultipleInstances Queue -Hidden
Register-ScheduledTask -TaskName 'GpuLedOff_Boot' -Action $act -Trigger $trg -Principal $prn -Settings $set -Force
```

**注意触发方式**：不要用「开机时（At startup）」+ SYSTEM 身份。SYSTEM 跑在会话 0，那里没有桌面，`iGameGCard.dll` 经 NVAPI 初始化时枚举不到显卡，程序会返回 5（没有设备）。必须用**用户登录触发 + 用户身份**。

### 设置窗口

```
[x] 显卡 LED
[x] 机箱风扇灯 / 主板 ARGB
```

取消勾选 = 该设备不处理，交给硬件自己点亮。配置写在：

```
%LOCALAPPDATA%\GpuLedOff\settings.ini
```

（放在这里而不是安装目录，是因为 `C:\ProgramData` 下普通用户没有写权限。）

---

## 两个必须知道的硬件特性

1. **机箱灯关闭后，软件层面没有可靠的恢复手段。**
   能重新点亮，但只会是低亮度单色，不是出厂那个流转效果——灯效算法和逐颗颜色表没有接管。
   想恢复出厂灯效只能彻底断电（关电源开关）再开机；单纯重启无效，因为主板控制器没掉电。

2. **机箱灯的状态存在主板控制器里，跨重启保持。**
   冷启动（断电）后 BIOS 会重新点亮它；普通重启则保持上次的状态。

---

## 兼容性

只在 RTX 5060 Ti + B760M-F 上实测过。换其他型号可能需要调整：

- **显卡**：`iGameGCard.dll` 的导出函数与调用序列多半通用，但 `iGameGCard_Set_RGBList` 的第二个参数（RGB 列表，实测约 604 字节 = 4 + 200×3）在不同灯珠数量下可能需要重算。
- **主板**：`iGameMBoard_Get_Device_Info` 返回的 28576 字节结构体里，通道数组偏移 `276`、步长 `1768`、RGB 系数在通道内偏移 `156/160/164`，这些是这张 B760M-F 的布局。其他板子可能不同。
- 程序里对越界索引、空指针、不可读内存都做了检查，布局不符时应当安全地返回错误码而不是崩溃。

用调试版可以打印实际解析到的设备数量和通道信息。

---

## 退出码

| 码 | 含义 |
|---|---|
| 0 | 成功（至少一条链路完成） |
| 3 | 找不到 iGameGCard.dll / iGameMBoard.dll |
| 4 | DLL 加载失败或导出函数缺失 |
| 5 | 枚举不到灯控设备 |
| 6 | 设备在，但指令没能发出去 |

---

## 实现上值得一提的两个细节

**父子进程重试**：`iGameMBoard_Init` 会在内部起一个渲染线程，而它在颜色缓冲尚未建立时会解引用空指针（`iGameEasyCalc!Calc_sleep` 里 `movw $0,(r8,rdx)`，rdx 为空）。约 5~20% 概率在 `Init` 内部就崩掉，进程内无法干预。所以主程序只负责看守子进程的退出码，崩了就重来，最多 5 次。

**作业对象**：主进程和子进程放进同一个 job object（`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`）。主进程一旦被强制结束（任务管理器、计划任务「结束」、注销），内核会把子进程一起杀掉，不留孤儿。

---

## 免责声明

修改硬件灯效属于个人行为，风险自负。本程序直接调用厂商 DLL 的导出函数，不做任何固件刷写；但**任何涉及硬件 I2C / USB 写入的操作都不能保证在所有型号上安全**，请自行评估。

仓库不包含任何七彩虹或微软的二进制文件，所有厂商 DLL 需使用者自行从合法安装的软件中获取，其版权归各自权利人所有。

## 许可

本仓库代码采用 MIT 许可，见 [LICENSE](LICENSE)。
