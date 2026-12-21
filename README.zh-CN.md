> [!IMPORTANT]
> 本项目由维护者使用 **6.3 Astra Persistent** 专为个人电脑制作，仅分享自用版本，未针对其他电脑做兼容性优化。其他用户可能需要借助 AI Agent，按自己的硬件、驱动和传感器配置适配源码。

[English](README.md) · **简体中文**　|　[AAL 署名保障许可证](LICENSE) · [GPG 签名原文](LICENSE.asc)

# CornerScope

CornerScope 是一款轻量原生 Windows x64 桌角性能监控与任务管理工具，将 **CPU 各线程、多显卡 / 核显 / NPU 各模块活动、12V-2x6 16Pin 逐针电流、实时进程管理与启动应用管理** 集成在同一扇极低占用的窗口中。

[**下载 Windows x64 成品（v4.0.0）**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-win-x64.zip) · [下载源码](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-source.zip) · [发行说明与校验文件](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v4.0.0)

4.0.0 是面向日常主力替代任务管理器的重大版本升级：新增 **「进程」**（含专属独立显卡物理 VRAM 显存列、管理员按需无冲突系统 ETW 磁盘/网络速率、框选/多选/冻结与安全重启资源管理器）和 **「启动」**（与任务管理器双向互通）两大页面；新增 **多 GPU / 核显 / NPU 通用枚举与底边向下自由拉伸自动展开**；新增 **华硕夜神 16Pin 原生 I2C 逐针电流监控与四档安全保护**；新增 **Windows 原生 EMI 整机核心总功耗**、**MSI Afterburner CPU 温度自动回退**、**完整深色模式** 以及可选的 **管理员免 UAC 开机自启与一次授权永久免 UAC 启动**。

**深色模式 · 双显卡**　RTX 5090 和 RTX 5060 Ti 在同一条时间轴上分别显示引擎负载。

![深色模式 · 双显卡](assets/dual-gpu-dark.png)

## 可以看到与管理什么

