> [!IMPORTANT]
> I built this with **6.3 Astra Persistent** solely for my own PC. I’m sharing my personal build as-is. I haven’t optimized it for compatibility with other computers. You may need an AI agent to adapt the source to your hardware, drivers and sensor configuration.

**English** · [简体中文](README.zh-CN.md)　|　[AAL license](LICENSE) · [GPG-signed license](LICENSE.asc)

# CornerScope

A Windows desktop monitor that fits **32 logical CPU charts and 25 GPU metrics** into one corner of my screen.

[**Download the Windows x64 build**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.1.3/CornerScope-2.1.3-win-x64.zip) · [Source ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.1.3/CornerScope-2.1.3-source.zip) · [Release notes and checksums](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.1.3)

![CornerScope overview showing CPU histories, GPU engines and pipeline activity, three disks, memory, and network traffic](assets/overview.png)

I wanted to know what was busy when Windows reported 99% GPU usage. In this capture, the 3D engine is nearly full while the Tensor, shader and video engines tell different stories. Each chart covers the same 30 seconds. Click one to inspect it in detail.

## What I keep on screen

- **One chart per logical processor.** The sidebar keeps CPU speed, memory in use, disk activity, send and receive rates, temperatures and device names visible as I change pages.
- **A closer look at the GPU.** Separate histories for SM activity and occupancy, Tensor and RT work, shader activity, memory bandwidth, three NVENC engines and two NVDEC engines on my RTX 5090.
- **Readable history.** The default is a 500 ms refresh. A covered window keeps collecting without repainting. A slow counter holds its last valid value up to the edge of the chart. Real interruptions remain visible.
- **A choice of costs.** The native C++ monitor uses GDI, keeps a bounded in-memory history and runs the optional NVIDIA sampler in a separate process. No service, automatic startup or continuous log file.

[See the GPU grid](assets/gpu-grid.png) · [Inspect the CPU page](assets/cpu.png) · [See what each metric means](docs/guide.md#reading-the-gpu-charts)

## Run it

1. Download the **Windows x64** ZIP above, extract the entire folder and run `CornerScope.exe`. No build tools are needed. The app UI is in Simplified Chinese. The [English guide](docs/guide.md) maps the controls.
2. Give rate counters two samples to warm up. Click the left column to switch pages. Right-click anywhere for refresh rate, history length and GPU modes. Press **Esc** for the overview.
3. For the six extra NVIDIA counters, use an existing CUDA 13.2 CUPTI installation or run **`Setup-NVIDIA.cmd`** once. It offers a verified 13.9 MB download from NVIDIA. Restart the monitor afterwards. Hardware support and permission to use performance counters are required.
4. For temperatures and power, run your own [AIDA64](https://www.aida64.com/downloads) installation with [shared memory enabled](https://www.aida64.com/user-manual/hardware-monitoring/external-applications). The two included SensorPanel templates are optional and contain my machine’s labels. Back up your current layout before importing either one.

## How much work does it do?

With a game running on my Ryzen 9 9950X3D and RTX 5090, the full half-second setting averaged **0.135% of total CPU capacity** across the window and its sampler. Task Manager averaged **1.220%** in those same intervals. These are measurements of the 2.1 monitoring code on one machine. The public build adds release packaging, attribution and a local runtime check.

The additional GPU sampling has a cost. In a separate alternating test, whole-board power averaged **3.55 W higher** than with the older two-second setting and the 95th percentile of game submission intervals increased by **0.13 ms**. The game scene varied. [Methods, limits and other modes](docs/measurements.md)

## Before adapting it

I used **Windows 11 x64, Ryzen 9 9950X3D, 96 GB RAM, GeForce RTX 5090, NVIDIA driver 621.40, CUDA 13.2.1 and AIDA64 Extreme 8.20.8100**. The NVIDIA adapter selection, CPU click targets, DIMM sensor IDs and templates reflect that setup. AMD and Intel GPU support has not been implemented. A dash indicates unavailable data.

[Build the source and find the hardware assumptions](docs/guide.md#build-and-adapt) · [中文使用与编译指南](docs/guide.zh-CN.md)

## Attribution and license

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [Project URL](https://github.com/Yukikaze20170315/CornerScope)

Original material is under the [Attribution Assurance License](LICENSE) (SPDX `AAL`). Keep the [GPG-signed license](LICENSE.asc) and the visible attribution on launch when redistributing. See [signature verification](docs/guide.md#verify-a-release) and [third-party notices](THIRD_PARTY_NOTICES.md). NVIDIA components and AIDA64 retain their own licenses.
