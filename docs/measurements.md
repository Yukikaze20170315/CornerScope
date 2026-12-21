# Monitoring overhead on the reference PC

[Home](../README.md) · **English** · [简体中文](measurements.zh-CN.md)

The figures below were measured on Windows 11 x64 across two reference machines: a single-GPU desktop (Ryzen 9 9950X3D, 96 GB DDR5, ROG Astral RTX 5090, driver 621.40, CUDA 13.5.1 / CUPTI 13.5.76, AIDA64 Extreme 8.20.8100) and a dual-GPU desktop (Ryzen 9 9950X3D, 48 GB RAM, ROG Astral RTX 5090 + RTX 5060 Ti, driver 617.42, AIDA64 Extreme 7.65.7415). Historical 2.2 3D gaming and 2.1 baseline tables are kept below for comparison. Results on other hardware and workloads will vary.

## 4.1.0.1 steady-state overhead, NVAPI VRAM polling and dual-GPU verification

Single-GPU steady-state measurements used 1328 × 735 and 500 ms refresh, combining UI and GPU counter worker CPU times across all 32 logical processors.

- **4.1.0.1 full 500 ms live overview (35.11 s, with side-by-side core and VRAM temperatures):** **0.0389%** mean total host CPU across both processes, **0 B** process read/write I/O delta, steady handles (623 → 623).
- **Direct NVAPI VRAM temperature overhead (vs `nvidia-smi`):** Direct NVAPI queries averaged a **0.233 ms** median latency across 21 consecutive reads (max 0.340 ms), 21/21 matching AIDA64 VRAM readings. By contrast, `nvidia-smi` returned `N/A` for VRAM temperature on both machines, and spawning `nvidia-smi` every 500 ms took ~55–57 ms median per invocation (0.1465% and 0.2563% host CPU across two rounds). CornerScope never launches `nvidia-smi` during monitoring.
- **Dual-machine verification (4.1.0.1):**
  - Single-GPU PC (driver 621.40): RTX 5090 (PCI `01:00`) core 56 °C / VRAM 64 °C; 5/5 overview and detail checks passed.
  - Dual-GPU PC (driver 617.42): Same-frame overview read RTX 5090 (PCI `01:00`) core 47 °C / VRAM 56 °C and RTX 5060 Ti (PCI `03:00`) core 26 °C / VRAM 36 °C; 10/10 overview and detail checks passed. AIDA64 shared memory simultaneously supplied CPU 49 °C, two DIMMs 33 °C / 31 °C and Samsung 9100 PRO primary 41 °C.
- **4.1.0.1 automated regression:** Windows System mode **671 / 671** and Light GPM mode **672 / 672** passed with 0 failures (including 13/13 and 17/17 native 16-pin frames, reverse enumeration order, identity conflict rejection, hover diagnostics, all 6 widths and Light/Dark themes).

## 4.x architecture tab-switching and live desktop baseline

Measured on the same single-GPU reference PC at 1328 × 735 and 500 ms refresh:

| Scenario | Mean host CPU | Frames / Gaps | Process read / write I/O | Repaint P95 | Notes |
|---|---:|---:|---:|---:|---|
| Full 500 ms overview (61 s isolated) | **0.043%** | 122 / 0 | 1,726 B / 0 B | 2.64 ms | ~232 MiB working set; all 122 frames carry GPM + CUPTI |
| Light mode, 36 tab switches (107 s) | **0.124%** | 214 / 0 | 15.6 MB / 0 B | 5.43 ms | First Processes draw ~60 ms, subsequent <= ~4 ms; 6/6 ETW stops verified |
| Light mode, 119 rapid switches (29 s) | **0.931%** | 58 / 0 | 52.0 MB / 0 B | 5.95 ms | Stress-switching Overview/Processes/Startup; 20/20 ETW stops verified |
| Live desktop corner run (60.1 s, full 500 ms) | **0.335%** | — | 688 B / 23.3 KB | — | Peak 5 s window 0.546%; ~295 MiB combined working set; Processes ETW active during run |

- **Attributed GPU engine usage:** Matched PDH GPU engine counters reported `0.000000%` for the monitor and worker processes across all measured scenarios (note: indirect desktop compositor, driver or board power effects are not included in per-process GPU engine counters).
- **Four-mode regression baseline (4.0 architecture):** System 539/539, Light 540/540, Full 541/541, Paced 541/541 (0 failures).
- **Known measurement limits:** Short-duration observations and automated suites do not cover multi-hour 3D gaming frame-time sessions or real hardware over-current shutdowns. On 4.1.0.1, standalone exclusive-CUPTI Full/Paced regression runs were not re-executed concurrently alongside the resident instances.

---

## v2.2.0 persistent CUPTI session and 3D gaming comparison

In 2.1.x, calling `cuptiPmSamplingEnable`, `cuptiPmSamplingSetConfig` and `cuptiPmSamplingDisable` on every 500 ms tick caused 46–50 ms GPU queue freezes under heavy 3D load (~11% of cycles on the reference RTX 5090 with HAGS enabled) and could escalate to a 3D engine TDR timeout when combined with high-rate capture such as OBS.

Since v2.2.0 (retained in v4.1.0.1), CornerScope keeps a single persistent CUPTI session (`Start → 13 ms → Stop → DecodeData` per refresh, with `SetConfig` and `Disable` only on session open/close) using CUPTI 13.5.76 (CUDA 13.5.1):

- **Reference 3D game test (full 500 ms mode, 30 s steady-state, 6,358 frames):** 211.9 FPS, P99 6.57 ms, max 8.08 ms, **0 frame spikes > 12 ms**, **0 GPU queue freezes > 15 ms** (max 7.21 ms), 0 TDR events.
- **Power trade-off:** Keeping the hardware performance monitor enabled disables some GPU clock gating (~44 W higher board power under full 3D load: 507 W → 551 W). Closing the app, minimizing (when background recording is off), or switching to Light (NVML GPM) mode immediately disables CUPTI and restores native power draw.

---

## Historical v2.1 baseline vs Windows Task Manager

Earlier nine-mode baseline on the same single-GPU reference PC (visible at 1328 × 735 with a game and Task Manager running):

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

During the same 340 s baseline, Windows Task Manager averaged **1.223%** of host CPU capacity.
