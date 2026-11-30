# 技术细节

这份文档记录实现过程中真正验证过的东西：函数签名怎么来的、结构体布局怎么定的、哪里是坑。全部结论来自对厂商 DLL 的静态分析与运行时实测，没有猜测成分；不确定的地方会明确标注。

---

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

---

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

---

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

---

## 4. 两个容易搞错的签名

```
int iGameMBoard_Get_Device_Count(void)     返回数量本身
int iGameGCard_Get_Device_Count(void)      同上
```

**不是**输出参数。反汇编是 `(end - begin) / 24`（主板）和 `(end - begin) / 16`（显卡）。

误当输出指针用不会报错，只会拿到 0 个设备——然后你会以为是"没插设备"。

---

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

---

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

---

## 7. 引擎线程与崩溃（为什么要父子进程）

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

---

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

---

## 9. 局限

- 结构体偏移、全局单例偏移都是针对特定 DLL 版本硬编码的，换版本需要重新分析。
- 主板灯关闭后无法恢复出厂灯效：能点亮，但只有低亮度单色。因为灯效算法在 `iGameEasyCalc.dll` 的 20 个 `Calc_*` 函数里，逐颗颜色表在设备对象内部，我们没有接管。
- 只实测了 RTX 5060 Ti + B760M-F。

---

## 10. 分析工具

- **PE 导出表解析**：读 `IMAGE_EXPORT_DIRECTORY` 拿 RVA 和修饰名
- **反汇编**：`objdump -d --start-address=... --stop-address=...`
- **运行时验证**：Node + [koffi](https://koffi.dev/) 直接 FFI 调 DLL，比反复编译快得多
- **崩溃定位**：w64devkit 自带的 gdb，`--batch -ex run -ex "thread apply all bt"`
