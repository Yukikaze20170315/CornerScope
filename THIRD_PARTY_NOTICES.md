# Third-party notices

CornerScope’s original code, documentation and panel layouts are distributed under the Attribution Assurance License (SPDX AAL). See LICENSE, LICENSE.asc and SIGNING-KEY.asc. Third-party libraries and SDK files retain their own terms. The project license grants no rights to NVIDIA, FinalWire, Micro-Star International (MSI) or ASUS software.

## NVIDIA

The Windows release includes the unmodified Windows x64 CUPTI library, cupti64_13.dll (CUPTI 13.5.76), solely for use by CornerScope under the [CUDA Toolkit 13.5.1 license, sections 1.1, 1.2 and 2.6](https://docs.nvidia.com/cuda/eula/index.html). The license text accompanies the DLL in runtime/NVIDIA-CUDA-LICENSE.txt. Do not extract or redistribute NVIDIA components as a standalone product or relicense them under AAL. If redistributing your own build, obtain the SDK directly from NVIDIA and follow all relevant distribution conditions.

The optional helper retrieves NVIDIA’s official CUPTI archive to install nvperf_host.dll on the user's computer. It does not supply any proprietary header, driver or host-library code in the source repository. NVIDIA provides the graphics driver, NVAPI and NVML separately. The header notices below apply to NVIDIA material only.

### NVML header notice

Copyright 1993-2026 NVIDIA Corporation.  All rights reserved.

NOTICE TO USER:

This source code is subject to NVIDIA ownership rights under U.S. and
international Copyright laws.  Users and possessors of this source code
are hereby granted a nonexclusive, royalty-free license to use this code
in individual and commercial software.

NVIDIA MAKES NO REPRESENTATION ABOUT THE SUITABILITY OF THIS SOURCE
CODE FOR ANY PURPOSE.  IT IS PROVIDED "AS IS" WITHOUT EXPRESS OR
IMPLIED WARRANTY OF ANY KIND.  NVIDIA DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOURCE CODE, INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE.
IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY SPECIAL, INDIRECT, INCIDENTAL,
OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS
OF USE, DATA OR PROFITS,  WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION,  ARISING OUT OF OR IN CONNECTION WITH THE USE
OR PERFORMANCE OF THIS SOURCE CODE.

U.S. Government End Users.   This source code is a "commercial item" as
that term is defined at  48 C.F.R. 2.101 (OCT 1995), consisting  of
"commercial computer  software"  and "commercial computer software
documentation" as such terms are  used in 48 C.F.R. 12.212 (SEPT 1995)
and is provided to the U.S. Government only as a commercial end item.
Consistent with 48 C.F.R.12.212 and 48 C.F.R. 227.7202-1 through
227.7202-4 (JUNE 1995), all U.S. Government End Users acquire the
source code with only those rights set forth herein.

Any use of this source code in individual and commercial software must
include, in the user documentation and internal comments to the code,
the above Disclaimer and U.S. Government End Users Notice.

### CUDA and CUPTI header notices

CUDA driver API declarations © 1993–2023 NVIDIA Corporation. The following disclaimer and government end-user notice also apply to them.

Copyright 2024 NVIDIA Corporation. All rights reserved.

NOTICE TO LICENSEE:

This source code and/or documentation ("Licensed Deliverables") are
subject to NVIDIA intellectual property rights under U.S. and
international Copyright laws.

These Licensed Deliverables contained herein is PROPRIETARY and
CONFIDENTIAL to NVIDIA and is being provided under the terms and
conditions of a form of NVIDIA software license agreement by and
between NVIDIA and Licensee ("License Agreement") or electronically
accepted by Licensee.  Notwithstanding any terms or conditions to
the contrary in the License Agreement, reproduction or disclosure
of the Licensed Deliverables to any third party without the express
written consent of NVIDIA is prohibited.

NOTWITHSTANDING ANY TERMS OR CONDITIONS TO THE CONTRARY IN THE
LICENSE AGREEMENT, NVIDIA MAKES NO REPRESENTATION ABOUT THE
SUITABILITY OF THESE LICENSED DELIVERABLES FOR ANY PURPOSE.  IT IS
PROVIDED "AS IS" WITHOUT EXPRESS OR IMPLIED WARRANTY OF ANY KIND.
NVIDIA DISCLAIMS ALL WARRANTIES WITH REGARD TO THESE LICENSED
DELIVERABLES, INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY,
NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE.
NOTWITHSTANDING ANY TERMS OR CONDITIONS TO THE CONTRARY IN THE
LICENSE AGREEMENT, IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY
SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, OR ANY
DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS
ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
OF THESE LICENSED DELIVERABLES.

U.S. Government End Users.  These Licensed Deliverables are a
"commercial item" as that term is defined at 48 C.F.R. 2.101 (OCT
1995), consisting of "commercial computer software" and "commercial
computer software documentation" as such terms are used in 48
C.F.R. 12.212 (SEPT 1995) and is provided to the U.S. Government
only as a commercial end item.  Consistent with 48 C.F.R.12.212 and
48 C.F.R. 227.7202-1 through 227.7202-4 (JUNE 1995), all U.S.
Government End Users acquire the source code with only those rights
set forth herein.

Any use of this source code in individual and commercial software must
include, in the user documentation and internal comments to the code,
the above Disclaimer and U.S. Government End Users Notice.

## Author avatar

The maintainer supplied `assets/author.jpg` as their profile image. It is displayed for identification. The AAL covering CornerScope's original code does not grant separate rights to the underlying artwork.

## AIDA64 and MSI Afterburner

AIDA64 is a product of FinalWire Ltd., and MSI Afterburner is a product of Micro-Star International Co., Ltd. Both are optional, separately obtained external tools. CornerScope only reads their local shared-memory interfaces (`AIDA64_SensorValues` and `MAHMSharedMemory`) in read-only mode when already running; no AIDA64 or MSI Afterburner executable, library, license, key or user configuration is distributed here. The SPZIP files are original SensorPanel layouts for this particular machine. Neither NVIDIA, FinalWire, MSI nor ASUS sponsors or endorses CornerScope.

## 中文说明

AAL 只覆盖本项目有权许可的原创内容。维护者提供的头像用于标识作者，代码许可不另行授予该图像的美术作品权利。Windows 发行包内的 CUPTI 主库仅供 CornerScope 使用，遵循随附的 NVIDIA 条款。可选工具从 NVIDIA 官方下载配套组件。AIDA64 与 MSI Afterburner 均为独立外部软件，本程序仅在其运行时只读访问本地共享内存，不打包或分发其程序、授权或配置；SPZIP 为原创布局。引用硬件与软件名称仅为说明适用条件。
