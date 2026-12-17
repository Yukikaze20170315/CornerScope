# CornerScope for Windows

[Home](../README.md) · **English** · [简体中文](guide.zh-CN.md)

This monitor was made with **6.3 Astra Persistent** for the maintainer’s personal PC and is shared as-is. No compatibility work has been done for other computers. If a graph is missing or the layout does not fit, you may need an AI agent to adapt the source to your setup.

## First launch

Download [the prebuilt Windows x64 ZIP](https://github.com/Yukikaze20170315/CornerScope/releases/download/v2.2.0/CornerScope-2.2.0-win-x64.zip), extract it into a writable folder and run `CornerScope.exe`. Keep the files together. The startup banner shows the author's portrait, bilingual name and role, and clickable project URL for five seconds. The portrait is embedded in the executable and works offline. Sensor histories start empty and fill from right to left. No installer, service or auto-start entry is needed.

The app itself is in Simplified Chinese. Use the English or Chinese links at the top of the documentation to switch languages. The Windows build and source ZIP serve different purposes. GitHub’s automatic source archives contain no executable.

### Controls

| In the window | Action |
|---|---|
| 总览 · overview | Click or press Esc to see the CPU and GPU grids together. Click any chart to open its detail view. |
| CPU · 内存 · 磁盘 · 以太网 · GPU | Use the sidebar, arrow keys or 1–6. The number keys select overview, CPU, GPU, memory, network and disks in that order. |
| GPU | Click a chart title to select a metric. Right-click → 显卡页显示全部 25 项 switches between four selected charts and the complete grid. |
| 内存 · memory | Click 专用工作集 or 提交量 to sort by private working set or commit. Scroll through the list. |
| 历史时长 · history | Choose a 30, 60 or 120 second window. This changes the horizontal scale. |
| 刷新间隔 · refresh | Choose 500 ms, 1 s, 2 s or 5 s. Hover a chart for a dated sample. |
| 保持置顶 · always on top | Press P to toggle. Drag blank space to move the window. Ctrl + wheel changes size. Right-click → 贴靠桌角 places it in a corner or moves it to another display. |
| 被遮挡时继续记录 · record while covered | On by default. Painting stops while fully covered. Minimized recording is separate and off by default. Locking the session or turning off the display pauses collection. |
| 作者署名 · attribution | Show the project credit again. F1 opens the bundled Chinese instructions. |

### Interactive credit and window transitions

Right-click the panel, select **作者署名** and click the underlined URL to open the project in the default Windows browser. Hovering keeps the link available after the five-second timeout. Press and drag off the link before releasing to cancel. The app opens the URL only on a click.

The window fades on startup, close, minimize and restore. Showing the attribution separately fades just the banner. Animation timers stop and the temporary layered window style is removed after the transition. Hardware updates keep their selected cadence.

Preferences are saved on normal exit in `%LOCALAPPDATA%\CornerScope\view.ini`. History lives in memory. The app itself does not fetch dependencies. The optional setup tool contacts NVIDIA only after you choose to download.

## NVIDIA counters

The monitor has four persistent GPU modes under **显卡采样**. The counts below describe the RTX 5090 in the reference PC.

| Mode | Metrics | Sampling |
|---|---:|---|
| 全项常开 · full | 25 | The default. Reads Windows and GPM at each refresh and keeps a persistent CUPTI session (reading ~13 ms per refresh without reconfiguring hardware counters). Keeping CUPTI active disables some GPU clock gating and adds ~40–80 W board power on the reference RTX 5090. |
| 全项分时 · paced | 25 | Uses the same persistent CUPTI session, reading the six CUPTI metrics every 4 s (or every 5 s if the display interval is 5 s). |
| 轻量常开 · light | 19 | Uses Windows and GPM only. Zero extra hardware-sampling power and zero stalls; the six CUPTI-only fields are unavailable. |
| 系统监控 · system | 9 | Windows 3D, copy, memory and video counters. Releases the NVIDIA helper immediately. |

加长采样 temporarily extends the CUPTI read window to about 52 ms. It runs for one history window or until stopped, then returns to the selected persistent mode. Minimizing (when background recording is off), switching to Light/System mode, or exiting cleanly stops and disables the CUPTI session so GPU clock gating and native power draw return immediately.

### Enable the six extra charts

1. If CUDA Toolkit 13.5 (or 13.2) is installed with CUPTI in its standard location, start the monitor first. CornerScope automatically loads the newest CUDA 13.x CUPTI installation.
2. Otherwise, close CornerScope, read [NVIDIA's terms](https://docs.nvidia.com/cuda/eula/index.html) and run `Setup-NVIDIA.cmd` from the extracted Windows package. Choose **Y** to fetch the official 17.6 MB CUPTI 13.5.76 archive. The script checks the SHA-256 of the archive and each selected file. It installs the missing companion locally in `runtime` and leaves other files alone. It needs no administrator rights to write a user-owned folder.
3. Restart the app. A compatible NVIDIA driver (supporting CUDA 13.5 for CUPTI 13.5.76), supported hardware and access to [performance counters](https://developer.nvidia.com/nvidia-development-tools-solutions-err_nvgpuctrperm-permission-issue-performance-counters) are still required. The [Microsoft Visual C++ x64 runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe) may be needed by the NVIDIA libraries.
4. If local policy blocks the script, install [CUDA Toolkit 13.5.1](https://developer.nvidia.com/cuda-downloads) with CUPTI, or obtain the [official Windows archive](https://developer.download.nvidia.com/compute/cuda/redist/cuda_cupti/windows-x86_64/cuda_cupti-windows-x86_64-13.5.76-archive.zip) yourself. Compare its SHA-256 with the value in [the helper](../tools/Get-NvidiaCounters.ps1). Copy only the matching `lib/x64/nvperf_host.dll` into the release’s `runtime` directory next to `cupti64_13.dll`.

A dash means no usable reading. Check the tooltip over 总览 if 采样受限 appears. Another profiler or independent copy of the monitor can temporarily occupy the hardware counters. Stop the competing collection and let the sampler retry. GPU monitoring does not require changing the AIDA64 layout.

## Reading the GPU charts

- **3D, Copy, memory and video** come from Windows graphics counters. The top-line percentage follows the busiest engine. The three encode and two decode plots are separate WDDM nodes on this particular card.
- **SM, Tensor, integer, FP16/32/64, memory bandwidth, optical flow and JPEG** primarily use [NVIDIA NVML GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmEnums.html). Tensor reports the share of time the SMs performed tensor operations. It does not count physical cores or identify which application used them.
- **RT, FMA, compute/pixel/vertex shaders and DRAM activity** use [CUPTI PM Sampling](https://docs.nvidia.com/cupti/13.2.1/api/group__CUPTI__PM__SAMPLING__API.html). FMA describes one instruction pipeline. SM and Tensor can fall back to CUPTI when available. Short samples can miss peaks.
- These device-wide metrics can overlap. They do not sum to 100%. The graph extends a valid value to the current edge without storing additional measurements. Actual gaps and expired counters remain visible.

## AIDA64 and SensorPanel

[AIDA64](https://www.aida64.com/downloads) is optional, separately licensed and not included. For temperatures and power, enable *Preferences → Hardware Monitoring → External Applications → Enable shared memory* and select the relevant sensors. The monitor reads `AIDA64_SensorValues`. Its own 500 ms display interval does not change AIDA64’s polling interval.

Both supplied 1328 × 735 SPZIP layouts contain fixed labels and sensor IDs for the reference PC. Back up your existing SensorPanel in [SensorPanel Manager](https://www.aida64.com/user-manual/sensorpanel/sensorpanel-manager) before importing one. Confirm NIC 1, the physical disk order, DIMM slots and temperature IDs on your PC.

- `CornerScope.spzip` is an AIDA64-only single page with 49 graphs and 64 values.
- `CornerScope-Plus.spzip` has 55 graphs and 71 values. Only this layout needs the **向 AIDA64 增强模板输出…** option. Choose **否** (No) if you use the standalone window. Enabling output writes DW1–DW9 and Str1–Str10 to AIDA64’s per-user ImportValues key. It keeps the required GPU sampling active even when minimized. Occupied slots are refused and values still owned by the app are removed on normal exit.

## Build and adapt

Use Windows 11 x64, Visual Studio 2022 Build Tools with C++ x64 tools, a Windows SDK and CUDA 13.5 (or 13.2) NVML/CUPTI headers. Run in PowerShell from the source root. Use a new output directory each time.

```powershell
.\src\build.ps1 -OutputDirectory "$env:TEMP\CornerScope-build"
```

The build produces the executable and both SPZIP layouts. To check a build on hardware matching the reference PC, append `-TestSeconds 40 -TestMode Full`. Other test modes are `Paced`, `Gpm` and `Windows`. This is a machine-specific regression test. It expects the original CPU, memory, disk topology, enabled AIDA64 sensors and GPU counters. Test images can contain local process names. Keep the validation directory private.

| File | What to adapt for another PC |
|---|---|
| [sensors.cpp](../src/sensors.cpp) | NVIDIA-only adapter selection, physical NIC choice, disk enumeration, DIMM 2/4 and AIDA64 sensor IDs. |
| [pages.cpp](../src/pages.cpp) | The overview can draw different thread counts but click targets use 32 logical processors. The sidebar shows three disks. |
| [counters.cpp](../src/counters.cpp) | NVML device 0, single-pass GPU metrics, CUDA 13.x paths and pinned app-local CUPTI 13.5.76 / 13.2.75 hashes. Pair adapters by identity before using multiple GPUs. |
| [template.cpp](../src/template.cpp) | CPU, GPU, RAM and disk labels, capacity ranges, sensor IDs and screen size in the optional native layouts. |
| [verify.inl](../src/verify.inl) | Update the reference-machine assertions when porting the layout. |

## Verify a release

Download the ZIP, `SHA256SUMS.txt` and `SHA256SUMS.txt.asc` from the [release page](https://github.com/Yukikaze20170315/CornerScope/releases/tag/v2.2.0). The public project key is [SIGNING-KEY.asc](../SIGNING-KEY.asc). Compare the fingerprint before relying on it.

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

Match the computed digest to the line for that file. The GPG signature covers the release checksums. It is separate from Windows Authenticode. The [clear-signed AAL text](../LICENSE.asc) contains its own signature. Keep it with any redistribution.

**盗版の雪風酱（Yukikaze20170315）** · 项目维护者 / CornerScope project maintainer · [https://github.com/Yukikaze20170315/CornerScope](https://github.com/Yukikaze20170315/CornerScope)
