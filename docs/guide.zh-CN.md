# CornerScope 使用说明

[返回首页](../README.zh-CN.md) · [English](guide.md) · **简体中文**

本面板由维护者使用 **6.3 Astra Persistent** 专为个人电脑制作，仅分享自用版本，未针对其他电脑做兼容性优化。如果显示缺项或布局错位，可能需要用 AI Agent 根据自己的环境适配源码。

## 首次使用

下载 [Windows x64 成品](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-win-x64.zip)，完整解压到有写入权限的目录，运行 `CornerScope.exe`。启动时显示头像、双语作者名与身份以及可点击项目网址，约 5 秒后自动消失。头像已嵌入程序，离线也能显示。曲线从右向左积累，部分速率在第二个样本才出现。程序不安装服务，不设置自启。

程序界面是简体中文。项目介绍、操作说明和实测报告可以通过页首的语言链接切换。GitHub 自动生成的源码归档不包含编译好的程序。

| 操作 | 方法 |
|---|---|
| 总览 | 点左上角或按 Esc。点任意逻辑处理器图或显卡小图即可进入详情 |
| 切换页面 | 点左栏、按左右键或数字键 1–6，依次为总览、处理器、显卡、内存、网络、磁盘 |
| 查看显卡分项 | 点四张大图的标题更换指标。右击勾选“显卡页显示全部 25 项”可以展开完整网格 |
| 进程内存 | 点“专用工作集”或“提交量”排序，滚轮或翻页键查看 |
| 历史时长 | 可选 30、60、120 秒。相同宽度下，30 秒图的横移速度是 60 秒图的两倍 |
| 刷新间隔 | 可选 500 毫秒、1 秒、2 秒、5 秒。把鼠标放在图上可查看采样时间与读数 |
| 位置与尺寸 | 拖动留白处移动。Ctrl 加滚轮缩放。P 切换置顶。右键“贴靠桌角”可以切换屏幕 |
| 后台记录 | 默认完全遮挡后继续采集、停止绘图。最小化后默认暂停，右键可单独设置。锁屏和关屏时暂停 |
| 查看署名 | 右击选择“作者署名”。F1 打开随包的中文说明 |

### 署名链接与渐变

右击窗口选择“作者署名”，点击带下划线的网址即可通过 Windows 默认浏览器打开项目主页。指针停在链接上时，署名不会因超时而消失。按下后移到链接外再松开可以取消。链接只在点击后打开。

主窗口在启动、关闭、最小化和恢复时渐变，单独显示署名时只有署名区域渐变。过渡结束后停止动画定时器并撤销临时透明样式。监控仍按所选间隔更新。

正常退出时将显示偏好保存到 `%LOCALAPPDATA%\CornerScope\view.ini`。历史留在内存中。监控程序本身不下载依赖，只有主动运行可选工具并确认后才会联系 NVIDIA。

## NVIDIA 设置

右击窗口，进入“显卡采样”。以下数量以参考电脑上的 RTX 5090 为例。

| 常驻模式 | 项目数 | 采样方式 |
|---|---:|---|
| 全项常开 | 25 | 默认档。每次刷新读 Windows 与 GPM，并维护持久 CUPTI 会话每次读取约 13 毫秒（不反复重配硬件计数器；开启期间驱动会关闭部分显卡时钟门控并增加约 40–80 W 板卡功耗） |
| 全项分时 | 25 | 维持持久 CUPTI 会话，其中 6 项每 4 秒读取一次（刷新设为 5 秒时每 5 秒读取一次） |
| 轻量常开 | 19 | 只读 Windows 与 GPM，无额外硬件采样功耗、零停顿，6 项 CUPTI 专用读数不可用 |
| 系统监控 | 9 | 读取 Windows 3D、复制、显存和视频引擎，立即释放独立的 NVIDIA 采集进程 |

“加长采样”会把单次采样窗口延长到约 52 毫秒。持续时间等于所选历史时长，可以提前结束，到时恢复原模式。最小化暂停、切回轻量／系统监控或正常退出时，采集子进程会立即完整停止并释放 CUPTI 硬件状态，恢复显卡原生时钟门控与功耗。

### 启用 6 张额外图表

