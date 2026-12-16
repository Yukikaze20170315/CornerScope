> [!IMPORTANT]
> 这是我用 **6.3 Astra Persistent** 专门为自己的电脑制作的桌角监控面板。我没有针对其他电脑做过兼容性优化，只是把个人使用的版本分享出来。如果你想使用，可能需要让 AI Agent 根据你的硬件、驱动和传感器配置自行适配源码。

[English](README.md) · **简体中文**　|　[AAL 署名保障许可证](LICENSE) · [GPG 签名原文](LICENSE.asc)

# CornerScope

一个放在 Windows 桌角的性能监控面板。在我的电脑上，同一页能看到 **32 个逻辑处理器的历史曲线和 25 项显卡指标**。

[**下载 Windows x64 成品**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.1.3/CornerScope-2.1.3-win-x64.zip) · [下载源码](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.1.3/CornerScope-2.1.3-source.zip) · [发行说明与校验文件](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.1.3)

![桌角总览，包含逐线程 CPU 历史、显卡引擎和管线活动、三块磁盘、内存与网络](assets/overview.png)

我想知道，Windows 显示显卡占用 99% 时，里面到底哪些单元在忙。上图里，3D 引擎已经接近满载，Tensor、着色器和视频引擎却各有不同的负载。所有图表看的是同一段 30 秒，点其中一张就能进入详情。

## 我常看的内容

- **每个逻辑处理器各有一张图。** 切换页面时，左栏始终能看到 CPU 频率、内存用量、各盘活动率、网络收发速率、温度和设备名称。
- **展开显卡内部负载。** 在我的 RTX 5090 上，可以分别看 SM 活跃度和占用率、Tensor、光追、着色器、显存带宽，以及三路 NVENC 和两路 NVDEC。
- **保留连续的历史。** 默认每 500 毫秒刷新。窗口被完全遮挡后继续记录、暂停绘图。慢速指标沿用仍然有效的读数直到图表右端，真正停采时保留空档。
- **采样开销可以自己选。** 原生 C++ 窗口用 GDI 绘图，历史只保存在有容量上限的内存中。可选的 NVIDIA 采集进程独立运行。程序不装服务、不设自启、不持续写日志。

[显卡分项大图](assets/gpu-grid.png) · [CPU 详情](assets/cpu.png) · [各项读数的含义](docs/guide.zh-CN.md#显卡读数)

## 怎么用

1. 下载上面的 **Windows x64 成品**，完整解压整个目录，运行 `CornerScope.exe`。不用安装开发工具。程序界面是简体中文。[完整使用说明](docs/guide.zh-CN.md)
2. 部分速率要等第二次采样才会出现。点左栏切页，右键可以设置刷新间隔、历史时长和显卡采样方式。按 **Esc** 回到总览。
3. 要看 6 项额外的显卡计数器，可以沿用已安装的 CUDA 13.2 CUPTI，或运行一次 **`Setup-NVIDIA.cmd`**。确认后工具会从 NVIDIA 官方下载约 13.9 MB 的文件并校验，完成后重启面板。还需要显卡支持，并有权访问性能计数器。
4. 温度与功耗需要另行运行你自己的 [AIDA64](https://www.aida64.com/downloads)，并[启用共享内存](https://www.aida64.com/user-manual/hardware-monitoring/external-applications)。附带的两个 SensorPanel 模板可以不用，里面的硬件标签是按我的电脑制作的。导入前请先备份原有布局。

## 占用有多大

在我的 Ryzen 9 9950X3D 和 RTX 5090 上运行游戏时，全项半秒档的窗口与采集进程合计平均占用整机 **0.135% CPU**，同期任务管理器为 **1.220%**。这组数据来自单机上的 2.1 监控代码。公开版另加了发行包装、启动署名和本地运行库校验。

读取更多显卡指标也有代价。另一次交替测试中，与原来的 2 秒分时档相比，整卡平均功耗高 **3.55 W**，游戏画面提交间隔的第 95 百分位高 **0.13 毫秒**。游戏场景有变化。[测量方法、限制与其他档位](docs/measurements.zh-CN.md)

## 自行适配前

我使用的环境是 **Windows 11 x64、锐龙 9 9950X3D、96 GB 内存、GeForce RTX 5090、NVIDIA 驱动 621.40、CUDA 13.2.1 和 AIDA64 Extreme 8.20.8100**。显卡选择、CPU 图表点击区域、内存条温度编号和模板都带有本机假设。当前没有实现 AMD 和 Intel 显卡支持。横线代表没有读到数据。

[编译步骤与硬件适配位置](docs/guide.zh-CN.md#编译与适配) · [English guide](docs/guide.md)

## 署名与许可

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [项目网址](https://github.com/Yukikaze20170315/CornerScope)

项目原创部分采用 [AAL 署名保障许可证](LICENSE)。二次发布时须保留[经过 GPG 签名的许可文本](LICENSE.asc)，并在启动时醒目展示署名。参阅[签名验证](docs/guide.zh-CN.md#验证发行包)和[第三方声明](THIRD_PARTY_NOTICES.md)。NVIDIA 组件和 AIDA64 各自遵循原许可。
