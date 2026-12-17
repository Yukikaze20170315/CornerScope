# Monitoring overhead on the reference PC

[Home](../README.md) · **English** · [简体中文](measurements.zh-CN.md)

These figures describe the 2.1 monitoring code on **one Windows 11 x64 PC** with a Ryzen 9 9950X3D, RTX 5090 (driver 621.40), 96 GB of DDR5 and AIDA64 Extreme 8.20.8100. A game and Task Manager were running. Game scenes and background activity varied. Results on other PCs and workloads will vary.

## CPU and disk activity

The test covered nine combinations in 17 intervals of roughly 20 seconds each, after warm-up. The monitor was visible at 1328 × 735. The default used 30 seconds of history. The 2 s paced configuration used 60 seconds. CPU figures combine the UI and any active counter worker. They use thread run time divided by elapsed time and 32 logical processors. They exclude AIDA64, Task Manager and the external measurement tools. GPU and power readings cover the entire card.

| Mode | Refresh | Seconds | Mean CPU | Peak 1 s CPU | Board GPU | Board power | Physical read / write |
|---|---:|---:|---:|---:|---:|---:|---:|
| Full | 0.5 s | 60 | 0.135% | 0.196% | 94.14% | 400.9 W | 0 / 0 B |
| Full | 1 s | 40 | 0.070% | 0.134% | 94.41% | 399.5 W | 0 / 0 B |
| Full | 2 s | 40 | 0.035% | 0.083% | 94.49% | 397.8 W | 0 / 0 B |
| Full | 5 s | 20 | 0.013% | 0.071% | 94.49% | 401.1 W | 0 / 0 B |
| Paced | 0.5 s | 40 | 0.037% | 0.089% | 94.73% | 398.3 W | 0 / 0 B |
| Paced | 2 s | 40 | 0.019% | 0.066% | 94.73% | 399.3 W | 0 / 0 B |
| Light | 0.5 s | 40 | 0.024% | 0.027% | 94.61% | 398.3 W | 0 / 0 B |
| System | 0.5 s | 40 | 0.023% | 0.027% | 94.68% | 398.3 W | 0 / 0 B |
| Longer capture | 0.5 s | 20 | 0.176% | 0.203% | 94.02% | 404.9 W | 0 / 0 B |

Task Manager averaged 1.220% of CPU capacity over the three full 500 ms intervals. Across all 340.13 seconds, it averaged 1.223%. During the full half-second runs, 120 refreshes yielded 120 distinct GPM and 120 distinct CUPTI timestamps. Drawing took 2.36 ms on average per update.

Of 275,228 physical disk events, 101 could not be attributed to the issuing thread. None of the matched reads or writes came from the monitor or the worker. Separate process read/write counts also stayed flat. Opening the app, checking local libraries, saving preferences and updating software fall outside these steady-state figures. Device queries still cost time.

## GPU power and game submission intervals

A second test used four settings in four balanced orders. Each appeared once at each position. Each interval lasted about 16.2 seconds. The first 4 seconds and last 0.25 seconds were excluded. GPU figures are equally weighted interval averages. Game timing uses the distribution of intervals between DXGI Present submissions.

| Mode | Refresh | Board GPU | Board power | Windows 3D | DWM 3D | Game P95 | Game P99 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Full | 0.5 s | 94.02% | 403.52 W | 98.83% | 3.91% | 4.955 ms | 6.296 ms |
| Full | 1 s | 94.42% | 401.32 W | 98.90% | 3.79% | 4.673 ms | 6.204 ms |
| Paced | 0.5 s | 94.38% | 400.65 W | 98.75% | 3.67% | 4.806 ms | 6.266 ms |
| Paced | 2 s | 94.50% | 399.97 W | 98.92% | 4.01% | 4.824 ms | 6.372 ms |

Full 500 ms versus paced 2 s increased measured board power by 3.55 W and the P95 submission interval by 0.131 ms. Lower reported utilization on an already busy GPU does not establish a performance gain. These measurements include scene changes and desktop composition. Submission timing is different from end-to-end input latency.

## Verification and limitations

The 2.1.3 verifier passed 349 checks on the reference system. After warm-up, all 68 updates in the 34-second full-mode run had distinct GPM and CUPTI timestamps. The checks cover the monitor on this PC. They do not establish support for other hardware. Competing profilers may temporarily make the six CUPTI metrics unavailable.

The overview and CPU images were captured during the gaming test. The GPU grid shows a separate workload on the same PC.

## Transitions in builds from main

The full-mode verifier passed 373 checks on the reference PC. Two steady-state runs of about 36 seconds each used full sampling every 500 ms. The monitor and worker together averaged 0.1031% of total CPU capacity before the change and 0.1027% afterwards. Neither run showed an increase in process read or write bytes. This small difference does not establish a performance improvement.

With sensor input paused in the test window, no extra animation frames or paints were observed during the static credit hold or the idle interval after it disappeared. Transitions use pixel blending or desktop composition while playing. The animation timer and temporary layered style are released at the end.

## v2.2.0 persistent CUPTI session and CUPTI 13.5.76

In 2.1.x, calling `cuptiPmSamplingEnable`, `cuptiPmSamplingSetConfig` and `cuptiPmSamplingDisable` on every 500 ms tick caused 46–50 ms GPU queue freezes under heavy 3D load (~11% of cycles on the reference RTX 5090 with HAGS enabled) and could escalate to a 3D engine TDR timeout when combined with high-rate capture such as OBS.

Version 2.2.0 keeps a single persistent CUPTI session (`Start → 13 ms → Stop → DecodeData` per refresh, with `SetConfig` and `Disable` only on session open/close) and upgrades bundled CUPTI support to 13.5.76 (CUDA 13.5.1):

- **Reference game test (full 500 ms mode, 30 s steady-state, 6,358 frames):** 211.9 FPS, P99 6.57 ms, max 8.08 ms, **0 frame spikes > 12 ms**, **0 GPU queue freezes > 15 ms** (max 7.21 ms), 0 TDR events.
- **CPU and disk overhead:** 0.032%–0.050% of 32-thread host CPU (UI + worker combined), 0 B process disk read/write, stable private memory across 600 accelerated stress cycles (+0.00 MB).
- **Power trade-off:** Keeping the hardware performance monitor enabled disables some GPU clock gating (~44 W higher board power under full 3D load: 507 W → 551 W). Closing the app (232 ms total including the 170 ms fade-out), minimizing, or switching to Light (NVML GPM) mode immediately disables CUPTI and restores native power draw.
- **Automated verification:** Both system CUDA 13.5.1 and isolated portable `runtime\` (`cupti64_13.dll` + `nvperf_host.dll`) passed **373 / 373** full-mode checks.
