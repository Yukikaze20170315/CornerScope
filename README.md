> [!IMPORTANT]
> CornerScope was built with **6.3 Astra Persistent** exclusively for the maintainer’s own PC. This personal build is shared as-is, without compatibility tuning for other computers. You may need an AI agent to adapt the source to your hardware, drivers and sensors.

**English** · [简体中文](README.zh-CN.md)　|　[AAL license](LICENSE) · [GPG-signed license](LICENSE.asc)

# CornerScope

A native Windows x64 desktop performance monitor and lightweight task manager that puts **per-thread CPU activity, multi-GPU / NPU engines, per-pin 12V-2x6 current, live processes and startup apps** in one low-overhead window.

[**Download the Windows x64 build (v4.0.0)**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-win-x64.zip) · [Source ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-source.zip) · [Release notes and checksums](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v4.0.0)

Version 4.0.0 expands CornerScope from a single-GPU corner monitor into a full multi-GPU, light/dark, low-overhead performance and task utility: adding **Processes** (with a dedicated physical VRAM column and on-demand kernel ETW disk/network rates) and **Startup apps** tabs, **multi-GPU / iGPU / NPU** discovery with **vertical drag-to-expand**, **ROG Astral 16-pin native I2C per-pin monitoring and four-tier safety protection**, **estimated system power** via native Windows EMI, **MSI Afterburner** shared-memory CPU temperature fallback, **dark mode**, and optional **UAC-free elevated autostart / launch** via Windows Task Scheduler.

**Dark mode · Dual GPUs**　The RTX 5090 and RTX 5060 Ti each have their own engine charts on the same timeline.

![Dark mode · Dual GPUs](assets/dual-gpu-dark.png)

## What you can see and manage

