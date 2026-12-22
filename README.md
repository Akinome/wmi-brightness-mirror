# WMI Brightness Mirror

一个极小的 Windows 后台程序：当 Windows 调整笔记本内置屏幕亮度时，把 Windows 最终得到的亮度百分比通过 DDC/CI 同步给鼠标所在的物理显示器。

它主要解决这类问题：

- 笔记本的 Fn 亮度键只能调整内置屏，外接显示器没有反应。
- 第三方工具可以单独调整外接屏，但不能自然地跟随系统亮度键和 Windows 亮度条。
- 长按 Fn 亮度键时，希望外接屏连续变化，并与 Windows 原生指示条保持一致。

当前实现不监听键盘，不模拟按键，不显示 OSD，也没有窗口或托盘图标。它订阅 Windows 自己的亮度变化事件，因此点按、长按连续调整以及设置中的亮度条都会使用同一套结果。

## 工作方式

```text
Fn 亮度键 / Windows 亮度设置 / 其他系统亮度操作
                         |
                         v
             WmiMonitorBrightnessEvent
                         |
                         v
         BrightnessKeys.exe（后台等待事件）
                         |
                         v
         dxva2.dll / DDC/CI SetMonitorBrightness
                         |
                         v
              鼠标所在的物理显示器
```

程序启动时执行以下操作：

1. 从 `dxva2.dll` 加载物理显示器和 DDC/CI 相关函数。
2. 连接 WMI 的 `ROOT\WMI` 命名空间。
3. 读取一次内置屏的当前亮度，并同步给鼠标所在显示器。
4. 订阅 `WmiMonitorBrightnessEvent`。
5. 每收到一次亮度事件，就通过 DDC/CI 把相同的系统百分比写入鼠标所在物理显示器。

目标显示器由 `GetCursorPos`、`MonitorFromPoint` 和物理显示器枚举确定。程序还会按照显示器自己报告的最小、最大亮度值限制写入值。

## 下载与使用

仓库中的 `dist/BrightnessKeys.exe` 是当前验证过的 Windows x64 可执行文件。它没有代码签名，Windows SmartScreen 可能显示未知发布者提示。

1. 下载 `dist/BrightnessKeys.exe`。
2. 双击运行。程序没有界面，也没有通知，这是正常现象。
3. 按 Fn 亮度键或在 Windows 亮度设置中调整，鼠标所在显示器应当跟随。

如果外接显示器没有反应：

- 在显示器自身菜单中确认 DDC/CI 已开启。
- 尽量使用直连视频线，排除不转发 DDC/CI 的转接器、扩展坞或 KVM。
- 确认电脑仍有一个通过 WMI 提供亮度事件的内置屏。
- 关闭可能独占 DDC/CI 的设备控制或显示器管理软件后再试。

## 配置开机启动

程序本身不写注册表，也不要求管理员权限。需要开机启动时，在 PowerShell 中进入仓库目录并执行：

```powershell
$exe = (Resolve-Path '.\dist\BrightnessKeys.exe').Path
$run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
Set-ItemProperty -LiteralPath $run -Name 'BrightnessHotkey' -Value ('"' + $exe + '"')
```

停止当前进程：

```powershell
Stop-Process -Name BrightnessKeys -ErrorAction SilentlyContinue
```

取消开机启动：

```powershell
Remove-ItemProperty -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'BrightnessHotkey'
```

如果移动了 exe 的位置，需要更新注册表中的路径。

## 适用范围

此方案要求同时满足：

- 电脑存在能通过 WMI 报告亮度变化的内置屏。
- 要调整的外接显示器支持 DDC/CI 亮度控制。

它不是通用的外接屏亮度控制器。只有 Windows 自身改变内置屏亮度时，才会产生它所跟随的事件；直接用显示器按钮或其他工具只改变外接屏时，本程序不会获知。启动时的初始同步可能覆盖外接屏当时的亮度。

多屏环境中，程序尝试调整鼠标所在的物理显示器，而不是固定识别某一块“外接屏”。当前代码已在原开发机器上验证：AMD Radeon 780M、活动桌面为外接 DELL S2319HS、内置屏提供 WMI 亮度事件。其他硬件组合需要自行测试。

## 资源占用

Windows 任务管理器中显示的“内存”是进程的**专用工作集**（Working Set - Private）。在本项目原开发机器上复测时，各项数值如下：

- 任务管理器“内存” / 专用工作集约 **1.3 MB**（1,376,256 字节）。
- 总工作集约 **11.3 MB**（11,829,248 字节）。这个数值还包括进程映射的 Windows 共享 DLL 页面，不等于程序独占的物理内存。
- 专用字节数（Private Bytes，也用于表示进程提交的专用虚拟内存）约 **1.7～1.8 MB**。
- 空闲时 CPU 为 0%，等待 WMI 事件，不循环轮询亮度，也不安装键盘钩子。

因此，平时看任务管理器时，约 1.3 MB 才是与“程序占了多少内存”最直接对应的数字；11 MB 不应被描述成程序独占内存。数值会随 Windows 版本、驱动和运行状态略有变化，不代表所有机器上的固定值。

## 构建

需要支持 Windows API 的 MinGW-w64 GCC。源码只依赖 Windows 自带组件，不需要 Python、.NET 或其他运行时。

在仓库根目录执行：

```powershell
gcc -O2 -mwindows `
  -o .\dist\BrightnessKeys.exe `
  .\src\brightness_keys.c `
  -lwbemuuid -lole32 -loleaut32 -luser32
```

覆盖正在运行的 exe 前，应先执行 `Stop-Process -Name BrightnessKeys -ErrorAction SilentlyContinue`。

调试构建可使用 `-DKEYS_DEBUG -mconsole` 代替 `-mwindows`，这样会保留控制台并输出诊断信息。

## 文件

```text
.
├── README.md
├── dist
│   ├── BrightnessKeys.exe
│   └── SHA256SUMS.txt
└── src
    └── brightness_keys.c
```

`dist/SHA256SUMS.txt` 可用于核对下载的可执行文件。

## 相关项目和思路

发布前检索 GitHub，已经存在若干相近实现：

- [ramensoftware/windhawk-mods：Per-monitor brightness and more in Quick Settings](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/per-monitor-brightness.wh.cpp)：思路最接近，也使用 `WmiMonitorBrightnessEvent` 和 DDC/CI，并明确提供“笔记本亮度键控制所有显示器”的选项。它运行在 Windhawk 中，功能更多，体积和依赖也更大。
- [RicoTen/Screen_Brightness_Adapter](https://github.com/RicoTen/Screen_Brightness_Adapter)：读取内置屏亮度，经线性映射后通过 DDC/CI 设置外接屏；有 WinUI 3 托盘界面、亮度映射和动画。
- [JKR0805/monitor-brightness](https://github.com/JKR0805/monitor-brightness)：通过 DDC/CI 和 WMI 控制显示器，并支持跟随 `WmiMonitorBrightnessEvent`；提供托盘面板。
- [xanderfrangos/twinkle-tray](https://github.com/xanderfrangos/twinkle-tray)：成熟的多显示器亮度管理工具，重点是托盘中的独立亮度控制，而不是只做无界面的系统亮度跟随。
- [emoacht/Monitorian](https://github.com/emoacht/Monitorian)：成熟的 Windows 多显示器亮度调整工具，使用 DDC/CI 和 WMI 控制显示器。

本项目不是上述项目的分支，也没有复制它们的实现代码。它把“只跟随 Windows 的系统亮度结果、不监听按键、不显示额外界面”保留为一个单文件原生实现。