1. 如果已经安装了 CUDA Toolkit 13.5（或 13.2）及 CUPTI，可以先直接运行程序，程序会自动优先加载最新的 CUDA 13.x CUPTI。
2. 否则先退出 CornerScope，阅读 [NVIDIA 许可条款](https://docs.nvidia.com/cuda/eula/index.html)，再运行成品根目录的 `Setup-NVIDIA.cmd`。输入 **Y**，工具会从 NVIDIA 官方下载约 17.6 MB 的 CUPTI 13.5.76 归档，校验压缩包和所需文件的 SHA-256，只在同目录的 `runtime` 下补齐缺少的组件。已有同名文件不一致时会停止，不覆盖文件。
3. 重新启动面板。需要匹配的驱动（使用 CUPTI 13.5.76 需支持 CUDA 13.5 的驱动）、硬件支持和[计数器访问权限](https://developer.nvidia.com/nvidia-development-tools-solutions-err_nvgpuctrperm-permission-issue-performance-counters)。NVIDIA 库还可能需要 [Microsoft Visual C++ x64 运行库](https://aka.ms/vs/17/release/vc_redist.x64.exe)。
4. 如果本机策略不允许运行脚本，可以安装带 CUPTI 的 [CUDA Toolkit 13.5.1](https://developer.nvidia.com/cuda-downloads)，或自行从 [NVIDIA 官方归档](https://developer.download.nvidia.com/compute/cuda/redist/cuda_cupti/windows-x86_64/cuda_cupti-windows-x86_64-13.5.76-archive.zip) 获取。先对照[下载工具](../tools/Get-NvidiaCounters.ps1)里的 SHA-256，再把归档中的 `lib/x64/nvperf_host.dll` 放到发行包 `runtime` 目录，和 `cupti64_13.dll` 放在一起。

横线表示没有有效读数。若显示“采样受限”，把鼠标悬停在总览上查看原因。另一个分析工具或另一份独立运行的面板可能占用硬件计数器。停止冲突的采集后，等待程序重试。读取这些指标无需导入 AIDA64 模板。

## 显卡读数

- **3D、Copy、显存和视频引擎**使用 Windows 图形计数器。总占用取最忙的引擎。三路编码和两路解码对应本机不同的 WDDM 节点。
- **SM、Tensor、整数、FP16/32/64、显存带宽、光流和 JPEG** 主要来自 [NVIDIA NVML GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmEnums.html)。Tensor 表示流式多处理器执行张量运算的时间占比，不能据此计算正在工作的物理核心数量，也无法归因到某个游戏。
- **RT、FMA、计算／像素／顶点着色器和 DRAM 活跃度**使用 [CUPTI PM Sampling](https://docs.nvidia.com/cupti/13.2.1/api/group__CUPTI__PM__SAMPLING__API.html)。FMA 只反映乘加管线。全项模式下，SM 与 Tensor 还可以用 CUPTI 的读数补充。短采可能漏掉瞬时峰值。
- 各模块可以同时工作，百分比不能相加。图表把仍有效的读数延伸到右端，不会向历史记录插入重复测量。真实停采或失联仍保留缺口。

## AIDA64 与原生模板

[AIDA64](https://www.aida64.com/downloads) 是另行授权的可选软件。查看温度与功耗时，在“文件 → 设置 → 硬件监视 → 外部程序”中启用共享内存，勾选需要的传感器。程序读取 `AIDA64_SensorValues`。面板每 500 毫秒刷新不会改变 AIDA64 自己的轮询频率。

两份 1328 × 735 的 SPZIP 里都有参考电脑的硬件标签、传感器编号和盘符。导入前请用 [SensorPanel 管理器](https://www.aida64.com/user-manual/sensorpanel/sensorpanel-manager) 导出原布局。换电脑后核对 NIC 1、物理磁盘顺序、内存插槽和温度传感器编号。

- `CornerScope.spzip` 由 AIDA64 独立显示，包含 49 张图和 64 个读数。
- `CornerScope-Plus.spzip` 含 55 张图和 71 个读数。只有使用这份增强模板才需要勾选“向 AIDA64 增强模板输出…”。只使用交互窗口时选“否”即可。启用后程序会在当前用户的 AIDA64 ImportValues 注册表项下更新 DW1–DW9 和 Str1–Str10，最小化后也继续提供所需的显卡数据。已有槽位被占用时拒绝启用，正常退出时仅回收仍属于本次写入的值。

## 编译与适配

使用 Windows 11 x64、Visual Studio 2022 Build Tools 的 C++ x64 工具、Windows SDK 以及 CUDA 13.5（或 13.2）的 NVML 和 CUPTI 头文件。在源码根目录用 PowerShell 运行以下命令，每次使用新的输出目录。

```powershell
.\src\build.ps1 -OutputDirectory "$env:TEMP\CornerScope-build"
```

构建产出程序和两份 SPZIP。要在和参考电脑相同的硬件上做回归测试，追加 `-TestSeconds 40 -TestMode Full`。也可选 `Paced`、`Gpm` 或 `Windows`。测试中有多项本机专用断言，涉及 CPU、内存、磁盘拓扑、AIDA64 温度和显卡计数器。在其他机器上运行前应同步调整。验证截图可能带进程名，请勿直接公开整个验证目录。

| 文件 | 换电脑后值得检查的位置 |
|---|---|
| [sensors.cpp](../src/sensors.cpp) | NVIDIA 显卡筛选、物理网卡选择、磁盘枚举、DIMM 2/4 和 AIDA64 温度编号 |
| [pages.cpp](../src/pages.cpp) | 线程图随逻辑处理器数量绘制，点击区域仍按 32 线程计算。左栏固定三个磁盘区 |
| [counters.cpp](../src/counters.cpp) | NVML 设备 0、单次可采集的指标、CUDA 13.x 路径和本地库 13.5.76 / 13.2.75 版本校验。多卡机器先统一显卡映射 |
| [template.cpp](../src/template.cpp) | 原生模板中的型号、容量上限、传感器编号和分辨率 |
| [verify.inl](../src/verify.inl) | 换硬件时一起调整参考机断言 |

## 验证发行包

从[发行页](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.2.0)下载 ZIP、`SHA256SUMS.txt` 和 `SHA256SUMS.txt.asc`。项目公钥见 [SIGNING-KEY.asc](../SIGNING-KEY.asc)。信任它之前请先核对指纹。

```text
DBF1 2962 48D5 62AE 1EB0  E60F EE1D 2BD2 CD6E 1583
```

```powershell
gpg --show-keys --fingerprint SIGNING-KEY.asc
gpg --import SIGNING-KEY.asc
gpg --verify SHA256SUMS.txt.asc SHA256SUMS.txt
Get-FileHash -Algorithm SHA256 CornerScope-2.2.0-win-x64.zip
gpg --verify LICENSE.asc
```

对照校验清单中的同名文件。GPG 签名覆盖发行包校验清单，和 Windows Authenticode 代码签名是两回事。二次发布时请保留[经过签名的 AAL 文本](../LICENSE.asc)。

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [https://github.com/Yukikaze20170315/CornerScope](https://github.com/Yukikaze20170315/CornerScope)
