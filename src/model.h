#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <winternl.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using std::wstring;
using std::vector;
using std::array;
using std::min;
using std::max;
using std::to_wstring;
constexpr double MiB = 1048576.;
constexpr double GiB = 1073741824.;
constexpr double NA = -1.;
constexpr size_t MaxGpus = 8;
constexpr size_t MaxNvGpus = 4;
constexpr size_t MaxDisks = 12;
constexpr size_t MaxNics = 6;
constexpr size_t PinCount = 6;

inline bool good(double v) { return std::isfinite(v) && v >= 0; }
inline double percent(double v) { return good(v) ? min(100., v) : NA; }
inline wstring fmt(const wchar_t* pattern, ...) {
    wchar_t s[1024]{};
    va_list args;
    va_start(args,pattern);
    _vsnwprintf_s(s,_countof(s),_TRUNCATE,pattern,args);
    va_end(args);
    return s;
}
inline wstring wide(const std::string& s, UINT cp=CP_UTF8) {
    int n=MultiByteToWideChar(cp,0,s.data(),int(s.size()),nullptr,0);
    wstring w(n,L'\0');
    if(n) MultiByteToWideChar(cp,0,s.data(),int(s.size()),w.data(),n);
    return w;
}
inline std::string utf8(const wstring& w) {
    int n=WideCharToMultiByte(CP_UTF8,0,w.data(),int(w.size()),nullptr,0,nullptr,nullptr);
    std::string s(n,'\0');
    if(n) WideCharToMultiByte(CP_UTF8,0,w.data(),int(w.size()),s.data(),n,nullptr,nullptr);
    return s;
}
inline wstring trim(const wstring& s) {
    auto i=s.find_first_not_of(L" \t\r\n");
    return i==wstring::npos?L"":s.substr(i,s.find_last_not_of(L" \t\r\n")-i+1);
}
inline wstring exePath() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr,path,_countof(path));
    return path;
}
enum class PrivState : int { Unknown = 0, Standard = 1, Elevated = 2 };
inline PrivState queryPrivilegeState() {
    HANDLE token=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return PrivState::Unknown;
    TOKEN_ELEVATION e{}; DWORD size=0;
    auto ok=GetTokenInformation(token,TokenElevation,&e,sizeof(e),&size);
    CloseHandle(token);
    if(!ok||size<sizeof(e))return PrivState::Unknown;
    return e.TokenIsElevated?PrivState::Elevated:PrivState::Standard;
}
inline bool elevated() { return queryPrivilegeState()==PrivState::Elevated; }

struct MemoryStick { wstring model, slot; unsigned mt=0; double gib=0; };
struct Disk {
    wstring model, drive, bus, kind;
    unsigned index=0;
    double bytes=0;
};
struct NicInfo {
    wstring name, alias;
    uint64_t luid=0;
    bool wifi=false;
    double speed=NA;
};
enum class GpuKind : int { Discrete=0, Integrated=1, Npu=2, Unknown=3 };
// Windows 适配器 LUID 在本次系统启动内标识适配器。硬件属性与可用的
// NVML UUID 一起核对，避免将同槽位的新设备视作上一次的目标。
struct GpuIdentity {
    uint64_t luid=0;
    uint32_t vendor=0,device=0,subsys=0;
    unsigned bus=0,slot=0;
    bool pciKnown=false,astral=false;
    array<char,96> uuid{};
    bool valid() const { return luid!=0; }
    // 探测暂时失败时仍保留上次确认的标识，但该次读数不能授权硬件操作。
    bool controlReady() const {return valid()&&astral&&pciKnown&&uuid[0];}
    bool sameCardForCooldown(const GpuIdentity& known) const {
        if(!valid()||!known.valid())return false;
        if(uuid[0]&&known.uuid[0])return uuid==known.uuid;
        if(luid!=known.luid||vendor!=known.vendor||device!=known.device)return false;
        if(subsys&&known.subsys&&subsys!=known.subsys)return false;
        return !pciKnown||!known.pciKnown||(bus==known.bus&&slot==known.slot);
    }
    void retainEvidence(const GpuIdentity& known) {
        if(!uuid[0])uuid=known.uuid;
        if(!subsys)subsys=known.subsys;
        if(!pciKnown&&known.pciKnown){pciKnown=true;bus=known.bus;slot=known.slot;}
    }
    bool operator==(const GpuIdentity& b) const {
        return luid==b.luid&&vendor==b.vendor&&device==b.device&&subsys==b.subsys&&
               bus==b.bus&&slot==b.slot&&pciKnown==b.pciKnown&&astral==b.astral&&uuid==b.uuid;
    }
};
struct GpuInfo {
    wstring name;
    wstring shortLabel;
    LUID luid{};
    uint32_t vendorId=0, deviceId=0, subsysId=0;
    unsigned pciBus=0, pciDev=0;
    bool pciKnown=false;
    int nvmlIndex=-1;
    int cudaIndex=-1;
    bool nvmlVerified=false;
    array<char,96> nvmlUuid{};
    GpuIdentity identity() const {
        return {(uint64_t(uint32_t(luid.HighPart))<<32)|luid.LowPart,vendorId,deviceId,subsysId,
                pciBus,pciDev,pciKnown,hasAstral16Pin,nvmlUuid};
    }
    GpuKind kind=GpuKind::Discrete;
    bool isNvidia=false;
    bool hasAstral16Pin=false;
    double vramTotal=NA, sharedLimit=NA;
    unsigned maxGen=0, maxWidth=0;
    array<int,3> enc{-1,-1,-1};
    array<int,2> dec{-1,-1};
    int encCount=0, decCount=0;
    int graphicsNode=-1, computeNode=-1, videoOtherNode=-1;
};

