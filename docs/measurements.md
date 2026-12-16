# What the monitor cost on my PC

[Home](../README.md) · **English** · [简体中文](measurements.zh-CN.md)

These figures describe the 2.1 monitoring code on **one Windows 11 x64 PC** with a Ryzen 9 9950X3D, RTX 5090 (driver 621.40), 96 GB of DDR5 and AIDA64 Extreme 8.20.8100. A game and Task Manager were running. Game scenes and background activity varied. Results on other PCs and workloads will vary.

## CPU and disk activity

I tested nine combinations in 17 intervals of roughly 20 seconds each, after warm-up. The monitor was visible at 1328 × 735. The default used 30 seconds of history. The older 2 s paced configuration used 60 seconds. CPU figures combine the UI and any active counter worker. They use thread run time divided by elapsed time and 32 logical processors. They exclude AIDA64, Task Manager and the external measurement tools. GPU and power readings cover the entire card.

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

I ran a second test with four settings in four balanced orders. Each appeared once at each position. Each interval lasted about 16.2 seconds. I excluded the first 4 seconds and last 0.25 seconds. GPU figures are equally weighted interval averages. Game timing uses the distribution of intervals between DXGI Present submissions.

| Mode | Refresh | Board GPU | Board power | Windows 3D | DWM 3D | Game P95 | Game P99 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Full | 0.5 s | 94.02% | 403.52 W | 98.83% | 3.91% | 4.955 ms | 6.296 ms |
| Full | 1 s | 94.42% | 401.32 W | 98.90% | 3.79% | 4.673 ms | 6.204 ms |
| Paced | 0.5 s | 94.38% | 400.65 W | 98.75% | 3.67% | 4.806 ms | 6.266 ms |
| Paced | 2 s | 94.50% | 399.97 W | 98.92% | 4.01% | 4.824 ms | 6.372 ms |

Full 500 ms versus paced 2 s increased measured board power by 3.55 W and the P95 submission interval by 0.131 ms. Lower reported utilization on an already busy GPU does not establish a performance gain. These measurements include scene changes and desktop composition. Submission timing is different from end-to-end input latency.

## Public build check

Version 2.1.1 adds the startup credit, optional local runtime and integrity checks. I ran the verifier with both CUDA environment paths pointed at an empty location and confirmed the worker loaded the DLLs from the portable folder. The first run competed with another instance for GPU counters. Staggering the two samplers produced 80 distinct GPM and 80 distinct CUPTI readings after the initial warm-up sample, with 336 checks passing. Avoid running multiple profilers at once.

The overview and CPU screenshots show the 2.1 monitoring layout during the game test. The GPU grid was captured in the public 2.1.1 verifier.
