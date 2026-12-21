> [!IMPORTANT]
> CornerScope was built with **6.3 Astra Persistent** exclusively for the maintainer’s own PC. This personal build is shared as-is, without compatibility tuning for other computers. You may need an AI agent to adapt the source to your hardware, drivers and sensors.

**English** · [简体中文](README.zh-CN.md)　|　[AAL license](LICENSE) · [GPG-signed license](LICENSE.asc)

# CornerScope

<blockquote>
<p><strong>A Note from the Author</strong></p>
<p><em>I’m terrible at naming things and had no idea what to call this tool, so I had an AI come up with a fancy-sounding English name for me.<br>
That’s how it ended up being called “CornerScope.” Personally, I still prefer calling it “Task Manager Pro Max”—call it whatever you like.</em></p>
<p><em>I’ve always liked the visual design of Windows Task Manager and love keeping it pinned on my desktop as an always-on window, but its resource overhead is way too high.<br>
It actually takes around 1.5% total CPU on my 9950X3D—hey, that’s 1.5% across a 16-core CPU, which is even more absurd when you think about it on a single-core basis.<br>
On top of that, there are hidden issues like I/O contention and thread blocking that don’t even show up in the CPU percentage, yet noticeably affect day-to-day responsiveness.</em></p>
<p><em>That was ridiculous, so I built CornerScope. On my 9950X3D it uses only around 0.03% total CPU—roughly 50× lower overhead than Windows Task Manager.<br>
I kept all the features I actually use, and left out the parts of Task Manager I rarely touch. Whether anything else gets added later is purely up to my mood and whether I end up needing it.<br>
I also added per-pin 16-pin current monitoring, automatic alerts, and auto-shutdown for my ROG Astral GPU to help prevent connector melting.</em></p>
</blockquote>

> [!NOTE]
> All text and documentation below were written and published by an AI Agent rather than the author personally. Please evaluate them accordingly.

A native Windows x64 desktop performance monitor and lightweight task manager that puts **per-thread CPU activity, multi-GPU / NPU engines, core and VRAM temperatures, per-pin 12V-2x6 current, live processes and startup apps** in one low-overhead window.

[**Download the Windows x64 build (v4.1.0.1)**](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.1.0.1/CornerScope-4.1.0.1-win-x64.zip) · [Source ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.1.0.1/CornerScope-4.1.0.1-source.zip) · [Release notes and checksums](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v4.1.0.1)

**Dark mode · Dual GPUs**　The RTX 5090 and RTX 5060 Ti each have their own engine charts on the same timeline.

![Dark mode · Dual GPUs](assets/dual-gpu-dark.png)

## What you can see and manage

