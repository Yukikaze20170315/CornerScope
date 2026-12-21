# CornerScope for Windows

[Home](../README.md) · **English** · [简体中文](guide.zh-CN.md)

This monitor was made with **6.3 Astra Persistent** for the maintainer’s personal PC and is shared as-is. No compatibility work has been done for other computers. If a graph is missing or the layout does not fit, you may need an AI agent to adapt the source to your setup.

## First launch

Download [the prebuilt Windows x64 ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v4.0.0/CornerScope-4.0.0-win-x64.zip), extract it into a writable folder and run `CornerScope.exe`. Keep the files together. The startup banner shows the author's portrait, bilingual name and role, and clickable project URL for five seconds. The portrait is embedded in the executable and works offline. Sensor histories start empty and fill from right to left.

The app itself is in Simplified Chinese. Use the English or Chinese links at the top of the documentation to switch languages. The Windows build and source ZIP serve different purposes. GitHub’s automatic source archives contain no executable.

### Controls

| In the window | Action |
|---|---|
| 总览 · 进程 · 启动 | Switch between Overview, Processes and Startup apps from the top-left bar. Press **Esc** from any page to return to Overview. |
| 整机总功耗 (top-right pill) | Displays estimated core system power (Windows native EMI CPU package + discrete GPUs, or digital PSU telemetry when present). Hover for the component breakdown. |
| CPU · 内存 · 磁盘 · 以太网 · GPU / NPU | Click the sidebar (scrollable when devices exceed one screen), use arrow keys or keys 1–6. |
| 多卡与底边拉伸 · multi-GPU & vertical stretch | Click **切换 GPU** in compact height to switch the primary overview card. Drag the bottom edge downward to stretch charts and automatically expand the 2nd, 3rd and 4th GPU/iGPU/NPU blocks; double-click the bottom edge to reset. |
| 进程页 · Processes | Name sort partitions into Apps / Background / Windows processes. Click any of the 8 headers (Name, CPU, Memory, Disk, Network, GPU, physical GPU VRAM, GPU Engine) to sort. Click, **Ctrl** multi-select, **Shift** range select, or drag-marquee select; hold **Ctrl** or drag to freeze row order. Right-click to expand children, End Task (switches to Restart when only the active desktop `explorer.exe` is selected), or Open File Location. |
| 启动页 · Startup apps | Lists HKCU/HKLM/WOW6432Node `Run`, user/common Startup folders and Store UWP/MSIX `StartupTask` items. Right-click or double-click to enable/disable (synced with Windows Task Manager via `StartupApproved` / UWP `State`) or open file location. |
| 外观主题 · Theme | Right-click → **外观主题** to switch Light, Dark, or Follow Windows (`WM_SETTINGCHANGE` live updates + DWM dark frame). |
| 历史时长与刷新间隔 | Choose 30, 60 or 120 s history and 500 ms, 1 s, 2 s or 5 s refresh. Hover charts for exact timestamps and values. |
| 窗口尺寸与置顶 | Drag blank space to move; Ctrl + wheel or right-click **窗口尺寸** selects among 6 preset widths; **P** toggles always-on-top; **贴靠桌角** snaps to corners or moves displays. |
| 启动与权限 · Autostart & UAC-free launch | Optional right-click menu to configure silent elevated logon autostart and one-time-UAC elevated launch via Task Scheduler 2.0 and a protected `C:\Program Files\CornerScope\` copy with atomic handoff. |
| 16Pin 供电保护 | On compatible ROG Astral cards, shows live per-pin 12V-2x6 currents, 4-tier alerts, safe drill tests, and an opt-in (off by default) high-risk auto power-limit + 30 s shutdown safeguard. |
| 作者署名与帮助 | Right-click → **作者署名** shows the clickable project URL again. Press **F1** to open the bundled Chinese instructions. |

Preferences are saved on normal exit in `%LOCALAPPDATA%\CornerScope\view.ini`. History stays in memory. The monitor itself makes no network requests; the optional setup script contacts NVIDIA only after explicit confirmation.

## ROG Astral 16-pin protection

- **Native I2C telemetry:** Reads 6 per-pin currents and voltages directly from the onboard monitor chip via `NvAPI_I2CReadEx` (~2.5 ms per read, no GPU Tweak III or AIDA64 required). If native reading is unavailable, AIDA64 readings can be displayed as a fallback with warning notifications only (fallback readings never arm automatic hardware actions).
- **Four severity tiers:** Green (safe), Amber (elevated, color change only), Red (over-current or suspected open-circuit/imbalanced pin; Windows toast + soft tone after sustained confirmation with 15-minute anti-spam cooldown), and Crimson (critical over-current; urgent audible alert with no cooldown).
- **Opt-in auto power-limit & shutdown (off by default):** Restricted strictly to verified native readings and identity-verified GPUs. When enabled and sustained critical over-current persists, displays a 30-second countdown overlay with a prominent **取消关机** (Cancel) button (5-minute cooldown after manual cancel). Software readings cannot guarantee hardware connector safety. Drill tests never touch GPU power limits or shut down Windows.

## Processes, VRAM and on-demand ETW

- **Dedicated physical GPU VRAM column:** Reports actual local VRAM residency (`Local Usage`) on confirmed discrete GPUs only, excluding shared system memory and non-discrete adapters.
- **On-demand kernel ETW:** When running elevated and viewing the Processes tab, CornerScope opens an isolated, conflict-free kernel system logger (`CornerScope_IO_<PID>`) for physical disk and network rates, and stops and verifies cleanup as soon as you leave the Processes tab. In standard-user mode, disk falls back to process I/O counters and network may show unavailable.
- **Safe process actions:** Refuses to terminate protected/PPL system processes, itself, or its descendants. Group selections keep their locked target set during automatic refreshes (click the group again to include newly spawned children). If a right-click target exits or changes before release, the menu action is cancelled.

## Missing readings and data sources

In 4.1, hover over a dash, empty chart, chart title or limited table cell to see the cause, provider and next step. A valid 0% means no activity was measured. Rates need two samples after startup or a pause. Right-click **数据来源** to see the active CPU sensor. The 4.0.0 download predates these tooltips.

### NVIDIA drivers and VRAM temperature

A standard Game Ready or Studio installation for a supported GPU normally includes [NVML](https://docs.nvidia.com/deploy/nvml-api/620/nvml-api-reference.html), [NVAPI](https://forums.developer.nvidia.com/t/getting-started-with-nvapi-c/286078) and the [CUDA driver API](https://developer.nvidia.com/cuda/faq). [GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmFunctions.html) is part of NVML. Device support, driver version and permissions determine which readings are available. RT, FMA, three shader stages and DRAM activity require [CUPTI](https://docs.nvidia.com/cupti/index.html) and its companion library. The prebuilt app can use the release setup script instead of a full CUDA Toolkit installation.

The overview shows **核心** (core) and **显存** (memory) separately for each GPU. Hover over the memory temperature in the overview or GPU details for its source and PCI address when available. The reader polls only the cards displaying that value, at the selected refresh interval. It never launches `nvidia-smi`.

CornerScope looks for an [explicit NVAPI memory sensor](https://docs.nvidia.com/nvapi/group__gputhermal.html) first. On GeForce RTX 50 cards with a confirmed GB20x architecture, a driver-specific channel is also available. This extension was tested on the RTX 5090 and RTX 5060 Ti. Its interface can change between drivers. AIDA64 can supply a missing value when the adapter is unambiguous. With multiple GPUs, numeric labels alone cannot identify the board.

### AIDA64 temperature setup

1. Run [AIDA64](https://www.aida64.com/downloads) separately in the same Windows sign-in session. Open **Computer → Sensor** and check which temperatures are available.
2. In **File → Preferences → Hardware Monitoring → External Applications**, select **Enable shared memory** and the temperature items for the CPU, CCDs, DIMMs, drives or GPU memory. Click **Apply**. See [AIDA64’s shared-memory guide](https://www.aida64.com/user-manual/hardware-monitoring/external-applications).
3. Leave AIDA64 running. CornerScope reads its shared table each sampling cycle. No SensorPanel import is required. For access errors, check the privileges of both applications. If a sensor is absent in AIDA64 itself, enabling sharing cannot supply it.

| Reading | Where it comes from |
|---|---|
| CPU and CCD temperatures | AIDA64 supplies `TCPU`, then `TCPUDIO` if needed, and `TCCD1` / `TCCD2`. A single-CCD processor may only expose one value. |
| Memory | The sidebar shows the highest valid AIDA64 `TDIMMTS1`–`TDIMMTS4` reading. The memory page shows individual modules. SMBIOS supplies model and speed. |
| Storage | AIDA64 `THDD` primary temperatures require an unambiguous model match. A secondary sensor cannot replace a primary reading. Windows supplies drive letters, activity and throughput. |
| GPU sensors | NVIDIA core temperature, power and clocks use NVML. VRAM temperature uses NVAPI. Other GPUs use WDDM where available. AIDA64 can supply missing values on a single GPU or with a unique model match. |
| Power | Digital PSU telemetry takes precedence. Otherwise the estimate uses available CPU package and discrete GPU readings. AIDA64 supplies package power with Windows EMI as fallback. Hover for the components included. Peripherals and conversion losses are outside this sum. |
| Windows and processes | Windows kernel statistics, device drivers, IP Helper and performance counters provide system readings. Without kernel ETW, the disk column shows total process I/O and network rates are unavailable. Startup data comes from Run entries, Startup folders and app manifests. |
| GPU engines, memory and NPUs | Windows DXCore, WDDM, D3DKMT and performance counters. The process VRAM column covers local physical memory on confirmed discrete cards. |
| NVIDIA metrics | NVML GPM supplies SM, Tensor, integer, FP, bandwidth, optical flow and JPEG counters. CUDA, CUPTI and nvperf_host supply RT, FMA, three shader stages and DRAM activity, with fallback readings for SM activity and Tensor. |
| ROG Astral 16-pin | NVAPI reads the controller over I²C. AIDA64 fallback currents are for display and warnings only. Missing measured voltage appears as a dash. |

Task Manager, GPU Tweak III and RTSS can stay closed. The GPU sampling child runs the same executable as the monitor. If the driver denies counter access, right-click **启动与权限 → 立即以管理员身份重启** to restart as administrator. See [NVIDIA’s counter permission guide](https://developer.nvidia.com/ERR_NVGPUCTRPERM). If counters are busy, wait for the other profiling session to finish.

## NVIDIA counters

The monitor offers four persistent GPU modes under **显卡采样** (counts below reflect the reference RTX 5090):

| Mode | Metrics | Sampling |
|---|---:|---|
| 全项常开 · full | 25 | Default. Reads Windows and NVML GPM each refresh and keeps a persistent CUPTI session (~13 ms read per refresh without reconfiguring counters). Keeping CUPTI active disables some GPU clock gating (~40–80 W higher board power on the reference RTX 5090). |
| 全项分时 · paced | 25 | Same persistent CUPTI session, reading the six CUPTI metrics every 4 s (or every 5 s on the 5 s interval). |
| 轻量常开 · light | 19 | Uses Windows and NVML GPM. Releases the CUPTI session. Hover over an unavailable chart for instructions. |
| 系统监控 · system | 9 | Windows DXCore / WDDM 3D, copy, memory and video counters only; releases the NVIDIA worker immediately. |

Multi-GPU machines isolate GPM and CUPTI per NVIDIA card (up to 4 cards, matched by PCI Bus ID) and only sample extra cards when they are expanded or actively viewed.

### Enable the six extra CUPTI charts

1. If CUDA Toolkit 13.5 (or 13.2) is already installed with CUPTI, launch CornerScope directly—it automatically loads the newest CUDA 13.x CUPTI library.
2. Otherwise close CornerScope, review [NVIDIA's terms](https://docs.nvidia.com/cuda/eula/index.html) and run `Setup-NVIDIA.cmd` from the extracted release folder. Confirm **Y** to download and SHA-256-verify the official 17.6 MB CUPTI 13.5.76 archive and install `nvperf_host.dll` into `runtime\` next to `cupti64_13.dll`.
3. Restart CornerScope. A CUDA 13.5-compatible NVIDIA driver, performance-counter permissions (or elevated launch via **启动与权限**), and the [Microsoft Visual C++ x64 runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe) may be required.

## Reading the GPU charts

- **3D, Copy, memory and video** come from Windows WDDM / DXCore counters (three NVENC and two NVDEC engines on RTX 5090; per-card actual engine count on other GPUs).
- **SM, Tensor, integer, FP16/32/64, memory bandwidth, optical flow and JPEG** primarily use [NVIDIA NVML GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmEnums.html).
- **RT, FMA, compute/pixel/vertex shaders and DRAM activity** use [CUPTI PM Sampling](https://docs.nvidia.com/cupti/13.2.1/api/group__CUPTI__PM__SAMPLING__API.html). Metrics can overlap and do not sum to 100%.

## AIDA64 and SensorPanel

[AIDA64](https://www.aida64.com/downloads) is optional and separately licensed. Enable *Preferences → Hardware Monitoring → External Applications → Enable shared memory* to expose `AIDA64_SensorValues`. On multi-GPU machines, AIDA64 fallback temperature/clock/power values are only applied when uniquely matched by model name (never blindly by index).

Both 1328 × 735 `.spzip` layouts (`CornerScope.spzip` and `CornerScope-Plus.spzip`) are optional AIDA64 SensorPanel templates built for the reference machine. Back up your current layout before importing.

## Build and adapt

Requires Windows 11 x64, Visual Studio 2022 Build Tools (MSVC x64 C++), Windows SDK, and CUDA 13.5 (or 13.2) NVML/CUPTI headers. Run in PowerShell from the source root with a fresh output directory:

```powershell
.\src\build.ps1 -OutputDirectory "$env:TEMP\CornerScope-build"
```

Pass `-BuildVerify` to build the isolated verifier (compiled without OS shutdown or GPU power-limit APIs), or `-TestSeconds 10 -TestMode Full` (`Windows`, `Gpm`, `Full`, `Paced`) to run the machine-specific regression suite. Validation screenshots can contain local process names—keep validation folders private.

| File | Role / What to adapt for another PC |
|---|---|
| [sensors.cpp](../src/sensors.cpp) and [cpu_thermal.h](../src/cpu_thermal.h) | Device discovery, AIDA64 temperatures, power, NVIDIA sensors and ROG Astral 16-pin readings |
| [vram_thermal.h](../src/vram_thermal.h) | PCI binding, architecture checks and VRAM sensor validation |
| [readout_help.h](../src/readout_help.h) | Explanations and setup instructions for unavailable readings |
| [counters.cpp](../src/counters.cpp) | Per-card NVML GPM and persistent CUPTI 13.5.76 / 13.2.75 worker process and Job Object lifecycle. |
| [procmgr.h](../src/procmgr.h) & [procmgr.cpp](../src/procmgr.cpp) | Process grouping, dedicated discrete VRAM parser, on-demand kernel ETW disk/net tracker, PE icon cache and safe End Task / Shell recovery. |
| [startupmgr.h](../src/startupmgr.h) & [startupmgr.cpp](../src/startupmgr.cpp) | Registry `Run`, Startup folder, XmlLite UWP `StartupTask` and `StartupApproved` reader/writer. |
| [startup.h](../src/startup.h) | Task Scheduler 2.0 UAC-free autostart/elevation, protected managed copy ACLs and `HandoffGate`. |
| [pages.cpp](../src/pages.cpp), [main.cpp](../src/main.cpp), [ui.h](../src/ui.h) | Layout, vertical multi-GPU expansion, light/dark themes, 16-pin guard state machine and interaction logic. |
| [template.cpp](../src/template.cpp) & [verify.inl](../src/verify.inl) | Optional AIDA64 SPZIP builder and reference-machine verification suite. |

## Verify a release

Download the ZIP, `SHA256SUMS.txt` and `SHA256SUMS.txt.asc` from the [v4.0.0 release page](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v4.0.0). Public key: [SIGNING-KEY.asc](../SIGNING-KEY.asc).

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