- **Overview & hardware pages (`总览` + sidebar).** Watch every logical processor alongside memory, multiple disks, network interfaces, and multiple GPUs / iGPUs / NPUs on a shared timeline (default 500 ms refresh, 30 s window). The top-right pill reports live **core system power** using native Windows EMI CPU package power plus discrete GPUs (or digital PSU telemetry when available).
- **Multi-GPU / iGPU / NPU & vertical stretch.** Uses `DXCore` to enumerate discrete GPUs (NVIDIA, AMD, Intel), integrated graphics and Windows 11 MCDM NPUs, with isolated per-card NVML/GPM/CUPTI sessions for up to four NVIDIA GPUs. Keep any of the 6 preset widths or drag the bottom edge downward to stretch charts and automatically expand the 2nd, 3rd and 4th GPU/NPU blocks (double-click the bottom edge to reset).
- **ROG Astral 16-pin native I2C monitoring & four-tier protection.** Reads per-pin 12V-2x6 currents and voltages directly via `NvAPI_I2CReadEx` (without GPU Tweak III or AIDA64), with four severity tiers (safe green, elevated amber, risk red with open-circuit/imbalance detection and 15-minute anti-spam cooldown, and critical crimson with audible alerts). Includes an opt-in (off by default) high-risk auto power-limit + 30 s countdown shutdown safeguard restricted strictly to verified native readings, plus a safe drill menu.
- **Fast Processes page (`进程`).** Groups processes into Apps, Background processes and Windows processes when sorted by name, and supports sorting across 8 columns: **Name, CPU, Memory, Disk, Network, GPU, dedicated physical GPU VRAM (local usage only), and GPU Engine**. Supports click, Ctrl multi-select, Shift range select, drag marquee selection, selection freeze during interaction, group expand/collapse, safe End Task, single-selected Explorer Restart (with standalone recovery fallback), and Open File Location. When elevated, an on-demand conflict-free kernel ETW session measures physical disk and network rates and stops automatically as soon as you leave the Processes tab.
- **Startup apps page (`启动`).** Lists HKCU/HKLM/WOW6432Node `Run` entries, user/common Startup folders and Microsoft Store UWP/MSIX `StartupTask` declarations (parsed via native `XmlLite`), reading and writing Windows `StartupApproved` and UWP `State` in sync with Task Manager.
- **Dark mode & UAC-free elevation.** Switch between Light, Dark and Follow Windows theme (`DWM` dark frame aware). Optional right-click **启动与权限** menu configures silent elevated logon autostart and one-time-UAC elevated launching using Windows Task Scheduler 2.0 and a protected `C:\Program Files\CornerScope\` copy with atomic process handoff.
- **Flexible thermal sources.** Reads CPU temperature from AIDA64 shared memory (`TCPU` / `TCPUDIO`) first and automatically falls back to a running **MSI Afterburner** shared-memory instance (`MAHMSharedMemory`) in the same session when AIDA64 is absent.

[GPU metric guide](docs/guide.md#reading-the-gpu-charts)

**Light mode · Single GPU**　The overview shows 32 logical processors, 25 RTX 5090 metrics, and temperatures for memory and three drives.

![Light mode · Single GPU](assets/single-gpu-light.png)

**ROG Astral 16-pin alert drill**　The drill simulates 13.20 A on pin 3 to demonstrate the warning and countdown. The drill does not shut down the PC.

![ROG Astral 16-pin alert drill](assets/astral-16pin-drill.png)

## Getting started

1. Download the **Windows x64** ZIP above, extract the entire folder and run `CornerScope.exe`. No build tools are required. The UI is in Simplified Chinese; the [English guide](docs/guide.md) maps every tab and menu.
2. Switch between **总览** (Overview), **进程** (Processes) and **启动** (Startup) from the top-left bar, or click any device in the left sidebar. Right-click anywhere for refresh rate, history length, GPU sampling mode, theme, 16-pin protection settings, and optional startup/elevation controls. Press **Esc** for the overview.
3. For the six extra NVIDIA CUPTI counters (RT, FMA, shaders, DRAM activity), use an existing CUDA 13.5 (or 13.2) installation or run **`Setup-NVIDIA.cmd`** once to fetch and SHA-256-verify the official 17.6 MB NVIDIA CUPTI 13.5.76 archive (`nvperf_host.dll`). Keeping CUPTI active disables some GPU clock gating (~40–80 W higher board power on the reference RTX 5090); switch to **轻量常开 (Light / NVML GPM)** for 19 GPU metrics with zero extra hardware-sampling power.
4. For optional temperatures beyond Windows EMI / NVML, run a separately licensed [AIDA64](https://www.aida64.com/downloads) (with shared memory enabled) or MSI Afterburner (for CPU temperature fallback). Both included AIDA64 SensorPanel `.spzip` layouts are optional.

## Performance on the reference PC

On the reference Windows 11 x64 PC (Ryzen 9 9950X3D, 96 GB RAM, RTX 5090, driver 621.40, CUDA 13.5.1 / CUPTI 13.5.76) at 1328 × 735 and 500 ms refresh:

- **Full 500 ms overview (61 s isolated run, UI + counter worker combined):** **0.043%** average total CPU capacity, 122 / 122 frames with 0 gaps, 2.64 ms P95 repaint, 0 B process write I/O.
- **Everyday tab switching (107 s, 36 switches across Overview / Processes / Startup):** **0.124%** average total CPU, 5.43 ms P95 repaint, ETW cleanly stopped on every exit from the Processes tab.
- **Live desktop-corner run (60 s, full 500 ms + active Processes ETW):** **0.335%** average total CPU (peak 5 s window 0.546%), 0.000% attributed GPU engine usage.
- **Regression suite:** passed all four sampling modes (**539** System / **540** Light / **541** Full / **541** Paced checks, 0 failures) and verified dual-GPU (RTX 5090 + RTX 5060 Ti) + Afterburner CPU temperature telemetry on a second multi-GPU machine.

[Detailed measurements, limits and methods](docs/measurements.md)

## Compatibility

Tested on **Windows 11 x64** with a single-GPU machine (Ryzen 9 9950X3D, 96 GB RAM, ROG Astral RTX 5090, AIDA64 Extreme 8.20.8100) and a dual-GPU machine (Ryzen 9 9950X3D, 48 GB RAM, ROG Astral RTX 5090 + RTX 5060 Ti, MSI Afterburner, no AIDA64). The CPU reader covers one Windows processor group (up to 64 logical processors). Native 16-pin I2C telemetry is specific to compatible ASUS ROG Astral cards; other GPUs simply omit the 16-pin bar. Non-NVIDIA GPUs and NPUs display Windows DXCore / WDDM metrics without NVIDIA GPM/CUPTI charts. A dash (`—`) indicates an unavailable sensor.

[Build from source & hardware adaptation guide](docs/guide.md#build-and-adapt) · [中文使用与编译指南](docs/guide.zh-CN.md)

## Attribution and license

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [Project URL](https://github.com/Yukikaze20170315/CornerScope)

Original material is under the [Attribution Assurance License](LICENSE) (SPDX `AAL`). Keep the [GPG-signed license](LICENSE.asc) and the visible attribution on launch when redistributing. See [signature verification](docs/guide.md#verify-a-release) and [third-party notices](THIRD_PARTY_NOTICES.md). NVIDIA components, AIDA64 and MSI Afterburner retain their own licenses.