struct Hardware {
    wstring cpu, gpu, nic, nicAlias, cpuShort;
    unsigned cores=0, threads=0, baseMHz=0;
    bool isAmdCpu=false;
    double installed=NA, nicSpeed=NA, vramTotal=NA, sharedLimit=NA;
    vector<MemoryStick> ram;
    vector<Disk> disk;
    vector<NicInfo> nics;
    vector<GpuInfo> gpus;
    array<int,3> enc{-1,-1,-1};
    array<int,2> dec{-1,-1};
    unsigned maxGen=0, maxWidth=0;
    void syncLegacyPrimary() {
        if(!nics.empty()){nic=nics[0].name;nicAlias=nics[0].alias;nicSpeed=nics[0].speed;}
        else {nic=L"未连接物理网卡";nicAlias=L"";nicSpeed=NA;}
        if(!gpus.empty()){
            const auto& g=gpus[0];
            gpu=g.name;vramTotal=g.vramTotal;sharedLimit=g.sharedLimit;
            enc=g.enc;dec=g.dec;maxGen=g.maxGen;maxWidth=g.maxWidth;
        } else {
            gpu=L"GPU";vramTotal=sharedLimit=NA;enc={-1,-1,-1};dec={-1,-1};maxGen=maxWidth=0;
        }
    }
};

struct AppMem { wstring name; uint32_t count=0; double ram=0, commit=0; };
struct Ram {
    double pct=NA, used=NA, total=NA, available=NA;
    double active=NA, modified=NA, standby=NA, free=NA;
    double commit=NA, limit=NA, paged=NA, nonpaged=NA, cache=NA;
    array<double,4> temp{NA,NA,NA,NA};
};

constexpr size_t PmCount=8;
enum class SensorMode : int { Windows=0, Gpm=1, Full=2, Paced=3, Burst=4 };
enum GpmSlot { SmActive, SmOccupancy, IntegerPipe, TensorPipe, DramBandwidth, Fp64, Fp32, Fp16, Jpeg, OpticalFlow, GpmCount };
using GpmReadings=array<double,GpmCount>;
using PmReadings=array<double,PmCount>;

inline int detailPeriodMs(SensorMode mode,int intervalMs){
    return mode==SensorMode::Paced?max(4000,intervalMs):intervalMs;
}
inline wstring intervalText(int ms){
    return ms<1000?fmt(L"%d 毫秒",ms):fmt(L"%d 秒",ms/1000);
}

