# CornerScope 使用说明

[返回首页](../README.zh-CN.md) · [English](guide.md) · **简体中文**

本面板由维护者使用 **6.3 Astra Persistent** 专为个人电脑制作，仅分享自用版本，未针对其他电脑做兼容性优化。如果显示缺项或布局错位，可能需要用 AI Agent 根据自己的环境适配源码。

## 首次使用

下载 [Windows x64 成品](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-win-x64.zip)，完整解压到有写入权限的目录，运行 `CornerScope.exe`。启动时显示头像、双语作者名与身份以及可点击项目网址，约 5 秒后自动消失。头像已嵌入程序，离线也能显示。曲线从右向左积累，部分速率在第二个样本出现。

程序界面为简体中文。GitHub 自动生成的源码归档不包含可执行程序。

| 操作 | 方法 |
|---|---|
| 总览 · 进程 · 启动 | 点击左上角标签页切换三大主页面；在任意页面按 **Esc** 返回总览 |
| 整机总功耗（顶栏最右侧） | 显示整机核心总功耗（优先数字电源，缺省为 Windows 原生 EMI CPU 封装功耗 + 独立显卡功耗），悬停查看拆项 |
| 左侧硬件栏 | 点击切换 CPU / 内存 / 磁盘 / 网络 / 各 GPU 与 NPU 详情；设备超出一屏时支持滚轮滚动；亦可用左右键或数字键 1–6 |
| 多卡与底边拉伸 | 单卡高度下点 **「切换 GPU」** 切换主览卡；拖动窗口底边向下拉伸可放大图表并自动展开第 2/3/4 个显卡或 NPU，双击底边复位 |
| 进程页 | 按名称排序分「应用 / 后台进程 / Windows 进程」三大类；8 列（含专属独显物理 VRAM 显存列）均可点击排序；支持单击、`Ctrl` 多选、`Shift` 连选、左键拖框批选，操作或按住 `Ctrl` 自动冻结顺序；右键可展开子进程、结束任务（单选当前桌面 `explorer.exe` 自动变为「重新启动」并带失败恢复入口）、打开文件位置 |
| 启动页 | 扫描 HKCU/HKLM/32 位 `Run`、用户/公共启动文件夹及微软商店 UWP/MSIX `StartupTask`；右键或双击启用/禁用，与 Windows 任务管理器双向同步 |
| 外观主题 | 右键 → **外观主题** 切换浅色、深色或跟随 Windows 系统（实时响应系统切换并同步深色窗口边框） |
| 历史时长与刷新间隔 | 可选 30 / 60 / 120 秒历史与 500 毫秒 / 1 秒 / 2 秒 / 5 秒刷新，鼠标悬停图表查看精确时间与读数 |
| 窗口尺寸与置顶 | 拖动留白移动，Ctrl + 滚轮或右键 **窗口尺寸** 切换 6 档宽度，**P** 切换置顶，右键 **贴靠桌角** 切屏或贴边 |
| 启动与权限 | 右键 → **启动与权限** 可选启用管理员免 UAC 开机自启与一次授权永久免 UAC 管理员启动（基于系统计划任务与受保护 `C:\Program Files\CornerScope\` 托管副本） |
| 16Pin 供电保护 | 兼容夜神显卡下显示 6 针电流与四档安全状态，右键可开关自动保护、进行安全演习（绝不关机） |
| 作者署名与帮助 | 右键选择 **作者署名** 可再次打开可点击项目链接；按 **F1** 打开随包中文使用说明 |

正常退出时将偏好保存至 `%LOCALAPPDATA%\CornerScope\view.ini`。历史数据仅驻留内存。主程序自身不联网，只有主动运行 `Setup-NVIDIA.cmd` 并确认后才会从 NVIDIA 官方下载配套组件。

## 夜神 16Pin 原生监控与四档安全保护

- **原生 I2C 直读：** 直接经 `NvAPI_I2CReadEx` 读取板载监测芯片的 6 路 12V-2x6 供电针脚电流与电压（单次约 2.5 ms，无需运行 GPU Tweak III 或 AIDA64）。无法原生读取时可回退显示 AIDA64 传感器数据（仅提醒、绝不触发自动硬件动作）。
- **四档状态与告警：**
  - **绿色（安全）** / **黄色（偏高，仅变色不打扰）**；
  - **红色（已有风险）**：单针过流或高负载下疑似虚接断针，持续确认后发送 Windows 通知与柔和双音（15 分钟防骚扰冷却），同时出现过流与疑似虚接时分别标明各自针脚；
  - **深红黑（极高风险）**：持续确认后立即触发尖锐连鸣警报，无冷却限制。
- **可选高危自动保护（默认关闭）：** 仅对经过身份核验的原生可信读数生效。开启后如持续高危，弹出 30 秒倒计时红色浮层并给出 **「取消关机」** 按钮（手动取消后 5 分钟内不重复自动启动倒计时）；到期前尝试降显卡功耗墙并执行离电关机，同时以 UTF-8 保存关机诊断记录。软件读数与阈值不能保证接口绝对安全；右键演习仅用于体验提醒与界面，绝不修改功耗或关机。

## 进程页、专属物理显存与按需 ETW

- **专属 GPU 显存列：** 仅统计已确认独立显卡的物理本地专用 VRAM 驻留量（`Local Usage`），不含系统共享显存，缺失计数器时显示不可用。
- **管理员按需系统 ETW：** 管理员权限下切入「进程」页时，自动开启独立无冲突系统内核日志会话（`CornerScope_IO_<PID>`）统计物理磁盘与网络速率；离开进程页或关闭程序时立即停止并确认清理（零常驻后台 ETW 开销）。非管理员模式下磁盘回退至进程 I/O 差分，网络列可能不可用。
- **操作防误伤机制：** 禁止结束系统关键/受保护进程、本程序自身及子进程；自动刷新不会把后来新启动的同组进程偷偷纳入已有选择（需重新单击组名才更新全组成员）；右键按住到松开期间若目标进程退出或启动项内容变更，自动取消本次菜单动作。

## 缺少读数时

以下悬停提示适用于 4.1。已发布的 4.0.0 尚未包含此功能。

将鼠标移到横线、空图表、图名或受限的表格单元格上，查看原因、来源和操作。正常的 0% 表示本次采样没有活动。启动或恢复后的第一帧可能只有一个样本，速率需要前后两次读数。右键「数据来源」可查看当前 CPU 温度来源。

### NVIDIA 驱动和显存温度

正常安装支持该显卡的 Game Ready 或 Studio 驱动后，通常已有 [NVML](https://docs.nvidia.com/deploy/nvml-api/620/nvml-api-reference.html)、[NVAPI](https://forums.developer.nvidia.com/t/getting-started-with-nvapi-c/286078) 和 [CUDA 驱动接口](https://developer.nvidia.com/cuda/faq)。[GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmFunctions.html) 是 NVML 的一组接口，能读取哪些指标取决于设备、驱动和权限。光追、FMA、三项着色器和 DRAM 活跃度另需 [CUPTI](https://docs.nvidia.com/cupti/index.html) 及配套库。使用成品无需安装整套 CUDA Toolkit。缺少配套库时，在发行包内运行一次 `Setup-NVIDIA.cmd`，按提示确认后重新启动程序。若提示无法加载配套库，再检查 [Microsoft Visual C++ x64 运行库](https://aka.ms/vs/17/release/vc_redist.x64.exe)。

总览每张 GPU 的标题栏分别显示「核心」和「显存」。在总览或 GPU 详情页悬停显存温度即可查看数据来源和可用的 PCI 地址。程序按当前刷新间隔读取正在显示该数值的显卡，不调用 `nvidia-smi`。

显存温度优先采用 [NVAPI 标注的显存传感器](https://docs.nvidia.com/nvapi/group__gputhermal.html)。已核对架构的 GeForce RTX 50 系另可使用驱动扩展通道，当前在 RTX 5090 和 RTX 5060 Ti 实测通过。扩展通道没有公开的兼容性保证。若没有有效驱动读数，程序再尝试 AIDA64 的显存温度。多卡时若 AIDA64 只提供编号，无法唯一匹配的读数显示横线。

### AIDA64 温度设置

1. 启动另行安装和授权的 [AIDA64](https://www.aida64.com/downloads)。先在「计算机 → 传感器」确认所需温度有数值。
2. 打开「文件 → 设置 → 硬件监视工具 → 外部程序」，勾选「允许共享内存」，同时勾选相应的 CPU、CCD、DIMM、硬盘或显存温度，点击「应用」。参看 [AIDA64 官方共享内存说明](https://www.aida64.com/user-manual/hardware-monitoring/external-applications)。
3. 保持两款程序在同一 Windows 登录会话中运行。CornerScope 每次采样都重新读取共享区，无需导入模板。若提示拒绝访问，核对两个程序的权限。AIDA64 本身没有报告的传感器，单靠勾选共享也无法显示。

| 项目 | 来源和读数条件 |
|---|---|
| CPU、CCD | AIDA64 共享内存。先读 TCPU，再读 TCPUDIO。CCD 1 和 2 分别使用 TCCD1、TCCD2。单 CCD 处理器可能只有一组值。 |
| 内存条 | AIDA64 的 TDIMMTS1 至 TDIMMTS4。左栏显示可用读数的最高温度，内存详情页分条显示。内存型号和速率来自 SMBIOS。 |
| 磁盘 | AIDA64 的 THDD 主温度按硬盘型号匹配。多盘同名或只有次级温度时保留横线。活动时间、读写量和盘符由 Windows 提供。 |
| 显卡温度、功耗、频率 | NVIDIA 的核心温度、功耗和频率优先读取 NVML，显存温度优先读取 NVAPI。其他显卡尝试 WDDM。AIDA64 可补充缺项，多卡时须有唯一型号。 |
| CPU 封装和总功耗 | 有数字电源读数时优先采用。否则合计可用的 CPU 封装与显卡功耗。封装功耗先读 AIDA64，再尝试 Windows EMI。缺项时悬停核对组成。合计不包含所有外设和电源损耗。 |
| 系统、网络、进程和启动 | Windows 内核、存储驱动、IP Helper、性能计数器和 ETW 提供统计。启动项来自 Run、启动文件夹和应用清单。没有进程 ETW 数据时，磁盘列显示进程 I/O 合计，网络列留空。 |
| 图形引擎、显存与 NPU | Windows DXCore、WDDM、D3DKMT 和性能计数器。进程专用显存列仅统计独显本地物理显存。 |
| NVIDIA 扩展指标 | NVML GPM 提供 SM、Tensor、整数、浮点、显存带宽、光流和 JPEG。CUDA 驱动、CUPTI 和 nvperf_host 提供 RT、FMA、三种着色器、DRAM 活动，也可补充 SM 活跃和 Tensor。 |
| 夜神 16Pin | NVAPI 通过 I²C 读取板载芯片。AIDA64 六针备用数据仅供显示和提醒。没有电压读数时显示横线。 |

无需保持任务管理器、GPU Tweak III、RTSS 或其他温度工具运行。显卡采集子进程和主窗口使用同一个 CornerScope.exe。右键「显卡采样」可换档。若提示驱动拒绝性能计数器，右键「启动与权限 → 立即以管理员身份重启」，详见 [NVIDIA 计数器权限说明](https://developer.nvidia.com/ERR_NVGPUCTRPERM)。若提示计数器被占用，请等待其他性能分析任务结束。

## NVIDIA 显卡采样设置

右键窗口进入 **「显卡采样」**（下表项目数以参考机 RTX 5090 为例）：

| 常驻模式 | 项目数 | 采样方式 |
|---|---:|---|
| 全项常开 | 25 | 默认档。每轮读 Windows 与 NVML GPM，并维护持久 CUPTI 会话每轮短采约 13 ms（不反复重配计数器；持久开启期间驱动关闭部分时钟门控，参考机约增加 40–80 W 板卡功耗） |
| 全项分时 | 25 | 维持持久 CUPTI 会话，6 项 CUPTI 专用指标每 4 秒更新一次（刷新 5 秒档时随刷新更新） |
| 轻量常开 | 19 | 仅采集 Windows 与 NVML GPM 指标，释放 CUPTI 会话。其余 6 项可悬停查看启用方式。 |
| 系统监控 | 9 | 仅读 Windows DXCore / WDDM 引擎、显存与编解码计数，立即释放 NVIDIA 采集子进程 |

多卡环境下按 PCI Bus ID 隔离最多 4 张 NVIDIA 显卡的 GPM 与 CUPTI 采集，仅对当前展开或查看中的显卡启用深度采集。

### 启用 6 项额外 CUPTI 指标

1. 若本机已安装带 CUPTI 的 CUDA Toolkit 13.5（或 13.2），直接运行程序即可自动识别并优先加载最新版本。
2. 否则先退出 CornerScope，阅读 [NVIDIA 许可条款](https://docs.nvidia.com/cuda/eula/index.html) 后运行解压目录的 `Setup-NVIDIA.cmd`，输入 **Y** 从 NVIDIA 官方下载约 17.6 MB 的 CUPTI 13.5.76 归档并校验 SHA-256，仅在 `runtime\` 中补齐 `nvperf_host.dll`。
3. 重启面板即可生效（需匹配驱动与计数器权限，可借助「启动与权限」以管理员身份免 UAC 启动；部分系统需安装 [Microsoft Visual C++ x64 运行库](https://aka.ms/vs/17/release/vc_redist.x64.exe)）。

## 显卡读数

- **3D、Copy、显存与视频引擎** 来自 Windows WDDM / DXCore 计数器（按每张卡实际节点数展示，RTX 5090 显示 3 路 NVENC + 2 路 NVDEC）。
- **SM、Tensor、整数、FP16/32/64、显存带宽、光流与 JPEG** 主要来自 [NVIDIA NVML GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmEnums.html)。
- **RT、FMA、计算／像素／顶点着色器与 DRAM 活跃度** 来自 [CUPTI PM Sampling](https://docs.nvidia.com/cupti/13.2.1/api/group__CUPTI__PM__SAMPLING__API.html)。不同单元可并发工作，百分比不能相加。

## AIDA64 与原生模板

[AIDA64](https://www.aida64.com/downloads) 需单独安装和授权。交互版只需要对应的共享传感器。如需导入附带的 `CornerScope.spzip` 或 `CornerScope-Plus.spzip`，请先备份原布局。

## 编译与适配

需要 Windows 11 x64、Visual Studio 2022 Build Tools（MSVC x64 C++）、Windows SDK 以及 CUDA 13.5（或 13.2）的 NVML/CUPTI 头文件。在源码根目录使用 PowerShell 执行：

```powershell
.\src\build.ps1 -OutputDirectory "$env:TEMP\CornerScope-build"
```

追加 `-BuildVerify` 可编译移除关机与功耗控制 API 的隔离验证程序；追加 `-TestSeconds 10 -TestMode Full`（可选 `Windows` / `Gpm` / `Full` / `Paced`）可运行参考机回归验证。验证截图可能含本机进程名，请勿直接公开验证目录。

| 文件 | 作用 / 换电脑时重点适配位置 |
|---|---|
| [sensors.cpp](../src/sensors.cpp) 与 [cpu_thermal.h](../src/cpu_thermal.h) | 设备发现、温度、功耗、NVIDIA 显卡与夜神 16Pin 读数 |
| [vram_thermal.h](../src/vram_thermal.h) | 按 PCI 地址绑定物理显卡、检查架构和传感器、验证显存温度 |
| [readout_help.h](../src/readout_help.h) | 根据采样状态解释读数缺失原因、来源和设置 |
| [counters.cpp](../src/counters.cpp) | 多卡隔离 NVML GPM 与持久 CUPTI 13.5.76 / 13.2.75 子进程及 Job Object 生命周期 |
| [procmgr.h](../src/procmgr.h) 与 [procmgr.cpp](../src/procmgr.cpp) | 进程三类分组、独显物理 VRAM 解析、按需内核 ETW、PE 图标缓存与安全结束/桌面 Shell 恢复 |
| [startupmgr.h](../src/startupmgr.h) 与 [startupmgr.cpp](../src/startupmgr.cpp) | `Run` 注册表、启动文件夹、`XmlLite` UWP `StartupTask` 与 `StartupApproved` 读写 |
| [startup.h](../src/startup.h) | Task Scheduler 2.0 免 UAC 自启/提权、托管目录只读 ACL 与跨进程原子交接闸门 |
| [pages.cpp](../src/pages.cpp)、[main.cpp](../src/main.cpp)、[ui.h](../src/ui.h) | 界面绘制、底边拉伸多卡展开、深浅主题、16Pin 保护状态机与交互逻辑 |
| [template.cpp](../src/template.cpp) 与 [verify.inl](../src/verify.inl) | 可选 AIDA64 SPZIP 模板生成与参考机全量回归自测 |

## 验证发行包

从 [v4.0.0 发行页](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v4.0.0) 下载 ZIP、`SHA256SUMS.txt` 与 `SHA256SUMS.txt.asc`。项目公钥见 [SIGNING-KEY.asc](../SIGNING-KEY.asc)。

```text
DBF1 2962 48D5 62AE 1EB0  E60F EE1D 2BD2 CD6E 1583
```

```powershell
gpg --show-keys --fingerprint SIGNING-KEY.asc
gpg --import SIGNING-KEY.asc
gpg --verify SHA256SUMS.txt.asc SHA256SUMS.txt
Get-FileHash -Algorithm SHA256 CornerScope-4.0.0-win-x64.zip
gpg --verify LICENSE.asc
```

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [https://github.com/Yukikaze20170315/CornerScope](https://github.com/Yukikaze20170315/CornerScope)
