> [!IMPORTANT]
> CornerScope was built with **6.3 Astra Persistent** exclusively for the maintainer’s own PC. This personal build is shared as-is, without compatibility tuning for other computers. You may need an AI agent to adapt the source to your hardware, drivers and sensors.

**English** · [简体中文](README.zh-CN.md)　|　[AAL license](LICENSE) · [GPG-signed license](LICENSE.asc)

# CornerScope

A Windows desktop monitor that shows **per-thread CPU activity and NVIDIA GPU metrics on one timeline**. The reference PC fits 32 logical processor charts and 25 GPU metrics in a 1328 × 735 window.

[**Download the Windows x64 build (v2.2.0)**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-win-x64.zip) · [Source ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-source.zip) · [Release notes and checksums](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.2.0)

Version 2.2.0 replaces per-refresh CUPTI enable/disable cycling with a persistent sampling session to eliminate GPU pipeline stalls and TDR resets under heavy 3D load, upgrades bundled CUPTI support to 13.5.76 (CUDA 13.5.1), hardens worker cleanup with a Windows Job Object, and includes the clickable credit link and window/banner fade transitions.

![CornerScope overview showing CPU histories, GPU engines and pipeline activity, three disks, memory, and network traffic](assets/overview.png)

What does 99% GPU usage mean? In this capture, the 3D engine is at **98.8%**, Tensor activity is **11.8%** and the three video encoders are idle. The charts cover the same 30 seconds. Click a chart to see its history in detail. The metrics describe different kinds of work and can overlap.

## What you can see

- **CPU and system activity.** Check individual logical processors alongside CPU speed, memory use, disk activity, network traffic and temperatures. The sidebar stays visible as you switch pages.
- **GPU engines and pipelines.** Inspect SM activity and occupancy, Tensor and RT activity, shaders and memory bandwidth. The RTX 5090 used here also reports three separate video encoders and two decoders.
- **Continuous history.** A 500 ms refresh and 30-second history are the defaults. A covered window keeps collecting without repainting. A slower counter holds its latest valid reading to the chart edge. Gaps indicate missing data.
- **Adjustable sampling.** Choose full, paced, light or system monitoring. The native C++ panel uses GDI and a bounded in-memory history. The optional NVIDIA sampler runs in a separate process. The app installs no service or startup entry and writes no continuous log.

[See the GPU grid](assets/gpu-grid.png) · [Inspect the CPU page](assets/cpu.png) · [See what each metric means](docs/guide.md#reading-the-gpu-charts)

## Getting started

1. Download the **Windows x64** ZIP above, extract the entire folder and run `CornerScope.exe`. No build tools are needed. The app UI is in Simplified Chinese. The [English guide](docs/guide.md) maps the controls.
2. Give rate counters two samples to warm up. Click the left column to switch pages. Right-click anywhere for refresh rate, history length and GPU modes. Press **Esc** for the overview.
3. For the six extra NVIDIA counters, use an existing CUDA 13.5 (or 13.2) CUPTI installation or run **`Setup-NVIDIA.cmd`** once. It offers a verified 17.6 MB download of NVIDIA CUPTI 13.5.76. Restart the monitor afterwards. Hardware support, a compatible driver and permission to use performance counters are required. Keeping CUPTI active disables some GPU clock gating and adds roughly 40–80 W board power on the reference RTX 5090; switch to **轻量常开 (Light / GPM)** for zero extra hardware-sampling power with 19 GPU metrics.
4. For temperatures and power, run a separately licensed [AIDA64](https://www.aida64.com/downloads) installation with [shared memory enabled](https://www.aida64.com/user-manual/hardware-monitoring/external-applications). Both supplied SensorPanel layouts are optional and use the reference PC’s device labels. Back up your current layout before importing one.

## Performance on the reference PC

In steady-state 3D game tests on the reference Ryzen 9 9950X3D and RTX 5090, **v2.2.0** in full 500 ms mode averaged **0.032%–0.050% of total CPU capacity** (UI + worker combined, down from 0.135% in 2.1.x), with **0 GPU queue freezes > 15 ms** and **0 frame spikes > 12 ms** during a 30-second steady-state capture (211.9 FPS, max 8.08 ms) and zero process disk I/O. Keeping the persistent CUPTI session enabled adds ~44 W board power under load (507 W → 551 W), which drops immediately when switching to Light (NVML GPM) mode, minimizing or exiting. [Methods, limits and other modes](docs/measurements.md)

## Compatibility

Tested on **Windows 11 x64, Ryzen 9 9950X3D, 96 GB RAM, GeForce RTX 5090, NVIDIA driver 621.40, CUDA 13.5.1 (CUPTI 13.5.76) and AIDA64 Extreme 8.20.8100**. The CPU reader is limited to one Windows processor group and 64 logical processors. Chart click targets assume 32 logical processors. NVIDIA device selection, DIMM sensor IDs and template labels are machine-specific. AMD and Intel GPUs are unsupported. A dash indicates an unavailable reading.

[Build the source and find the hardware assumptions](docs/guide.md#build-and-adapt) · [中文使用与编译指南](docs/guide.zh-CN.md)

## Attribution and license

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [Project URL](https://github.com/Yukikaze20170315/CornerScope)

Original material is under the [Attribution Assurance License](LICENSE) (SPDX `AAL`). Keep the [GPG-signed license](LICENSE.asc) and the visible attribution on launch when redistributing. See [signature verification](docs/guide.md#verify-a-release) and [third-party notices](THIRD_PARTY_NOTICES.md). NVIDIA components and AIDA64 retain their own licenses.