enum class PinLevel : int { Safe=0, Warm=1, Risk=2, Critical=3 };
struct PinConfig {
    double warmAmps=8.0;
    double riskAmps=9.2;
    double riskResetAmps=8.8;
    double criticalAmps=12.5;
    double openCircuitTotalAmps=15.0;
    double openCircuitPinAmps=0.3;
    int riskHoldSec=15;
    int riskCooldownSec=900;     // 15 分钟防骚扰冷却
    int criticalHoldSec=10;
    int criticalRepeatSec=10;    // 第四档无防骚扰，每 10 秒持续急鸣
    int shutdownDelaySec=30;
    bool autoShutdown=false;     // 默认关闭，需用户主动勾选
};
struct PinEval {
    PinLevel level=PinLevel::Safe;
    bool openCircuit=false;
    int worstPin=-1, minPin=-1, maxPin=-1;
    double worstAmps=0;
    double maxAmps=0;
    double minAmps=0;
    bool valid=false;
};
struct PinPower {
    bool available=false;
    bool trustedNative=false;    // 仅原生 I2C 实读通过校验为 true；AIDA64 回退为 false（禁触发关机/降功耗）
    array<double,PinCount> amps{NA,NA,NA,NA,NA,NA};
    array<double,PinCount> volts{NA,NA,NA,NA,NA,NA};
    double totalAmps=NA, totalWatts=NA;
    PinLevel level=PinLevel::Safe;
    int worstPin=-1;
    bool openCircuit=false;
    ULONGLONG at=0;
    PinEval evaluate(const PinConfig& cfg) const {
        PinEval ev{};
        if(!available)return ev;
        double mx=-1,mn=1e9;int maxIdx=-1,minIdx=-1,cnt=0;
        for(int i=0;i<int(PinCount);i++)if(good(amps[i])){
            if(amps[i]>=mx){mx=amps[i];maxIdx=i;}
            if(amps[i]<=mn){mn=amps[i];minIdx=i;}
            ++cnt;
        }
        if(cnt<int(PinCount))return ev;
        ev.valid=true;ev.maxAmps=mx;ev.minAmps=mn;ev.minPin=minIdx;ev.maxPin=maxIdx;
        bool isOpen=(good(totalAmps)&&totalAmps>=cfg.openCircuitTotalAmps&&mn<cfg.openCircuitPinAmps);
        if(mx>=cfg.criticalAmps){ev.level=PinLevel::Critical;ev.worstPin=maxIdx;ev.worstAmps=mx;ev.openCircuit=isOpen;}
        else if(mx>=cfg.riskAmps){ev.level=PinLevel::Risk;ev.worstPin=maxIdx;ev.worstAmps=mx;ev.openCircuit=isOpen;}
        else if(isOpen){ev.level=PinLevel::Risk;ev.worstPin=minIdx;ev.worstAmps=mn;ev.openCircuit=true;}
        else if(mx>=cfg.warmAmps){ev.level=PinLevel::Warm;ev.worstPin=maxIdx;ev.worstAmps=mx;}
        else {ev.level=PinLevel::Safe;ev.worstPin=maxIdx;ev.worstAmps=mx;}
        return ev;
    }
    PinLevel classify(const PinConfig& cfg) const {return evaluate(cfg).level;}
};

// Report the provider's last result without opening devices on the UI thread.
enum class CounterIssue : uint8_t {
    None, Waiting, Permission, Unsupported, Busy, Driver, Runtime, Integrity,
    Mapping, Buffer, Unavailable, Worker, Expired
};
using GpmIssues=array<CounterIssue,GpmCount>;
enum class AidaState : uint8_t { Missing, Denied, Unreadable, Empty, NoValues, Ready };

enum class VramSource : uint8_t { None, Pending, Unmatched, Unsupported, Failed, Nvapi, Blackwell, Aida64 };
struct GpuData {
    double load=NA, clock=NA, watts=NA, temp=NA, memTemp=NA, memory=NA, copy=NA, graphics=NA;
    double compute=NA, shared=NA;
    VramSource memSource=VramSource::None;
    unsigned gen=0, width=0;
    array<double,3> enc{NA,NA,NA};
    array<double,2> dec{NA,NA};
    PmReadings unit;   // SM、FMA、Tensor、RT、CS、PS、VS、DRAM
    GpmReadings gpm;
    GpmIssues gpmIssues{};
    CounterIssue pmIssue=CounterIssue::None;
    PinPower pins;
    GpuIdentity identity{};
    ULONGLONG detailAt=0, gpmAt=0;
    int detailMs=500;
    wstring status;
    bool collecting=false,hasGpm=false,workerStarted=false;
    GpuData(){unit.fill(NA);gpm.fill(NA);}
};

struct IO {double read=NA, write=NA, temp=NA, active=NA;bool ambiguousTemp=false;};
struct NicSample {uint64_t luid=0; double down=NA, up=NA, rxTotal=NA, txTotal=NA;};

enum class PowerSource { None=0, CoreSum=1, PsuOutput=2, PsuInput=3, PsuGeneric=4 };

struct PowerSummary {
    double watts=NA, cpuW=NA, gpuSumW=0;
    PowerSource source=PowerSource::None;
    bool hasCpu=false;
    int gpuCount=0;
    bool fromPsu() const {return source==PowerSource::PsuOutput||source==PowerSource::PsuInput||source==PowerSource::PsuGeneric;}
};