- **Overview & hardware pages (`总览` + sidebar).** Watch every logical processor alongside memory, multiple disks, network interfaces, and multiple GPUs / iGPUs / NPUs on a shared timeline (default 500 ms refresh, 30 s window). The top-right pill reports live **core system power** (preferring digital PSU telemetry when present, otherwise native Windows EMI CPU package power plus discrete GPUs).
- **Multi-GPU / iGPU / NPU, side-by-side core & VRAM temperatures, and vertical stretch.** Uses `DXCore` to enumerate discrete GPUs (NVIDIA, AMD, Intel), integrated graphics and Windows 11 MCDM NPUs, with isolated PCI-bound NVML/GPM/CUPTI sessions for up to four NVIDIA GPUs. Each GPU header in the overview displays both **core** and **VRAM** temperatures side by side (compatible GeForce RTX 50 cards read VRAM temperatures directly per physical adapter via NVAPI without launching `nvidia-smi`; hover to view the provider and PCI address). Keep any of the 6 preset widths or drag the bottom edge downward to stretch charts and automatically expand the 2nd, 3rd and 4th GPU/NPU blocks (double-click the bottom edge to reset).
- **ROG Astral 16-pin native I2C monitoring & four-tier protection.** Reads per-pin 12V-2x6 currents and voltages directly via `NvAPI_I2CReadEx` (~2.5 ms/read, without GPU Tweak III or AIDA64), with four severity tiers (safe green, elevated amber, risk red with open-circuit/imbalance detection and 15-minute anti-spam cooldown, and critical crimson with audible alerts). Includes an opt-in (off by default) high-risk auto power-limit + 30 s countdown shutdown safeguard restricted strictly to identity-verified native readings, plus a safe drill menu.
- **Fast Processes page (`进程`).** Groups processes into Apps, Background processes and Windows processes when sorted by name, and supports sorting across 8 columns: **Name, CPU, Memory, Disk, Network, GPU, dedicated physical GPU VRAM (local usage only), and GPU Engine**. Supports click, Ctrl multi-select, Shift range select, drag marquee selection, selection freeze during interaction, group expand/collapse, safe End Task, single-selected Explorer Restart (with standalone recovery fallback), and Open File Location. When elevated, an on-demand conflict-free kernel ETW session measures physical disk and network rates and stops automatically as soon as you leave the Processes tab.
- **Startup apps page (`启动`).** Lists HKCU/HKLM/WOW6432Node `Run` entries, user/common Startup folders and Microsoft Store UWP/MSIX `StartupTask` declarations (parsed via native `XmlLite`), reading and writing Windows `StartupApproved` and UWP `State` in sync with Task Manager.
- **Dark mode & UAC-free elevation.** Switch between Light, Dark and Follow Windows theme (`DWM` dark frame aware). Optional right-click **启动与权限** menu configures silent elevated logon autostart and one-time-UAC elevated launching using Windows Task Scheduler 2.0 and a protected `C:\Program Files\CornerScope\` copy with atomic process handoff.
- **Hover diagnostics for missing readings.** Hover over any dash (`—`), blank chart, chart title or restricted table cell in the overview, sidebar, device pages or tables to see the cause, data source and exact setup step—distinguishing pending samples, privilege limits, missing CUPTI libraries, unsupported hardware, disabled AIDA64 sharing, and ambiguous multi-GPU or duplicate-model drive labels. Valid 0% readings stay visible.

[GPU metric guide](docs/guide.md#reading-the-gpu-charts)

**Light mode · Single GPU**　The overview shows 32 logical processors, 25 RTX 5090 metrics, and temperatures for memory and three drives.

![Light mode · Single GPU](assets/single-gpu-light.png)

**ROG Astral 16-pin alert drill**　The drill simulates 13.20 A on pin 3 to demonstrate the warning and countdown. The drill does not shut down the PC.

![ROG Astral 16-pin alert drill](assets/astral-16pin-drill.png)

## Getting started

1. Download the **Windows x64** ZIP above, extract the entire folder and run `CornerScope.exe`. No build tools are required. The UI is in Simplified Chinese; the [English guide](docs/guide.md) maps every tab and menu.
2. Switch between **总览** (Overview), **进程** (Processes) and **启动** (Startup) from the top-left bar, or click any device in the left sidebar. Right-click anywhere for refresh rate, history length, GPU sampling mode, theme, 16-pin protection settings, and optional startup/elevation controls. Press **Esc** for the overview and **F1** for the bundled Chinese help.
3. A standard NVIDIA Game Ready or Studio driver provides NVML, NVAPI, GPM and CUDA driver interfaces. For the six extra NVIDIA CUPTI counters (RT, FMA, shaders, DRAM activity), use an existing CUDA 13.5 (or 13.2) installation or run **`Setup-NVIDIA.cmd`** once to fetch and SHA-256-verify the official 17.6 MB NVIDIA CUPTI 13.5.76 archive (`nvperf_host.dll`). Keeping CUPTI active disables some GPU clock gating (~40–80 W higher board power on the reference RTX 5090); switch to **轻量常开 (Light / NVML GPM)** for 19 GPU metrics without an active CUPTI session.
4. For CPU, CCD, DIMM and drive temperatures or optional VRAM fallback, run [AIDA64](https://www.aida64.com/downloads). Select **File → Preferences → Hardware Monitoring → External Applications → Enable shared memory**, select the sensors and click **Apply**. No other resident third-party monitor is needed. [Data sources and troubleshooting](docs/guide.md#missing-readings-and-data-sources)

## 4.1.0.1 performance on the reference PC

On the reference Windows 11 x64 PC (Ryzen 9 9950X3D, 96 GB RAM, RTX 5090, driver 621.40, CUDA 13.5.1 / CUPTI 13.5.76) at 1328 × 735 and 500 ms refresh:

- **4.1.0.1 full 500 ms overview (35 s live run, UI + counter worker combined, with overview core & VRAM temperatures):** **0.039%** average total CPU capacity, 0 B process read/write I/O delta, steady 623 handles.
- **Direct NVAPI VRAM temperature overhead:** **0.233 ms** median per query across 21 consecutive reads (max 0.340 ms), 21/21 matching AIDA64 without spawning `nvidia-smi`.
- **Tab switching & live desktop corner baseline (same 4.x architecture, 500 ms refresh):** **0.124%** average total CPU across 36 tab switches (5.43 ms P95 repaint, clean ETW teardown on every tab exit); **0.335%** average CPU during a 60 s live desktop run with active Processes ETW, 0.000% attributed GPU engine usage.
- **Verification scope:** System (**671 / 671**) and Light GPM (**672 / 672**) regression suites passed with 0 failures; PCI binding, NVAPI VRAM temperatures, native 16-pin readings and AIDA64 parsing were verified on both single-GPU (RTX 5090) and dual-GPU (RTX 5090 + RTX 5060 Ti) machines.

[Detailed measurements, limits and methods](docs/measurements.md)

## Compatibility

Tested on **Windows 11 x64** with a single-GPU machine (Ryzen 9 9950X3D, 96 GB RAM, ROG Astral RTX 5090, driver 621.40, AIDA64 Extreme 8.20.8100) and a dual-GPU machine (Ryzen 9 9950X3D, 48 GB RAM, ROG Astral RTX 5090 + RTX 5060 Ti, driver 617.42, AIDA64 Extreme 7.65.7415). The CPU reader covers one Windows processor group (up to 64 logical processors). VRAM temperatures prefer NVAPI (including the verified GB20x extension on GeForce RTX 50 cards) with AIDA64 fallback when uniquely matched. Native 16-pin I2C telemetry is specific to compatible ASUS ROG Astral cards; other GPUs simply omit the 16-pin bar. Non-NVIDIA GPUs and NPUs display Windows DXCore / WDDM metrics without NVIDIA GPM/CUPTI charts. A dash (`—`) indicates an unavailable sensor; hover over it for details.

[Build from source & hardware adaptation guide](docs/guide.md#build-and-adapt) · [中文使用与编译指南](docs/guide.zh-CN.md)

## Attribution and license

<img src="assets/author.jpg" width="48" height="48" align="left" alt="">

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [Project URL](https://github.com/Yukikaze20170315/CornerScope)

Original material is under the [Attribution Assurance License](LICENSE) (SPDX `AAL`). Keep the [GPG-signed license](LICENSE.asc) and the visible attribution on launch when redistributing. See [signature verification](docs/guide.md#verify-a-release) and [third-party notices](THIRD_PARTY_NOTICES.md). NVIDIA components and AIDA64 retain their own licenses.
