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

## Thermal and power sources

- **Core system power:** Prefers digital PSU readings when available; otherwise combines native Windows EMI CPU package energy readings (no AIDA64 required) with discrete GPU board power (skipping iGPU/NPU double-counting when CPU package power is present).
- **CPU temperature:** Reads AIDA64 shared memory (`TCPU`, then `TCPUDIO`) first; if absent or stale, automatically falls back to a running **MSI Afterburner** shared-memory instance (`MAHMSharedMemory` `CPU temperature`, whole-CPU Celsius readings only, within 10 s freshness) in the same Windows session. Right-click → **数据来源** shows the active temperature source.

## NVIDIA counters

The monitor offers four persistent GPU modes under **显卡采样** (counts below reflect the reference RTX 5090):

| Mode | Metrics | Sampling |
|---|---:|---|
| 全项常开 · full | 25 | Default. Reads Windows and NVML GPM each refresh and keeps a persistent CUPTI session (~13 ms read per refresh without reconfiguring counters). Keeping CUPTI active disables some GPU clock gating (~40–80 W higher board power on the reference RTX 5090). |
| 全项分时 · paced | 25 | Same persistent CUPTI session, reading the six CUPTI metrics every 4 s (or every 5 s on the 5 s interval). |
| 轻量常开 · light | 19 | Windows + NVML GPM only. Zero extra hardware-sampling power and zero stalls; the six CUPTI-only charts show a dash. |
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
| [sensors.cpp](../src/sensors.cpp) & [cpu_thermal.h](../src/cpu_thermal.h) | DXCore multi-GPU/NPU discovery, PCI/NVML identity binding, Windows EMI power, ROG Astral I2C, AIDA64 and MSI Afterburner thermal readers. |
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