struct Sample {
    ULONGLONG ms=0;
    uint64_t epoch=0;
    uint64_t readerGeneration=0;
    int intervalMs=500;       // 计划采样周期（保护过期上限严格绑定此计划周期，绝不被采样抖动延迟放宽）
    int actualElapsedMs=0;    // 实测帧间隔（仅供记录，不放宽保护过期判定）
    bool gap=false;
    SYSTEMTIME time{};
    double cpu=NA, ghz=NA, cpuT=NA, pkgW=NA, psuW=NA, ccd1=NA, ccd2=NA;
    AidaState aidaState=AidaState::Missing;
    bool aidaDiskTemps=false, aidaCpuInvalid=false;
    bool unassignedVramT=false,unassignedGpuT=false,unassignedGpuW=false;
    enum class CpuThermometer { None, Cpu, Diode };
    CpuThermometer cpuThermometer=CpuThermometer::None;
    PowerSource psuSource=PowerSource::None;
    bool pkgFromEmi=false;
    array<double,64> thread;
    Ram ram;
    GpuData gpu; // 指向当前主 GPU (gpus[0]) 的快照，保留与原生输出/旧接口的兼容
    vector<GpuData> gpus;
    double down=NA, up=NA, rxTotal=NA, txTotal=NA;
    array<NicSample,MaxNics> nics{};
    array<IO,MaxDisks> disk{};
    bool aida=false;
    explicit Sample() {thread.fill(NA);}
    // 汇总核心功耗：当 CPU 封装功耗已存在时，自动跳过核显与同封装 NPU 以避免重复统计
    PowerSummary totalPower(const Hardware* hw=nullptr) const {
        PowerSummary p{};
        if(good(psuW)&&psuW>0){
            p.watts=psuW;
            p.source=psuSource==PowerSource::None?PowerSource::PsuGeneric:psuSource;
            return p;
        }
        double sum=0;bool any=false;
        if(good(pkgW)&&pkgW>=0){p.hasCpu=true;p.cpuW=pkgW;sum+=pkgW;any=true;}
        if(!gpus.empty()) {
            for(size_t i=0;i<gpus.size();i++) {
                const auto& g=gpus[i];
                if(!good(g.watts)||g.watts<0)continue;
                if(p.hasCpu&&hw&&i<hw->gpus.size()&&hw->gpus[i].kind!=GpuKind::Discrete)continue;
                p.gpuSumW+=g.watts;p.gpuCount++;sum+=g.watts;any=true;
            }
        } else if(good(gpu.watts)&&gpu.watts>=0) {
            if(!p.hasCpu||!hw||hw->gpus.empty()||hw->gpus[0].kind==GpuKind::Discrete) {
                p.gpuSumW=gpu.watts;p.gpuCount=1;sum+=gpu.watts;any=true;
            }
        }
        if(any){p.watts=sum;p.source=PowerSource::CoreSum;}
        return p;
    }
};

enum class Page { Home, Cpu, Gpu, Ram, Net, Disk, Processes, Startup };
constexpr int Pages=8;
constexpr const wchar_t* PageKeys[]={L"overview",L"cpu",L"gpu",L"memory",L"network",L"disks",L"processes",L"startup"};
constexpr const wchar_t* PageNames[]={L"总览",L"处理器",L"显卡",L"内存",L"网络",L"磁盘",L"进程",L"启动应用"};

struct Display {
    Hardware hw;
    std::deque<Sample> series;
    vector<AppMem> apps;
    int processes=0;
};

#ifdef SCOPE_VERIFY
struct VerifyPowerCall {
    uint64_t calls=0, generation=0;
    int gpuIndex=-1;
    GpuIdentity target{};
};
VerifyPowerCall verifyPowerCalls();
void verifyParseAidaXml(Sample& sample,const Hardware& hw,const std::string& xml);
#endif

struct Reader {
    struct Impl;
    std::unique_ptr<Impl> p;
    Reader();
    ~Reader();
    Sample sample(bool needApps, SensorMode mode, int intervalMs, bool onlyEngines=false, uint32_t gpuActiveMask=1u, uint32_t vramMask=0u);
    void rest();
    void endDeep();
    bool throttleGpuPower(int gpuIndex,const GpuIdentity& expected,uint64_t generation,
                          const std::function<bool()>& authorized);
    const Hardware& hardware() const;
    const vector<AppMem>& applications() const;
    int processes() const;
};

class PmWorker {
    struct Channel;
    Channel* view=nullptr;
    HANDLE mapping=nullptr, process=nullptr, wake=nullptr, job=nullptr;
    SensorMode mode=SensorMode::Windows;
    ULONGLONG retryAfter=0;
    bool failed=false;
    wstring why;
    void stop();
public:
    ~PmWorker();
    static int run(HANDLE handle);
    void poll(vector<GpuData>& gpus, const vector<GpuInfo>& infos, SensorMode mode, int intervalMs, uint32_t activeMask);
};
