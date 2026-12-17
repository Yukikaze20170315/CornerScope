> [!IMPORTANT]
> 本项目由维护者使用 **6.3 Astra Persistent** 专为个人电脑制作，仅分享自用版本，未针对其他电脑做兼容性优化。其他用户可能需要借助 AI Agent，按自己的硬件、驱动和传感器配置适配源码。

[English](README.md) · **简体中文**　|　[AAL 署名保障许可证](LICENSE) · [GPG 签名原文](LICENSE.asc)

# CornerScope

CornerScope 是一款 Windows 桌角性能监控面板，将 **CPU 各线程和 NVIDIA 显卡各模块的活动放在同一条时间轴上**。在参考电脑上，1328 × 735 的窗口可以同时显示 32 个逻辑处理器的历史图和 25 项显卡指标。

[**下载 Windows x64 成品（v2.2.0）**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-win-x64.zip) · [下载源码](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-source.zip) · [发行说明与校验文件](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.2.0)

2.2.0 将 CUPTI 采集重构为持久会话（不再每半秒反复重配和关闭硬件计数器），彻底消除了高负载 3D 游戏下的整卡停顿和叠加录屏触发 TDR 黑屏问题；同时将内置与配套支持升级至 NVIDIA CUPTI 13.5.76（CUDA 13.5.1），补齐子进程 Job Object 绑定与 5 秒退出回收兜底，并正式包含可点击署名链接与整窗／署名渐入渐出动画。

![桌角总览，包含逐线程 CPU 历史、显卡引擎和管线活动、三块磁盘、内存与网络](assets/overview.png)

显卡占用 99% 时，哪些单元在忙？上图中 3D 引擎占用 **98.8%**，Tensor 活动占比为 **11.8%**，三路视频编码器均处于空闲状态。各图展示同一段 30 秒的历史，点击即可查看详情。不同指标代表的工作可以同时发生，百分比不能相加。

## 可以看到什么

- **处理器与系统负载。** 查看每个逻辑处理器的动态，同时对照 CPU 频率、内存用量、磁盘活动、网络流量和温度。切页时左侧硬件栏始终可见。
- **显卡引擎与运算单元。** 查看 SM 活跃度与占用率、Tensor、光追、着色器和显存带宽。参考机上的 RTX 5090 还能分别显示三路视频编码和两路视频解码引擎。
- **连续历史。** 默认每半秒更新一次，显示最近 30 秒。被完全遮挡时继续采集并暂停绘图。慢速计数器将最近一次有效读数延伸到图表右端，实际缺测时保留空档。
- **可调采样。** 可选全项常开、全项分时、轻量常开或系统监控。原生 C++ 窗口使用 GDI 绘图，历史保存在容量有限的内存中，NVIDIA 采集进程独立运行。程序不装服务、不设自启、不持续写日志。

[显卡分项大图](assets/gpu-grid.png) · [CPU 详情](assets/cpu.png) · [各项读数的含义](docs/guide.zh-CN.md#显卡读数)

## 开始使用

1. 下载上面的 **Windows x64 成品**，完整解压整个目录，运行 `CornerScope.exe`。不用安装开发工具。程序界面是简体中文。[完整使用说明](docs/guide.zh-CN.md)
2. 部分速率要等第二次采样才会出现。点左栏切页，右键可以设置刷新间隔、历史时长和显卡采样方式。按 **Esc** 回到总览。
3. 要看 6 项额外的显卡计数器，可沿用已安装的 CUDA 13.5（或 13.2）CUPTI，或运行一次 **`Setup-NVIDIA.cmd`**。确认后工具会从 NVIDIA 官方下载约 17.6 MB 的 CUPTI 13.5.76 归档并校验，完成后重启面板。持久开启 CUPTI 期间，NVIDIA 驱动会关闭部分显卡时钟门控并增加约 40–80 W 板卡功耗；如更看重省电，可随时右键切换「轻量常开」（保留 19 项，无额外硬件采样功耗）。
4. 查看温度与功耗时，需要另行运行已授权的 [AIDA64](https://www.aida64.com/downloads)，并[启用共享内存](https://www.aida64.com/user-manual/hardware-monitoring/external-applications)。附带的两份 SensorPanel 布局均为可选项，使用参考电脑的硬件标签。导入前请先备份原布局。

## 参考电脑上的性能开销

在锐龙 9 9950X3D 与 RTX 5090 的满载 3D 游戏测试中，**2.2.0** 全项半秒档的窗口与采集进程合计平均占整机 CPU 的 **0.032%–0.050%**（较 2.1.x 的 0.135% 明显下降），稳态 30 秒采集实现 **0 次 >15 ms GPU 队列停摆**与 **0 次 >12 ms 游戏帧尖峰**（211.9 FPS，最大单帧 8.08 ms），进程硬盘读写为 0。持久开启 CUPTI 期间满载板卡功耗增加约 44 W（507 W → 551 W），切到轻量常开、最小化或退出后即恢复原生功耗。[测量方法、限制与其他档位](docs/measurements.zh-CN.md)

## 兼容性

实测环境为 **Windows 11 x64、锐龙 9 9950X3D、96 GB 内存、GeForce RTX 5090、NVIDIA 驱动 621.40、CUDA 13.5.1（CUPTI 13.5.76）和 AIDA64 Extreme 8.20.8100**。CPU 读取限于一个 Windows 处理器组，最多 64 个逻辑处理器，图表点击区域按 32 个逻辑处理器设计。显卡选择、内存温度编号和模板标签依赖参考机配置。未实现 AMD 和 Intel 显卡支持。横线表示暂无有效读数。

[编译步骤与硬件适配位置](docs/guide.zh-CN.md#编译与适配) · [English guide](docs/guide.md)

## 署名与许可

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [项目网址](https://github.com/Yukikaze20170315/CornerScope)

项目原创部分采用 [AAL 署名保障许可证](LICENSE)。二次发布时须保留[经过 GPG 签名的许可文本](LICENSE.asc)，并在启动时醒目展示署名。参阅[签名验证](docs/guide.zh-CN.md#验证发行包)和[第三方声明](THIRD_PARTY_NOTICES.md)。NVIDIA 组件和 AIDA64 各自遵循原许可。