- **总览与各硬件详情（`总览` + 左侧栏）。** 在同一时间轴（默认 500 毫秒刷新、30 秒窗口）上查看全部逻辑处理器、内存、多块硬盘、多张网卡以及多张显卡 / 核显 / NPU 活动。左上角切换 **总览 / 进程 / 启动**，最右侧实时显示 **整机核心总功耗**（通过 Windows 原生 EMI 直读 CPU 封装功耗叠加各独立显卡功耗，存在数字电源读数时优先采用）。
- **多显卡 / 核显 / NPU 与底边自由纵向拉伸。** 基于 `DXCore` 通用识别多张独显（支持 NVIDIA / AMD / Intel）、核显与 Windows 11 MCDM NPU，并为最多 4 张 NVIDIA 显卡分别建立隔离的 NVML / GPM / 持久 CUPTI 采集。保留 6 档固定宽度，同时支持拖拽窗口底边向下拉伸（双击底边复位）：字号与左栏卡片不变，左侧设备超出一屏自动滚轮浏览；右侧先拉高图表，高度足够后自动缩回默认图高并依次展开第 2、3、4 个显卡 / 核显 / NPU。
- **夜神 16Pin 原生 I2C 逐针电流与四档安全保护。** 直接经 `NvAPI_I2CReadEx` 读取显卡板载芯片的 6 路 12V-2x6 供电针脚电流与电压（不依赖 GPU Tweak III 或 AIDA64，单次约 2.5 ms），内置绿（正常）、黄（偏高不打扰）、红（过流或疑似虚接断针，15 分钟防骚扰冷却 + 系统通知与柔和双音）、深红黑（极高风险无冷却急鸣）四档状态机；提供默认关闭的高危自动降功耗墙 + 30 秒倒计时保护关机（仅允许原生可信读数与已核验身份的显卡触发，随时可点击浮层「取消关机」），并附安全演习菜单。
- **高速「进程」页（`进程`）。** 按名称排序自动严格划分为「应用 / 后台进程 / Windows 进程」三大类；支持按 **进程名、CPU、内存、磁盘、网络、GPU、专属 GPU 显存（仅统计独立显卡物理本地专用 VRAM 驻留量）、GPU 引擎** 8 列排序；支持单击、`Ctrl` 多选、`Shift` 连选、左键拖拽框选（含边缘自动滚动）、操作/按住 `Ctrl` 自动冻结顺序、展开子进程、安全结束任务（保护系统关键进程与自身/子进程）、单选桌面 `explorer.exe` 自动切换为「重新启动」（含失败独立恢复按钮）及打开文件位置。管理员模式下按需开启无冲突系统内核 ETW 实时采集物理磁盘与网络速率，切离进程页立即自动休眠停止。
- **「启动应用」页（`启动`）。** 枚举 HKCU/HKLM/32 位 `Run` 注册表项、用户/公共启动文件夹与商店 UWP/MSIX `StartupTask`（原生 `XmlLite` 解析），读写系统原版 `StartupApproved` 与 UWP `State`，启用/禁用结果与 Windows 任务管理器双向同步，自动识别并保护策略锁定项与无效快捷方式。
- **深色模式与免 UAC 管理员启动。** 支持浅色、深色、跟随 Windows 系统三种主题，自动适配窗口深色边框与暗色 16Pin 告警条。右键 **「启动与权限」** 可选配置管理员免 UAC 开机自启与一次 UAC 授权后双击永久免 UAC 管理员启动（基于 Task Scheduler 2.0 与受保护托管目录 `C:\Program Files\CornerScope\` 及跨进程原子交接，无需修改程序兼容属性）。
- **多来源 CPU 温度。** 优先读取 AIDA64 共享内存（`TCPU` / `TCPUDIO`），无 AIDA64 或无有效读数时自动回退读取同会话内已运行的 **MSI Afterburner** 共享内存（`CPU temperature`）。

[各项读数说明](docs/guide.zh-CN.md#显卡读数)

**浅色模式 · 单显卡**　32 个逻辑处理器和 RTX 5090 的 25 项指标同屏显示，左栏可查看内存和三块硬盘的温度。

![浅色模式 · 单显卡](assets/single-gpu-light.png)

**夜神 16Pin · 报警演习**　演习将第 3 针模拟为 13.20 A，展示告警和倒计时。演习不会关机。

![夜神 16Pin · 报警演习](assets/astral-16pin-drill.png)

## 开始使用

1. 下载上面的 **Windows x64 成品**，完整解压整个目录，运行 `CornerScope.exe`（无需开发工具，界面为简体中文）。[完整使用说明](docs/guide.zh-CN.md)
2. 左上角切换 **总览 / 进程 / 启动**，点击左栏查看具体硬件详情，拖拽窗口底边向下拉伸。右键任意位置可调整刷新间隔、历史时长、显卡采样档位、主题、16Pin 保护与可选自启权限。按 **Esc** 返回总览。
3. 要查看 6 项额外的 NVIDIA CUPTI 底层计数器（RT / FMA / 着色器 / DRAM 活跃度），可沿用已安装的 CUDA 13.5（或 13.2），或运行一次 **`Setup-NVIDIA.cmd`** 从 NVIDIA 官方下载并 SHA-256 校验 17.6 MB 的 CUPTI 13.5.76 归档补齐 `nvperf_host.dll`。持久开启 CUPTI 会关闭部分显卡时钟门控（参考机 RTX 5090 约增加 40–80 W 板卡功耗）；如更看重省电，可随时切换「轻量常开（NVML GPM）」（19 项显卡指标，零额外硬件采样功耗）。
4. 除 Windows 原生 EMI 与 NVML 外，如需完整温度或传感器，可运行另行授权的 [AIDA64](https://www.aida64.com/downloads)（启用共享内存）或 MSI Afterburner（提供 CPU 温度回退）。附带的两份 SensorPanel `.spzip` 布局均为可选项。

## 参考电脑上的性能开销

在参考电脑（Windows 11 x64、锐龙 9 9950X3D、96 GB 内存、RTX 5090、驱动 621.40、CUDA 13.5.1 / CUPTI 13.5.76）1328 × 735、500 毫秒刷新下实测：

- **全项常开总览（61 秒独立实测，窗口 + 采集进程合计）：** 平均整机 CPU 仅 **0.043%**，连续 122 / 122 帧零断层，重绘 P95 **2.64 ms**，进程写入 0 B。
- **日常跨页切换（107 秒切换 36 次总览 / 进程 / 启动）：** 平均整机 CPU **0.124%**，重绘 P95 **5.43 ms**，每次离开进程页均确认 ETW 彻底停止。
- **常规桌面常驻实测（60 秒，全项 500 ms + 期间开启进程页 ETW）：** 平均整机 CPU **0.335%**（最高 5 秒窗口 0.546%），归属本程序的 GPU 引擎占用为 0.000%。
- **四档自动化回归与双卡实机验证：** 系统监控（539）、轻量常开（540）、全项常开（541）、全项分时（541）全部 0 失败；另在无 AIDA64 的双卡机（RTX 5090 + RTX 5060 Ti + Afterburner）上通过实机 CPU 温度、双卡身份匹配与 16Pin 原生读数验证。

[详细实测数据、边界与方法](docs/measurements.zh-CN.md)

## 兼容性

实测环境涵盖 **Windows 11 x64 单卡机**（锐龙 9 9950X3D、96 GB、ROG Astral RTX 5090、AIDA64 Extreme 8.20.8100）与 **双卡机**（锐龙 9 9950X3D、48 GB、ROG Astral RTX 5090 + RTX 5060 Ti、MSI Afterburner、无 AIDA64）。CPU 读取覆盖单个 Windows 处理器组（最多 64 个逻辑处理器）。原生 16Pin I2C 读数仅适用于具备对应硬件传感器的华硕夜神显卡，其他显卡自动隐藏 16Pin 状态条。AMD / Intel 显卡及 NPU 通过 Windows DXCore / WDDM 展示基础指标。横线（`—`）表示当前无可用读数。

[编译步骤与硬件适配位置](docs/guide.zh-CN.md#编译与适配) · [English guide](docs/guide.md)

## 署名与许可

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [项目网址](https://github.com/Yukikaze20170315/CornerScope)

项目原创部分采用 [AAL 署名保障许可证](LICENSE)。二次发布时须保留[经过 GPG 签名的许可文本](LICENSE.asc)，并在启动时醒目展示署名。参阅[签名验证](docs/guide.zh-CN.md#验证发行包)和[第三方声明](THIRD_PARTY_NOTICES.md)。NVIDIA 组件、AIDA64 与 MSI Afterburner 各自遵循原许可。
