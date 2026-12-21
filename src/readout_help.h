#pragma once
#include "ui.h"

// These explanations use the last published snapshot only. Hovering never opens a
// device, changes permissions, starts a logger or acquires a counter session.
namespace readout {
inline constexpr auto admin=L"右键 CornerScope → 启动与权限 → 立即以管理员身份重启。";
inline constexpr auto share=L"AIDA64 → 文件 → 设置 → 硬件监视工具 → 外部程序\n";

inline ReadoutTip aida(const Sample& s,const wchar_t* title,const wchar_t* field,
                       const wchar_t* item,const wchar_t* detail=nullptr) {
    wstring why,action;
    switch(s.aidaState) {
    case AidaState::Missing:
        why=L"未找到共享区。请确认 AIDA64 已启动并允许共享。";
        break;
    case AidaState::Denied:
        why=L"Windows 拒绝了对 AIDA64 共享区的读取。";
        action=L"请在同一登录会话以相同权限运行两款软件。";
        break;
    case AidaState::Unreadable:
        why=L"无法读取完整的 AIDA64 共享数据。";
        action=L"先确认 AIDA64 传感器页能正常刷新。";
        break;
    case AidaState::Empty:
        why=L"已连接 AIDA64，但共享区仍为空。";
        break;
    case AidaState::NoValues:
        why=L"AIDA64 共享区没有可解析的读数。";
        break;
    case AidaState::Ready:
        why=detail?detail:L"已连接 AIDA64，但没有该项的有效读数。";
        break;
    }
    if(!action.empty())action+=L"\n";
    action+=share;
    action+=L"勾选「允许共享内存」和"+wstring(item)+L"，点「应用」。";
    if(s.aidaState==AidaState::Ready)action+=L"\n若传感器页也没有该项，请核对硬件支持。";
    return {title,why,L"AIDA64 · "+wstring(field),action};
}
inline ReadoutTip cpuTemp(const Sample& s) {
    auto tip=aida(s,L"CPU 温度",L"TCPU / TCPUDIO",L"CPU 或 CPU Diode 温度");
    if(s.aidaCpuInvalid)tip.reason=L"AIDA64 返回的 CPU 温度无效，已忽略。";
    return tip;
}
inline ReadoutTip dimm(const Sample& s) {
    return aida(s,L"内存条温度",L"TDIMMTS1–4",L"对应的 DIMM 温度");
}
inline ReadoutTip driveTemp(const Sample& s,const IO& drive) {
    if(drive.ambiguousTemp)return {L"磁盘温度",L"多块硬盘或多个主温度使用相同型号，无法唯一对应。",
        L"AIDA64 · THDD",L"请在 AIDA64 的传感器页分别核对。仅开启共享无法区分同型号硬盘。"};
    return aida(s,L"磁盘温度",L"THDD · 按硬盘型号匹配",L"对应硬盘的主温度",
        s.aidaDiskTemps?L"已读到磁盘温度，但未匹配到这块硬盘的型号。":L"未读到磁盘主温度。单独的控制器温度不能替代它。");
}
inline ReadoutTip package(const Sample& s) {
    auto tip=aida(s,L"CPU 封装功耗",L"PCPUPKG",L"CPU Package 功耗");
    tip.source+=L" / Windows EMI";
    tip.reason=L"Windows EMI 暂无有效功耗。"+tip.reason;
    return tip;
}
inline ReadoutTip graphicsSensor(const Sample& s,const GpuInfo* gpu,bool watts,bool memory=false,VramSource source=VramSource::None) {
    auto title=memory?L"显存温度":watts?L"板卡功耗":L"GPU 核心温度";
    if(gpu&&gpu->kind==GpuKind::Npu)
        return {title,L"此 NPU 没有独立的这项遥测。",L"Windows MCDM / WDDM",
                L"查看 NPU 计算引擎和共享内存。AIDA64 的显卡读数不会分配给 NPU。"};
    const bool nativeMemory=memory&&gpu&&gpu->isNvidia;
    if(nativeMemory&&source==VramSource::Pending)
        return {title,L"等待这张显卡的首个显存温度样本。",L"NVIDIA NVAPI / AIDA64",
                L"等到下次刷新即可。读取显存温度无需 CUPTI。"};
    if(memory?s.unassignedVramT:watts?s.unassignedGpuW:s.unassignedGpuT)
        return {title,L"已收到同类数据，但多卡标签不能唯一对应到这张卡。",
                memory?(nativeMemory?L"NVIDIA NVAPI / AIDA64 · TGPU…MEM":L"AIDA64 · TGPU…MEM"):watts?L"驱动 / AIDA64 · PGPU…":L"驱动 / AIDA64 · TGPU…",
                nativeMemory?L"此卡没有可验证的 NVAPI 温度。请核对显卡驱动与 AIDA64 传感器型号，仅凭 GPU 序号无法匹配。":
                             L"请在 AIDA64「计算机 → 传感器」核对完整型号。仅凭 GPU 序号无法匹配。"};
    auto t=aida(s,title,memory?L"TGPU…MEM":watts?L"PGPU…":L"TGPU…",
                memory?L"GPU 显存温度":watts?L"GPU 功耗":L"GPU 温度",
                L"未收到此卡的有效值。多卡时仅接受型号唯一匹配的读数。");
    if(nativeMemory) {
        const wchar_t* reason=source==VramSource::Unmatched?L"无法唯一核对 PCI 地址。":
            source==VramSource::Failed?L"驱动未返回有效的显存温度。":L"驱动或此卡未提供可用的显存温度。";
        t.reason=reason+t.reason;
        t.source=L"NVIDIA NVAPI / "+t.source;
        t.action=L"核对 NVIDIA 驱动。备用读数可按下列方式开启。\n"+t.action;
    }
    if(!memory&&gpu&&(gpu->isNvidia||!watts)){
        const bool nv=gpu->isNvidia;
        t.source=(nv?L"NVIDIA NVML / ":L"Windows WDDM / ")+t.source;
        t.reason=(nv?L"NVML 未提供有效值。":L"显卡驱动未提供有效温度。")+t.reason;
        t.action=L"先检查显卡驱动，也可使用以下备用来源。\n"+t.action;
    }
    return t;
}
inline ReadoutTip pins(bool missingVoltage=false) {
    return {missingVoltage?L"16Pin 针脚电压":L"16Pin 针脚电流",
            missingVoltage?L"检测到电流，但没有该针脚的实测电压。":L"没有读到完整、有效的六针数据。",
            L"夜神板载传感器 · NVIDIA NVAPI I²C / AIDA64",
            L"确认显卡支持逐针读数，并检查 NVIDIA 驱动。备用显示可在 AIDA64「设置 → 硬件监视工具 → 外部程序」允许共享内存并勾选六针电流和电压。备用读数仅用于显示与提醒。"};
}

enum class SystemItem { Cpu, Speed, Memory, Firmware, Storage, DiskIo, Network, Pcie, Processes, Startup };
inline ReadoutTip system(SystemItem item,bool first=false) {
    if(first&&(item==SystemItem::Cpu||item==SystemItem::Speed||item==SystemItem::DiskIo||item==SystemItem::Network))
        return {L"等待采样",L"计算速率或利用率需要前后两次有效读数。",L"Windows 性能计数器",
                L"请等下一个刷新周期。无需安装其他监控软件。"};
    switch(item){
    case SystemItem::Cpu:
        return {L"CPU 利用率",L"暂时没有可比较的处理器时间。",L"Windows 内核 · 逻辑处理器统计",
                L"等待下一次刷新。持续缺失时，检查 Windows 能否识别全部逻辑处理器。"};
    case SystemItem::Speed:
        return {L"CPU 频率",L"缺少基准频率或有效的频率统计。",L"Windows 处理器电源管理",
                L"检查芯片组驱动与 Windows 处理器信息。AIDA64 共享设置不会改变该读数。"};
    case SystemItem::Memory:
        return {L"内存统计",L"Windows 没有提供所需的内存页统计。",L"Windows 内核 · 内存管理器",
                L"等待下次刷新并检查系统性能统计。无需开启温度共享。"};
    case SystemItem::Firmware:
        return {L"内存规格",L"固件没有完整报告厂商、插槽、容量或速率。",L"主板 SMBIOS · Windows 固件表",
                L"可用主板固件中的内存信息核对型号。共享温度不会补齐固件字段。"};
    case SystemItem::Storage:
        return {L"硬盘信息",L"系统没有返回完整的物理磁盘信息。",L"Windows 存储驱动",
                L"在「磁盘管理」核对设备和分区。虚拟盘、阵列或转接盒可能隐藏物理设备。"};
    case SystemItem::DiskIo:
        return {L"磁盘活动与读写",L"未取得可比较的读写量或空闲时间。",L"Windows 存储驱动 · 磁盘性能统计",
                L"检查存储控制器驱动和物理盘访问权限。可用管理员身份复查，无需 AIDA64。"};
    case SystemItem::Network:
        return {L"网卡统计",L"网卡未连接、刚切换，或驱动暂未返回计数。",L"Windows IP Helper · 网卡驱动",
                L"确认网卡已启用并连接，在左栏选择活动网卡，等两次刷新。"};
    case SystemItem::Pcie:
        return {L"PCIe 链路",L"系统未返回链路速率或通道数。核显可能没有独立链路。",L"Windows PCI 设备属性",
                L"检查芯片组和显卡驱动。此项无需单独的监控软件。"};
    case SystemItem::Startup:
        return {L"启动应用",L"扫描尚未完成或没有可列出的启动项。",L"Windows Run、启动文件夹、应用清单",
                L"等待扫描完成后点击「刷新」。由其他服务或计划任务启动的程序不在此列表。"};
    case SystemItem::Processes:
        return {L"进程列表",L"尚未收到有效进程快照。",L"Windows 内核 · 进程统计",
                L"请稍候。持续缺失时重新进入「进程」页并核对权限。"};
    }
    return {};
}
inline ReadoutTip perProcess(bool disk,bool elevated) {
    wstring why=disk?L"当前为进程 I/O 合计，可能包含非磁盘操作。":L"没有可用的进程网络速率。";
    why+=elevated?L"内核事件会话尚未就绪或不可用。":L"当前为普通权限。";
    return {disk?L"进程磁盘速率":L"进程网络速率",why,L"Windows 内核事件跟踪 (ETW)",
            elevated?L"稍后重新进入「进程」页。持续缺失时检查已有内核跟踪会话和系统策略。":admin};
}
inline ReadoutTip wddm(const wstring& name,bool first=false) {
    return {name,first?L"引擎计数器正在建立采样基线。":L"Windows 未返回该引擎或显存分区的有效统计。",
            L"Windows WDDM · 显卡或 NPU 驱动",
            first?L"等待两个刷新周期即可，无需额外软件。":L"核对设备驱动和引擎支持。部分设备没有独立显存或此引擎，无需开启 AIDA64。"};
}
inline ReadoutTip vram(bool discrete) {
    return {L"进程专用显存",discrete?L"没有可用的独显本地显存驻留统计。":L"没有识别到可统计的独立显卡。",
            L"Windows WDDM · GPU 进程内存计数器",
            L"核对独显驱动与 Windows GPU 计数器。此列不含核显、NPU 及系统共享内存。"};
}

inline int gpmSlot(int id) {
    switch(id) {
    case Sm:return SmActive;
    case Occupancy:return SmOccupancy;
    case IntMath:return IntegerPipe;
    case Tensor:return TensorPipe;
    case Bandwidth:return DramBandwidth;
    case Float64:return Fp64;
    case Float32:return Fp32;
    case Float16:return Fp16;
    case Jpg:return Jpeg;
    case Flow:return OpticalFlow;
    default:return -1;
    }
}
inline bool needsPm(int id) {
    return id==Ray||id==Dram||id==Fma||id==Compute||id==Pixel||id==Vertex;
}
inline ReadoutTip module(int id,const GpuInfo* card,const GpuData& g,const View& v,bool first) {
    const wstring name=ModuleNames[id];
    const int slot=gpmSlot(id);
    const bool deep=needsPm(id);
    if(slot<0&&!deep)return wddm(name,first&&id!=Shared&&id!=Dedicated);
    const bool dual=id==Sm||id==Tensor;
    wstring source=deep?L"NVIDIA CUDA · CUPTI / nvperf_host":
        dual?L"NVIDIA NVML GPM / CUPTI":L"NVIDIA 驱动 · NVML GPM";
    if(!card||!card->isNvidia)
        return {name,L"当前设备没有可用的 NVIDIA 硬件计数器。",source,
                L"选择支持该项的 NVIDIA 显卡，或改看 Windows 提供的引擎统计。"};
    const auto mode=v.activeMode();
    if(mode==SensorMode::Windows||(mode==SensorMode::Gpm&&deep))
        return {name,mode==SensorMode::Windows?L"「系统监控」仅采集 Windows 指标。":L"「轻量常开」没有启用 CUPTI。",
                source,deep?L"右键 → 显卡采样 → 全项常开或全项分时。缺少组件时请按 F1 查看 NVIDIA 设置。":
                            L"右键 → 显卡采样 → 轻量常开或全项常开。"};
    if(card->nvmlIndex<0)
        return {name,L"无法将此卡与 NVIDIA 驱动中的设备对应。",source,L"检查 NVIDIA 驱动和设备状态，再重新启动 CornerScope。"};
    auto issue=deep?g.pmIssue:g.gpmIssues[slot];
    // SM and Tensor can also be supplied by a valid PM sample in full modes.
    const bool usePm=dual&&mode>=SensorMode::Full&&
        (issue==CounterIssue::Unsupported||issue==CounterIssue::Driver||issue==CounterIssue::Unavailable)&&
        g.pmIssue!=CounterIssue::None;
    if(usePm)issue=g.pmIssue;
    const bool pm=deep||usePm;
    const wstring reason=pm?g.status:L"";
    const wstring checkDriver=L"核对 NVIDIA 驱动和显卡支持。更新驱动后重新启动 CornerScope。";
    switch(issue) {
    case CounterIssue::Permission:
        return {name,L"NVIDIA 驱动拒绝访问性能计数器。",source,
                v.elevated?L"已是管理员。请检查 NVIDIA 性能计数器访问策略及设备支持。":admin};
    case CounterIssue::Unsupported:
        return {name,pm&&!reason.empty()?reason:L"该卡或驱动不支持此 GPM 指标。",source,
                dual&&!pm&&mode==SensorMode::Gpm?L"右键 → 显卡采样 → 全项常开，可尝试使用 CUPTI。":checkDriver};
    case CounterIssue::Busy:
        return {name,L"其他采集会话正在使用硬件计数器。",source,
                L"等其他性能分析任务结束后再试。CornerScope 会自动重试。"};
    case CounterIssue::Integrity:
        return {name,L"本地 NVIDIA 组件未通过校验。",source,
                L"重新解压完整发行包，按 F1 中的 NVIDIA 设置运行 Setup-NVIDIA.cmd。"};
    case CounterIssue::Runtime:
        return {name,reason.empty()?L"找不到可用的 CUPTI 组件。":reason,source,
                L"按 F1 中的 NVIDIA 设置运行发行包内的 Setup-NVIDIA.cmd，再重新启动 CornerScope。"};
    case CounterIssue::Mapping:
        return {name,L"CUDA 与显卡的 PCI 地址未能匹配。",source,checkDriver};
    case CounterIssue::Driver:
        return {name,pm&&!reason.empty()?reason:L"未找到可用的 NVML GPM 接口。",source,checkDriver};
    case CounterIssue::Buffer:
        return {name,L"驱动没有返回完整的采样缓冲区。",source,
                L"等待自动重试。若反复出现，可在「显卡采样」选择「全项分时」。"};
    case CounterIssue::Worker:
        return {name,L"显卡采集子进程未启动或已退出。",source,
                L"等待自动重试。检查程序和 runtime 文件是否完整，再重新启动 CornerScope。"};
    case CounterIssue::Expired:
        return {name,L"上一次采样已超时，旧值已停止显示。",source,
                L"保持该显卡可见并等待下一轮。若长期空白，请检查驱动或其他性能分析任务。"};
    case CounterIssue::Waiting:
    case CounterIssue::None:
        if(first||g.status==L"正在连接计数器"||g.status==L"按需待机"||issue==CounterIssue::Waiting)
            return {name,L"等待此卡返回新的有效样本。",source,
                mode==SensorMode::Paced&&pm?L"「全项分时」每 4 至 5 秒采集一次。保持此卡可见并等待下一轮。":
                L"保持此卡在视野内并等待两个刷新周期。若始终空白，请检查驱动和计数器权限。"};
        break;
    case CounterIssue::Unavailable:break;
    }
    return {name,reason.empty()?L"此指标没有返回可用读数。":reason,source,
            !v.elevated?L"请确认驱动支持该项。若计数器受限，右键 → 启动与权限 → 立即以管理员身份重启。":checkDriver};
}
}
