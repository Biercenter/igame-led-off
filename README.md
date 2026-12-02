# iGame 灯效开机设置

*Set the LED on a Colorful iGame graphics card and the motherboard ARGB (incl. CPU fan light) at logon — off, or a static rainbow — with a tiny Win32 replacement for the always-running iGame Center.*

开机登录后按你的设置处理**七彩虹 iGame 显卡 LED** 与**主板 ARGB（含 CPU 风扇灯）**的小工具，不依赖 iGame Center、不常驻后台。

每台设备三种状态：**关灯 / 开灯（静态彩虹）/ 不接管**。

开灯时风扇是每把一整圈静态彩虹（红→黄→绿→青→蓝→紫），显卡那颗灯是电光蓝。

完全离线、无后台常驻、不写日志、不留进程。执行约 1~2 秒后自行退出。

---

## ⚠️ 先读这一段：适用范围与失效声明

本文里的**结构体偏移、全局单例地址、报文格式、哪个函数是空壳**，全部是针对下面「[分析基准](#分析基准dll-指纹)」那张表所列的**具体 DLL 二进制**实测得出的，不是通用规范。

厂商更新 iGame Center 后，这些数字**可能立刻失效**，而且**不会报错**——DLL 依然会返回 `true`，只是灯不动。

失效的表现有两种，后者更麻烦：

- 程序返回 `5`（枚举不到设备）或 `6`（指令没发出去）——**明确报错，好查**
- 程序返回 `0`（自认为成功）但灯还亮着——**不报错，退出码会骗你**

所以判断成败要看硬件，不要只看退出码。

如果你手上的 DLL 指纹和下表不一致，请直接跳到「[失效之后怎么办](#失效之后怎么办)」，不要照着改代码。

本文档中的地址、偏移、结构布局是**观察结果**，不是厂商文档；未在本机验证过的推断会明确标注。

---

## 灯不灭了？先跑这三条

开机自动运行的程序没有窗口，退出码要去计划任务里读——**它是唯一能指出断在哪一层的线索**。

```powershell
# 1. 退出码：断在哪一层
Get-ScheduledTaskInfo -TaskName GpuLedOff_Boot | Select-Object LastRunTime, LastTaskResult

# 2. 指纹：手上的 DLL 是不是同一批
Get-FileHash -Algorithm MD5 C:\ProgramData\GpuLedOff\iGameAPI\iGameMBoard.dll

# 3. 细看：换调试版，跑完读 C:\Users\Public\ledoff_trace.txt
gcc -O2 -g -mwindows -DLEDOFF_DEBUG -o GpuLedOff.exe src/ledoff.c
```

退出码含义见「[退出码](#退出码)」，按层排查的完整步骤见「[失效之后怎么办](#失效之后怎么办)」。

---

## 目录

- [灯不灭了？先跑这三条](#灯不灭了先跑这三条)
- [它解决什么问题](#它解决什么问题)
- [原理（关键发现）](#原理关键发现)
- [目录结构](#目录结构)
- [编译](#编译)
- [组装运行环境](#组装运行环境)
- [使用](#使用)
- [三个必须知道的硬件特性](#三个必须知道的硬件特性)
- [为什么是 20 槽](#为什么是-20-槽)
- [兼容性](#兼容性)
- [退出码](#退出码)
- [分析基准：DLL 指纹](#分析基准dll-指纹)
- [失效之后怎么办](#失效之后怎么办)
- [技术细节](#技术细节)
  - [1. 调用链总览](#1-调用链总览)
  - [2. 最关键的坑：Set 只改内存，不发数据](#2-最关键的坑set-只改内存不发数据)
  - [3. 结构体布局](#3-结构体布局)
  - [4. 两个容易搞错的签名](#4-两个容易搞错的签名)
  - [5. 设备对象指针](#5-设备对象指针)
  - [6. 显卡：只有一条路有效](#6-显卡只有一条路有效)
  - [7. 引擎线程与崩溃](#7-引擎线程与崩溃)
  - [8. 为什么不用"开机启动 + SYSTEM"](#8-为什么不用开机启动--system)
  - [9. 分析工具](#9-分析工具)
- [实现上值得一提的两个细节](#实现上值得一提的两个细节)
- [免责声明](#免责声明)
- [许可](#许可)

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

细节见下面的[技术细节](#技术细节)。

---

## 目录结构

```
src/ledoff.c            主程序：开灯/关灯/不接管 + 父子进程重试
src/settings.c          设置窗口：三态单选，点一下立即下发
src/settings.rc         资源：程序图标 + requireAdministrator 清单 + 版本信息
src/app.manifest        清单：管理员权限 + Common-Controls v6 + DPI 感知
src/app.ico             程序图标
installer/setup.iss     Inno Setup 安装脚本
installer/task.ps1      注册/删除开机任务（安装器调用，无窗口）
build.ps1               一键编译
```

---

## 编译

### 需要什么

| 工具 | 用途 | 是否必需 |
|---|---|---|
| MinGW-w64（gcc + windres） | 编译两个 exe | 必需 |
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
dist\GpuLedOff.exe       约 24 KB
dist\LightSettings.exe   约 350 KB（图标和清单一起嵌进去）
```

也可以手工编译（注意设置窗口要先过一遍资源，否则没有图标、也不会请求管理员）：

```bash
cd src
windres settings.rc -o settings_res.o
gcc -O2 -s -mwindows            -o GpuLedOff.exe     ledoff.c \
    -lshell32 -ladvapi32 -luser32 -lole32 -lgdi32 -lm
gcc -O2 -s -municode -mwindows  -o LightSettings.exe settings.c settings_res.o \
    -luser32 -lgdi32 -lshell32 -lcomctl32
```

`-mwindows` 让程序不弹控制台窗口；`-municode` 是设置窗口用 `wWinMain` 所必需；
`settings_res.o` 里是图标 + `requireAdministrator` 清单，设置窗口靠它一次提权，
否则每点一个选项都要单独弹 UAC。

调试版（会把每一步写进 `C:\Users\Public\ledoff_trace.txt`）：

```bash
gcc -O2 -g -mwindows -DLEDOFF_DEBUG -o GpuLedOff.exe ledoff.c \
    -lshell32 -ladvapi32 -luser32 -lole32 -lgdi32 -lm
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

**注意触发方式**：不要用「开机时（At startup）」+ SYSTEM 身份，原因见[第 8 节](#8-为什么不用开机启动--system)。

### 设置窗口

每台设备有三个状态，点一下立刻写配置并下发到硬件，没有「保存」按钮：

```
显卡 LED　·　iGame RTX 5060 Ti 8G
  ( ) 关灯        ( ) 开灯（电光蓝）      ( ) 不接管（交给硬件）
机箱风扇 / 主板 ARGB　·　七彩虹 战斧 B760M-F
  ( ) 关灯        ( ) 开灯（静态彩虹）    ( ) 不接管（交给主板控制器）
```

标题里的型号是**运行时读出来的**，不用手写：

| 来源 | 注册表位置 | 处理 |
|---|---|---|
| 显卡型号 | `HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-...}\0000` 的 `DriverDesc` | 去掉 `NVIDIA GeForce ` 前缀，前面补 `iGame` |
| 显存 | 同键下的 `HardwareInformation.qwMemorySize` | 8 GB 的卡报上来是 8546942976（7.96 GiB），所以四舍五入而不是截断 |
| 主板型号 | `HKLM\HARDWARE\DESCRIPTION\System\BIOS` 的 `BaseBoardProduct` | `BATTLE-AX` 就是七彩虹战斧，替换成中文 |

读不到就不显示型号，只留功能名；型号太长（超过 462 px）也会自动退回只显示功能名，保证不撑破分组框。

「不接管」= 开机时不操作该设备，交给硬件自行点亮。配置写在：
```
%LOCALAPPDATA%\GpuLedOff\settings.ini
```

```ini
[Lights]
GpuMode=on          ; off / on / ignore
BoardMode=on
```

（放在这里而不是安装目录，是因为 `C:\ProgramData` 下普通用户没有写权限。）

设置窗口本身带 `requireAdministrator` 清单，打开时弹一次 UAC，之后所有操作都不再单独提权——
因为显卡那条链路（NVAPI → I2C）没有管理员权限时 `Get_Device_Count` 会静默返回 0。

#### 配色是写死的常量

| 位置 | 值 | 说明 |
|---|---|---|
| 机箱彩虹 | 每 20 槽一圈，整体相位 +0.5 | 见下方「为什么是 20 槽」 |
| 显卡单灯 | `RGB(81, 40, 255)` | 电光蓝；纯蓝紫的视亮度太低，加一点绿才不发闷 |

想换颜色，改 `src/ledoff.c` 顶部的 `LIGHT_SAT` / `LIGHT_VAL` / `LIGHT_PHASE` / `GPU_RGB_*` 即可，
风扇和显卡共用同一套饱和度与亮度。

---

## 三个必须知道的硬件特性

1. **机箱灯的动画是软件逐帧推出来的，静态色才是常驻的。**
   iGame Center 的流转/呼吸是把每帧颜色写进调色板再下发，服务一停灯就冻在原地。
   本工具不下发动画，只下发一帧静态颜色，所以不需要常驻进程，关机重开也还在。

2. **机箱灯的状态存在主板控制器里，跨重启保持。**
   冷启动（断电）后 BIOS 会重新点亮它；普通重启则保持上次的状态。

3. **一颗风扇环只吃 20 个调色板槽位，不是 60。**
   调色板 200 个 RGB = 10 条报文 × 20 色，每条报文固定带 20 个颜色。
   按「一个通道 60 颗灯珠」铺 0→360° 的色环时，环上只会截到 1/3 圈，
   看起来像「只有红→绿」——这是最容易误判的一处。正确做法是让色相以 20 槽为周期循环：

   ```c
   hue = ((i % 20) / 20.0) + LIGHT_PHASE;   /* 任意 20 槽窗口都是一整圈 */
   ```

---

## 为什么是 20 槽

一开始按 iGame Center 配置里的 `5V_1/5V_2/5V_3 各 60 颗` 理解，认为每个通道 60 颗灯珠，
于是把 60 个槽位铺成一条 0→360° 的色环。结果风扇上只出现「红→橙→绿」，
即整条色带的 1/3 —— 说明实际被消费的只有前 20 个槽位。

反过来验算也一致：把色带压到 `0.42→0.92` 时，环上只剩青绿（`0.42→0.58`），
同样是 1/3 的比例。所以：

- 200 槽 = 10 条报文 × 20 色，报文才是真正的传输单位
- 一把风扇环 = 20 颗 = 20 个槽位
- 想让每把风扇都是完整彩虹，色相必须按 20 取模，而不是按 60 或 200

把整圈旋转 180°（`LIGHT_PHASE = 0.5`）可以做到「黄落在原来蓝的位置」而完全不产生断层——
纯旋转，色带本身没被改写。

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

## 分析基准：DLL 指纹

本项目所有偏移都基于下面这份二进制。**用之前先比一下 MD5**，不一致就说明布局可能已经变了。

| DLL | 大小 | MD5 |
|---|---|---|
| iGameGCard.dll | 214,640 | `bc4af66b4f3ba1d8f4f6be1ce7258093` |
| iGameMBoard.dll | 536,688 | `284d5332610f1d86c53de7bede505a65` |
| iGameRGBDevice.dll | 211,568 | `8095158d67efa16490b3178b7f2eb508` |
| iGameEasyCalc.dll | 291,952 | `c6569cab724856c4834fbb55cf5e5ff0` |
| iGameUSBHID.dll | 254,576 | `3a985969a6a4ea3ae70cf7c7953460a8` |
| iGameAPI.NVAPI.dll | 348,272 | `7ec795beab2b72b62d43175871f16a2b` |

这些 DLL 没有版本资源（`FileVersion` 为空），所以只能用指纹定位，没法写"适用于 2.x.x"。

核对自己的文件：

```powershell
Get-FileHash -Algorithm MD5 C:\path\to\iGameAPI\iGameMBoard.dll
```

---

## 失效之后怎么办

换了一份 DLL、灯不灭了，按这个顺序查：

**1. 先看退出码，判断断在哪一层**

| 码 | 说明 | 下一步 |
|---|---|---|
| 3 | DLL 没加载起来 | 路径不对，或 `iGameAPI\` 子目录名不对 |
| 4 | 导出函数找不到 | 修饰名变了 → 查导出表 |
| 5 | 设备数是 0 | 结构体布局或 Device_Count 签名变了 |
| 6 | 有设备但发不出去 | 发送链或报文格式变了 |
| **0 但灯还亮** | **指令发出去了，固件不认** | 见下面「退出码 0 却没灭」 |

**最容易误判的是最后一行。** 本项目最耗时的一个 bug 就是它：所有函数返回 `true`、退出码 `0`、日志显示 `calcMode` 从 0 变成 2，灯却纹丝不动。原因是厂商把流程拆成了「设状态」和「发状态」两半，只调前一半时**每一步都是成功的**，只是从来没往硬件写过东西。

所以**退出码 0 不等于灯灭了**。判断成败要眼看硬件，不要相信返回值。

**2. 用调试版看实际解析结果**

```bash
gcc -O2 -g -mwindows -DLEDOFF_DEBUG -o GpuLedOff.exe src/ledoff.c
```

跑完读 `C:\Users\Public\ledoff_trace.txt`，每一步都有记录：

```
worker start
dir resolved              ← 参数解析出的 DLL 目录
settings: default         ← 没读到 settings.ini，按"全关"处理
gpu done
init                      ← 主板 Init
engine stopped
count ok                  ← 枚举到设备数 > 0
send: easy / sdata / gmsg / wdata ok    ← 四步发送链，缺任何一步都不会灭
work done
```

看到 `count ok` 但没有 `wdata ok`，说明断在发送链中间。

**2b. 退出码 0 却没灭，查这两处**

指令发出去了、固件却不认，只有两种可能：

- **结构体偏移变了。** 程序按旧的偏移去改 RGB 系数，改到了错误的位置——报文合法，内容却是"原样重发一遍满亮度"。按下面第 5 步重新定位 `O_CHANNEL` / `CHAN_STRIDE` / RGB 系数偏移。
- **灯效模式不对。** 通道结构 +152 处是灯效模式（本机实测 `Sleep=0`、`EasyCalc=2`）。模式不同，"RGB 归零"未必等于全灭，可能要改成 Sleep 模式才彻底断掉。

先用调试版确认 `count ok` 和 `wdata ok` 都在。两者都在而灯不灭，就只可能是上面两条。

**3. 重新取导出表**

```bash
objdump -p iGameMBoard.dll | grep -i "iGameMBoard_\|setEasyCalc\|getMessageList\|writeData"
```

如果 `?writeData@iGameMBoard_B760W4@@...` 里的类名从 `B760W4` 变成了别的（比如 `Z790X5`），那就得把 `src/ledoff.c` 里那两个修饰名一起换掉。

**4. 重新定位全局单例**

在 `Set_EasyCalc` 的包装函数里找 `lea 0x1800????,%rcx`，那个地址减去 ImageBase 就是新的偏移，替换 `O_MBOARD_MGR`。

**5. 重新定位结构体偏移**

用调试版打印 `Get_Device_Info` 拿到的 28 KB 数据，找通道名（`"5V_1"` 这类 ASCII）出现的位置，反推 `O_CHANNEL` 与 `CHAN_STRIDE`；再在通道结构里找三个连续的 `1.0f`，那就是 RGB 系数。

这一步没有捷径，只能对着 hexdump 看。

---

# 技术细节

> 下面所有地址和偏移都是**观察结果**，来自对特定二进制文件的静态分析与运行时实测，不是厂商公开的接口约定。读的时候请始终带着这个问题：*这段结论对哪一份 DLL 成立？*

## 1. 调用链总览

```
显卡：
  iGameGCard.dll
      └─ iGameAPI.NVAPI.dll
            └─ nvapi64.dll
                  └─ GPU I2C 通道  →  灯控 MCU
      （需要管理员权限）

主板：
  iGameMBoard.dll
      ├─ iGameUSBHID.dll（hidapi）
      │     └─ USB HID  →  VID_2F4C PID_1017
      └─ iGameRGBDevice.dll（真正的灯效计算与报文构造）
            └─ iGameEasyCalc.dll（20 个灯效循环 + 渲染线程）
      （不需要管理员权限）
```

两个 DLL 的分工很容易被误判：**`iGameMBoard.dll` 只是个转发层**，真正的实现继承自 `iGameRGBDevice.dll` 的 `RGBDevice` 类。这从导入表能直接看出来：

```
DLL Name: iGameRGBDevice.dll
  ?setEasyCalc@RGBDevice@@QEAA_NUiGameLEDDevice@@@Z
  ?setEasyCalcData@RGBDevice@@MEAAXXZ
```

## 2. 最关键的坑：Set 只改内存，不发数据

`iGameMBoard_Set_EasyCalc` 的完整实现（x64 反汇编）：

```asm
mov  %rcx,%rsi                  ; 参数：设备结构体指针
mov  $0x6fa0,%ecx               ; 28576 = sizeof(iGameLEDDevice)
rep  movsb                      ; 整个结构体拷到栈上（按值传递）
lea  0x18007d810,%rcx           ; 全局单例 USBLEDDeviceManager
call 0x1800255d0                ; → setEasyCalc
```

再往下：

```asm
cmp  dword ptr [rdx+0x100],2    ; 设备类型必须 == 2（主板）
jne  fail
mov  r8,[rcx+8]                 ; manager->设备数组
mov  rdi,[rdx+0x104]            ; dev->deviceIndex
cmp  rdi,rax
jae  fail                       ; 越界 → false
mov  r8,[r8+rdi*24]             ; 取设备对象（步长 24 字节）
call qword ptr [0x180056380]    ; → RGBDevice::setEasyCalc
```

而 `RGBDevice::setEasyCalc` 只有三件事：

```asm
call *0x28(%rax)                ; 通知某个子对象
call 0x18001d150                ; memcpy(this+8, dev, 28576)   ← 只是抄进内存
movl $0x2,0x6f9c(%rdi)          ; this->mode = 2
mov  $0x1,%al                   ; return true
```

**它没有发送任何 USB 报文。** 所以无论调多少次、返回多少次 true，灯都不会动。

更极端的是 `iGameRGBDevice.dll` 里的 `writeData`：

```asm
mov $0x1,%al
ret
```

空函数。这解释了为什么最初所有尝试都"成功但没有效果"。

### 真正发送数据的地方

`iGameMBoard_B760W4::writeData`（在 `iGameMBoard.dll` 里，地址与 `RGBDevice::writeData` 不同）：

```asm
mov  0x24b40(%rcx),%r8          ; this->messages.begin
...
cmp  $0x41,%r8                  ; 每条报文 65 字节（0x41）
movups (%rdx),%xmm0 ...         ; 拷贝报文内容
lea  0x24ba8(%rdi),%rcx         ; this->hidDevice
call qword ptr [0x180056440]    ; → hid_write
```

所以完整链路是四步：

| 顺序 | 函数 | 作用 |
|---|---|---|
| 1 | `iGameMBoard_Set_EasyCalc(dev)` | 把设备状态 memcpy 进 DLL 对象 |
| 2 | `RGBDevice::setEasyCalcData(this)` | 把状态算成颜色数据 |
| 3 | `B760W4::getMessageList(this)` | 打包成 65 字节 HID 报文 |
| 4 | `B760W4::writeData(this)` | `hid_write` 真正写给设备 |

**只做第 1 步 = 什么都不发生。**

这四步的 2~4 在导出表里能用 C++ 修饰名直接 `GetProcAddress`：

```
?setEasyCalcData@RGBDevice@@MEAAXXZ          iGameRGBDevice.dll
?getMessageList@iGameMBoard_B760W4@@MEAAXXZ  iGameMBoard.dll
?writeData@iGameMBoard_B760W4@@MEAA_NXZ      iGameMBoard.dll
```

x64 只有一个调用约定，成员函数的第一个参数就是 `this`，所以从 C 里直接按 `(void *self)` 调用即可。

### 报文格式

`getMessageList` 里拼出来的固定头：

```asm
movb $0x00,(%rdx)               ; [0] = 0x00
movzbl 0x24ca0(%rsi),%eax       ; 读 16 位设备字段
... append al / shr $8 / append al   ; [1] = 低字节, [2] = 高字节
movb $0x88,(%rdx)               ; [3] = 0x88  ← 固定命令码
```

之后每通道 20 字节，4 个通道共 60 字节，加上 5 字节头 = **65 字节**，与 `cmp $0x41` 一致。

实测 4 通道设备 `getMessageList` 之后报文缓冲长度为 264 字节。

## 3. 结构体布局

`iGameLEDDevice`，**28576 字节**（`0x6fa0`）：

| 偏移 | 类型 | 含义 |
|---|---|---|
| +256 | int | 设备类型（1=显卡，2=主板） |
| +272 | int | 通道数量 |
| +276 | — | 通道数组起点 |

通道结构，步长 **1768 字节**（`0x6e8`）：

| 偏移 | 类型 | 含义 |
|---|---|---|
| +0 | char[32] | 通道名（`"5V_1"` / `"12V_1"` 等） |
| +128 | int | 当前 LED 数量 |
| +132 | int | LED 数量上限 |
| +136 | int | 通道索引 |
| +152 | int | 灯效模式 |
| +156 | float | R 强度系数 |
| +160 | float | G 强度系数 |
| +164 | float | B 强度系数 |

**关灯就是把 +156/+160/+164 三个 float 写成 0。** 它们默认是 `1.0`，意思是"满亮度渲染"，所以不改它们而只调 Set 系列，等于把灯按满亮度重画了一遍。

本机实测（B760M-F）：

```
device 'MBoard'  type=2  channels=4
  ch0 '5V_1'  len=60
  ch1 '5V_2'  len=60
  ch2 '5V_3'  len=60
  ch3 '12V_1' len=1
```

## 4. 两个容易搞错的签名

```
int iGameMBoard_Get_Device_Count(void)     返回数量本身
int iGameGCard_Get_Device_Count(void)      同上
```

**不是**输出参数。反汇编是 `(end - begin) / 24`（主板）和 `(end - begin) / 16`（显卡）。

误当输出指针用不会报错，只会拿到 0 个设备——然后你会以为是"没插设备"。

## 5. 设备对象指针

`Set_EasyCalc` 的包装函数里有这么一句：

```asm
lea 0x18007d810,%rcx     ; 全局单例 USBLEDDeviceManager
```

于是运行时可以这样拿到底层设备对象：

```c
void *mgr = (unsigned char *)GetModuleHandleA("iGameMBoard.dll") + 0x7d810;
void *vec = *(void **)(mgr + 8);     // 设备数组 begin
void *dev0 = *(void **)vec;          // 第一个设备对象 = B760W4 实例
```

`setEasyCalcData` / `getMessageList` / `writeData` 都需要这个 `this`。

**这是硬编码偏移，换 DLL 版本就会失效**，所以程序里做了 `VirtualQuery` 可读性检查，拿不到就安全退出而不是崩。

## 6. 显卡：只有一条路有效

导出表里有 `Set_DeviceCalc` / `Set_EasyCalc` / `Set_RGBList`，但在这张 5060 Ti 上：

- `Set_DeviceCalc` → 返回成功，灯不动（空壳）
- `Set_EasyCalc` → 同上
- `Set_RGBList(dev, zeroedList)` → **真正写 I2C，灯灭**

`Set_RGBList` 的包装函数会拷贝两份参数：

```asm
mov $0x7220,%eax            ; 栈上分配 29216 字节
...
; 第一份：设备结构体 0x6fa0 = 28576 字节
; 第二份：RGB 列表，约 0x25c = 604 字节 = 4 + 200×3
call 0x1800036d0            ; → NVCardDeviceManager::setRGBList
```

604 正好是 `4 + 200×3`，与 `Calc_sleep` 里处理的 200 颗灯一致。

这条路走 NVAPI，**需要管理员权限**；不够权限时不会报错，只是静默失败。这是早期版本"任务跑了但显卡灯不灭"的原因之一。

## 7. 引擎线程与崩溃

`iGameMBoard_Init` 会立刻创建一个渲染线程，线程入口是 `iGameEasyCalc_Set_StateReality`。这个线程不停调用灯效函数，其中一个分支是 `Calc_sleep`：

```asm
mov  0x138(%r9),%rdx        ; this->colorBuffer
...
movw $0x0,(%r8,%rdx,1)      ; ← 崩在这里
```

颜色缓冲还没建立时 `this+0x138` 是 NULL，于是写成空指针 → 访问违例。

**实测约 5~20% 概率在 `Init` 内部就崩掉**，进程内完全无法干预。加上 `setEasyCalcData` 会释放并重建这个缓冲，与渲染线程天然存在竞争。

处理办法：

1. `iGameEasyCalc_Stop()` 先把 20 个效果循环的停止标志置 1（这个函数实现就是连续写 20 个 `movb $1`，无害）；
2. 枚举本进程线程，用 `NtQueryInformationThread(ThreadQuerySetStartAddress=9)` 找出入口落在 `iGameEasyCalc.dll` 范围内的那个，等它退出，超时则 `TerminateThread`；
3. 即便如此，仍有小概率在 `Init` 里就崩——只能在**进程级**解决：主进程看守子进程退出码，非 0 就重试，最多 5 次。

退出时也不要走正常返回：DLL 析构会释放渲染线程仍在使用的内存。程序里直接 `TerminateProcess(GetCurrentProcess(), rc)`。

## 8. 为什么不用"开机启动 + SYSTEM"

这是最有价值的一条教训。

```
SYSTEM 身份 → 会话 0 → 没有 WinSta0\Default 桌面 → 不关联任何显示器
```

`iGameGCard.dll` 经 NVAPI 初始化时要枚举显示适配器，在会话 0 里**不保证能枚举到显卡**。程序会返回 5（没有设备），灯当然不灭。

而所有成功的测试都是在"用户身份 + 有桌面会话"下做的。所以正确的配置是：

```
触发：用户登录 + 延迟 2 秒
身份：当前用户 + 最高权限（InteractiveToken + Highest）
```

「最高权限」这个令牌保证了显卡那条 I2C 路径有管理员权限，但不会弹 UAC。

## 9. 分析工具

- **PE 导出表解析**：读 `IMAGE_EXPORT_DIRECTORY` 拿 RVA 和修饰名
- **反汇编**：`objdump -d --start-address=... --stop-address=...`
- **运行时验证**：Node + [koffi](https://koffi.dev/) 直接 FFI 调 DLL，比反复编译快得多
- **崩溃定位**：w64devkit 自带的 gdb，`--batch -ex run -ex "thread apply all bt"`

---

## 实现上值得一提的两个细节

**父子进程重试**：`iGameMBoard_Init` 会在内部起一个渲染线程，而它在颜色缓冲尚未建立时会解引用空指针（见[第 7 节](#7-引擎线程与崩溃)）。进程内无法干预，所以主程序只负责看守子进程的退出码，崩了就重来，最多 5 次。

**作业对象**：主进程和子进程放进同一个 job object（`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`）。主进程一旦被强制结束（任务管理器、计划任务「结束」、注销），内核会把子进程一起杀掉，不留孤儿。

---

## 免责声明

修改硬件灯效属于个人行为，风险自负。本程序直接调用厂商 DLL 的导出函数，不做任何固件刷写；但**任何涉及硬件 I2C / USB 写入的操作都不能保证在所有型号上安全**，请自行评估。

本文档中的反汇编与内存布局信息，目的是让用户理解自己的设备被如何控制、以及在厂商更新后如何自行修复，不包含任何厂商的二进制文件、密钥或绕过授权的手段。

仓库不包含任何七彩虹或微软的二进制文件，所有厂商 DLL 需使用者自行从合法安装的软件中获取，其版权归各自权利人所有。

## 许可

本仓库代码采用 MIT 许可，见 [LICENSE](LICENSE)。
