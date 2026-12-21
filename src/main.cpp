#include "ui.h"
#include "bridge.h"
#include "cpu_thermal.h"
#ifdef SCOPE_VERIFY
#include "vram_thermal.h"
#endif
#include "startup.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <mmsystem.h>
#ifdef SCOPE_VERIFY
#include <evntrace.h>
#include <perflib.h>
#endif
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
constexpr wchar_t ClassName[]=L"CornerScope.Desktop.Public";
constexpr UINT NewSample=WM_APP+1, SamplingFailed=WM_APP+2, ShowAttribution=WM_APP+3, TriggerDrill=WM_APP+4, ExecutePowerOff=WM_APP+5, MaintenanceDone=WM_APP+6, CloseForHandoff=WM_APP+7, ExecHandoffClose=WM_APP+8, ProcUpdated=WM_APP+9, StartupUpdated=WM_APP+10, ProcActionDone=WM_APP+11, StartupActionDone=WM_APP+12;
UINT wakeExistingMsg(){static UINT m=RegisterWindowMessageW(L"CornerScope.WakeExisting.Public");return m;}
UINT taskbarCreatedMsg(){static UINT m=RegisterWindowMessageW(L"TaskbarCreated");return m;}
constexpr int ScaleBase=100,CornerBase=200,TimeBase=300,Help=400,NextScreen=401;
constexpr int Widths[]={896,1008,1120,1328,1456,1680};
constexpr int Spans[]={30,60,120};
constexpr int IntervalsMs[]={500,1000,2000,5000};
constexpr int RateBase=320,About=402;
static_assert(ScaleBase+6<=CornerBase&&CornerBase+4<=TimeBase&&About<int(PickNic));
constexpr const wchar_t* Sizes[]={L"896 × 496",L"1008 × 558",L"1120 × 620",L"1328 × 735",L"1456 × 806",L"1680 × 930"};
constexpr const wchar_t* Corners[]={L"左上角",L"右上角",L"左下角",L"右下角"};

// 事件记录统一为 UTF-8。只有用户看完且内容未变化时才归档，读失败保留原文件。
namespace pin_log {
    bool append(const wstring& file,const wstring& message) {
        const auto bytes=utf8(message);
        if(bytes.empty()||bytes.find('\0')!=std::string::npos)return false;
        std::ofstream out(std::filesystem::path(file),std::ios::binary|std::ios::app);
        if(!out)return false;
        out.write(bytes.data(),std::streamsize(bytes.size()));
        out.close();
        return !out.fail();
    }
    wstring read(const wstring& file) {
        std::ifstream in(std::filesystem::path(file),std::ios::binary|std::ios::ate);
        const std::streamoff size=in.tellg();
        if(!in||size<=0||size>65536)return {};
        std::string bytes(size_t(size),'\0');
        if(!in.seekg(0)||!in.read(bytes.data(),size)||bytes.find('\0')!=std::string::npos)return {};
        if(bytes.compare(0,3,"\xEF\xBB\xBF")==0)bytes.erase(0,3);
        const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
        if(!count)return {};
        wstring msg(size_t(count),L'\0');
        if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),msg.data(),count)!=count)return {};
        return msg;
    }
    bool acknowledge(const wstring& file,const wstring& message,int response) {
        if(response!=IDOK||message.empty()||read(file)!=message)return false;
        SYSTEMTIME now{};GetLocalTime(&now);
        std::filesystem::path path(file);
        const auto name=path.stem().wstring()+fmt(L"-%04u%02u%02u-%02u%02u%02u-%03u.txt",
            now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        const auto saved=path.parent_path()/name;
        return MoveFileW(file.c_str(),saved.c_str())!=FALSE;
    }
}

struct Options {
    wstring file, shutdownLog;
    bool dirty=false,save=false;
    int x=0,y=0,scale=3,extraH=0;
    bool hasPosition=false;
    Options(bool allowWrite):save(allowWrite) {
        PWSTR p=nullptr;
        if(allowWrite && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&p))) {
            wstring base=wstring(p)+L"\\CornerScope";
            file=base+L"\\view.ini";
            shutdownLog=base+L"\\last_16pin_shutdown.txt";
            CoTaskMemFree(p);
        }
    }
    void load(View& v) {
        if(file.empty()||GetFileAttributesW(file.c_str())==INVALID_FILE_ATTRIBUTES)return;
        auto get=[&](const wchar_t* key,int def){return int(GetPrivateProfileIntW(L"Display",key,def,file.c_str()));};
        x=get(L"X",0);y=get(L"Y",0);hasPosition=get(L"Placed",0)!=0;
        scale=std::clamp(get(L"Scale",3),0,5);
        extraH=max(0,get(L"ExtraH",0));
        const int old=get(L"Interval",0);
        v.intervalMs=get(L"IntervalMs",0);
        v.span=get(L"Seconds",View::DefaultSpan);
        if(!v.intervalMs&&old==2&&v.span==60)v.span=View::DefaultSpan;
        else if(!v.intervalMs&&(old==1||old==2||old==5))v.intervalMs=old*1000;
        if(v.span!=30&&v.span!=60&&v.span!=120)v.span=View::DefaultSpan;
        if(std::find(std::begin(IntervalsMs),std::end(IntervalsMs),v.intervalMs)==std::end(IntervalsMs))
            v.intervalMs=View::DefaultIntervalMs;
        v.keepCovered=get(L"KeepCovered",1)!=0;
        v.top=get(L"Top",0)!=0;
        v.profile=SensorMode(std::clamp(get(L"Profile",2),0,int(SensorMode::Paced)));
        v.cpuLabels=get(L"ThreadValues",1)!=0;v.background=get(L"Background",0)!=0;
        v.gpuGrid=get(L"GpuGrid",0)!=0;
        v.show16Pin=get(L"Show16Pin",1)!=0;
        v.themeMode=ThemeMode(std::clamp(get(L"Theme",int(ThemeMode::Light)),0,2));
        v.pinCfg.autoShutdown=get(L"PinAutoShutdown",0)!=0;
        int warm=get(L"PinWarmMa",8000), risk=get(L"PinRiskMa",9200), crit=get(L"PinCritMa",12500);
        if(warm>=4000&&warm<risk&&risk<crit&&crit<=25000) {
            v.pinCfg.warmAmps=warm/1000.;v.pinCfg.riskAmps=risk/1000.;v.pinCfg.criticalAmps=crit/1000.;
            v.pinCfg.riskResetAmps=max(v.pinCfg.warmAmps,v.pinCfg.riskAmps-0.4);
        }
        v.pinCfg.riskHoldSec=std::clamp(get(L"PinRiskHoldSec",15),3,900);
        v.pinCfg.riskCooldownSec=std::clamp(get(L"PinRiskCooldownSec",900),60,7200);
        v.pinCfg.criticalHoldSec=std::clamp(get(L"PinCritHoldSec",10),1,300);
        v.pinCfg.shutdownDelaySec=std::clamp(get(L"PinShutdownDelaySec",30),5,300);
        v.overviewGpus.clear();
        for(int i=0;i<int(MaxGpus);i++) {
            int gi=get(fmt(L"OverviewGpu%d",i).c_str(),-1);
            if(gi>=0&&gi<int(MaxGpus))v.overviewGpus.push_back(gi);
        }
        for(int i=0;i<4;i++) {
            int mod=get(fmt(L"Graph%d",i).c_str(),v.slots[i]);
            if(mod>=0&&mod<ModuleCount)v.slots[i]=mod;
        }
    }
    void write(const View& v) {
        if(!save||!dirty||file.empty())return;
        CreateDirectoryW(std::filesystem::path(file).parent_path().c_str(),nullptr);
        auto put=[&](const wchar_t* k,int n){WritePrivateProfileStringW(L"Display",k,to_wstring(n).c_str(),file.c_str());};
        put(L"X",x);put(L"Y",y);put(L"Placed",hasPosition);put(L"Scale",scale);put(L"ExtraH",extraH);
        put(L"Seconds",v.span);put(L"IntervalMs",v.intervalMs);put(L"Top",v.top);
        put(L"Profile",int(v.profile));put(L"ThreadValues",v.cpuLabels);
        put(L"GpuGrid",v.gpuGrid);put(L"Background",v.background);put(L"KeepCovered",v.keepCovered);
        put(L"Show16Pin",v.show16Pin);put(L"Theme",int(v.themeMode));put(L"PinAutoShutdown",v.pinCfg.autoShutdown);
        put(L"PinWarmMa",int(lround(v.pinCfg.warmAmps*1000)));
        put(L"PinRiskMa",int(lround(v.pinCfg.riskAmps*1000)));
        put(L"PinCritMa",int(lround(v.pinCfg.criticalAmps*1000)));
        put(L"PinRiskHoldSec",v.pinCfg.riskHoldSec);
        put(L"PinRiskCooldownSec",v.pinCfg.riskCooldownSec);
        put(L"PinCritHoldSec",v.pinCfg.criticalHoldSec);
        put(L"PinShutdownDelaySec",v.pinCfg.shutdownDelaySec);
        for(int i=0;i<int(MaxGpus);i++)
            put(fmt(L"OverviewGpu%d",i).c_str(),i<int(v.overviewGpus.size())?v.overviewGpus[i]:-1);
        for(int i=0;i<4;i++)put(fmt(L"Graph%d",i).c_str(),v.slots[i]);
        dirty=false;
    }
};

// 四档 16Pin 针脚电流防抖与保护状态机（无 UI 耦合，支持确定性单元测试）
struct PinGuard {
    struct Event {
        bool riskNotify=false;
        bool critNotify=false;
        bool startShutdown=false;
        bool executeShutdown=false;
        int gpuIndex=-1, pinIndex=-1;
        double amps=0;
        bool openCircuit=false;
        bool overCurrent=false;
    };
    struct State {
        ULONGLONG lastSampleMs=0;
        ULONGLONG riskStartMs=0, riskClearStartMs=0, lastRiskNotifyMs=0;
        bool riskLatched=false;
        ULONGLONG critStartMs=0, nativeCritStartMs=0, lastCritNotifyMs=0;
        ULONGLONG shutdownDeadline=0, cancelUntilMs=0, retryShutdownAfterMs=0;
        int worstPin=0;
        double worstAmps=0;
        bool shutdownSubmitted=false;
    };
    array<State,MaxGpus> st{};
    array<GpuIdentity,MaxGpus> identities{};
    array<GpuIdentity,MaxGpus> knownCards{};

    // 每帧保留当时的设备身份。UI 可一次收到多个 Reader 的积压帧，
    // 不能用最新 Hardware 的下标解释整个批次。
    bool bindDevices(const Sample& sample) {
        array<GpuIdentity,MaxGpus> next{};
        const size_t count=min(MaxGpus,sample.gpus.size());
        for(size_t i=0;i<count;i++) {
            const auto& key=sample.gpus[i].identity;
            if(!key.valid())continue;
            bool unique=true;
            for(size_t j=0;j<count;j++)
                if(i!=j&&(sample.gpus[j].identity.luid==key.luid||
                    (key.uuid[0]&&key.uuid==sample.gpus[j].identity.uuid))){unique=false;break;}
            if(unique)next[i]=key;
        }
        const bool changed=next!=identities;
        if(changed) {
            const auto old=st;
            const auto oldCards=knownCards;
            knownCards=next;
            st={};
            for(size_t i=0;i<count;i++)if(next[i].valid()) {
                for(size_t j=0;j<MaxGpus;j++)if(next[i].sameCardForCooldown(oldCards[j])) {
                    knownCards[i].retainEvidence(oldCards[j]);
                    // 拓扑变化中只迁移同一卡的用户取消决定和提醒/重试冷却。
                    st[i].cancelUntilMs=old[j].cancelUntilMs;
                    st[i].retryShutdownAfterMs=old[j].retryShutdownAfterMs;
                    st[i].lastRiskNotifyMs=old[j].lastRiskNotifyMs;
                    st[i].lastCritNotifyMs=old[j].lastCritNotifyMs;
                    break;
                }
            }
            identities=next;
        }
        for(size_t i=0;i<MaxGpus;i++)if(!identities[i].valid())st[i]={};
        return changed;
    }

    void resetTiming(int gpuIndex) {
        if(gpuIndex<0||size_t(gpuIndex)>=MaxGpus)return;
        auto& s=st[gpuIndex];
        s.riskStartMs=0;s.riskClearStartMs=0;s.riskLatched=false;
        s.critStartMs=0;s.nativeCritStartMs=0;s.shutdownDeadline=0;s.shutdownSubmitted=false;
    }

    void resetAllTimings() {
        for(int i=0;i<int(MaxGpus);i++)resetTiming(i);
    }

    // H03：关闭自动关机开关时立刻清空所有待执行倒计时
    void clearAllShutdowns() {
        for(auto& s:st){s.shutdownDeadline=0;s.shutdownSubmitted=false;}
    }

    // H07：关机请求失败后，恢复已提交标志并施以 15 秒受控冷却重试，避免既永久锁死又无限刷屏
    void onShutdownFailed(ULONGLONG nowMs) {
        for(auto& s:st) {
            if(s.shutdownSubmitted) {
                s.shutdownSubmitted=false;
                s.shutdownDeadline=0;
                s.retryShutdownAfterMs=nowMs+15000ull;
            }
        }
    }

    // H01：多卡同时进入倒计时时，点击「取消关机」一次性取消全部活跃倒计时，避免其他卡继续真实关机！
    void cancelAllShutdowns(ULONGLONG nowMs) {
        for(auto& s:st) {
            if(s.shutdownDeadline||s.critStartMs) {
                s.shutdownDeadline=0;
                s.shutdownSubmitted=false;
                s.cancelUntilMs=nowMs+300000ull; // 手动取消后 5 分钟内不再自动重启倒计时
            }
        }
    }

    bool hasActiveShutdown() const {
        for(const auto& s:st)if(s.shutdownDeadline)return true;
        return false;
    }

    // H04：独立判断任意卡当前是否处于真实高危状态（不依赖 autoShutdown 开关）
    bool hasActiveCritical() const {
        for(const auto& s:st)if(s.critStartMs)return true;
        return false;
    }

    Event evaluate(int gpuIndex,const PinPower& p,const PinConfig& cfg,ULONGLONG nowMs,bool gap=false,int intervalMs=500) {
        Event ev{};
        if(gpuIndex<0||size_t(gpuIndex)>=MaxGpus)return ev;
        auto& s=st[gpuIndex];
        // H02：采样中断（锁屏/休眠/I2C 连续失败/时间跳变）立即清空未完成的连续超限计时与过期倒计时，恢复后必须重新连续确认！
        const ULONGLONG maxGapMs=ULONGLONG(max(intervalMs*3,5000));
        if(gap||!p.available||(s.lastSampleMs&&nowMs>s.lastSampleMs+maxGapMs)||nowMs<s.lastSampleMs) {
            resetTiming(gpuIndex);
            s.lastSampleMs=p.available?nowMs:0;
            if(!p.available)return ev;
        }
        const PinEval pe=p.evaluate(cfg);
        if(!pe.valid) {
            resetTiming(gpuIndex);
            s.lastSampleMs=0;
            return ev;
        }
        s.lastSampleMs=nowMs;
        if(!cfg.autoShutdown){s.shutdownDeadline=0;s.shutdownSubmitted=false;}

        const bool isCrit=(pe.level==PinLevel::Critical);
        const bool isRisk=(pe.level==PinLevel::Risk);
        const bool isBelowReset=(pe.maxAmps<cfg.riskResetAmps)&&!pe.openCircuit;
        s.worstPin=pe.worstPin>=0?pe.worstPin:0;
        s.worstAmps=pe.worstAmps;

        // 1. 第四档（深红黑，极大风险）：安全绝对优先，无防骚扰冷却！
        if(isCrit) {
            if(!s.critStartMs)s.critStartMs=nowMs;
            if(nowMs-s.critStartMs>=ULONGLONG(cfg.criticalHoldSec)*1000ull) {
                if(!s.lastCritNotifyMs||nowMs-s.lastCritNotifyMs>=ULONGLONG(cfg.criticalRepeatSec)*1000ull) {
                    s.lastCritNotifyMs=nowMs;
                    ev.critNotify=true;ev.gpuIndex=gpuIndex;ev.pinIndex=s.worstPin;ev.amps=pe.maxAmps;
                }
            }
            // H02 + H06：为原生可信保护单独维护连续计时！一旦切到非原生回退读数立刻清零旧倒计时，恢复原生后重新连续确认！
            if(p.trustedNative) {
                if(!s.nativeCritStartMs)s.nativeCritStartMs=nowMs;
                if(cfg.autoShutdown&&nowMs-s.nativeCritStartMs>=ULONGLONG(cfg.criticalHoldSec)*1000ull&&
                   nowMs>=s.cancelUntilMs&&nowMs>=s.retryShutdownAfterMs&&!s.shutdownSubmitted) {
                    if(!s.shutdownDeadline) {
                        s.shutdownDeadline=nowMs+ULONGLONG(cfg.shutdownDelaySec)*1000ull;
                        ev.startShutdown=true;ev.gpuIndex=gpuIndex;ev.pinIndex=s.worstPin;ev.amps=pe.maxAmps;
                    } else if(nowMs>=s.shutdownDeadline) {
                        s.shutdownSubmitted=true;
                        s.shutdownDeadline=0;
                        ev.executeShutdown=true;ev.gpuIndex=gpuIndex;ev.pinIndex=s.worstPin;ev.amps=pe.maxAmps;
                    }
                }
            } else {
                s.nativeCritStartMs=0;
                s.shutdownDeadline=0;
                s.shutdownSubmitted=false;
            }
        } else {
            s.critStartMs=0;
            s.nativeCritStartMs=0;
            s.shutdownDeadline=0;
            s.shutdownSubmitted=false;
        }

        // 2. 第三档（红色，已有风险）：连续超线防抖 + 迟滞回差 + 15 分钟防骚扰冷却！
        if(isRisk) {
            s.riskClearStartMs=0;
            if(!s.riskStartMs)s.riskStartMs=nowMs;
            if(nowMs-s.riskStartMs>=ULONGLONG(cfg.riskHoldSec)*1000ull) {
                s.riskLatched=true;
                if(!s.lastRiskNotifyMs||nowMs-s.lastRiskNotifyMs>=ULONGLONG(cfg.riskCooldownSec)*1000ull) {
                    s.lastRiskNotifyMs=nowMs;
                    ev.riskNotify=true;ev.gpuIndex=gpuIndex;ev.pinIndex=s.worstPin;
                    ev.amps=pe.worstAmps;
                    ev.openCircuit=pe.openCircuit;
                    ev.overCurrent=(pe.maxAmps>=cfg.riskAmps);
                }
            }
        } else if(isBelowReset) {
            if(s.riskStartMs||s.riskLatched) {
                if(!s.riskClearStartMs)s.riskClearStartMs=nowMs;
                if(nowMs-s.riskClearStartMs>=5000ull) {
                    s.riskStartMs=0;s.riskLatched=false;s.riskClearStartMs=0;
                }
            }
        }
        return ev;
    }
};

// 纯内存合成 16-bit 44.1kHz WAV，通过系统默认音频设备播放（不依赖系统 Beep 驱动或外部音频文件）
static vector<BYTE> buildAlertWav(bool critical) {
    constexpr uint32_t rate=44100;
    const double totalSec=critical?0.92:0.48;
    const uint32_t samples=uint32_t(rate*totalSec);
    vector<BYTE> buf(44+samples*2,0);
    auto wr32=[&](size_t off,uint32_t val){memcpy(buf.data()+off,&val,4);};
    auto wr16=[&](size_t off,uint16_t val){memcpy(buf.data()+off,&val,2);};
    memcpy(buf.data(),"RIFF",4);wr32(4,36+samples*2);memcpy(buf.data()+8,"WAVEfmt ",8);
    wr32(16,16);wr16(20,1);wr16(22,1);wr32(24,rate);wr32(28,rate*2);wr16(32,2);wr16(34,16);
    memcpy(buf.data()+36,"data",4);wr32(40,samples*2);
    int16_t* pcm=reinterpret_cast<int16_t*>(buf.data()+44);
    constexpr double tau=6.283185307179586;
    constexpr double halfPi=1.5707963267948966;
    for(uint32_t i=0;i<samples;i++) {
        double t=double(i)/rate;
        double y=0.0;
        if(!critical) {
            // L04：修正为半正弦起音 sin(π/2 * ramp) + 平滑指数衰减，全段清澈柔和绝不静音！
            if(t<0.17) {
                double u=t/0.17;
                double attack=sin(halfPi*min(1.0,u/0.10));
                double env=attack*exp(-3.4*u);
                y=0.45*env*sin(tau*784.0*t);
            } else if(t>=0.20&&t<0.46) {
                double lt=t-0.20, u=lt/0.26;
                double attack=sin(halfPi*min(1.0,u/0.08));
                double env=attack*exp(-2.8*u);
                y=0.48*env*(0.85*sin(tau*1046.5*lt)+0.15*sin(tau*2093.0*lt));
            }
        } else {
            // 深红黑高危档：尖锐刺耳 4 连交错急鸣（2600Hz / 3400Hz 含奇次谐波，穿透力强）
            int pulse=int(t/0.22);
            double lt=t-pulse*0.22;
            if(pulse<4&&lt<0.165) {
                double f=(pulse%2==0)?2600.0:3400.0;
                double env=(lt<0.006)?(lt/0.006):(lt>0.155?(0.165-lt)/0.010:1.0);
                double raw=0.68*sin(tau*f*lt)+0.24*sin(tau*f*3.0*lt)+0.10*sin(tau*f*5.0*lt);
                y=0.68*env*std::clamp(raw,-1.0,1.0);
            }
        }
        pcm[i]=int16_t(std::clamp(y,-1.0,1.0)*32000.0);
    }
    return buf;
}

void playAlertSound(bool critical) {
    static const vector<BYTE> wavSoft=buildAlertWav(false);
    static const vector<BYTE> wavCrit=buildAlertWav(true);
    const auto& wav=critical?wavCrit:wavSoft;
    PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()),nullptr,SND_MEMORY|SND_ASYNC|SND_NODEFAULT);
}

#ifdef SCOPE_VERIFY
bool triggerSystemPowerOff(const std::function<bool()>&) { return false; }
#else
bool triggerSystemPowerOff(const std::function<bool()>& authorized) {
    HANDLE tok=nullptr;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY,&tok)) {
        TOKEN_PRIVILEGES tp{};
        if(LookupPrivilegeValueW(nullptr,SE_SHUTDOWN_NAME,&tp.Privileges[0].Luid)) {
            tp.PrivilegeCount=1;
            tp.Privileges[0].Attributes=SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(tok,FALSE,&tp,0,nullptr,nullptr);
        }
        CloseHandle(tok);
    }
    return authorized()&&ExitWindowsEx(EWX_POWEROFF|EWX_FORCEIFHUNG,
                                     SHTDN_REASON_MAJOR_HARDWARE|SHTDN_REASON_MINOR_POWER_SUPPLY)!=0;
}
#endif

RECT workArea(HMONITOR monitor) {
    MONITORINFO m{sizeof(m)};
    if(GetMonitorInfoW(monitor,&m))return m.rcWork;
    RECT r{};SystemParametersInfoW(SPI_GETWORKAREA,0,&r,0);return r;
}

struct Feed {
    static constexpr size_t HistoryLimit=256;
    struct Packet {
        Hardware hardware;
        std::deque<Sample> samples;
        vector<AppMem> apps;
        int processes=0;
    };
    HWND window=nullptr;
    HANDLE quit=CreateEventW(nullptr,TRUE,FALSE,nullptr),changed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE throttleDone=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::atomic<bool> apps{false},counters{false},pause{false},minimal{false};
    std::atomic<SensorMode> profile{SensorMode::Full};
    std::atomic<ULONGLONG> deadline{0};
    std::atomic<int> intervalMs{View::DefaultIntervalMs};
    std::atomic<uint32_t> gpuMask{1u};
    std::atomic<uint32_t> vramMask{0u};
    struct PowerRequest {
        uint64_t generation=0,epoch=0,at=0;
        int plan=500;
        GpuIdentity target{};
        PinConfig config{};
    };
    // 仅由采样线程读写，避免 UI 尚未消费安全帧时执行上一帧的降功耗请求。
    std::atomic<double> criticalLimit{PinConfig{}.criticalAmps};
    struct PinSnapshot {
        uint64_t generation=0,at=0;
        double limit=0;
        array<ULONGLONG,MaxGpus> criticalSince{};
        bool gap=false;
        array<PinPower,MaxGpus> pins{};
    } recentPins;
    std::mutex requestMtx;
    array<PowerRequest,MaxGpus> requests{};
    std::atomic<uint64_t> activeReader{0},cancelSerial{0};
    std::atomic<uint32_t> throttleMask{0u}, throttleOkMask{0u};
    std::atomic<uint64_t> epoch{1ull};
    std::atomic<Packet*> latest{nullptr};
    // 单生产者。奇数标记消息包正在合并，此时 nullptr 不能表示无新数据。
    std::atomic<uint64_t> publishRevision{0};
#ifdef SCOPE_VERIFY
    std::function<void()> onMerging;
#endif
    bool hasUnconsumedSamples() const {
        const auto rev=publishRevision.load();
        return (rev&1)||latest.load()!=nullptr||rev!=publishRevision.load();
    }
    int protectionInterval(int plan) const {
        int current=intervalMs.load();
        if(counters.load()&&GetTickCount64()<deadline.load())current=min(current,1000);
        return min(plan,current);
    }
    ULONGLONG maxAge(int plan) const {
        return ULONGLONG(max(5000,protectionInterval(plan)*3));
    }
    std::atomic<bool> notified{false};
    std::atomic<bool> handoffPark{false};
    std::atomic<bool> handoffCommitted{false};
    HANDLE parkedEv=CreateEventW(nullptr,TRUE,TRUE,nullptr);
    HANDLE unparkEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    struct TestHook {
        HANDLE enteredEv=nullptr;
        HANDLE releaseEv=nullptr;
        HANDLE doneEv=nullptr;
        HANDLE postDoneEv=nullptr;
        std::atomic<uint64_t> started{0},completed{0};
        bool blockOnClose=false;
        bool injectThrow=false;
        std::function<void(Sample&)> postSampleMutator;
        explicit TestHook(bool onClose=false,bool doThrow=false) : blockOnClose(onClose), injectThrow(doThrow) {
            enteredEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            releaseEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            doneEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            postDoneEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        }
        ~TestHook() {
            if(enteredEv)CloseHandle(enteredEv);
            if(releaseEv)CloseHandle(releaseEv);
            if(doneEv)CloseHandle(doneEv);
            if(postDoneEv)CloseHandle(postDoneEv);
        }
        TestHook(const TestHook&)=delete;
        TestHook& operator=(const TestHook&)=delete;
    };
    std::mutex testHookMtx;
    std::shared_ptr<TestHook> testHook;
    uint64_t hookRevision=0;
    std::atomic<uint64_t> publishedWithoutHook{0};
    std::atomic<uint64_t> publishedCount{0ull};
    std::atomic<uint64_t> readerCreateCount{0ull};
    std::atomic<bool> threadExited{false};
    std::thread thread;
    uint64_t setTestHook(std::shared_ptr<TestHook> hk) {
        std::lock_guard<std::mutex> lk(testHookMtx);
        testHook=std::move(hk);
        return ++hookRevision;
    }
    std::shared_ptr<TestHook> getTestHook(uint64_t* revision=nullptr) {
        std::lock_guard<std::mutex> lk(testHookMtx);
        if(revision)*revision=hookRevision;
        return testHook;
    }
    // P0-H：不可逆提交交接后永久锁死停泊态并置位 quit，禁止任何后续消息解除停泊或重建 Reader！
    void commitHandoffStop() {
        handoffCommitted.store(true);
        handoffPark.store(true);
        if(quit)SetEvent(quit);
    }
    // P0-02/P0-H：权限交接前有界等待硬件采集线程销毁 Reader（释放 NVAPI/NVML/PDH/CUPTI 驱动资源）并停泊至零阻塞安全点；
    // 若已提交交接直接拒接绝不解泊；若已在停泊态直接返回 true 绝不误清 parkedEv！
    bool prepareForHandoff(DWORD waitMs=400) {
        if(handoffCommitted.load())return false;
        if(!thread.joinable()||threadExited.load()) {
            handoffPark.store(true);
            return true;
        }
        if(handoffPark.load()&&WaitForSingleObject(parkedEv,0)==WAIT_OBJECT_0)return true;
        ResetEvent(unparkEv);
        ResetEvent(parkedEv);
        handoffPark.store(true);
        SetEvent(changed);
        if(WaitForSingleObject(parkedEv,waitMs)==WAIT_OBJECT_0)return true;
        if(!handoffCommitted.load()) {
            handoffPark.store(false);
            SetEvent(unparkEv);
            SetEvent(changed);
        }
        return false;
    }
    void cancelHandoffHold() {
        if(handoffCommitted.load())return;
        handoffPark.store(false);
        if(unparkEv)SetEvent(unparkEv);
        if(changed)SetEvent(changed);
    }
    // P1-A：采集线程异常退出后的一键恢复重启入口（绝不在已提交交接态下重启，且必先清空上一代残留降功耗掩码！）
    void clearPendingThrottle() {
        std::lock_guard<std::mutex> lock(requestMtx);
        ++cancelSerial;
        requests={};
        throttleMask.store(0u);
        throttleOkMask.store(0u);
        if(throttleDone)SetEvent(throttleDone);
    }
    void retireReader() {
        activeReader.store(0);
        clearPendingThrottle();
    }
    void restart(HWND hwnd) {
        if(handoffCommitted.load())return;
        clearPendingThrottle();
        if(quit)SetEvent(quit);
        if(unparkEv)SetEvent(unparkEv);
        if(thread.joinable())thread.join();
        delete latest.exchange(nullptr);
        clearPendingThrottle();
        notified.store(false);
        handoffPark.store(false);
        threadExited.store(false);
        epoch.fetch_add(1ull);
        if(quit)ResetEvent(quit);
        if(changed)ResetEvent(changed);
        if(unparkEv)ResetEvent(unparkEv);
        if(parkedEv)ResetEvent(parkedEv);
        start(hwnd);
    }
    void invalidateInFlight() {
        epoch.fetch_add(1ull);
        delete latest.exchange(nullptr);
    }
    bool canControl(uint64_t generation) const {
        return generation&&generation==activeReader.load()&&!handoffPark.load()&&
               !handoffCommitted.load()&&!pause.load()&&!threadExited.load();
    }
    static bool nativeCritical(const PinPower& pins,const PinConfig& config) {
        return config.autoShutdown&&pins.available&&pins.trustedNative&&
               pins.classify(config)==PinLevel::Critical;
    }
    bool requestThrottleMask(uint32_t mask,const Sample& sample,const PinConfig& config) {
        std::lock_guard<std::mutex> lock(requestMtx);
        if(!mask||!canControl(sample.readerGeneration)||sample.epoch!=epoch.load())return false;
        uint32_t accepted=0;
        for(size_t i=0;i<MaxGpus&&i<sample.gpus.size();i++) {
            if(!(mask&(1u<<i))||!sample.gpus[i].identity.controlReady()||
               !nativeCritical(sample.gpus[i].pins,config))continue;
            requests[i]={sample.readerGeneration,sample.epoch,sample.ms,
                         protectionInterval(sample.intervalMs),sample.gpus[i].identity,config};
            accepted|=1u<<i;
        }
        if(!accepted)return false;
        ResetEvent(throttleDone);
        throttleOkMask.store(0u);
        throttleMask.fetch_or(accepted);
        SetEvent(changed);
        return true;
    }
    template<class Source> void runPendingThrottle(Source& reader,uint64_t generation) {
        if(!throttleMask.load())return;
        array<PowerRequest,MaxGpus> batch{};
        uint64_t serial;
        uint32_t mask;
        {
            std::lock_guard<std::mutex> lock(requestMtx);
            mask=throttleMask.exchange(0u);
            if(!mask)return;
            serial=cancelSerial.load();
            batch=requests;
            requests={};
        }
        // 驱动调用不持有 UI 所需的锁。每个设备独立核验时效、代次和物理身份。
        uint32_t ok=0;
        const auto& cards=reader.hardware().gpus;
        for(size_t i=0;i<MaxGpus&&i<cards.size();i++) {
            const auto& q=batch[i];
            if(!(mask&(1u<<i)))continue;
            const auto authorized=[&,i]() {
                const auto now=GetTickCount64();
                return q.generation==generation&&canControl(generation)&&q.epoch==epoch.load()&&
                       q.at&&now>=q.at&&now-q.at<=maxAge(q.plan)&&q.target.controlReady()&&
                       q.target==cards[i].identity()&&recentPins.generation==generation&&
                       recentPins.at>=q.at&&recentPins.criticalSince[i]&&recentPins.criticalSince[i]<=q.at&&
                       recentPins.limit==q.config.criticalAmps&&nativeCritical(recentPins.pins[i],q.config)&&
                       serial==cancelSerial.load();
            };
            if(authorized()&&reader.throttleGpuPower(int(i),q.target,generation,authorized))ok|=(1u<<i);
        }
        std::lock_guard<std::mutex> lock(requestMtx);
        if(serial==cancelSerial.load()&&!throttleMask.load()) {
            throttleOkMask.store(ok);
            SetEvent(throttleDone);
        }
    }
    void rememberPins(const Sample& sample) {
        PinConfig cfg;
        cfg.criticalAmps=criticalLimit.load();
        cfg.autoShutdown=true;
        const bool reset=sample.gap||sample.readerGeneration!=recentPins.generation||
                         recentPins.limit!=cfg.criticalAmps||sample.ms<recentPins.at;
        recentPins.generation=sample.readerGeneration;
        recentPins.at=sample.ms;
        recentPins.limit=cfg.criticalAmps;
        recentPins.gap=sample.gap;
        for(size_t i=0;i<MaxGpus;i++) {
            if(i<sample.gpus.size())recentPins.pins[i]=sample.gpus[i].pins;
            else recentPins.pins[i].available=false;
            auto& start=recentPins.criticalSince[i];
            if(!nativeCritical(recentPins.pins[i],cfg))start=0;
            else if(reset||!start)start=sample.ms;
        }
    }
    void publish(std::unique_ptr<Packet> frame,Sample&& sample) {
        ++publishRevision;
        struct RevisionGuard {
            Feed& feed; bool committed=false;
            ~RevisionGuard(){if(!committed){feed.activeReader.store(0);++feed.publishRevision;}}
        } revision{*this};
        rememberPins(sample);
        std::unique_ptr<Packet> pending(latest.exchange(nullptr));
#ifdef SCOPE_VERIFY
        if(onMerging)onMerging();
#endif
        if(pending)frame->samples.swap(pending->samples);
        if(frame->samples.size()>=HistoryLimit)frame->samples.pop_front();
        frame->samples.emplace_back(std::move(sample));
        latest.store(frame.release());
        ++publishRevision;
        revision.committed=true;
        publishedCount.fetch_add(1ull);
        if(!notified.exchange(true)&&!PostMessageW(window,NewSample,0,0))notified=false;
    }
    struct GpuIdStamp { LUID luid{}; bool astral=false; };
    static vector<GpuIdStamp> extractGpuStamps(const Hardware& hw) {
        vector<GpuIdStamp> out;
        out.reserve(hw.gpus.size());
        for(const auto& g:hw.gpus)out.push_back({g.luid,g.hasAstral16Pin});
        return out;
    }
    // P0-1B：双空 GPU 集合视为拓扑未变（避免无 GPU 时每帧设 gap=true 打断 CPU/内存历史曲线）；
    // 任一数量增减、顺序互换、LUID 或 16Pin 能力改变均返回 false 触发拓扑失效！
    static bool sameGpuStamps(const vector<GpuIdStamp>& a,const vector<GpuIdStamp>& b) {
        if(a.size()!=b.size())return false;
        for(size_t i=0;i<a.size();i++) {
            if(a[i].luid.LowPart!=b[i].luid.LowPart||a[i].luid.HighPart!=b[i].luid.HighPart||a[i].astral!=b[i].astral)
                return false;
        }
        return true;
    }
    static void stampCadence(Sample& sample,ULONGLONG previous,int previousStep,int cadence,bool gap) {
        gap=gap||!previous||sample.ms<previous;
        const ULONGLONG elapsed=gap?0:sample.ms-previous;
        sample.actualElapsedMs=gap?cadence:int(std::clamp<ULONGLONG>(elapsed,100ull,60000ull));
        sample.gap=gap||elapsed>ULONGLONG(max(cadence*3,4000));
        sample.intervalMs=sample.gap?cadence:min(cadence,previousStep);
    }
    void start(HWND hwnd) {
        window=hwnd;
        threadExited.store(false);
        ResetEvent(parkedEv);
        thread=std::thread([this](){
            struct ExitParkGuard {
                HANDLE ev;
                std::atomic<bool>* exited;
                ~ExitParkGuard(){
                    if(exited)exited->store(true);
                    if(ev)SetEvent(ev);
                }
            } exitPark{parkedEv,&threadExited};
            uint64_t generation=0;
            auto makeReader=[&]() {
                generation=readerCreateCount.fetch_add(1ull)+1;
                return std::make_unique<Reader>();
            };
            auto runHook=[](const std::shared_ptr<TestHook>& hk,bool onClose) {
                if(!hk||hk->blockOnClose!=onClose)return;
                struct DoneGuard {
                    HANDLE ev;
                    ~DoneGuard(){if(ev)SetEvent(ev);}
                } dg{hk->doneEv};
                if(hk->enteredEv)SetEvent(hk->enteredEv);
                if(hk->injectThrow)throw std::runtime_error("verify injected feed failure");
                if(hk->releaseEv)WaitForSingleObject(hk->releaseEv,3000);
            };
            try {
                SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                std::unique_ptr<Reader> reader=makeReader();
                HANDLE events[]={quit,changed};
                HANDLE parkWaits[]={quit,unparkEv};
                ULONGLONG next=GetTickCount64();
                ULONGLONG lastPublishedMs=0;
                vector<GpuIdStamp> lastStamps;
                bool hasLastStamps=false;
                int previousStep=intervalMs.load();
                bool gap=true;
                SensorMode lastMode=SensorMode::Windows;
                while(WaitForSingleObject(quit,0)!=WAIT_OBJECT_0&&!handoffCommitted.load()) {
                    if(handoffPark.load()) {
                        if(reader) {
                            retireReader();
                            runHook(getTestHook(),true);
                            reader.reset(); // P0-H：提交交接前彻底关闭全部 NVAPI/NVML/PDH/CUPTI 句柄！
                        }
                        while(handoffPark.load()&&!handoffCommitted.load()&&WaitForSingleObject(quit,0)!=WAIT_OBJECT_0) {
                            SetEvent(parkedEv);
                            DWORD pr=WaitForMultipleObjects(2,parkWaits,FALSE,INFINITE);
                            if(pr==WAIT_OBJECT_0||pr==WAIT_FAILED)break;
                            if(pr==WAIT_OBJECT_0+1&&handoffPark.load())ResetEvent(unparkEv);
                        }
                        if(handoffCommitted.load()||WaitForSingleObject(quit,0)==WAIT_OBJECT_0)break;
                        ResetEvent(parkedEv);
                        if(!reader)reader=makeReader();
                        // P0-G：短暂交接拒绝回滚不盲目置 gap=true！由下方真实时间间隔与 GPU LUID 身份校验决定连续性，
                        // 既防止 16Pin 有效倒计时被恢复首帧误清，又对真正中断/超限/硬件变更保持严格失效重置！
                        next=GetTickCount64();continue;
                    }
                    if(!reader)reader=makeReader();
                    runPendingThrottle(*reader,generation);
                    if(pause.load()){
                        reader->rest();
                        if(WaitForMultipleObjects(2,events,FALSE,INFINITE)!=WAIT_OBJECT_0+1)break;
                        next=GetTickCount64();gap=true;lastPublishedMs=0;hasLastStamps=false;continue;
                    }
                    auto tick=GetTickCount64();
                    if(tick<next){
                        auto cause=WaitForMultipleObjects(2,events,FALSE,DWORD(next-tick));
                        if(cause==WAIT_OBJECT_0)break;
                        if(cause==WAIT_OBJECT_0+1){
                            if(handoffPark.load()||handoffCommitted.load())continue;
                            runPendingThrottle(*reader,generation);
                            bool high=counters.load()&&GetTickCount64()<deadline.load();
                            auto requested=high?SensorMode::Burst:profile.load();
                            if(requested!=lastMode)reader->endDeep();
                            auto cadence=intervalMs.load();
                            if(high)cadence=min(1000,cadence);
                            next=min(next,GetTickCount64()+ULONGLONG(cadence));
                            continue;
                        }
                    }
                    if(pause.load()||handoffPark.load()||handoffCommitted.load())continue;
                    uint64_t sampleEpoch=epoch.load();
                    bool list=apps.load();
                    bool pm=counters.load()&&GetTickCount64()<deadline.load();
                    auto requested=pm?SensorMode::Burst:profile.load();
                    int cadence=intervalMs.load();
                    if(pm)cadence=min(1000,cadence);
                    auto frame=std::make_unique<Packet>();
                    uint64_t revision=0;
                    auto hk=getTestHook(&revision);
                    runHook(hk,false);
                    auto sample=reader->sample(list,requested,cadence,minimal.load(),gpuMask.load(),vramMask.load());
                    sample.readerGeneration=generation;
                    for(size_t i=0;i<sample.gpus.size()&&i<reader->hardware().gpus.size();i++)
                        sample.gpus[i].identity=reader->hardware().gpus[i].identity();
                    if(hk&&hk->postSampleMutator) {
                        ++hk->started;
                        ResetEvent(hk->postDoneEv);
                        struct PostDone {
                            TestHook& hook;
                            ~PostDone(){ ++hook.completed; SetEvent(hook.postDoneEv); }
                        } pd{*hk};
                        hk->postSampleMutator(sample);
                    }
                    // 仅因暂停或采样代次失效才丢弃；若仅因 handoffPark 刚置位，绝不丢弃已采完成的在途样本！
                    if(pause.load()||epoch.load()!=sampleEpoch){gap=true;lastPublishedMs=0;hasLastStamps=false;continue;}
                    if(!sample.gpus.empty()&&sample.gpus[0].workerStarted)PostMessageW(window,ShowAttribution,0,0);
                    lastMode=requested;
                    sample.epoch=sampleEpoch;
                    const auto curStamps=extractGpuStamps(reader->hardware());
                    stampCadence(sample,lastPublishedMs,previousStep,cadence,
                                 gap||!hasLastStamps||!sameGpuStamps(lastStamps,curStamps));
                    // 仅在本代首个有效样本完成后开放硬件请求。
                    activeReader.store(generation);
                    gap=false;
                    lastPublishedMs=sample.ms;
                    lastStamps=curStamps;
                    hasLastStamps=true;
                    frame->hardware=reader->hardware();
                    frame->processes=reader->processes();
                    if(list)frame->apps=reader->applications();
                    publish(std::move(frame),std::move(sample));
                    if(!hk&&revision)publishedWithoutHook.store(revision);
                    previousStep=cadence;
                    next+=previousStep;
                    auto now=GetTickCount64();
                    if(next<=now||next-now>7000)next=now+previousStep;
                }
            } catch(...) {
                retireReader();
                PostMessageW(window,SamplingFailed,0,0);
                return;
            }
            retireReader();
        });
    }
    size_t pull(Display& dst) {
        notified=false;
        std::unique_ptr<Packet> frame(latest.exchange(nullptr));
        if(!frame)return 0;
        dst.hw=std::move(frame->hardware);
        dst.apps=std::move(frame->apps);
        dst.processes=frame->processes;
        size_t added=frame->samples.size();
        for(auto& sample:frame->samples)dst.series.emplace_back(std::move(sample));
        while(dst.series.size()>HistoryLimit)dst.series.pop_front();
        return min(added,dst.series.size());
    }
    ~Feed(){
        if(quit)SetEvent(quit);
        if(unparkEv)SetEvent(unparkEv);
        if(thread.joinable())thread.join();
        delete latest.exchange(nullptr);
        if(quit)CloseHandle(quit);
        if(changed)CloseHandle(changed);
        if(throttleDone)CloseHandle(throttleDone);
        if(parkedEv)CloseHandle(parkedEv);
        if(unparkEv)CloseHandle(unparkEv);
    }
};

struct Fade {
    ULONGLONG began=0;
    UINT duration=0;
    BYTE from=255,to=255,alpha=255;
    bool active() const {return duration!=0;}
    void start(BYTE a,BYTE b,UINT ms,ULONGLONG now){
        began=now;from=a;to=b;alpha=a;duration=ms;
    }
    void finish(){duration=0;alpha=to;}
    void advance(ULONGLONG now){
        if(!active()||now-began>=duration){finish();return;}
        float t=float(now-began)/duration;
        alpha=BYTE(lround(from+(to-from)*t*t*(3-2*t)));
    }
};

enum class WindowTarget { Visible, Minimized, Closed };

class App {
public:
    HWND hwnd=nullptr;
    View v;
    Display data;
    Canvas surface;
    Options opt;
    NativeOutput output;
    Feed feed;
    ProcessManager procMgr;
    StartupManager startupMgr;
    PinGuard pinGuard;
    bool trayAdded=false;
    bool testing=false,tracking=false,redraw=true,mouseTimer=false,creditTimer=false;
    bool procMenuOpen=false, startupMenuOpen=false, procConfirmOpen=false, anyMenuOpen=false;
    int modalDialogDepth=0;
    bool marqueeTimer=false, opPollTimer=false, procDragPending=false, startupDragPending=false;
    bool procMarqueeBatchLatch=false;
    bool hasPendingStartupSnap=false, closeDeferredForOp=false, handoffCommitted=false;
    uint64_t asyncReapByEventCount=0;
    HANDLE asyncOpDoneEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    StartupSnapshot pendingStartupSnap;
    float dragDownX=0.f, dragDownY=0.f, dragStartContentY=0.f;
    int dragStartRowIdx=-1, lastClientX=-1, lastClientY=0;
    std::optional<StartupItem> lastStartupDownItem;
    bool dragCtrl=false, dragShift=false;
    std::unordered_set<wstring> marqueeBaseSel;
    struct ProcActionState {
        std::atomic<bool> alive{true};
        std::atomic<bool> busy{false};
        std::atomic<bool> done{false};
        std::atomic<bool> explorerRestarting{false};
        std::atomic<HANDLE> doneEv{nullptr};
        std::mutex mtx;
        uint64_t nextGen=1;
        uint64_t activeGen=0;
        bool lastWasRestart=false;
        bool lastRestartSucceeded=false;
        wstring banner;
    };
    std::shared_ptr<ProcActionState> procAct=std::make_shared<ProcActionState>();
    std::thread procActionThread;
    Fade windowFade,creditFade;
    WindowTarget target=WindowTarget::Visible;
    bool frameTimer=false,temporaryLayer=false,wasMinimized=false;
    bool pendingCredit=false,holdCredit=false;
#ifdef SCOPE_VERIFY
    int testOpens=0;
    wstring testTarget;
#endif
    int down=None,wheel=0;
    UINT64 bannerUntil=0;
    bool resizingBottom=false;
    int dragStartY=0, dragStartH=0, dragMinH=0, dragMaxH=0, dragW=0;
    int drillMode=0; // 0=关闭, 1=黄(8.5A), 2=红(9.8A), 3=深红黑高危(13.2A, 绝不关机)
    ULONGLONG drillUntil=0, drillShutdownEnd=0;
    std::atomic<bool> shutdownInFlight{false};
    std::atomic<uint64_t> shutdownToken{0ull};
    HANDLE shutdownCancelEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    ULONGLONG shutdownSubmittedAtMs=0, shutdownArmedAtMs=0, shutdownArmedSampleMs=0;
    int shutdownArmedPlanIntervalMs=500;
    uint64_t shutdownArmedEpoch=0;
    uint32_t shutdownArmedMask=0u;
    uint64_t shutdownReader=0,deferredShutdownToken=0;
    array<GpuIdentity,MaxGpus> shutdownTargets{};
    bool powerOffRequested=false;
    struct MaintResult {
        wstring op;
        bool ok=false, cancelled=false, handoffTriggered=false, silent=false;
        startup::TaskStatus latestStatus{};
        bool hasStatus=false;
    };
    struct MaintShared {
        std::atomic<bool> alive{true};
        std::atomic<bool> busy{false};
        std::atomic<bool> inUac{false};
        HANDLE cancelEv=nullptr;
        std::mutex mtx;
        MaintResult res;
        startup::TaskStatus cachedStatus{};
        bool cachedStatusValid=false;
        ULONGLONG cachedStatusAt=0;
        MaintShared(){cancelEv=CreateEventW(nullptr,TRUE,FALSE,nullptr);}
        ~MaintShared(){if(cancelEv)CloseHandle(cancelEv);}
    };
    std::shared_ptr<MaintShared> maint=std::make_shared<MaintShared>();
    bool showedMismatchHint=false;
    wstring shutdownDraftLog, pendingShutdownLog;
    std::thread shutdownThread;
    explicit App(bool test=false):opt(!test),procMgr(test),testing(test){
        opt.load(v);
        v.elevated=startup::isElevated();
        startupMgr.setActionDoneEvent(asyncOpDoneEv);
        procAct->doneEv.store(asyncOpDoneEv);
        applyTheme();
    }
    void applyTheme() {
        bool dark=(v.themeMode==ThemeMode::Dark)||(v.themeMode==ThemeMode::Auto&&systemUsesDarkTheme());
        v.darkTheme=dark;
        surface.setDark(dark);
        if(hwnd) {
            BOOL dm=dark?TRUE:FALSE;
            DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dm,sizeof(dm));
        }
        redraw=true;
    }
    ~App(){
        procMgr.setActive(false,nullptr,0);
        procAct->alive.store(false);
        procAct->doneEv.store(nullptr);
        startupMgr.setActionDoneEvent(nullptr);
        if(procActionThread.joinable())procActionThread.join();
        abortPendingShutdown(true);
        maint->alive.store(false);
        if(maint->cancelEv)SetEvent(maint->cancelEv);
        if(shutdownThread.joinable())shutdownThread.join();
        if(shutdownCancelEv)CloseHandle(shutdownCancelEv);
        if(asyncOpDoneEv)CloseHandle(asyncOpDoneEv);
    }
    static bool isPidAlive(DWORD pid) {
        if(!pid||pid==GetCurrentProcessId())return false;
        HANDLE h=OpenProcess(SYNCHRONIZE,FALSE,pid);
        if(!h)return false;
        bool alive=(WaitForSingleObject(h,0)==WAIT_TIMEOUT);
        CloseHandle(h);
        return alive;
    }
    void startMaintenanceAsync(const wstring& op,bool triggerElevatedAfter,bool silent=false) {
        if(testing||!hwnd)return;
        if(triggerElevatedAfter&&(pinGuard.hasActiveShutdown()||shutdownInFlight.load()||ProcessManager::hasPendingShellRecovery())) {
            if(!silent){
                notify(ProcessManager::hasPendingShellRecovery()
                       ? L"桌面外壳正待恢复，请先点击「恢复桌面外壳」后再切换权限"
                       : L"当前存在 16Pin 高危保护倒计时，暂不允许重启切换权限");
                refresh();
            }
            return;
        }
        if(maint->busy.exchange(true)) {
            if(!silent){notify(L"正在等待前一项权限设置完成，请稍候…");refresh();}
            return;
        }
        if(maint->cancelEv)ResetEvent(maint->cancelEv);
        HWND targetHwnd=hwnd;
        wstring self=exePath();
        bool alreadyElevated=v.elevated;
        auto shared=maint;
        if(!silent) {
            notify(op==L"restart-elevated"?L"正在申请管理员权限重启…":L"正在等待授权并应用启动设置…");
            refresh();
        }
        std::thread([shared,targetHwnd,op,self,triggerElevatedAfter,alreadyElevated,silent](){
            MaintResult res{};res.op=op;res.silent=silent;
            HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            try {
                if(op==L"refresh-status") {
                    res.latestStatus=startup::queryStatus(self);
                    res.hasStatus=true;
                    res.ok=true;
                } else if(op==L"restart-elevated") {
                    wstring dir=std::filesystem::path(self).parent_path().wstring();
                    SHELLEXECUTEINFOW sei{};
                    sei.cbSize=sizeof(sei);
                    sei.lpVerb=L"runas";
                    sei.lpFile=self.c_str();
                    sei.lpParameters=L"--elevated-launch --replace-existing";
                    sei.lpDirectory=dir.c_str();
                    sei.nShow=SW_SHOWNORMAL;
                    if(ShellExecuteExW(&sei)) {
                        res.ok=true;res.handoffTriggered=true;
                    } else if(GetLastError()==ERROR_CANCELLED) {
                        res.cancelled=true;
                    }
                } else {
                    wstring actualOp=op;
                    bool wantElevate=triggerElevatedAfter;
                    if(op==L"toggle-autostart"||op==L"toggle-elevlaunch"||op==L"sync-managed") {
                        auto cur=startup::queryStatus(self);
                        if(op==L"toggle-autostart")actualOp=cur.autoStartEnabled?L"autostart-off":L"autostart-on";
                        else if(op==L"toggle-elevlaunch"){
                            bool en=!cur.elevLaunchEnabled;
                            actualOp=en?L"elevlaunch-on":L"elevlaunch-off";
                            wantElevate=en;
                        } else if(op==L"sync-managed") {
                            wantElevate=!alreadyElevated&&cur.elevLaunchEnabled;
                        }
                    }
                    res.op=actualOp;
                    shared->inUac.store(true);
                    res.ok=startup::invokeMaintenanceWithUac(nullptr,actualOp,self,res.cancelled,shared->cancelEv);
                    shared->inUac.store(false);
                    if(shared->alive.load()&&(!shared->cancelEv||WaitForSingleObject(shared->cancelEv,0)!=WAIT_OBJECT_0)) {
                        res.latestStatus=startup::queryStatus(self);
                        res.hasStatus=true;
                        if(res.ok&&wantElevate&&!alreadyElevated&&res.latestStatus.elevLaunchEnabled&&res.latestStatus.matchesManagedBinary) {
                            res.handoffTriggered=startup::triggerElevatedLaunchTask(self);
                        }
                    }
                }
            } catch(...) {
                shared->inUac.store(false);
                res.ok=false;
            }
            if(SUCCEEDED(hr))CoUninitialize();
            {
                std::lock_guard<std::mutex> lk(shared->mtx);
                shared->res=std::move(res);
                if(shared->res.hasStatus) {
                    shared->cachedStatus=shared->res.latestStatus;
                    shared->cachedStatusValid=true;
                    shared->cachedStatusAt=GetTickCount64();
                }
            }
            shared->busy.store(false);
            if(shared->alive.load())PostMessageW(targetHwnd,MaintenanceDone,0,0);
        }).detach();
    }
    void abortPendingShutdown(bool clearLog) {
        shutdownToken.fetch_add(1ull);
        if(shutdownCancelEv)SetEvent(shutdownCancelEv);
        feed.clearPendingThrottle(); // P1-1：撤销关机时立即清空 Feed 待降功耗掩码，绝不遗留到下一代执行！
        shutdownInFlight.store(false);
        powerOffRequested=false;
        shutdownArmedAtMs=0;
        shutdownArmedSampleMs=0;
        shutdownArmedPlanIntervalMs=500;
        shutdownArmedEpoch=0;
        shutdownArmedMask=0u;
        shutdownReader=0;
        deferredShutdownToken=0;
        shutdownTargets={};
        shutdownDraftLog.clear();
        if(clearLog){shutdownSubmittedAtMs=0;pendingShutdownLog.clear();}
    }
    bool covered=false,screenOff=false,locked=false,live=false;
    HPOWERNOTIFY powerWatch=nullptr;
    bool hidden=false,coverWatch=false;

    bool inBottomGrip(int clientY) const {
        if(!hwnd)return false;
        RECT rc{};GetClientRect(hwnd,&rc);
        return rc.bottom>20&&clientY>=rc.bottom-10&&clientY<=rc.bottom+2;
    }
    // L02：显示拓扑/DPI/工作区变化或最小化前统一结束底边拖拽并释放捕获
    void abortBottomDrag() {
        if(!resizingBottom)return;
        resizingBottom=false;
        if(GetCapture()==hwnd)ReleaseCapture();
        recordPosition();
    }

    void sendBalloon(const wstring& title,const wstring& body,bool critical) {
        if(testing||!hwnd)return;
        if(!trayAdded) {
            NOTIFYICONDATAW add{};add.cbSize=sizeof(add);add.hWnd=hwnd;add.uID=1;
            add.uFlags=NIF_ICON|NIF_TIP;
            add.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101));
            wcscpy_s(add.szTip,L"CornerScope · 16Pin 针脚安全监控");
            if(Shell_NotifyIconW(NIM_ADD,&add)) {
                trayAdded=true;
                add.uVersion=NOTIFYICON_VERSION_4;
                Shell_NotifyIconW(NIM_SETVERSION,&add);
            }
        }
        NOTIFYICONDATAW nid{};nid.cbSize=sizeof(nid);nid.hWnd=hwnd;nid.uID=1;
        nid.uFlags=NIF_INFO|NIF_ICON|NIF_TIP;
        nid.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101));
        wcscpy_s(nid.szTip,L"CornerScope · 16Pin 针脚安全监控");
        wcsncpy_s(nid.szInfoTitle,title.c_str(),_TRUNCATE);
        wcsncpy_s(nid.szInfo,body.c_str(),_TRUNCATE);
        nid.dwInfoFlags=critical?(NIIF_ERROR|NIIF_NOSOUND|NIIF_RESPECT_QUIET_TIME):(NIIF_WARNING|NIIF_NOSOUND);
        if(critical)nid.dwInfoFlags&=~NIIF_RESPECT_QUIET_TIME;
        Shell_NotifyIconW(NIM_MODIFY,&nid);
    }

    void startPinDrill(int mode) {
        int next=std::clamp(mode,0,3);
        if(next&&v.samplingFailed) {
            notify(L"硬件采集已中断，请先重启采集");
            refresh();return;
        }
        // H04：只要当前存在真实高危过流或待执行倒计时（无论自动关机开关是否开启），均严禁启动演习遮蔽真实告警！
        if(next!=0&&(pinGuard.hasActiveCritical()||pinGuard.hasActiveShutdown())) {
            notify(L"当前存在真实高危过流告警，无法启动演习！");
            refresh();return;
        }
        drillMode=next;
        const auto now=GetTickCount64();
        v.pinDrillActive=(drillMode!=0);
        if(!drillMode) {
            drillUntil=0;drillShutdownEnd=0;
            v.drillGpu=-1;v.drillPins={};
            if(!pinGuard.hasActiveShutdown()){v.shutdownDeadline=0;v.shutdownGpu=-1;}
            notify(L"已结束 16Pin 警报演习，恢复真实传感器读数");
            refresh();return;
        }
        drillUntil=now+20000ull;
        drillShutdownEnd=0;
        v.show16Pin=true;
        buildDrillDisplayPins();
        if(drillMode==1) {
            v.shutdownDeadline=0;v.shutdownGpu=-1;
            notify(L"【演习】黄色偏高态 (8.50A)：仅高亮变色，不弹窗也不发声");
        } else if(drillMode==2) {
            v.shutdownDeadline=0;v.shutdownGpu=-1;
            sendBalloon(L"【演习】16Pin 针脚电流风险提醒",
                        L"模拟 Pin 3 持续达 9.80 A（超过 9.2 A 风险线）。实际运行时需连续超线 15 秒触发，且 15 分钟内防骚扰不重复。",false);
            if(!testing)playAlertSound(false);
            notify(L"【演习】红色风险警报 (9.80A)：已发 Windows 通知并播放柔和提示音");
        } else if(drillMode==3) {
            drillShutdownEnd=now+15000ull;
            v.shutdownDeadline=drillShutdownEnd;
            v.shutdownGpu=v.drillGpu;
            v.shutdownPin=2;v.shutdownAmps=13.20;
            if(v.attribution)finishCredit(false);
            sendBalloon(L"【演习·绝不关机】16Pin 针脚高危过流警报！",
                        L"模拟 Pin 3 高达 13.20 A（超过 12.5 A 高危线）。本次为安全演习，绝不会降功耗或关机；可点击面板「取消关机」测试。",true);
            if(!testing)playAlertSound(true);
        }
        refresh();
    }

    // H04：演习只写入独立的显示副本 v.drillPins，绝不篡改真实采样队列 data.series！
    void buildDrillDisplayPins() {
        int gi=v.resolvedGpu(data.hw,0);
        v.drillGpu=gi;
        PinPower p{};
        p.available=true;p.trustedNative=false;
        p.volts={12.08,12.06,12.02,12.07,12.09,12.08};
        if(drillMode==1)p.amps={7.60,7.80,8.50,7.90,7.70,7.60};
        else if(drillMode==2)p.amps={7.90,8.20,9.80,8.10,7.80,7.90};
        else p.amps={8.10,8.30,13.20,8.20,8.00,7.90};
        p.totalAmps=0;p.totalWatts=0;
        for(int i=0;i<int(PinCount);i++){p.totalAmps+=p.amps[i];p.totalWatts+=p.amps[i]*p.volts[i];}
        auto pe=p.evaluate(v.pinCfg);
        p.level=pe.level;p.openCircuit=pe.openCircuit;p.worstPin=pe.worstPin;
        v.drillPins=p;
    }
    void removeTray() {
        if(!trayAdded||!hwnd)return;
        NOTIFYICONDATAW nid{};nid.cbSize=sizeof(nid);nid.hWnd=hwnd;nid.uID=1;
        Shell_NotifyIconW(NIM_DELETE,&nid);trayAdded=false;
    }

    void checkPreviousShutdownLog() {
        if(testing||opt.shutdownLog.empty())return;
        if(GetFileAttributesW(opt.shutdownLog.c_str())==INVALID_FILE_ATTRIBUTES)return;
        auto msg=pin_log::read(opt.shutdownLog);
        if(msg.empty()) {
            notify(L"无法读取上次 16Pin 记录，已保留原文件");
            return;
        }
        int response=showModalBox((L"CornerScope 上次因 16Pin 针脚高危过流请求关机。\n\n"+msg+
            L"\n请停机检查供电连接。确认后，记录会保存在原目录并加上日期和时间。").c_str(),
            L"CornerScope · 16Pin 过流关机记录",MB_OK|MB_ICONWARNING);
        if(response==IDOK&&!pin_log::acknowledge(opt.shutdownLog,msg,response))
            notify(L"未能归档 16Pin 记录，已保留原文件");
    }

    enum class ShutdownDecision { Ignored, Disabled, TimedOut, ExpiredSample, LostTarget, PendingSample, Allowed };
    bool armedStillCritical() const {
        for(size_t i=0;i<MaxGpus;i++) {
            const auto& state=pinGuard.st[i];
            if((shutdownArmedMask&(1u<<i))&&state.shutdownSubmitted&&state.nativeCritStartMs&&
               shutdownTargets[i].controlReady()&&shutdownTargets[i]==pinGuard.identities[i])return true;
        }
        return false;
    }
    ShutdownDecision shutdownDecision(uint64_t token,ULONGLONG now) const {
        if(token!=shutdownToken.load()||!shutdownInFlight.load()||powerOffRequested)
            return ShutdownDecision::Ignored;
        if(!v.pinCfg.autoShutdown||locked||screenOff||v.samplingFailed||feed.pause.load()||
           feed.epoch.load()!=shutdownArmedEpoch)return ShutdownDecision::Disabled;
        if(!shutdownArmedAtMs||now<shutdownArmedAtMs||now-shutdownArmedAtMs>3000ull)
            return ShutdownDecision::TimedOut;
        if(!shutdownArmedSampleMs||now<shutdownArmedSampleMs||
           now-shutdownArmedSampleMs>feed.maxAge(shutdownArmedPlanIntervalMs))
            return ShutdownDecision::ExpiredSample;
        if(!feed.canControl(shutdownReader)||!armedStillCritical())return ShutdownDecision::LostTarget;
        return feed.hasUnconsumedSamples()?ShutdownDecision::PendingSample:ShutdownDecision::Allowed;
    }
#ifdef SCOPE_VERIFY
    ShutdownDecision lastDecision=ShutdownDecision::Ignored;
    ULONGLONG verifyDecisionTime=0;
#endif
    // H02：按时间顺序评估本次拉取的全部新增样本，校验暂停态、采样代次与批末时效，返回最终确认的执行掩码（供单元测试直接断言）
    uint32_t evaluatePinsBatch(size_t count,ULONGLONG nowOverride=0) {
        const ULONGLONG nowMs=nowOverride?nowOverride:GetTickCount64();
        // 若系统关机超过 60 秒仍未关闭进程且未下发 WM_ENDSESSION(FALSE)，认定本次关机已放弃：
        // 同步撤销在途锁并彻底清空待写日志（不留残余日志误记后续独立关机），进入 15 秒受控冷却重试！
        if(shutdownInFlight.load()&&shutdownSubmittedAtMs&&nowMs>shutdownSubmittedAtMs+60000ull) {
            abortPendingShutdown(true);
            pinGuard.onShutdownFailed(nowMs);
        }
        // 暂停态（锁屏/关屏/休眠/暂停采集）立即撤销在途关机线程、使保护计时失效并拒绝提交任何关机
        if(locked||screenOff||feed.pause.load()) {
            abortPendingShutdown(true);
            pinGuard.resetAllTimings();
            if(!v.pinDrillActive){v.shutdownDeadline=0;v.shutdownGpu=-1;}
            return 0u;
        }
        if(!count||data.series.empty())return 0u;
        const auto& latestSample=data.series.back();
        const ULONGLONG maxStaleMs=feed.maxAge(latestSample.intervalMs);
        // 若批末样本来自旧采样代次或相对当前时间已过期，立即撤销在途线程、清空计时并拒绝关机！
        if((latestSample.epoch&&latestSample.epoch!=feed.epoch.load())||
           (nowMs>latestSample.ms+maxStaleMs)) {
            abortPendingShutdown(true);
            pinGuard.resetAllTimings();
            if(!v.pinDrillActive){v.shutdownDeadline=0;v.shutdownGpu=-1;}
            return 0u;
        }
        size_t startIdx=data.series.size()>count?data.series.size()-count:0;
        ULONGLONG earliestDeadline=0;
        int earliestGpu=-1, earliestPin=0;
        double earliestAmps=0;
        bool needCritSound=false, needRiskSound=false, sawRealCritical=false;
        uint32_t execThrottleMask=0;
        array<wstring,MaxGpus> shutdownLines{};

        for(size_t si=startIdx;si<data.series.size();si++) {
            const auto& sample=data.series[si];
            if(sample.epoch&&sample.epoch!=feed.epoch.load())continue;
            const bool changed=pinGuard.bindDevices(sample);
            if(changed||sample.gap) {
                pinGuard.resetAllTimings();
                execThrottleMask=0;
            }
            for(size_t gi=0;gi<sample.gpus.size()&&gi<MaxGpus;gi++) {
                if(!pinGuard.identities[gi].valid())continue;
                const auto& p=sample.gpus[gi].pins;
                auto config=v.pinCfg;
                if(!pinGuard.identities[gi].controlReady())config.autoShutdown=false;
                auto ev=pinGuard.evaluate(int(gi),p,config,sample.ms,sample.gap,sample.intervalMs);
                if(pinGuard.st[gi].critStartMs||ev.critNotify||ev.executeShutdown)sawRealCritical=true;
                if(ev.critNotify) {
                    wstring name=gi<data.hw.gpus.size()?data.hw.gpus[gi].name:L"GPU";
                    wstring body=fmt(L"%s (GPU %zu) 16Pin 第 %d 针高达 %.2f A（超 %.1f A 高危线），随时可能熔毁接口，请立即停载或断电检查！",
                                     name.c_str(),gi,ev.pinIndex+1,ev.amps,v.pinCfg.criticalAmps);
                    const auto pe=p.evaluate(config);
                    if(pe.openCircuit)body+=fmt(L" P%d 仅 %.2f A，疑似虚接。",pe.minPin+1,pe.minAmps);
                    sendBalloon(L"16Pin 针脚高危过流警报！",body,true);
                    needCritSound=true;
                } else if(ev.riskNotify) {
                    wstring name=gi<data.hw.gpus.size()?data.hw.gpus[gi].name:L"GPU";
                    wstring body;
                    if(ev.openCircuit&&ev.overCurrent) {
                        const auto pe=p.evaluate(config);
                        body=fmt(L"%s (GPU %zu) P%d 过流 %.2f A，P%d 仅 %.2f A，疑似虚接。请检查 16Pin 插头。",
                                 name.c_str(),gi,pe.maxPin+1,pe.maxAmps,pe.minPin+1,pe.minAmps);
                    } else if(ev.openCircuit)
                        body=fmt(L"%s (GPU %zu) 高负载下第 %d 针仅 %.2f A，疑似虚接断针，请检查 16Pin 插头（15 分钟内不重复提醒）。",
                                 name.c_str(),gi,ev.pinIndex+1,ev.amps);
                    else
                        body=fmt(L"%s (GPU %zu) 第 %d 针持续超安全线，当前 %.2f A（阈值 %.1f A，15 分钟内不重复提醒）。",
                                 name.c_str(),gi,ev.pinIndex+1,ev.amps,v.pinCfg.riskAmps);
                    sendBalloon(L"16Pin 针脚电流风险提醒",body,false);
                    needRiskSound=true;
                }
                if(ev.executeShutdown) {
                    // 交接停泊时可能补读到期帧。保持原期限，让下一代同卡的
                    // 首个新鲜原生帧重新确认。新卡或失联会在 bindDevices/evaluate 中撤销。
                    if(sample.readerGeneration!=latestSample.readerGeneration||!feed.canControl(sample.readerGeneration)) {
                        auto& state=pinGuard.st[gi];
                        state.shutdownSubmitted=false;
                        state.shutdownDeadline=sample.ms;
                        continue;
                    }
                    execThrottleMask|=(1u<<gi);
                    shutdownLines[gi]=fmt(L"GPU %zu · Pin %d 实测电流：%.2f A（高危阈值 %.1f A）\n",
                                          gi,ev.pinIndex+1,ev.amps,v.pinCfg.criticalAmps);
                }
            }
            // 消失的卡已在 bindDevices 中整体移除，不能在新槽位继承任何状态。
        }
        // H02 / H06：若某张卡在本批后续样本已恢复安全、遇 gap 或切回非原生回退，其 shutdownSubmitted 已被清零，必须撤销该卡关机！
        uint32_t confirmedExecMask=0;
        wstring shutdownDetails;
        for(size_t gi=0;gi<MaxGpus;gi++) {
            if(((execThrottleMask>>gi)&1u)&&pinGuard.st[gi].shutdownSubmitted) {
                confirmedExecMask|=(1u<<gi);
                shutdownDetails+=shutdownLines[gi];
            }
        }
        execThrottleMask=confirmedExecMask;
        // 以全部新样本处理完后的最新真实状态汇总最早倒计时
        for(size_t gi=0;gi<MaxGpus;gi++) {
            if(pinGuard.st[gi].shutdownDeadline) {
                if(!earliestDeadline||pinGuard.st[gi].shutdownDeadline<earliestDeadline) {
                    earliestDeadline=pinGuard.st[gi].shutdownDeadline;
                    earliestGpu=int(gi);
                    earliestPin=pinGuard.st[gi].worstPin;
                    earliestAmps=pinGuard.st[gi].worstAmps;
                }
            }
        }
        // L04：每轮仅播最高等级一次声音，绝不让低级柔和音打断高危急鸣
        if(!testing) {
            if(needCritSound)playAlertSound(true);
            else if(needRiskSound)playAlertSound(false);
        }

        // H04：只要本批中途或批末存在任意真实高危状态（无论自动关机是否开启），立即中止演习由真实状态完全接管！
        if(sawRealCritical||pinGuard.hasActiveCritical()||earliestDeadline||execThrottleMask) {
            if(drillMode){drillMode=0;drillUntil=0;drillShutdownEnd=0;v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};}
            if((earliestDeadline||execThrottleMask)&&v.attribution)finishCredit(false); // M12
            if((earliestDeadline||execThrottleMask)&&(modalDialogDepth>0||anyMenuOpen||procConfirmOpen||procMenuOpen||startupMenuOpen))
                dismissAllModalUi();
        }

        // 若所有显卡均已退出高危状态，清空尚未落盘的旧关机日志并撤销未执行关机线程
        if(!pinGuard.hasActiveCritical()&&!earliestDeadline&&!execThrottleMask&&!shutdownInFlight.load()) {
            pendingShutdownLog.clear();shutdownSubmittedAtMs=0;
        }

        // 若在途关机等待降功耗回执期间，原触发卡持续产出更新鲜的原生高危样本，同步刷新样本时间戳与计划周期
        if(shutdownInFlight.load()&&!powerOffRequested&&shutdownArmedMask) {
            if(shutdownReader!=latestSample.readerGeneration||!armedStillCritical()) {
                abortPendingShutdown(true);
            } else if(latestSample.ms>shutdownArmedSampleMs) {
                shutdownArmedSampleMs=latestSample.ms;
                shutdownArmedPlanIntervalMs=latestSample.intervalMs;
            }
        }

        // H07：即使已有一次关机流程正在等待中，对后续新到期的高危卡也立刻补发降功耗掩码，绝不丢失；
        // 后台线程只等待降功耗回执，完成后发 ExecutePowerOff 回 UI 单线程同步复核并执行 ExitWindowsEx：
        // 1) 与休眠/锁屏/取消/WM_ENDSESSION 同线程串行，架构级消除跨线程 TOCTOU 竞态；
        // 2) 仅在 ExitWindowsEx 真实返回 TRUE 后才把 shutdownDraftLog 晋升为 pendingShutdownLog，彻底杜绝放弃后误记！
        if(execThrottleMask&&!testing&&feed.requestThrottleMask(execThrottleMask,latestSample,v.pinCfg)) {
            shutdownReader=latestSample.readerGeneration;
            for(size_t gi=0;gi<MaxGpus;gi++)if(execThrottleMask&(1u<<gi))
                shutdownTargets[gi]=pinGuard.identities[gi];
            shutdownArmedMask|=execThrottleMask;
            shutdownArmedSampleMs=latestSample.ms;
            shutdownArmedPlanIntervalMs=latestSample.intervalMs;
            if(!shutdownInFlight.exchange(true)) {
                const uint64_t myToken=shutdownToken.fetch_add(1ull)+1ull;
                shutdownArmedEpoch=feed.epoch.load();
                shutdownArmedAtMs=GetTickCount64();
                shutdownSubmittedAtMs=nowMs;
                powerOffRequested=false;
                if(shutdownCancelEv)ResetEvent(shutdownCancelEv);
                SYSTEMTIME stNow{};GetLocalTime(&stNow);
                shutdownDraftLog=fmt(L"时间：%04u-%02u-%02u %02u:%02u:%02u\n%s",
                                     stNow.wYear,stNow.wMonth,stNow.wDay,stNow.wHour,stNow.wMinute,stNow.wSecond,
                                     shutdownDetails.c_str());
                opt.write(v);
                if(shutdownThread.joinable())shutdownThread.join();
                HWND targetWnd=hwnd;
                HANDLE doneEv=feed.throttleDone;
                HANDLE cancelEv=shutdownCancelEv;
                shutdownThread=std::thread([targetWnd,doneEv,cancelEv,myToken](){
                    HANDLE waits[]={cancelEv,doneEv};
                    DWORD wr=cancelEv?WaitForMultipleObjects(2,waits,FALSE,800):WaitForSingleObject(doneEv,800);
                    if(cancelEv&&wr==WAIT_OBJECT_0)return;
                    if(targetWnd)PostMessageW(targetWnd,ExecutePowerOff,WPARAM(myToken),0);
                });
            }
        } else if(execThrottleMask&&!testing) {
            // 请求入队前 Reader 已关闭，下一帧必须重新确认同卡的原生读数。
            for(size_t i=0;i<MaxGpus;i++)if(execThrottleMask&(1u<<i)) {
                pinGuard.st[i].shutdownSubmitted=false;
                pinGuard.st[i].shutdownDeadline=latestSample.ms;
            }
        }

        // 2) 汇总展示状态：真实倒计时优先，其次是正在进行的安全演习
        if(earliestDeadline) {
            v.pinDrillActive=false;
            v.shutdownDeadline=earliestDeadline;
            v.shutdownGpu=earliestGpu;
            v.shutdownPin=earliestPin;
            v.shutdownAmps=earliestAmps;
            return confirmedExecMask;
        }
        if(drillMode) {
            v.pinDrillActive=true;
            if(drillMode==3&&drillShutdownEnd) {
                if(nowMs>=drillShutdownEnd) {
                    drillMode=0;drillUntil=0;drillShutdownEnd=0;
                    v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};
                    v.shutdownDeadline=0;v.shutdownGpu=-1;
                    notify(L"高危演习结束（未执行关机；真实高危且开启开关时将降功耗并关机）");
                    return confirmedExecMask;
                }
                v.shutdownDeadline=drillShutdownEnd;
                v.shutdownGpu=v.drillGpu;
                v.shutdownPin=2;v.shutdownAmps=13.20;
                return confirmedExecMask;
            }
            if(nowMs>=drillUntil) {
                drillMode=0;drillUntil=0;v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};
                notify(L"16Pin 警报演习已自动结束，恢复真实读数");
            }
            v.shutdownDeadline=0;v.shutdownGpu=-1;
            return confirmedExecMask;
        }
        v.pinDrillActive=false;
        v.shutdownDeadline=0;v.shutdownGpu=-1;
        return confirmedExecMask;
    }

    bool obscured() const {
        if(testing||!live||windowFade.active()||!IsWindowVisible(hwnd)||IsIconic(hwnd)||GetForegroundWindow()==hwnd)return false;
        DWORD cloak=0;
        if(SUCCEEDED(DwmGetWindowAttribute(hwnd,DWMWA_CLOAKED,&cloak,sizeof(cloak)))&&cloak)return true;
        RECT me{};if(!GetWindowRect(hwnd,&me))return false;
        const POINT points[]={{(me.left+me.right)/2,(me.top+me.bottom)/2},
            {me.left+16,me.top+16},{me.right-16,me.top+16},
            {me.left+16,me.bottom-16},{me.right-16,me.bottom-16}};
        array<HWND,5> windows{};size_t count=0;
        for(auto p:points){
            HWND hit=WindowFromPoint(p);
            if(hit==hwnd)return false;
            if(!hit)continue;
            HWND root=GetAncestor(hit,GA_ROOT);
            if(root==hwnd)return false;
            if(root&&std::find(windows.begin(),windows.begin()+count,root)==windows.begin()+count)
                windows[count++]=root;
        }
        struct State {HWND panel;RECT bounds;HRGN left;bool covered;};
        State state{hwnd,me,CreateRectRgnIndirect(&me),false};
        if(!state.left)return false;
        auto subtract=[](HWND w,LPARAM arg)->BOOL {
            auto& st=*reinterpret_cast<State*>(arg);
            if(w==st.panel)return FALSE;
            if(!IsWindowVisible(w)||IsIconic(w))return TRUE;
            RECT frame{},actual{},overlap{};
            if(!GetWindowRect(w,&frame)||!IntersectRect(&overlap,&st.bounds,&frame))return TRUE;
            if(GetWindowLongPtrW(w,GWL_EXSTYLE)&(WS_EX_TRANSPARENT|WS_EX_LAYERED))return TRUE;
            DWORD hidden=0;
            if(FAILED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&hidden,sizeof(hidden)))||hidden)return TRUE;
            if(FAILED(DwmGetWindowAttribute(w,DWMWA_EXTENDED_FRAME_BOUNDS,&actual,sizeof(actual)))||
               !IntersectRect(&overlap,&st.bounds,&actual))return TRUE;
            auto shape=CreateRectRgn(0,0,0,0);
            if(!shape)return TRUE;
            int type=GetWindowRgn(w,shape);
            if(type==ERROR)SetRectRgn(shape,overlap.left,overlap.top,overlap.right,overlap.bottom);
            else {
                OffsetRgn(shape,frame.left,frame.top);
                auto clip=CreateRectRgnIndirect(&overlap);
                if(!clip){DeleteObject(shape);return TRUE;}
                CombineRgn(shape,shape,clip,RGN_AND);DeleteObject(clip);
            }
            int remaining=CombineRgn(st.left,st.left,shape,RGN_DIFF);
            DeleteObject(shape);
            if(remaining==NULLREGION){st.covered=true;return FALSE;}
            return remaining==ERROR?FALSE:TRUE;
        };
        for(size_t i=0;i<count&&!state.covered;i++)subtract(windows[i],LPARAM(&state));
        if(!state.covered)EnumWindows(subtract,LPARAM(&state));
        DeleteObject(state.left);
        return state.covered;
    }
    void visibility() {
        bool hide=!hidden&&!locked&&!screenOff&&!IsIconic(hwnd)&&obscured();
        if(covered==hide)return;
        covered=hide;
        mode();if(!hide)refresh();
    }
    void mode() {
        const bool minimized=hidden||IsIconic(hwnd);
        bool idle=minimized||covered||screenOff||locked;
        bool full=!idle;
        bool history=minimized?v.background:v.keepCovered;
        bool halt=locked||screenOff||(idle&&!v.bridge&&!history);
        if(v.pmAllowed&&(GetTickCount64()>=v.pmUntil||locked||screenOff||
                          (idle&&!v.bridge&&!history))) {
            v.pmAllowed=false;v.pmUntil=0;
        }
        bool watch=covered&&!minimized&&!locked&&!screenOff&&(halt||v.activeIntervalMs()>1600);
        if(watch!=coverWatch){
            if(watch)SetCoalescableTimer(hwnd,3,1600,nullptr,250);
            else KillTimer(hwnd,3);
            coverWatch=watch;
        }
        feed.criticalLimit.store(v.pinCfg.criticalAmps);
        feed.apps=full&&v.page==Page::Ram;
        // VRAM temperature has no history plot. Use the next regular sample
        // instead of waking the sampler when switching pages.
        auto requested=v.gpuRequests(data,full);
        feed.vramMask=requested.vram;
        feed.deadline=v.pmUntil;
        feed.minimal=idle&&v.bridge&&!history;
        bool changedMask=feed.gpuMask.exchange(requested.counters)!=requested.counters;
        bool changedPm=feed.counters.exchange(v.pmAllowed)!=v.pmAllowed;
        bool changedProfile=feed.profile.exchange(v.profile)!=v.profile;
        bool changedSleep=feed.pause.exchange(halt)!=halt;
        if(halt&&(changedSleep||locked||screenOff)) {
            // 进入暂停/锁屏/休眠瞬间立刻撤销在途关机线程、使旧样本和未完成保护计时失效，绝不让休眠恢复误关机
            abortPendingShutdown(true);
            feed.invalidateInFlight();
            pinGuard.resetAllTimings();
            if(!v.pinDrillActive){v.shutdownDeadline=0;v.shutdownGpu=-1;}
        }
        bool newRate=feed.intervalMs.exchange(v.intervalMs)!=v.intervalMs;
        if(changedSleep||changedPm||newRate||changedProfile||changedMask)SetEvent(feed.changed);
        // 按页按需启停「进程」页后台采样与内核 ETW：离开进程页或暂停/遮挡/最小化瞬间休眠释放，性能页 0% 额外开销！
        const bool wantProc=full&&v.page==Page::Processes&&!testing;
        if(wantProc) {
            double totalRam=data.series.empty()?0.0:data.series.back().ram.total;
            procMgr.setHardware(data.hw.gpus,totalRam);
        }
        procMgr.setActive(wantProc,hwnd,ProcUpdated);
    }
    void clampAllScrolls() {
        v.scroll=std::clamp(v.scroll,0,v.scrollLimit(data));
        v.procScroll=v.clampedProcScroll();
        v.startupScroll=v.clampedStartupScroll();
        v.sideScroll=std::clamp(v.sideScroll,0.f,v.sideScrollLimit(data));
    }
    float clientScale() const {
        if(!hwnd)return v.viewScale>0.f?v.viewScale:1.f;
        RECT r{};GetClientRect(hwnd,&r);
        return max(1L,r.right)/1120.f;
    }
    // P0-06/P1-A：统一登记所有主窗口模态对话框，彻底移除绕过后门，真实 16Pin 高危倒计时期间一律禁止新弹阻塞模态框
    int showModalBox(const wchar_t* text,const wchar_t* title,UINT flags) {
        if(v.shutdownDeadline&&!v.pinDrillActive) {
            notify(L"当前处于 16Pin 高危保护倒计时期间，请优先处理供电安全");
            return IDCANCEL;
        }
        ++modalDialogDepth;
        int ret=MessageBoxW(hwnd,text,title,flags);
        --modalDialogDepth;
        return ret;
    }
    void dismissAllModalUi() {
        if(!hwnd)return;
        if(anyMenuOpen||procMenuOpen||startupMenuOpen)PostMessageW(hwnd,WM_CANCELMODE,0,0);
        EnumThreadWindows(GetCurrentThreadId(),[](HWND dlg,LPARAM lp) noexcept -> BOOL {
            try {
                HWND owner=reinterpret_cast<HWND>(lp);
                if(dlg==owner)return TRUE;
                wchar_t cls[64]{};
                if(GetClassNameW(dlg,cls,_countof(cls))&&_wcsicmp(cls,L"#32770")==0&&GetWindow(dlg,GW_OWNER)==owner) {
                    // 完整兼容 MB_YESNO / MB_OKCANCEL / MB_OK 三类模态确认与说明框
                    UINT cmdId=GetDlgItem(dlg,IDCANCEL)?IDCANCEL:
                               (GetDlgItem(dlg,IDNO)?IDNO:(GetDlgItem(dlg,IDOK)?IDOK:IDCANCEL));
                    PostMessageW(dlg,WM_COMMAND,MAKEWPARAM(cmdId,BN_CLICKED),LPARAM(GetDlgItem(dlg,int(cmdId))));
                }
            } catch(...) {
            }
            return TRUE;
        },LPARAM(hwnd));
    }
    void ensureOpPollTimer() {
        if(!opPollTimer&&hwnd) {
            opPollTimer=(SetTimer(hwnd,7,250,nullptr)!=0);
        }
    }
    void retireOpPollTimer() {
        if(opPollTimer&&!procAct->busy.load()&&!startupMgr.isApplying()) {
            if(hwnd)KillTimer(hwnd,7);
            opPollTimer=false;
        }
    }
    // L03/P1-A：与 render() 和 hitClient() 严格一致，倒计时浮层、采集异常告警浮层与署名浮层互斥
    bool overOverlayPx(int px,int py,float scale) const {
        return v.overlayAt(px,py,scale,!data.series.empty());
    }
    void syncProcBatchIntent() {
        v.procSelectionWasBatch=(v.procSelected.size()>1);
        procMarqueeBatchLatch=v.procSelectionWasBatch;
        syncSelectedProcTargets();
    }
    int findProcRowByKey(const wstring& key) const {
        if(key.empty())return -1;
        for(int i=0;i<int(v.procRows.size());i++) {
            if(v.procRows[i].kind!=ProcFlatRow::Kind::Header&&v.procRows[i].selectKey==key)return i;
        }
        return -1;
    }
    int findStartupRowById(const wstring& id) const {
        if(id.empty())return -1;
        for(int i=0;i<int(v.startupOrder.size());i++) {
            int idx=v.startupOrder[i];
            if(idx>=0&&size_t(idx)<v.startupSnap.items.size()&&v.startupSnap.items[idx].id==id)return i;
        }
        return -1;
    }
    // 按下时记录要操作的行和成员。表格自动刷新不能替用户改选。
    struct TablePress {
        Page page=Page::Home;
        wstring key;
        std::unordered_set<wstring> selection;
        vector<std::pair<DWORD,uint64_t>> processes;
        vector<StartupItem> startups;
    };
    std::optional<TablePress> tablePress;

    int processAt(int x,int y,float scale) const {
        const Rect r=procTableRect(v.logicalH);
        if(!toPxRect(r,scale).has(x,y))return -1;
        const auto i=tableRowAtClientY(y,r,26.f,scale,v.clampedProcScroll(),int(v.procRows.size()));
        if(i<0||size_t(i)>=v.procRows.size())return -1;
        const auto& row=v.procRows[i];
        return row.stale||row.kind==ProcFlatRow::Kind::Header?-1:i;
    }
    const StartupItem* startupAt(int x,int y,float scale) const {
        const Rect r=startupTableRect(v.logicalH);
        if(!toPxRect(r,scale).has(x,y))return nullptr;
        const int i=tableRowAtClientY(y,r,27.f,scale,v.clampedStartupScroll(),int(v.startupOrder.size()));
        if(i<0||size_t(i)>=v.startupOrder.size())return nullptr;
        const int idx=v.startupOrder[i];
        return idx>=0&&size_t(idx)<v.startupSnap.items.size()?&v.startupSnap.items[idx]:nullptr;
    }
    void selectLiveMembers(ProcFlatRow& row) {
        if(row.kind!=ProcFlatRow::Kind::Group||row.stale)return;
        const auto group=std::find_if(v.procSnap.groups.begin(),v.procSnap.groups.end(),
                                     [&](const ProcGroup& g){return g.key==row.groupKey;});
        if(group==v.procSnap.groups.end())return;
        row.targets.clear();
        for(const auto& child:group->children)row.targets.push_back(child.toTarget());
        row.childCount=int(row.targets.size());
        v.procFrozenTargets[row.groupKey]=row.targets;
    }
    vector<std::pair<DWORD,uint64_t>> selectedProcessIds() const {
        vector<std::pair<DWORD,uint64_t>> ids;
        for(const auto& row:v.procRows)if(!row.stale&&v.procSelected.count(row.selectKey))
            for(const auto& t:row.targets)ids.emplace_back(t.pid,t.createTime);
        std::sort(ids.begin(),ids.end());
        return ids;
    }
    bool beginTablePress(int x,int y,float scale) {
        if(data.series.empty()||overOverlayPx(x,y,scale))return false;
        TablePress p;p.page=v.page;
        if(p.page==Page::Processes) {
            int index=processAt(x,y,scale);
            if(index<0)return false;
            auto& row=v.procRows[index];
            p.key=row.selectKey;
            if(!v.procSelected.count(p.key)) {
                v.procSelected={p.key};v.procAnchorKey=p.key;
                selectLiveMembers(row);
                syncProcBatchIntent();
            }
            setProcFrozen(true);
            p.selection=v.procSelected;
            p.processes=selectedProcessIds();
        } else if(p.page==Page::Startup) {
            const auto* item=startupAt(x,y,scale);
            if(!item)return false;
            p.key=item->id;
            if(!v.startupSelected.count(p.key)) {
                v.startupSelected={p.key};v.startupAnchorKey=p.key;
            }
            p.selection=v.startupSelected;
            p.startups=evaluateStartupContext(v.startupSnap.items,p.selection,v.elevated).snapshotTargets;
        } else return false;
        tablePress=std::move(p);
        return true;
    }
    bool sameTablePress(int x,int y,float scale) const {
        if(!tablePress||tablePress->page!=v.page||data.series.empty()||overOverlayPx(x,y,scale))return false;
        const auto& p=*tablePress;
        if(p.page==Page::Processes) {
            const int i=processAt(x,y,scale);
            return i>=0&&v.procRows[i].selectKey==p.key&&p.selection==v.procSelected&&
                   p.processes==selectedProcessIds();
        }
        const auto* item=startupAt(x,y,scale);
        if(!item||p.key!=item->id||v.startupSelected!=p.selection||p.startups.size()!=p.selection.size())return false;
        for(const auto& before:p.startups) {
            auto it=std::find_if(v.startupSnap.items.begin(),v.startupSnap.items.end(),
                                [&](const StartupItem& entry){return entry.id==before.id;});
            if(it==v.startupSnap.items.end()||it->command!=before.command||it->exePath!=before.exePath||
               it->enabled!=before.enabled||it->source!=before.source||it->entryName!=before.entryName||
               it->uwpPackageFamily!=before.uwpPackageFamily||it->uwpRelExe!=before.uwpRelExe||
               it->shortcutVerified!=before.shortcutVerified||it->policyLocked!=before.policyLocked||
               it->needsAdmin!=before.needsAdmin)return false;
        }
        return true;
    }
    void thawTable() {
        if(v.procFrozen&&!shouldFreezeProc()) {
            setProcFrozen(false);
            rebuildProcRows();
        }
        refresh();
    }
    void cancelTablePress() {
        if(!tablePress)return;
        tablePress.reset();
        if(hwnd&&GetCapture()==hwnd)ReleaseCapture();
        thawTable();
    }
    bool shouldFreezeProc() const {
        return (tablePress&&tablePress->page==Page::Processes)||procDragPending||v.procMarquee||
               procMenuOpen||procConfirmOpen||GetKeyState(VK_CONTROL)<0||GetKeyState(VK_SHIFT)<0;
    }
    // H01：冻结期间独立锁定已选组的目标成员，防止展开/折叠/排序重建时把冻结期新子进程卷入待杀列表
    void syncSelectedProcTargets() {
        for(auto it=v.procFrozenTargets.begin();it!=v.procFrozenTargets.end();) {
            if(!v.procSelected.count(L"G:"+it->first))it=v.procFrozenTargets.erase(it);
            else ++it;
        }
        if(v.procSelected.empty())return;
        for(const auto& r:v.procRows) {
            if(r.kind==ProcFlatRow::Kind::Group&&!r.stale&&v.procSelected.count(r.selectKey)) {
                if(!v.procFrozenTargets.count(r.groupKey)) {
                    v.procFrozenTargets[r.groupKey]=r.targets;
                }
            }
        }
    }
    void purgeStaleProcSelection() {
        std::unordered_set<wstring> liveKeys;
        liveKeys.reserve(v.procRows.size());
        for(const auto& r:v.procRows) {
            if(r.kind!=ProcFlatRow::Kind::Header&&!r.stale)liveKeys.insert(r.selectKey);
        }
        for(auto it=v.procSelected.begin();it!=v.procSelected.end();) {
            if(!liveKeys.count(*it))it=v.procSelected.erase(it);
            else ++it;
        }
        for(auto it=marqueeBaseSel.begin();it!=marqueeBaseSel.end();) {
            if(!liveKeys.count(*it))it=marqueeBaseSel.erase(it);
            else ++it;
        }
        if(!v.procAnchorKey.empty()&&!liveKeys.count(v.procAnchorKey))v.procAnchorKey.clear();
        if(v.procSelected.empty()&&!procMarqueeBatchLatch)v.procSelectionWasBatch=false;
        syncSelectedProcTargets();
    }
    void setProcFrozen(bool freeze) {
        // 松开按键只恢复排序，选中目标的 PID 与创建时间持续有效，直到用户改选。
        v.procFrozen=freeze;
        syncSelectedProcTargets();
    }
    void rebuildProcRows() {
        syncSelectedProcTargets();
        const size_t locked=v.procFrozenTargets.size();
        auto rebuild=[&] {
            v.procRows=buildProcDisplayRows(v.procSnap,v.procSortCol,v.procSortAsc,
                                            v.procExpanded,&v.procFrozenTargets);
        };
        rebuild();
        purgeStaleProcSelection();
        // 同一路径有新进程时，撤销原选择后立即显示可点击的新行。
        if(!v.procFrozen&&v.procFrozenTargets.size()<locked)rebuild();
        v.procScroll=v.clampedProcScroll();
    }
    void updateFrozenProcMetrics() {
        refreshFrozenProcRows(v.procRows,v.procSnap);
        // L03：冻结刷新时立即同步清理已退出失效选中键、锚点与框选基准
        purgeStaleProcSelection();
    }
    void rebuildStartupOrder() {
        v.startupOrder=sortStartupIndices(v.startupSnap.items,v.startupSortCol,v.startupSortAsc);
        if(!v.startupSelected.empty()) {
            std::unordered_set<wstring> validIds;
            validIds.reserve(v.startupSnap.items.size());
            for(const auto& it:v.startupSnap.items)validIds.insert(it.id);
            for(auto it=v.startupSelected.begin();it!=v.startupSelected.end();) {
                if(!validIds.count(*it))it=v.startupSelected.erase(it);
                else ++it;
            }
            if(!v.startupAnchorKey.empty()&&!validIds.count(v.startupAnchorKey))v.startupAnchorKey.clear();
        }
        v.startupScroll=v.clampedStartupScroll();
    }
    void stopMarquee() {
        bool wasActive=procDragPending||v.procMarquee;
        procDragPending=false;startupDragPending=false;
        v.procMarquee=false;v.startupMarquee=false;
        dragStartRowIdx=-1;
        if(v.procSelected.empty()) {
            procMarqueeBatchLatch=false;
            v.procSelectionWasBatch=false;
        }
        if(marqueeTimer){KillTimer(hwnd,6);marqueeTimer=false;}
        if(wasActive&&v.procFrozen&&!shouldFreezeProc()) {
            setProcFrozen(false);
            rebuildProcRows();
        }
    }
    void updateProcMarqueeSelection() {
        const Rect tbl=procTableRect(v.logicalH);
        constexpr float RowH=26.f;
        const int scrollOff=v.clampedProcScroll();
        v.procScroll=scrollOff;
        if(v.procRows.empty())return;
        const float sc=clientScale();
        int curRow=tableClampedRowAtClientY(lastClientY,tbl,RowH,sc,scrollOff,int(v.procRows.size()));
        if(curRow<0)return;
        int startRow=(dragStartRowIdx>=0&&dragStartRowIdx<int(v.procRows.size()))?dragStartRowIdx:curRow;
        int r0=min(startRow,curRow), r1=max(startRow,curRow);
        std::unordered_set<wstring> next=dragCtrl?marqueeBaseSel:std::unordered_set<wstring>{};
        for(int i=r0;i<=r1;i++) {
            if(v.procRows[i].kind!=ProcFlatRow::Kind::Header&&!v.procRows[i].stale)next.insert(v.procRows[i].selectKey);
        }
        v.procSelected=std::move(next);
        // P0-03/H04-A：框选手势与自动滚动期间一旦建立批量意图便锁存不降级，绝不把剩余 Shell 变形为单独重启！
        if(v.procSelected.size()>1) {
            procMarqueeBatchLatch=true;
            v.procSelectionWasBatch=true;
        } else if(procMarqueeBatchLatch) {
            v.procSelectionWasBatch=true;
        } else {
            v.procSelectionWasBatch=false;
        }
        syncSelectedProcTargets();
    }
    void updateStartupMarqueeSelection() {
        const Rect tbl=startupTableRect(v.logicalH);
        constexpr float RowH=27.f;
        const int scrollOff=v.clampedStartupScroll();
        v.startupScroll=scrollOff;
        if(v.startupOrder.empty())return;
        const float sc=clientScale();
        int curRow=tableClampedRowAtClientY(lastClientY,tbl,RowH,sc,scrollOff,int(v.startupOrder.size()));
        if(curRow<0)return;
        int startRow=(dragStartRowIdx>=0&&dragStartRowIdx<int(v.startupOrder.size()))?dragStartRowIdx:curRow;
        int r0=min(startRow,curRow), r1=max(startRow,curRow);
        std::unordered_set<wstring> next=dragCtrl?marqueeBaseSel:std::unordered_set<wstring>{};
        for(int i=r0;i<=r1;i++) {
            int idx=v.startupOrder[i];
            if(idx>=0&&size_t(idx)<v.startupSnap.items.size())next.insert(v.startupSnap.items[idx].id);
        }
        v.startupSelected=std::move(next);
    }
    void completeProcActionWithGen(uint64_t expectedGen) {
        wstring msg;
        bool wasRestart=false, restartOk=false;
        {
            std::lock_guard<std::mutex> lk(procAct->mtx);
            if(expectedGen==0||expectedGen!=procAct->activeGen||!procAct->done.load())return;
            msg=procAct->banner;
            wasRestart=procAct->lastWasRestart;
            restartOk=procAct->lastRestartSucceeded;
            procAct->activeGen=0;
            procAct->done.store(false);
        }
        if(procActionThread.joinable())procActionThread.join();
        procAct->explorerRestarting.store(false);
        procAct->busy.store(false);
        v.explorerNeedsRecovery=ProcessManager::hasPendingShellRecovery();
        retireOpPollTimer();
        if(!msg.empty())notify(msg);
        procMgr.requestImmediateRefresh();
        if(closeDeferredForOp) {
            if(wasRestart&&!restartOk) {
                closeDeferredForOp=false;
                notify(msg.empty()?L"桌面外壳尚未恢复，已取消自动关闭以便点击「恢复桌面外壳」重试":msg);
            } else if(!startupMgr.isApplying()) {
                closeDeferredForOp=false;
                transition(WindowTarget::Closed);
            }
        }
        refresh();
    }
    void applyStartupToggleReport(const StartupToggleReport& rep) {
        if(!rep.results.empty()) {
            std::unordered_map<wstring,bool> updated;
            for(const auto& r:rep.results) {
                if(r.ok||r.err==StartupToggleItemResult::Err::PartialFailure)updated[r.id]=r.finalEnabled;
            }
            if(!updated.empty()) {
                for(auto& it:v.startupSnap.items) {
                    auto f=updated.find(it.id);
                    if(f!=updated.end())it.enabled=f->second;
                }
                rebuildStartupOrder();
            }
        }
        if(rep.succeeded>0&&rep.partialFailed==0&&rep.failedAdmin==0&&rep.skippedPolicy==0&&rep.skippedMismatch==0&&rep.failedOther==0) {
            notify(fmt(L"已%s %d 个启动应用（已与 Windows 任务管理器同步）",
                       rep.enableRequested?L"启用":L"禁用",rep.succeeded));
        } else if(rep.partialFailed>0) {
            notify(fmt(L"部分生效：成功 %d，部分写入 %d（已回读实际状态），失败 %d",
                       rep.succeeded,rep.partialFailed,rep.failedOther+rep.failedAdmin));
        } else if(rep.skippedMismatch>0&&rep.succeeded==0) {
            notify(L"所选启动项已在外部被修改或删除，已跳过写入并刷新列表");
        } else if(rep.failedAdmin>0&&rep.succeeded==0) {
            notify(L"系统级启动项需要管理员权限：右键「启动与权限」可开启免 UAC 管理员启动");
        } else if(rep.skippedPolicy>0&&rep.succeeded==0) {
            notify(L"该启动应用受系统策略或只读编码保护，无法修改");
        } else {
            notify(fmt(L"操作完成：成功 %d，需管理员 %d，受保护 %d，已变更 %d，失败 %d",
                       rep.succeeded,rep.failedAdmin,rep.skippedPolicy,rep.skippedMismatch,rep.failedOther));
        }
        retireOpPollTimer();
        if(!testing)startupMgr.scanAsync(hwnd,StartupUpdated);
        if(closeDeferredForOp&&!procAct->explorerRestarting.load()&&!startupMgr.isApplying()) {
            closeDeferredForOp=false;
            transition(WindowTarget::Closed);
            return;
        }
        refresh();
    }
    // R02/H08：独立于窗口消息的定时完成兜底回收（即便 PostMessageW 投递失败也能干净复位 busy/applying）
    void pollPendingAsyncOps() {
        if(procAct->busy.load()&&procAct->done.load()) {
            uint64_t g=0;
            {
                std::lock_guard<std::mutex> lk(procAct->mtx);
                g=procAct->activeGen;
            }
            if(g)completeProcActionWithGen(g);
        }
        if(startupMgr.isApplying()) {
            StartupToggleReport rep{};
            if(startupMgr.pollCompletedAction(rep)) {
                applyStartupToggleReport(rep);
            }
        }
        retireOpPollTimer();
    }
    void runExplorerRecovery() {
        if(procAct->busy.exchange(true)){notify(L"正在处理前一次进程操作，请稍候…");return;}
        struct Rollback {
            std::shared_ptr<ProcActionState> sh;
            bool armed=true;
            ~Rollback(){
                if(armed&&sh){
                    {std::lock_guard<std::mutex> lk(sh->mtx);sh->activeGen=0;}
                    sh->done.store(false);sh->explorerRestarting.store(false);sh->busy.store(false);
                }
            }
        } rb{procAct,true};
        try {
            uint64_t gen=0;
            {
                std::lock_guard<std::mutex> lk(procAct->mtx);
                if(procActionThread.joinable()){notify(L"前一次进程操作正在收尾，请稍候…");return;}
                gen=procAct->nextGen++;
                procAct->activeGen=gen;
                procAct->done.store(false);
                procAct->lastWasRestart=true;
                procAct->lastRestartSucceeded=false;
            }
            auto sh=procAct;
            HWND targetWnd=hwnd;
            sh->explorerRestarting.store(true);
            ensureOpPollTimer();
            notify(L"正在使用安全令牌重试恢复 Windows 桌面外壳…");
            procActionThread=std::thread([sh,targetWnd,gen]() {
                wstring reason;
                bool ok=false;
                try {
                    ok=ProcessManager::recoverDesktopShell(&reason);
                } catch(...) {
                    reason=L"恢复桌面外壳出现异常，可再次尝试";
                }
                {
                    std::lock_guard<std::mutex> lk(sh->mtx);
                    sh->banner=ok?L"已成功恢复 Windows 桌面外壳":(reason.empty()?L"恢复桌面外壳失败，可再次尝试":reason);
                    sh->lastWasRestart=true;
                    sh->lastRestartSucceeded=ok;
                }
                sh->done.store(true);
                if(HANDLE dev=sh->doneEv.load())SetEvent(dev);
                if(sh->alive.load()&&targetWnd)PostMessageW(targetWnd,ProcActionDone,WPARAM(gen),0);
            });
            rb.armed=false;
        } catch(...) {
            notify(L"无法启动恢复桌面线程");
        }
    }
    void runProcEndOrRestart(const ProcContextState& ctx) {
        if(!ctx.canEndTask)return;
        if(!ctx.isRestartExplorer&&ctx.targets.empty())return;
        if(ctx.hasCriticalWarn&&!ctx.isRestartExplorer&&!testing) {
            if(v.shutdownDeadline&&!v.pinDrillActive) {
                notify(L"当前处于 16Pin 高危保护倒计时期间，请优先处理供电安全");
                return;
            }
            procConfirmOpen=true;
            setProcFrozen(true);
            int mb=showModalBox(L"所选进程中包含关键系统组件，强制结束可能导致界面闪烁或服务中断。\n\n确定仍要继续结束任务吗？",
                                L"CornerScope · 结束系统进程确认",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING);
            procConfirmOpen=false;
            if(mb!=IDYES) {
                if(v.procFrozen&&!shouldFreezeProc()){setProcFrozen(false);rebuildProcRows();}
                refresh();
                return;
            }
        }
        if(procAct->busy.exchange(true)){notify(L"正在处理前一次进程操作，请稍候…");return;}
        struct Rollback {
            std::shared_ptr<ProcActionState> sh;
            bool armed=true;
            ~Rollback(){
                if(armed&&sh){
                    {std::lock_guard<std::mutex> lk(sh->mtx);sh->activeGen=0;}
                    sh->done.store(false);sh->explorerRestarting.store(false);sh->busy.store(false);
                }
            }
        } rb{procAct,true};
        try {
            uint64_t gen=0;
            {
                std::lock_guard<std::mutex> lk(procAct->mtx);
                if(procActionThread.joinable()) {
                    notify(L"前一次进程操作正在收尾，请稍候…");
                    return;
                }
                gen=procAct->nextGen++;
                procAct->activeGen=gen;
                procAct->done.store(false);
                procAct->lastWasRestart=ctx.isRestartExplorer;
                procAct->lastRestartSucceeded=false;
            }
            auto sh=procAct;
            HWND targetWnd=hwnd;
            bool isRestart=ctx.isRestartExplorer;
            bool skippedShell=ctx.skippedShellInBatch;
            ProcTarget shellTarget=ctx.shellTarget;
            vector<ProcTarget> targets=ctx.targets;
            if(isRestart)sh->explorerRestarting.store(true);
            ensureOpPollTimer();
            notify(isRestart?L"正在安全重新启动 Windows 资源管理器…":fmt(L"正在结束 %zu 个进程…",targets.size()));
            procActionThread=std::thread([sh,targetWnd,gen,isRestart,skippedShell,shellTarget,targets = std::move(targets)]() {
                wstring msg;
                bool restartOk=false;
                try {
                    if(isRestart) {
                        wstring reason;
                        restartOk=ProcessManager::restartExplorer(shellTarget,&reason);
                        msg=restartOk?L"已重新启动 Windows 资源管理器":(reason.empty()?L"重启 Windows 资源管理器失败，可点击「恢复桌面外壳」重试":reason);
                    } else {
                        auto rep=ProcessManager::terminateTargets(targets);
                        if(rep.succeeded>0&&rep.failed==0&&rep.skippedProtected==0&&rep.skippedMismatch==0&&!skippedShell)
                            msg=fmt(L"已结束 %d 个进程",rep.succeeded);
                        else if(rep.succeeded>0) {
                            msg=fmt(L"已结束 %d 个进程",rep.succeeded);
                            if(skippedShell)msg+=L"，已安全跳过桌面资源管理器";
                            if(rep.skippedProtected>0)msg+=fmt(L"，跳过受保护 %d 个",rep.skippedProtected);
                            if(rep.skippedMismatch>0)msg+=fmt(L"，已退出/身份变更 %d 个",rep.skippedMismatch);
                            if(rep.failed>0)msg+=fmt(L"，失败 %d 个",rep.failed);
                        } else if(rep.skippedProtected>0&&rep.failed==0&&rep.skippedMismatch==0)
                            msg=L"所选进程受系统保护，已跳过";
                        else if(rep.skippedMismatch>0&&rep.failed==0)
                            msg=L"目标进程已退出或身份已变化，已安全跳过";
                        else
                            msg=L"无法结束所选进程（系统受保护或需要管理员权限）";
                    }
                } catch(...) {
                    msg=L"进程操作出现异常，已安全中止";
                }
                {
                    std::lock_guard<std::mutex> lk(sh->mtx);
                    sh->banner=std::move(msg);
                    sh->lastWasRestart=isRestart;
                    sh->lastRestartSucceeded=restartOk;
                }
                sh->done.store(true);
                if(HANDLE dev=sh->doneEv.load())SetEvent(dev);
                if(sh->alive.load()&&targetWnd)PostMessageW(targetWnd,ProcActionDone,WPARAM(gen),0);
            });
            rb.armed=false;
        } catch(...) {
            notify(L"无法启动进程操作线程");
        }
    }
    void showProcContextMenu() {
        if(v.shutdownDeadline&&!v.pinDrillActive)return;
        setProcFrozen(true);
        v.explorerNeedsRecovery=ProcessManager::hasPendingShellRecovery();
        auto ctx=evaluateProcContext(v.procRows,v.procSelected,v.procSelectionWasBatch);
        HMENU root=CreatePopupMenu();
        if(v.explorerNeedsRecovery) {
            AppendMenuW(root,MF_STRING,ProcCtxRecoverShell,L"恢复桌面外壳 (Explorer)");
            AppendMenuW(root,MF_SEPARATOR,0,nullptr);
        }
        const wchar_t* expLabel=ctx.showCollapseLabel?L"折叠子进程":L"展开子进程";
        AppendMenuW(root,MF_STRING|((ctx.canExpand||ctx.canCollapse)?0:MF_GRAYED),ProcCtxToggleExpand,expLabel);
        const wchar_t* endLabel=ctx.isRestartExplorer?L"重新启动":
                                ((v.procSelected.size()>1||v.procSelectionWasBatch)?L"结束任务（批量）":L"结束任务");
        AppendMenuW(root,MF_STRING|(ctx.canEndTask?0:MF_GRAYED),ProcCtxEndTask,endLabel);
        AppendMenuW(root,MF_STRING|(ctx.canOpenLocation?0:MF_GRAYED),ProcCtxOpenLocation,L"打开文件所在的位置");
        AppendMenuW(root,MF_SEPARATOR,0,nullptr);
        AppendMenuW(root,MF_STRING,Menu,L"面板设置菜单…");

        procMenuOpen=true;anyMenuOpen=true;
        refresh();
        POINT pt{};GetCursorPos(&pt);
        UINT cmd=TrackPopupMenuEx(root,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,hwnd,nullptr);
        DestroyMenu(root);
        procMenuOpen=false;anyMenuOpen=false;

        if(cmd==ProcCtxRecoverShell) {
            runExplorerRecovery();
        } else if(cmd==ProcCtxToggleExpand) {
            bool doCollapse=ctx.showCollapseLabel;
            for(const auto& k:ctx.toggleGroupKeys) {
                if(doCollapse)v.procExpanded.erase(k);
                else v.procExpanded.insert(k);
            }
            setProcFrozen(shouldFreezeProc());
            rebuildProcRows();
            refresh();
            return;
        } else if(cmd==ProcCtxEndTask) {
            runProcEndOrRestart(ctx);
        } else if(cmd==ProcCtxOpenLocation) {
            if(!ProcessManager::openFileLocation(ctx.openPath))notify(L"未能定位该进程文件");
        } else if(cmd==Menu) {
            menu(Menu);
        }
        if(v.procFrozen&&!shouldFreezeProc()){setProcFrozen(false);rebuildProcRows();}
        refresh();
    }
    void applyStartupToggle(const StartupContextState& ctx,bool enable) {
        auto verified=resolveVerifiedStartupTargets(v.startupSnap.items,ctx.snapshotTargets,true);
        if(verified.empty()) {
            notify(L"所选启动项已变化或受策略锁定，已刷新列表");
            if(!testing)startupMgr.scanAsync(hwnd,StartupUpdated);
            refresh();return;
        }
        if(startupMgr.isApplying()){notify(L"正在应用前一次启动项修改，请稍候…");return;}
        notify(fmt(L"正在%s %zu 个启动应用…",enable?L"启用":L"禁用",verified.size()));
        if(!testing) {
            if(startupMgr.applyEnabledAsync(verified,enable,hwnd,StartupActionDone)) {
                ensureOpPollTimer();
            } else {
                notify(L"无法启动启动项修改任务，请稍候重试");
            }
        }
    }
    void showStartupContextMenu() {
        if(v.shutdownDeadline&&!v.pinDrillActive)return;
        auto ctx=evaluateStartupContext(v.startupSnap.items,v.startupSelected,v.elevated);
        HMENU root=CreatePopupMenu();
        AppendMenuW(root,MF_STRING|(ctx.canEnable?0:MF_GRAYED),StartupCtxEnable,
                    v.startupSelected.size()>1?L"启用（批量）":L"启用");
        AppendMenuW(root,MF_STRING|(ctx.canDisable?0:MF_GRAYED),StartupCtxDisable,
                    v.startupSelected.size()>1?L"禁用（批量）":L"禁用");
        AppendMenuW(root,MF_STRING|(ctx.canOpenLocation?0:MF_GRAYED),StartupCtxOpenLocation,L"打开文件所在的位置");
        AppendMenuW(root,MF_SEPARATOR,0,nullptr);
        AppendMenuW(root,MF_STRING,StartupCtxRefresh,L"刷新启动应用列表");
        AppendMenuW(root,MF_STRING,Menu,L"面板设置菜单…");

        startupMenuOpen=true;anyMenuOpen=true;
        POINT pt{};GetCursorPos(&pt);
        UINT cmd=TrackPopupMenuEx(root,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,hwnd,nullptr);
        DestroyMenu(root);
        startupMenuOpen=false;anyMenuOpen=false;

        if(hasPendingStartupSnap) {
            v.startupSnap=std::move(pendingStartupSnap);
            hasPendingStartupSnap=false;
            rebuildStartupOrder();
        }

        if(cmd==StartupCtxEnable)applyStartupToggle(ctx,true);
        else if(cmd==StartupCtxDisable)applyStartupToggle(ctx,false);
        else if(cmd==StartupCtxOpenLocation) {
            // H06：forWrite=false，允许只读/策略锁定启动项打开文件所在的位置
            auto verified=resolveVerifiedStartupTargets(v.startupSnap.items,ctx.snapshotTargets,false);
            if(verified.size()==1&&!verified[0].exePath.empty()) {
                StartupManager::openLocation(verified[0].exePath);
            } else {
                notify(L"该启动项路径已变化或不存在");
            }
        } else if(cmd==StartupCtxRefresh) {
            action(StartupRefreshBtn);
        } else if(cmd==Menu) {
            menu(Menu);
        }
        refresh();
    }
    void refresh() {
        redraw=true;
        if(!hidden&&!IsIconic(hwnd)&&!covered&&!screenOff&&!locked)InvalidateRect(hwnd,nullptr,FALSE);
    }
    void notify(const wstring& msg) {
        v.banner=msg;bannerUntil=GetTickCount64()+3300;refresh();
    }
    bool requestFrames(){
        if(!frameTimer)frameTimer=SetTimer(hwnd,5,15,nullptr)!=0;
        return frameTimer;
    }
    void retireFrames(){
        if(frameTimer&&!windowFade.active()&&!creditFade.active()){
            KillTimer(hwnd,5);frameTimer=false;
        }
    }
    void stopCreditTimer(){
        if(creditTimer)KillTimer(hwnd,4);
        creditTimer=false;
    }
    bool pointingAtLink() const {
        return v.attribution&&projectLinkBoundsFor(v.logicalH).has(v.mx,v.my);
    }
    void finishCredit(bool visible){
        creditFade.finish();v.blendingCredit=false;
        surface.releasePatch();
        v.attribution=visible;pendingCredit=false;holdCredit=false;
        if(!visible)stopCreditTimer();
        retireFrames();refresh();
    }
    void fadeCredit(bool visible){
        if(!visible){stopCreditTimer();holdCredit=false;}
        if(!live||!IsWindowVisible(hwnd)||IsIconic(hwnd)||covered||hidden||locked||screenOff||!requestFrames()){
            finishCredit(visible);return;
        }
        const BYTE start=creditFade.active()?creditFade.alpha:(visible?0:255);
        creditFade.start(start,visible?255:0,visible?200:180,GetTickCount64());
        v.blendingCredit=true;
        refresh();
    }
    void resumeExpiry(){
        if(holdCredit&&!pointingAtLink()&&down!=ProjectLink)fadeCredit(false);
    }
    void credit(){
        // M12：存在真实高危保护倒计时期间抑制署名浮层，避免遮挡「取消关机」按钮
        if(v.shutdownDeadline&&!v.pinDrillActive)return;
        stopCreditTimer();holdCredit=false;
        if(!v.attribution)pendingCredit=true;
        v.attribution=true;
        if(creditFade.active()&&!creditFade.to)fadeCredit(true);
        refresh();
    }
    void clearWindowLayer(){
        if(!temporaryLayer)return;
        temporaryLayer=false;
        const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style&~LONG_PTR(WS_EX_LAYERED));
    }
    void finishWindow(){
        windowFade.finish();
        if(target==WindowTarget::Closed){DestroyWindow(hwnd);return;}
        if(target==WindowTarget::Minimized){
            target=WindowTarget::Visible;
            ShowWindow(hwnd,SW_MINIMIZE);
        }
        clearWindowLayer();retireFrames();refresh();
    }
    void transition(WindowTarget next){
        // L02：任何路径触发最小化（含点击最小化按钮）前统一结束底边拖拽并释放捕获
        if(next==WindowTarget::Minimized)abortBottomDrag();
        if(target==WindowTarget::Closed||(!live&&next==WindowTarget::Visible))return;
        if(windowFade.active()&&target==next)return;
        target=next;
        const bool entering=next==WindowTarget::Visible;
        if(!live||locked||screenOff||IsIconic(hwnd)||(!entering&&(!IsWindowVisible(hwnd)||covered))){
            finishWindow();return;
        }
        const BYTE start=windowFade.active()?windowFade.alpha:(entering?0:255);
        if(!temporaryLayer){
            const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
            if(style&WS_EX_LAYERED){finishWindow();return;}
            SetLastError(ERROR_SUCCESS);
            if(!SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style|WS_EX_LAYERED)&&GetLastError()!=ERROR_SUCCESS){
                finishWindow();return;
            }
            temporaryLayer=true;
        }
        if(!SetLayeredWindowAttributes(hwnd,0,start,LWA_ALPHA)||!requestFrames()){
            finishWindow();return;
        }
        windowFade.start(start,entering?255:0,entering?220:170,GetTickCount64());
    }
    void animationFrame(ULONGLONG now){
        if(windowFade.active()){
            windowFade.advance(now);
            if(!SetLayeredWindowAttributes(hwnd,0,windowFade.alpha,LWA_ALPHA)||!windowFade.active()){
                bool closing=target==WindowTarget::Closed;
                finishWindow();
                if(closing)return;
            }
        }
        if(creditFade.active()){
            creditFade.advance(now);
            if(!creditFade.active()||hidden||IsIconic(hwnd)||covered||screenOff||locked){
                finishCredit(creditFade.to!=0);
            }else if(surface.hasPatch()){
                InvalidateRect(hwnd,&surface.patchBounds(),FALSE);
            }
        }
        retireFrames();
    }
    void openProject(){
#ifdef SCOPE_VERIFY
        if(testing){++testOpens;testTarget=ProjectUrl;return;}
#endif
        if((INT_PTR)ShellExecuteW(hwnd,L"open",ProjectUrl,nullptr,nullptr,SW_SHOWNORMAL)<=32){
            finishCredit(false);
            notify(L"未能打开项目网址，请检查 Windows 默认浏览器设置");
        }
    }
    void select(Page page) {
        cancelTablePress();
        stopMarquee();
        v.focusDisk=v.focusThread=-1;
        v.page=page;v.scroll=0;wheel=0;
        // M09：每次切入启动页都同步刷新最新系统状态，支持合并并发扫描请求
        if(page==Page::Startup&&!testing) {
            if(v.startupSnap.atMs==0)v.startupSnap.loading=true;
            startupMgr.scanAsync(hwnd,StartupUpdated);
        }
        clampAllScrolls();
        mode();refresh();
    }
    void scroll(int count) {
        if(v.page==Page::Processes) {
            v.procScroll=std::clamp(v.clampedProcScroll()+count,0,v.procScrollLimit());
            refresh();return;
        }
        if(v.page==Page::Startup) {
            v.startupScroll=std::clamp(v.clampedStartupScroll()+count,0,v.startupScrollLimit());
            refresh();return;
        }
        v.scroll=std::clamp(v.scroll+count,0,v.scrollLimit(data));refresh();
    }
    void recordPosition() {
        if(IsIconic(hwnd))return;
        RECT r{};GetWindowRect(hwnd,&r);
        opt.x=r.left;opt.y=r.top;
        double k=max(1L,r.right-r.left)/1120.;
        opt.extraH=max(0,int(lround((r.bottom-r.top)/k-620.)));
        v.logicalH=620.f+float(opt.extraH);
        clampAllScrolls();
        opt.hasPosition=true;opt.dirty=true;
    }
    void position(int corner=-1,HMONITOR monitor=nullptr,bool initial=false) {
        RECT r{};GetWindowRect(hwnd,&r);
        if(!monitor) {
            if(initial) {
                POINT pt{opt.x+Widths[opt.scale]/2,opt.y+int(Widths[opt.scale]*.28)};
                monitor=opt.hasPosition?MonitorFromPoint(pt,MONITOR_DEFAULTTOPRIMARY):
                                        MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
            }
            else monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        }
        auto wr=workArea(monitor);
        const int aw=wr.right-wr.left,ah=wr.bottom-wr.top;
        double k=Widths[opt.scale]/1120.;
        k=min(k,min(aw/1120.,ah/620.));
        int w=int(lround(k*1120.));
        int minH=int(lround(k*620.));
        int h=std::clamp(int(lround(k*(620.+opt.extraH))),minH,ah);
        v.logicalH=max(620.f,float(h/max(0.01,k)));
        clampAllScrolls();
        int left=initial?opt.x:r.right-w,top=initial?opt.y:r.top;
        if(initial&&!opt.hasPosition)corner=1;
        if(corner>=0){left=(corner&1)?wr.right-w:wr.left;top=(corner&2)?wr.bottom-h:wr.top;}
        left=std::clamp(left,int(wr.left),int(wr.right)-w);
        top=std::clamp(top,int(wr.top),int(wr.bottom)-h);
        SetWindowPos(hwnd,v.top?HWND_TOPMOST:HWND_NOTOPMOST,left,top,w,h,SWP_NOACTIVATE);
        if(!initial)recordPosition();
        mode();refresh();
    }
    void shiftScreen(){
        vector<HMONITOR> screens;
        EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR h,HDC,LPRECT,LPARAM p)->BOOL{
            reinterpret_cast<vector<HMONITOR>*>(p)->push_back(h);return TRUE;
        },LPARAM(&screens));
        auto current=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        if(screens.size()<2){notify(L"当前只有一个可用屏幕");return;}
        auto it=std::find(screens.begin(),screens.end(),current);
        auto next=it==screens.end()||++it==screens.end()?screens.front():*it;
        position(1,next);
    }
    void toggleBridge(){
        if(output.active()) {output.stop();v.bridge=false;notify(L"已停止向 AIDA64 增强模板输出");}
        else if(!testing) {
            const wchar_t* info=L"只看当前监控窗口，请选“否”。这不影响图表、刷新速度或显卡采样。\n\n"
                                 L"只有在 AIDA64 中导入了 CornerScope-Plus.spzip，才需要把显卡数据传给该模板。"
                                 L"启用后会更新 AIDA64 的 DW1–DW9、Str1–Str10 导入值，最小化后也会继续采集。\n\n"
                                 L"已占用的导入项不会被覆盖。正常退出时回收本次写入的值。是否启用输出？";
            if(showModalBox(info,L"向 AIDA64 增强模板输出显卡数据",MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION)!=IDYES)return;
            if(output.start()){v.bridge=true;notify(L"已向 AIDA64 增强模板输出，可最小化本窗口");}
            else notify(L"无法使用导入槽。请检查 AIDA64 的自定义值是否已被占用。");
        }
        mode();
    }
    void chooseOverviewGpu(int slot) {
        if(data.hw.gpus.size()<2)return;
        HMENU root=CreatePopupMenu();
        int cur=v.resolvedGpu(data.hw,slot);
        for(size_t i=0;i<data.hw.gpus.size()&&i<MaxGpus;i++) {
            const auto& g=data.hw.gpus[i];
            wstring label=g.shortLabel+L"    "+g.name;
            if(g.hasAstral16Pin)label+=L"  [夜神 16Pin]";
            else if(g.kind==GpuKind::Integrated)label+=L"  [核显]";
            else if(g.kind==GpuKind::Npu)label+=L"  [NPU]";
            AppendMenuW(root,MF_STRING|(int(i)==cur?MF_CHECKED:0),
                        AssignOverviewGpu+slot*int(MaxGpus)+int(i),label.c_str());
        }
        popup(root);
    }
    void assignOverviewGpu(int slot,int gpuIdx) {
        if(gpuIdx<0||size_t(gpuIdx)>=data.hw.gpus.size())return;
        vector<int> order;
        for(int i=0;size_t(i)<data.hw.gpus.size();i++)order.push_back(v.resolvedGpu(data.hw,i));
        if(slot<0||size_t(slot)>=order.size())return;
        auto it=std::find(order.begin(),order.end(),gpuIdx);
        if(it!=order.end())std::iter_swap(it,order.begin()+slot);
        else order[slot]=gpuIdx;
        v.overviewGpus=std::move(order);
        opt.dirty=true;mode();refresh();
    }
    void action(int id) {
        if(id>=PickDisk&&id<PickDisk+int(MaxDisks)){
            int k=id-PickDisk;
            select(Page::Disk);v.focusDisk=k;
            // L03：点击第 4 块及以后的磁盘时自动滚入可视区域
            int perPage=max(3,int((v.logicalH-66.f)/188.f));
            if(k>=perPage)v.scroll=std::clamp(k-perPage+1,0,v.scrollLimit(data));
            refresh();return;
        }
        if(id>=PickNic&&id<PickNic+int(MaxNics)){
            v.activeNic=id-PickNic;select(Page::Net);return;
        }
        if(id>=PickGpu&&id<PickGpu+int(MaxGpus)){
            v.activeGpu=id-PickGpu;select(Page::Gpu);return;
        }
        if(id>=PickOverviewGpu&&id<PickOverviewGpu+int(MaxGpus)){
            chooseOverviewGpu(id-PickOverviewGpu);return;
        }
        if(id>=AssignOverviewGpu&&id<AssignOverviewGpu+int(MaxGpus*MaxGpus)){
            int rem=id-AssignOverviewGpu;
            assignOverviewGpu(rem/int(MaxGpus),rem%int(MaxGpus));return;
        }
        if(id>=FocusThread&&id<FocusThread+64){
            select(Page::Cpu);v.focusThread=id-FocusThread;return;
        }
        if(id>=FocusModule&&id<FocusModule+int(MaxGpus)*ModuleCount){
            int rem=id-FocusModule;
            int gi=rem/ModuleCount, module=rem%ModuleCount;
            v.activeGpu=gi;
            v.gpuGrid=false;select(Page::Gpu);
            if(v.fixedGpuSlot(data.hw,0))return;
            auto it=std::find(v.slots.begin(),v.slots.end(),module);
            if(it!=v.slots.end())std::iter_swap(it,v.slots.begin());
            else v.slots[0]=module;
            return;
        }
        if(id>=PickSlot&&id<PickSlot+4){chooseGpu(id-PickSlot);return;}
        if(id>=ChooseModule&&id<ChooseModule+4*ModuleCount) {
            int slot=(id-ChooseModule)/ModuleCount,metric=(id-ChooseModule)%ModuleCount;
            if(v.fixedGpuSlot(data.hw,slot))return;
            auto it=std::find(v.slots.begin(),v.slots.end(),metric);
            if(it!=v.slots.end())std::iter_swap(it,v.slots.begin()+slot);
            else v.slots[slot]=metric;
            opt.dirty=true;refresh();return;
        }
        if(id>=ProfileBase&&id<ProfileBase+int(std::size(ProfileLabels))){
            v.profile=SensorMode(id-ProfileBase);v.pmAllowed=false;v.pmUntil=0;
            opt.dirty=true;mode();refresh();return;
        }
        if(id>=FirstPage&&id<FirstPage+Pages){select(Page(id-FirstPage));return;}
        if(id>=ProcColSortBase&&id<ProcColSortBase+ProcColCount) {
            ProcSortCol col=ProcSortCol(id-ProcColSortBase);
            if(v.procSortCol==col)v.procSortAsc=!v.procSortAsc;
            else {
                v.procSortCol=col;
                v.procSortAsc=(col==ProcSortCol::Name); // 名称默认升序分三大类；资源数值列首次点击默认降序！
            }
            v.procScroll=0;
            rebuildProcRows();
            refresh();return;
        }
        if(id>=StartupColSortBase&&id<StartupColSortBase+StartupColCount) {
            StartupSortCol col=StartupSortCol(id-StartupColSortBase);
            if(v.startupSortCol==col)v.startupSortAsc=!v.startupSortAsc;
            else {v.startupSortCol=col;v.startupSortAsc=true;}
            v.startupScroll=0;
            rebuildStartupOrder();
            refresh();return;
        }
        if(id==StartupRefreshBtn) {
            if(!testing) {
                v.startupSnap.loading=true;
                startupMgr.scanAsync(hwnd,StartupUpdated);
            }
            refresh();return;
        }
        if(id==RetrySampling) {
            if(!v.samplingFailed)return;
            drillMode=0;drillUntil=drillShutdownEnd=0;
            v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};
            v.shutdownDeadline=0;v.shutdownGpu=-1;
            v.samplingFailed=false;
            feed.restart(hwnd);
            notify(L"正在重新启动硬件采集线程…");
            refresh();return;
        }
        if(id==ProcCtxRecoverShell) {
            runExplorerRecovery();
            refresh();return;
        }
        if(id==ProcTableArea||id==StartupTableArea)return;
        if(id>=ScaleBase&&id<ScaleBase+6){opt.scale=id-ScaleBase;opt.dirty=true;position();return;}
        if(id>=CornerBase&&id<CornerBase+4){position(id-CornerBase);return;}
        if(id>=TimeBase&&id<TimeBase+3){v.span=Spans[id-TimeBase];opt.dirty=true;refresh();return;}
        if(id>=RateBase&&id<RateBase+int(std::size(IntervalsMs))){v.intervalMs=IntervalsMs[id-RateBase];opt.dirty=true;mode();refresh();return;}
        switch(id) {
        case Period:case Menu:case ChooseRate:case ChooseProfile:menu(id);return;
        case ToggleGpuGrid:v.gpuGrid=!v.gpuGrid;opt.dirty=true;mode();break;
        case ToggleCpuLabels:v.cpuLabels=!v.cpuLabels;opt.dirty=true;break;
        case Toggle16Pin:v.show16Pin=!v.show16Pin;opt.dirty=true;break;
        case TogglePinShutdown:
            v.pinCfg.autoShutdown=!v.pinCfg.autoShutdown;opt.dirty=true;
            // H03：关闭自动关机保护时立即撤销任何在途关机线程与待执行倒计时
            if(!v.pinCfg.autoShutdown) {
                abortPendingShutdown(true);
                pinGuard.clearAllShutdowns();
                if(!v.pinDrillActive){v.shutdownDeadline=0;v.shutdownGpu=-1;}
            }
            notify(v.pinCfg.autoShutdown
                   ? fmt(L"已开启高危过流 (≥%.1fA) 自动降功耗并关机保护",v.pinCfg.criticalAmps)
                   : L"已关闭高危过流自动关机保护（已解除任何待执行倒计时，仍保留报警）");
            return;
        case AbortPinShutdown:
            if(v.pinDrillActive&&!pinGuard.hasActiveShutdown()) {
                drillMode=0;drillUntil=0;drillShutdownEnd=0;v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};
                v.shutdownDeadline=0;v.shutdownGpu=-1;
                notify(L"【演习】取消关机按钮响应成功！已恢复真实传感器读数");
                refresh();return;
            }
            // H01：一次取消所有已进入倒计时的显卡，并撤销任何在途关机线程！
            abortPendingShutdown(true);
            pinGuard.cancelAllShutdowns(GetTickCount64());
            v.shutdownDeadline=0;v.shutdownGpu=-1;
            notify(L"已取消全部显卡的本次自动关机，请立刻停载并检查 16Pin 供电线");return;
        case PinDrillWarm:startPinDrill(1);return;
        case PinDrillRisk:startPinDrill(2);return;
        case PinDrillCrit:startPinDrill(3);return;
        case PinDrillStop:startPinDrill(0);return;
        case ThemeAuto:case ThemeLight:case ThemeDark:
            v.themeMode=id==ThemeDark?ThemeMode::Dark:id==ThemeAuto?ThemeMode::Auto:ThemeMode::Light;
            opt.dirty=true;applyTheme();
            notify(id==ThemeDark?L"已切换为深色模式":id==ThemeAuto?L"外观主题已设为跟随 Windows 系统":L"已切换为浅色模式");
            refresh();return;
        case ToggleAutoStart:
            startMaintenanceAsync(L"toggle-autostart",false);
            return;
        case ToggleElevatedLaunch:
            startMaintenanceAsync(L"toggle-elevlaunch",true);
            return;
        case SyncManagedCopy:
            startMaintenanceAsync(L"sync-managed",true);
            return;
        case RestartElevated:
            startMaintenanceAsync(L"restart-elevated",true);
            return;
        case StartupHelp: {
            auto mDir=startup::managedInstallDir();
            showModalBox(fmt(
                L"CornerScope 通过 Windows 原生任务计划程序（Task Scheduler）提供两种正规免 UAC 机制：\n\n"
                L"1. 开机自启（管理员 · 免 UAC）：\n"
                L"   注册当前用户登录触发任务（交互式最高权限、无 72 小时超时、电池模式可用），彻底避免传统自启因 UAC 拦截导致开机起不来的问题。\n\n"
                L"2. 双击免 UAC 管理员启动（只需授权一次）：\n"
                L"   首次勾选时申请一次 UAC 授权，之后无论双击原目录图标还是桌面快捷方式，程序都会自动静默切入管理员模式（解锁全部 6 项底层 GPU 指标与 16Pin 紧急降功耗），全程不再弹 UAC，也无需手动改文件兼容性属性。\n\n"
                L"安全保护：\n"
                L"   为防止普通程序篡改便携目录借机提权，启用上述任一项时程序会自动同步一份只读受保护副本到：\n   %s\n"
                L"   两项均取消勾选后会自动卸载任务并清理受保护副本；若您手动替换了新版程序，右键点「同步更新受保护托管副本」即可一键同步。",
                mDir.empty()?L"C:\\Program Files\\CornerScope":mDir.c_str()).c_str(),
                L"开机自启与免 UAC 管理员说明",MB_OK|MB_ICONINFORMATION);
            return;
        }
        case ResetHeight:
            opt.extraH=0;opt.dirty=true;position();return;
        case PinSettingsInfo:
            showModalBox(fmt(
                L"夜神 16Pin (12V-2x6) 六针电流由板载 ITE IT8915 传感芯片通过原生 NVAPI I2C 直读，无需运行 GPU Tweak III 或 AIDA64。\n\n"
                L"当前四档安全分级：\n"
                L"• 绿色（低于提醒阈值）< %.1f A\n"
                L"• 黄色（有压力，仅变色不警告）：%.1f ～ %.2f A\n"
                L"• 红色（有风险）：≥ %.1f A（或总电流 ≥ %.0f A 时任一针 < %.1f A 虚接）\n"
                L"   连续超线 %d 秒后弹出通知并轻响提示音，%d 分钟内防骚扰不重复打扰。\n"
                L"• 深红黑（极高风险）：≥ %.1f A\n"
                L"   连续超线 %d 秒立刻弹窗并持续尖锐报警（无防骚扰冷却）。\n"
                L"   开启自动保护后，倒计时 %d 秒结束时尝试降低功率限制，并再次核实是否需要关机。\n"
                L"   只有逐针原生读数连续有效且显卡身份明确时才允许自动操作。身份不明、备用数据和演习只提示。\n\n"
                L"注：软件级关机保护无法在系统死机时生效，不等同于电源硬件物理断电。",
                v.pinCfg.warmAmps,v.pinCfg.warmAmps,v.pinCfg.riskAmps-0.01,
                v.pinCfg.riskAmps,v.pinCfg.openCircuitTotalAmps,v.pinCfg.openCircuitPinAmps,
                v.pinCfg.riskHoldSec,v.pinCfg.riskCooldownSec/60,
                v.pinCfg.criticalAmps,v.pinCfg.criticalHoldSec,v.pinCfg.shutdownDelaySec).c_str(),
                L"16Pin 针脚电流安全保护",MB_OK|MB_ICONINFORMATION);
            return;
        case KeepSampling:
            v.background=!v.background;opt.dirty=true;mode();
            notify(v.background?L"最小化后继续记录，锁屏或关屏仍暂停":L"最小化后暂停常规采集");return;
        case KeepCovered:
            v.keepCovered=!v.keepCovered;opt.dirty=true;mode();
            notify(v.keepCovered?L"被遮挡时保留历史，停止绘图":L"完全遮挡后暂停常规采集");return;
        case Pin:
            v.top=!v.top;opt.dirty=true;
            SetWindowPos(hwnd,v.top?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);break;
        case Minimize:transition(WindowTarget::Minimized);return;
        case ProjectLink:openProject();return;
        case CreditBody:return;
        case Close:PostMessageW(hwnd,WM_CLOSE,0,0);return;
        case NextScreen:shiftScreen();break;
        case PM:
            v.pmAllowed=!v.pmAllowed;
            v.pmUntil=v.pmAllowed?GetTickCount64()+ULONGLONG(v.span)*1000:0;
            mode();
            notify(v.pmAllowed?fmt(L"加长采样 %d 秒，结束后恢复%s",v.span,ProfileLabels[int(v.profile)]):
                    wstring(L"已恢复")+ProfileLabels[int(v.profile)]);break;
        case Bridge:toggleBridge();break;
        case SortCommit:case SortRam:v.byCommit=id==SortCommit;v.scroll=0;break;
        case ScrollDown:scroll(5);break;
        case ScrollUp:scroll(-5);break;
        case Sensor: {
            const Sample* last=data.series.empty()?nullptr:&data.series.back();
            auto info=fmt(L"CPU 温度    %s\n\n",cpu_thermal::sourceName(last));
            info+=L"CPU、CCD、内存条和硬盘温度来自 AIDA64。打开「文件 → 设置 → 硬件监视工具 → 外部程序」，勾选「允许共享内存」和对应温度，点击「应用」。\n\n"
                  L"Windows 提供 CPU、内存、磁盘、网卡和 GPU 引擎统计。CPU 封装功耗还可使用 Windows EMI。进程磁盘和网络速率优先使用管理员模式下的 ETW。\n\n"
                  L"NVIDIA 显存温度优先按 PCI 地址匹配 NVAPI 物理显卡。无可用读数时尝试 AIDA64，多卡需唯一型号。悬停显存温度可看来源。\n\n"
                  L"NVIDIA 驱动提供 NVML、GPM 和 NVAPI。光追等 6 项还需 CUPTI 及配套库，按 F1 查看安装方法。其他显卡使用 WDDM。夜神六针通过 NVAPI I²C 读取。\n\n"
                  L"将鼠标移到横线、空图表或受限读数上，可查看该项的来源和设置方法。";
            showModalBox(info.c_str(),L"数据来源",MB_OK|MB_ICONINFORMATION);break;
        }
        case About:credit();return;
        case Help: {
            auto path=std::filesystem::path(exePath()).parent_path()/L"使用说明.md";
            if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) {
                if((INT_PTR)ShellExecuteW(hwnd,L"open",L"notepad.exe",(L"\""+path.wstring()+L"\"").c_str(),nullptr,SW_SHOWNORMAL)>32)return;
            }
            showModalBox(L"点击左栏切换页面，拖动底边可向下自由拉伸，右键打开菜单。\n多卡时点击总览 GPU 旁的「切换 GPU」可自选显示哪张卡；拉高到足够高度时自动展开更多 GPU。",L"CornerScope",MB_OK);break;
        }
        }
        refresh();
    }
    void popup(HMENU root){
        if(v.shutdownDeadline&&!v.pinDrillActive){DestroyMenu(root);return;}
        anyMenuOpen=true;
        POINT p{};GetCursorPos(&p);
        UINT cmd=TrackPopupMenuEx(root,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_RIGHTALIGN,p.x,p.y,hwnd,nullptr);
        DestroyMenu(root);anyMenuOpen=false;
        if(cmd)action(int(cmd));
    }
    void chooseGpu(int slot) {
        if(v.fixedGpuSlot(data.hw,slot))return;
        HMENU root=CreatePopupMenu();
        for(int i=0;i<ModuleCount;i++){
            if(i&&i%5==0)AppendMenuW(root,MF_SEPARATOR,0,nullptr);
            AppendMenuW(root,MF_STRING|(v.slots[slot]==i?MF_CHECKED:0),
                        ChooseModule+slot*ModuleCount+i,ModuleNames[i]);
        }
        popup(root);
    }
    void menu(int which) {
        auto root=CreatePopupMenu();
        auto item=[](HMENU m,int id,const wstring& name,bool check=false) {
            AppendMenuW(m,MF_STRING|(check?MF_CHECKED:0),id,name.c_str());
        };
        auto sub=[](HMENU parent,HMENU child,const wchar_t* label){AppendMenuW(parent,MF_POPUP,UINT_PTR(child),label);};
        auto fill=[&](HMENU dest,int section){
            if(section==Period){
                for(int i=0;i<3;i++)item(dest,TimeBase+i,fmt(L"%d 秒",Spans[i]),v.span==Spans[i]);
            } else if(section==ChooseRate){
                for(int i=0;i<int(std::size(IntervalsMs));i++)
                    item(dest,RateBase+i,L"每 "+intervalText(IntervalsMs[i]),v.intervalMs==IntervalsMs[i]);
            } else {
                item(dest,ProfileBase+2,L"全项常开    25 项随刷新更新（持续启用 CUPTI，额外功耗较高）",!v.pmAllowed&&v.profile==SensorMode::Full);
                item(dest,ProfileBase+3,L"全项分时    6 项每 "+intervalText(detailPeriodMs(SensorMode::Paced,v.intervalMs))+L"读取",!v.pmAllowed&&v.profile==SensorMode::Paced);
                item(dest,ProfileBase+1,L"轻量常开    19 项 GPM 与系统指标（低功耗无卡顿）",!v.pmAllowed&&v.profile==SensorMode::Gpm);
                item(dest,ProfileBase,L"系统监控    仅 Windows 引擎，不启用 GPM / CUPTI 深度采集",!v.pmAllowed&&v.profile==SensorMode::Windows);
                AppendMenuW(dest,MF_SEPARATOR,0,nullptr);
                item(dest,PM,v.pmAllowed?L"结束加长采样":fmt(L"加长采样 %d 秒    52 ms 采样窗",v.span),v.pmAllowed);
            }
        };
        if(which!=Menu){fill(root,which);popup(root);return;}
        auto scale=CreatePopupMenu(),corners=CreatePopupMenu();
        for(int i=0;i<6;i++)item(scale,ScaleBase+i,Sizes[i],opt.scale==i);
        AppendMenuW(scale,MF_SEPARATOR,0,nullptr);
        item(scale,ResetHeight,L"恢复默认最小高度（取消纵向拉伸）",opt.extraH==0);
        for(int i=0;i<4;i++)item(corners,CornerBase+i,Corners[i]);
        item(corners,NextScreen,L"移到下一块屏幕");
        item(root,Pin,L"保持置顶\tP",v.top);
        item(root,ToggleGpuGrid,L"显卡页显示全部模块",v.gpuGrid);
        item(root,ToggleCpuLabels,L"显示各逻辑处理器的百分比",v.cpuLabels);
        sub(root,scale,L"面板尺寸（底边可向下拉伸）");sub(root,corners,L"贴靠桌角");
        if(data.hw.gpus.size()>1) {
            auto gpuSel=CreatePopupMenu();
            int cur=v.resolvedGpu(data.hw,0);
            for(size_t i=0;i<data.hw.gpus.size()&&i<MaxGpus;i++) {
                item(gpuSel,AssignOverviewGpu+int(i),data.hw.gpus[i].shortLabel+L"    "+data.hw.gpus[i].name,int(i)==cur);
            }
            sub(root,gpuSel,L"总览主显卡选择");
        }
        auto pinMenu=CreatePopupMenu();
        item(pinMenu,Toggle16Pin,L"显示夜神 16Pin 针脚电流条",v.show16Pin);
        item(pinMenu,TogglePinShutdown,fmt(L"高危过流 (≥%.1fA) 自动降功耗并关机（默认关闭）",v.pinCfg.criticalAmps),v.pinCfg.autoShutdown);
        AppendMenuW(pinMenu,MF_SEPARATOR,0,nullptr);
        item(pinMenu,PinDrillWarm,L"演习：黄色偏高态（8.50A，仅变色不警告）",drillMode==1);
        item(pinMenu,PinDrillRisk,L"演习：红色风险警报（9.80A，柔和声音+通知）",drillMode==2);
        item(pinMenu,PinDrillCrit,L"演习：深红黑高危警报（13.20A，刺耳警报+倒计时，不关机）",drillMode==3);
        if(v.samplingFailed)for(int cmd:{PinDrillWarm,PinDrillRisk,PinDrillCrit})
            EnableMenuItem(pinMenu,cmd,MF_BYCOMMAND|MF_GRAYED);
        if(drillMode)item(pinMenu,PinDrillStop,L"结束警报演习（恢复真实读数）");
        AppendMenuW(pinMenu,MF_SEPARATOR,0,nullptr);
        item(pinMenu,PinSettingsInfo,L"查看四档分级阈值与保护说明…");
        sub(root,pinMenu,L"16Pin 针脚保护");

        auto duration=CreatePopupMenu(),rate=CreatePopupMenu(),profile=CreatePopupMenu();
        fill(duration,Period);fill(rate,ChooseRate);fill(profile,ChooseProfile);
        sub(root,duration,fmt(L"历史时长    %d 秒",v.span).c_str());
        sub(root,rate,(L"刷新间隔    "+intervalText(v.intervalMs)).c_str());
        auto current=wstring(L"显卡采样    ")+(v.pmAllowed?L"加长采样":ProfileLabels[int(v.profile)]);
        sub(root,profile,current.c_str());
        item(root,KeepCovered,L"被遮挡时继续记录",v.keepCovered);
        item(root,KeepSampling,L"最小化后继续记录",v.background);

        auto themeMenu=CreatePopupMenu();
        item(themeMenu,ThemeLight,L"浅色模式",v.themeMode==ThemeMode::Light);
        item(themeMenu,ThemeDark,L"深色模式",v.themeMode==ThemeMode::Dark);
        item(themeMenu,ThemeAuto,L"跟随 Windows 系统",v.themeMode==ThemeMode::Auto);
        sub(root,themeMenu,v.themeMode==ThemeMode::Dark?L"外观主题    深色":
                           v.themeMode==ThemeMode::Auto?(v.darkTheme?L"外观主题    跟随系统 (深色)":L"外观主题    跟随系统 (浅色)"):
                                                         L"外观主题    浅色");

        auto startMenu=CreatePopupMenu();
        startup::TaskStatus st{};
        bool haveSt=false;
        ULONGLONG stAt=0;
        {
            std::lock_guard<std::mutex> lk(maint->mtx);
            st=maint->cachedStatus;
            haveSt=maint->cachedStatusValid;
            stAt=maint->cachedStatusAt;
        }
        if(!testing&&(!haveSt||GetTickCount64()>stAt+5000ull)) {
            startMaintenanceAsync(L"refresh-status",false,true);
        }
        AppendMenuW(startMenu,MF_STRING|MF_GRAYED,0,
                    v.elevated?L"当前权限 · 管理员":L"当前权限 · 普通用户（部分指标可能受限）");
        AppendMenuW(startMenu,MF_SEPARATOR,0,nullptr);
        item(startMenu,ToggleAutoStart,L"开机自启（管理员 · 免 UAC）",haveSt&&st.autoStartEnabled);
        item(startMenu,ToggleElevatedLaunch,L"双击免 UAC 管理员启动（只需授权一次）",haveSt&&st.elevLaunchEnabled);
        if(haveSt&&(st.autoStartEnabled||st.elevLaunchEnabled)&&!st.matchesManagedBinary) {
            item(startMenu,SyncManagedCopy,L"同步更新受保护托管副本至当前版本…");
        }
        if(!v.elevated) {
            item(startMenu,RestartElevated,L"立即以管理员身份重启（本次申请 UAC）");
        }
        AppendMenuW(startMenu,MF_SEPARATOR,0,nullptr);
        item(startMenu,StartupHelp,L"说明：开机自启与免 UAC 安全机制…");
        wstring startLabel=L"启动与权限";
        if(haveSt&&st.autoStartEnabled&&st.elevLaunchEnabled)startLabel+=L"    自启 + 免 UAC";
        else if(haveSt&&st.autoStartEnabled)startLabel+=L"    已开自启";
        else if(haveSt&&st.elevLaunchEnabled)startLabel+=L"    已免 UAC";
        sub(root,startMenu,startLabel.c_str());

        AppendMenuW(root,MF_SEPARATOR,0,nullptr);
        item(root,Bridge,v.bridge?L"停止向 AIDA64 增强模板输出":L"向 AIDA64 增强模板输出…",v.bridge);
        item(root,Sensor,L"数据来源");item(root,Help,L"使用说明\tF1");
        item(root,About,L"作者署名    AAL");
        AppendMenuW(root,MF_SEPARATOR,0,nullptr);item(root,Close,L"退出\tAlt + F4");
        popup(root);
    }
    void point(LPARAM l) {
        RECT r{};GetClientRect(hwnd,&r);
        float k=max(1L,r.right)/1120.f;
        lastClientX=GET_X_LPARAM(l);
        lastClientY=GET_Y_LPARAM(l);
        v.mxPx=lastClientX;
        v.myPx=lastClientY;
        v.viewScale=k;
        v.mx=lastClientX/k;
        v.my=lastClientY/k;
        v.logicalH=max(620.f,r.bottom/k);
    }
    void paint() {
        PAINTSTRUCT ps{};auto dc=BeginPaint(hwnd,&ps);RECT r{};GetClientRect(hwnd,&r);
        if(r.right>0&&r.bottom>0&&!IsIconic(hwnd)&&!covered&&!hidden&&!locked&&!screenOff) {
            if(pendingCredit){
                pendingCredit=false;
                if(!windowFade.active())fadeCredit(true);
            }
            if(redraw||r.right!=surface.width||r.bottom!=surface.height) {
                surface.begin(r.right,r.bottom);
                v.viewScale=max(1L,r.right)/1120.f;
                v.logicalH=surface.logicalHeight();
                render(surface,data,v);redraw=!surface.end();
            }
            if(v.blendingCredit)surface.blendPatch(creditFade.alpha);
            surface.blit(dc);
            if(v.attribution&&!creditTimer&&!holdCredit&&(!creditFade.active()||creditFade.to))
                creditTimer=SetTimer(hwnd,4,5000,nullptr)!=0;
        }
        EndPaint(hwnd,&ps);
    }
    void consumeSamples() {
        size_t added=feed.pull(data);
        if(!added)return;
        if(v.samplingFailed)v.samplingFailed=false;
#ifdef SCOPE_VERIFY
        evaluatePinsBatch(added,verifyDecisionTime);
#else
        evaluatePinsBatch(added);
#endif
        if(live){visibility();mode();}
        if(v.bridge&&!data.series.empty()&&!output.send(data.series.back())){
            v.bridge=false;mode();notify(L"导入值变化或已被占用，已停止输出");
        }
        if(GetTickCount64()>bannerUntil)v.banner.clear();
        v.scroll=std::clamp(v.scroll,0,v.scrollLimit(data));
        v.sideScroll=std::clamp(v.sideScroll,0.f,v.sideScrollLimit(data));
        refresh();
    }
    ULONGLONG processExitDeadline=0;
    void stopProcessMonitor() {
        // WM_ENDSESSION 与 WM_DESTROY 可以连续到达，两者和之后的析构共享一次等待预算。
        const auto now=GetTickCount64();
        if(!processExitDeadline)processExitDeadline=now+1000;
        const auto remain=now<processExitDeadline?DWORD(processExitDeadline-now):0u;
        if(!procMgr.stopForShutdown(remain))
            OutputDebugStringW(L"CornerScope: process monitor cleanup still pending\n");
    }
    LRESULT proc(UINT msg,WPARAM w,LPARAM l) {
        if(msg==wakeExistingMsg()) {
            if(IsIconic(hwnd))ShowWindow(hwnd,SW_RESTORE);
            else ShowWindow(hwnd,SW_SHOW);
            SetForegroundWindow(hwnd);
            credit();
            return 0;
        }
        if(msg==taskbarCreatedMsg()) {
            if(trayAdded) {
                trayAdded=false;
                NOTIFYICONDATAW add{};add.cbSize=sizeof(add);add.hWnd=hwnd;add.uID=1;
                add.uFlags=NIF_ICON|NIF_TIP;
                add.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101));
                wcscpy_s(add.szTip,L"CornerScope · 16Pin 针脚安全监控");
                if(Shell_NotifyIconW(NIM_ADD,&add)) {
                    trayAdded=true;
                    add.uVersion=NOTIFYICON_VERSION_4;
                    Shell_NotifyIconW(NIM_SETVERSION,&add);
                }
            }
            return 0;
        }
        switch(msg) {
            case WM_ERASEBKGND:return 1;
            case ShowAttribution:credit();return 0;
            case TriggerDrill:startPinDrill(int(w));return 0;
            case CloseForHandoff: {
                // P0-B/P0-G/P0-H/P0-02/P0-04：
                // 0) 持久化 handoffCommitted：一旦前一次交接已提交，绝不允许后续重入请求再次解泊或重建 Reader！
                // 1) RAII 回滚保证只要未在 HandoffGate 成功提交，凡进入过准备阶段均必解冻并调用 mode() 复原；
                // 2) 停稳后、提交前立即拉取并评估 feed.latest 全部滞留样本（含在途已完成采样与第 10 秒 16Pin 高危帧），再二次核验保护状态！
                if(handoffCommitted)return 0;
                pollPendingAsyncOps();
                const DWORD newPid=DWORD(w);
                bool touchedProc=false, touchedFeed=false;
                struct HandoffRollback {
                    App* self;
                    bool* touchedProc;
                    bool* touchedFeed;
                    bool committed=false;
                    ~HandoffRollback() {
                        if(committed||!self||self->handoffCommitted)return;
                        if(*touchedFeed)self->feed.cancelHandoffHold();
                        if(*touchedProc) {
                            self->procMgr.cancelHandoffHold();
                            self->mode();
                        }
                    }
                } rb{this,&touchedProc,&touchedFeed,false};

                auto canAllowHandoff=[&]() -> bool {
                    return !handoffCommitted&&!pinGuard.hasActiveCritical()&&!pinGuard.hasActiveShutdown()&&
                           !shutdownInFlight.load()&&!maint->inUac.load()&&
                           modalDialogDepth==0&&!anyMenuOpen&&!procMenuOpen&&!startupMenuOpen&&!procConfirmOpen&&
                           !procAct->explorerRestarting.load()&&!procAct->busy.load()&&
                           !ProcessManager::hasPendingShellRecovery()&&
                           !startupMgr.isApplying()&&isPidAlive(newPid);
                };

                bool allow=canAllowHandoff();
                if(allow) {
                    touchedProc=true;
                    allow=procMgr.prepareForHandoff(400);
                }
                if(allow) {
                    touchedFeed=true;
                    allow=feed.prepareForHandoff(400);
                }
                if(allow) {
                    // Feed 已停泊（Reader 已彻底关闭且在途样本已入 latest）：先消费全部已到达滞留帧再核验 16Pin 保护状态！
                    size_t lateAdded=feed.pull(data);
                    if(lateAdded) {
                        evaluatePinsBatch(lateAdded);
                        refresh();
                    }
                    pollPendingAsyncOps();
                    allow=canAllowHandoff();
                }
                if(startup::HandoffGate::tryOldCommit(newPid,allow)) {
                    handoffCommitted=true;
                    rb.committed=true;
                    feed.commitHandoffStop();
                    opt.write(v);
                    if(!PostMessageW(hwnd,ExecHandoffClose,0,0))DestroyWindow(hwnd);
                    return 1;
                }
                return 0;
            }
            case ExecHandoffClose:
                // 已在 HandoffGate 原子提交，不可逆销毁窗口退出以把互斥锁交给新实例
                DestroyWindow(hwnd);
                return 0;
            case MaintenanceDone: {
                MaintResult res{};
                {
                    std::lock_guard<std::mutex> lk(maint->mtx);
                    res=maint->res;
                }
                if(res.silent) {
                    if(!testing&&!v.elevated&&!showedMismatchHint&&res.hasStatus&&
                       res.latestStatus.elevLaunchEnabled&&!res.latestStatus.matchesManagedBinary) {
                        showedMismatchHint=true;
                        notify(L"免 UAC 托管副本版本与当前不一致：右键「启动与权限」可一键同步更新");
                        refresh();
                    }
                    return 0;
                }
                if(res.op==L"restart-elevated") {
                    if(res.ok&&res.handoffTriggered)notify(L"已拉起管理员实例，正在无缝接管…");
                    else if(res.cancelled)notify(L"已取消 UAC 授权，继续当前监控");
                    else notify(L"以管理员身份重启失败，继续当前监控");
                } else if(res.op==L"autostart-on") {
                    if(res.ok)notify(L"已开启管理员开机自启（免 UAC，重启登录后自动静默启动）");
                    else if(res.cancelled)notify(L"已取消 UAC 授权，开机自启未更改");
                    else notify(L"开启开机自启失败，请确认账户权限及运行库完整性");
                } else if(res.op==L"autostart-off") {
                    if(res.ok)notify(L"已关闭管理员开机自启");
                    else if(res.cancelled)notify(L"已取消 UAC 授权，开机自启未更改");
                    else notify(L"关闭开机自启失败");
                } else if(res.op==L"elevlaunch-on") {
                    if(res.ok) {
                        if(res.handoffTriggered)notify(L"已启用永久免 UAC 启动，正在无缝切入管理员模式…");
                        else notify(v.elevated?L"已启用永久免 UAC 管理员启动（以后双击零弹窗）"
                                              :L"已启用免 UAC 启动，下次双击图标自动以管理员权限启动");
                    } else if(res.cancelled)notify(L"已取消 UAC 授权，未启用免 UAC 启动");
                    else notify(L"配置免 UAC 管理员启动失败");
                } else if(res.op==L"elevlaunch-off") {
                    if(res.ok)notify(L"已关闭双击免 UAC 管理员启动");
                    else if(res.cancelled)notify(L"已取消 UAC 授权，未更改设置");
                    else notify(L"关闭双击免 UAC 管理员启动失败");
                } else if(res.op==L"sync-managed") {
                    if(res.ok)notify(res.handoffTriggered?L"已同步更新托管副本，正在切入管理员新版…":L"已将受保护托管副本更新至当前版本");
                    else if(res.cancelled)notify(L"已取消 UAC 授权，托管副本未更新");
                    else notify(L"同步更新托管副本失败");
                }
                refresh();return 0;
            }
            case ExecutePowerOff: {
                // 执行回执与采样消息来自不同线程，先处理已经发布的新读数。
                if(uint64_t(w)==shutdownToken.load()&&shutdownInFlight.load()&&!powerOffRequested&&feed.latest.load())
                    consumeSamples();
                ULONGLONG nowTick=GetTickCount64();
#ifdef SCOPE_VERIFY
                if(verifyDecisionTime)nowTick=verifyDecisionTime;
#endif
                const auto decision=shutdownDecision(uint64_t(w),nowTick);
#ifdef SCOPE_VERIFY
                lastDecision=decision;
#endif
                // 延迟到达的旧消息不能撤销较新的保护请求。
                if(decision==ShutdownDecision::Ignored)return 0;
                if(decision==ShutdownDecision::PendingSample) {
                    // 不等待生产者。下一条样本消息将先撤销失效请求，再复核同一令牌。
                    deferredShutdownToken=uint64_t(w);
                    return 0;
                }
                if(decision!=ShutdownDecision::Allowed) {
                    // 任何条件不符（休眠/暂停/取消/超时/原触发卡已恢复或切到非原生回退）立即彻底放弃并清草稿日志！
                    abortPendingShutdown(true);
                    pinGuard.onShutdownFailed(nowTick);
                    return 0;
                }
                auto recheck=[&] {
                    auto late=shutdownDecision(uint64_t(w),GetTickCount64());
                    if(late==ShutdownDecision::PendingSample)deferredShutdownToken=uint64_t(w);
                    return late==ShutdownDecision::Allowed;
                };
                if(!testing&&triggerSystemPowerOff(recheck)) {
                    powerOffRequested=true;
                    pendingShutdownLog=std::move(shutdownDraftLog);
                    shutdownDraftLog.clear();
                    shutdownSubmittedAtMs=nowTick;
                } else if(!deferredShutdownToken) {
                    abortPendingShutdown(true);
                    pinGuard.onShutdownFailed(nowTick);
                    notify(L"自动关机请求未成功，15 秒后将受控重试，请立刻手动停载并检查 16Pin 供电！");
                }
                return 0;
            }
            case ProcUpdated: {
                if(!procMgr.pull(v.procSnap))return 0;
                v.explorerNeedsRecovery=ProcessManager::hasPendingShellRecovery();
                bool wantFreeze=shouldFreezeProc();
                if(wantFreeze)setProcFrozen(true);
                else if(v.procFrozen)setProcFrozen(false);
                if(v.procFrozen&&!v.procRows.empty()) {
                    updateFrozenProcMetrics();
                } else {
                    rebuildProcRows();
                }
                if(v.page==Page::Processes)refresh();
                return 0;
            }
            case StartupUpdated: {
                StartupSnapshot incoming{};
                if(!startupMgr.pull(incoming))return 0;
                if(startupMenuOpen) {
                    // H06：右键菜单打开期间暂存新快照，避免替换底下列表
                    pendingStartupSnap=std::move(incoming);
                    hasPendingStartupSnap=true;
                    return 0;
                }
                v.startupSnap=std::move(incoming);
                rebuildStartupOrder();
                if(v.page==Page::Startup)refresh();
                return 0;
            }
            case StartupActionDone: {
                StartupToggleReport rep{};
                if(!startupMgr.completeAction(uint64_t(w),rep))return 0;
                applyStartupToggleReport(rep);
                return 0;
            }
            case ProcActionDone: {
                completeProcActionWithGen(uint64_t(w));
                return 0;
            }
            case WM_PAINT:paint();return 0;
            case WM_NCHITTEST:return HTCLIENT;
            case WM_SETCURSOR:
                if(LOWORD(l)==HTCLIENT) {
                    POINT pt{};GetCursorPos(&pt);ScreenToClient(hwnd,&pt);
                    if(resizingBottom||inBottomGrip(pt.y)) {
                        SetCursor(LoadCursorW(nullptr,IDC_SIZENS));return TRUE;
                    }
                }
                break;
            case WM_SIZING: {
                if(w==WMSZ_BOTTOM) {
                    auto r=(RECT*)l;
                    auto mon=workArea(MonitorFromRect(r,MONITOR_DEFAULTTONEAREST));
                    double k=max(1L,r->right-r->left)/1120.;
                    int minH=int(lround(k*620.));
                    int maxH=max(minH,int(mon.bottom-r->top));
                    int curH=std::clamp(int(r->bottom-r->top),minH,maxH);
                    r->bottom=r->top+curH;
                    v.logicalH=max(620.f,float(curH/max(0.01,k)));
                    clampAllScrolls();
                    redraw=true;
                    return TRUE;
                }
                break;
            }
            case WM_SHOWWINDOW:
                if(live){hidden=w==FALSE;visibility();mode();refresh();}
                break;
            case WM_SYSCOMMAND:
                if((w&0xfff0)==SC_MINIMIZE&&!IsIconic(hwnd)&&live){
                    abortBottomDrag();
                    transition(WindowTarget::Minimized);return 0;
                }
                break;
            case WM_SIZE:
                if(w==SIZE_MINIMIZED){abortBottomDrag();stopMarquee();}
                if(live){
                    const bool restored=wasMinimized&&w!=SIZE_MINIMIZED;
                    wasMinimized=w==SIZE_MINIMIZED;
                    if(restored)transition(WindowTarget::Visible);
                    RECT rc{};GetClientRect(hwnd,&rc);
                    if(rc.right>0&&rc.bottom>0)v.logicalH=max(620.f,rc.bottom/(rc.right/1120.f));
                    clampAllScrolls();
                    visibility();
                }
                mode();refresh();return 0;
            case WM_ACTIVATE:if(LOWORD(w)!=WA_INACTIVE&&live){visibility();mode();refresh();}break;
            case WM_WTSSESSION_CHANGE:
                if(w==WTS_SESSION_LOCK||w==WTS_SESSION_UNLOCK){locked=w==WTS_SESSION_LOCK;visibility();mode();refresh();}
                return 0;
            case WM_POWERBROADCAST:
                if(w==PBT_POWERSETTINGCHANGE&&l) {
                    auto p=(const POWERBROADCAST_SETTING*)l;
                    if(IsEqualGUID(p->PowerSetting,GUID_CONSOLE_DISPLAY_STATE)&&p->DataLength>=4){
                        screenOff=p->Data[0]==0;visibility();mode();refresh();
                    }
                } else if(w==PBT_APMSUSPEND||w==PBT_APMRESUMEAUTOMATIC){
                    screenOff=w==PBT_APMSUSPEND;visibility();mode();refresh();
                }
                return TRUE;
            case WM_DISPLAYCHANGE:abortBottomDrag();if(!IsIconic(hwnd))position();return 0;
            case WM_DPICHANGED:abortBottomDrag();if(!IsIconic(hwnd))position();return 0;
            case WM_SETTINGCHANGE:
                if(w==SPI_SETWORKAREA){abortBottomDrag();if(!IsIconic(hwnd))position();}
                if(l&&_wcsicmp(reinterpret_cast<const wchar_t*>(l),L"ImmersiveColorSet")==0&&v.themeMode==ThemeMode::Auto) {
                    applyTheme();refresh();
                }
                return 0;
            case WM_EXITSIZEMOVE:recordPosition();mode();refresh();return 0;
            case WM_MOVING: {
                auto r=(RECT*)l;auto wr=workArea(MonitorFromRect(r,MONITOR_DEFAULTTONEAREST));
                int dx=abs(r->left-wr.left)<=12?wr.left-r->left:abs(r->right-wr.right)<=12?wr.right-r->right:0;
                int dy=abs(r->top-wr.top)<=12?wr.top-r->top:abs(r->bottom-wr.bottom)<=12?wr.bottom-r->bottom:0;
                OffsetRect(r,dx,dy);return TRUE;
            }
            case WM_KEYDOWN:
                if(w==VK_ESCAPE&&tablePress){cancelTablePress();return 0;}
                if(w>='1'&&w<='8')select(Page(w-'1'));
                else if(w==VK_CONTROL||w==VK_SHIFT) {
                    if(v.page==Page::Processes&&!v.procFrozen){setProcFrozen(true);refresh();}
                } else if(w=='A'&&(GetKeyState(VK_CONTROL)<0)) {
                    if(v.page==Page::Processes) {
                        v.procSelected.clear();
                        for(const auto& r:v.procRows)if(r.kind!=ProcFlatRow::Kind::Header&&!r.stale)v.procSelected.insert(r.selectKey);
                        syncProcBatchIntent();
                            refresh();
                    } else if(v.page==Page::Startup) {
                        v.startupSelected.clear();
                        for(const auto& it:v.startupSnap.items)v.startupSelected.insert(it.id);
                        refresh();
                    }
                } else if(w==VK_DELETE&&v.page==Page::Processes&&!v.procSelected.empty()) {
                    auto ctx=evaluateProcContext(v.procRows,v.procSelected,v.procSelectionWasBatch);
                    if(ctx.canEndTask)runProcEndOrRestart(ctx);
                } else if(w==VK_F5) {
                    if(v.page==Page::Processes)procMgr.requestImmediateRefresh();
                    else if(v.page==Page::Startup)action(StartupRefreshBtn);
                } else if(w==VK_LEFT||w==VK_RIGHT||w==VK_TAB) {
                    int change=w==VK_LEFT||(w==VK_TAB&&GetKeyState(VK_SHIFT)<0)?-1:1;
                    select(Page((int(v.page)+change+Pages)%Pages));
                } else if(w=='P')action(Pin);
                else if(w==VK_F1)action(Help);
                else if(w==VK_ESCAPE) {
                    if(v.page==Page::Processes&&!v.procSelected.empty()){v.procSelected.clear();syncProcBatchIntent();refresh();}
                    else if(v.page==Page::Startup&&!v.startupSelected.empty()){v.startupSelected.clear();refresh();}
                    else select(Page::Home);
                } else if(w==VK_DOWN||w==VK_UP)scroll(w==VK_DOWN?1:-1);
                else if(w==VK_NEXT||w==VK_PRIOR)scroll(w==VK_NEXT?10:-10);
                else if(w==VK_HOME||w==VK_END)scroll(w==VK_HOME?-100000:100000);
                return 0;
            case WM_KEYUP:
                if((w==VK_CONTROL||w==VK_SHIFT)&&v.page==Page::Processes&&v.procFrozen&&!shouldFreezeProc()) {
                    setProcFrozen(false);
                    rebuildProcRows();
                    refresh();
                }
                return 0;
            case WM_MOUSEWHEEL: {
                if(data.series.empty()||overOverlayPx(lastClientX,lastClientY,v.viewScale))return 0;
                wheel+=GET_WHEEL_DELTA_WPARAM(w);
                int units=wheel/WHEEL_DELTA;wheel%=WHEEL_DELTA;
                if(!units)return 0;
                if(GET_KEYSTATE_WPARAM(w)&MK_CONTROL){action(ScaleBase+std::clamp(opt.scale+units,0,5));return 0;}
                float sideLim=v.sideScrollLimit(data);
                if(v.mx>=0&&v.mx<252&&sideLim>0) {
                    v.sideScroll=std::clamp(v.sideScroll-units*41.f,0.f,sideLim);
                    refresh();return 0;
                }
                if(v.page==Page::Processes||v.page==Page::Startup) {
                    scroll(-units*3);
                    return 0;
                }
                if(v.scrollLimit(data)>0)scroll(-units*(v.page==Page::Ram?3:1));
                else select(Page((int(v.page)-units%Pages+Pages)%Pages));
                return 0;
            }
            case WM_MOUSEMOVE: {
                if(resizingBottom) {
                    POINT pt{};GetCursorPos(&pt);
                    int curH=std::clamp(int(dragStartH+(pt.y-dragStartY)),dragMinH,dragMaxH);
                    double k=max(1,dragW)/1120.;
                    v.logicalH=max(620.f,float(curH/max(0.01,k)));
                    clampAllScrolls();
                    SetWindowPos(hwnd,nullptr,0,0,dragW,curH,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                    SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
                    redraw=true;InvalidateRect(hwnd,nullptr,FALSE);UpdateWindow(hwnd);
                    return 0;
                }
                point(l);
                if(procDragPending||v.procMarquee) {
                    const Rect tbl=procTableRect(v.logicalH);
                    if(!v.procMarquee&&(fabsf(v.mx-dragDownX)>4.f||fabsf(v.my-dragDownY)>4.f)) {
                        v.procMarquee=true;
                        setProcFrozen(true);
                        v.marqueeX0=std::clamp(dragDownX,tbl.x,tbl.right());
                        v.marqueeY0=std::clamp(dragDownY,tbl.y,tbl.bottom());
                        if(!marqueeTimer){SetTimer(hwnd,6,45,nullptr);marqueeTimer=true;}
                    }
                    if(v.procMarquee) {
                        v.marqueeX1=std::clamp(v.mx,tbl.x,tbl.right());
                        v.marqueeY1=std::clamp(v.my,tbl.y,tbl.bottom());
                        updateProcMarqueeSelection();
                        refresh();
                    }
                    return 0;
                }
                if(startupDragPending||v.startupMarquee) {
                    const Rect tbl=startupTableRect(v.logicalH);
                    if(!v.startupMarquee&&(fabsf(v.mx-dragDownX)>4.f||fabsf(v.my-dragDownY)>4.f)) {
                        v.startupMarquee=true;
                        v.marqueeX0=std::clamp(dragDownX,tbl.x,tbl.right());
                        v.marqueeY0=std::clamp(dragDownY,tbl.y,tbl.bottom());
                        if(!marqueeTimer){SetTimer(hwnd,6,45,nullptr);marqueeTimer=true;}
                    }
                    if(v.startupMarquee) {
                        v.marqueeX1=std::clamp(v.mx,tbl.x,tbl.right());
                        v.marqueeY1=std::clamp(v.my,tbl.y,tbl.bottom());
                        updateStartupMarqueeSelection();
                        refresh();
                    }
                    return 0;
                }
                if(!tracking){TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,hwnd,0};TrackMouseEvent(&t);tracking=true;}
                if(inBottomGrip(GET_Y_LPARAM(l))) {
                    SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
                    if(!mouseTimer){SetTimer(hwnd,2,65,nullptr);mouseTimer=true;}
                    return 0;
                }
                const int hit=v.hitClient(lastClientX,lastClientY,v.viewScale,data);
                SetCursor(LoadCursorW(nullptr,(hit!=None&&hit!=CreditBody&&hit!=ProcTableArea&&hit!=StartupTableArea)?IDC_HAND:IDC_ARROW));
                if(hit==ProjectLink&&creditFade.active()&&!creditFade.to)credit();
                resumeExpiry();
                if(!mouseTimer){SetTimer(hwnd,2,65,nullptr);mouseTimer=true;}
                return 0;
            }
            case WM_TIMER:
                if(w==2){KillTimer(hwnd,2);mouseTimer=false;refresh();}
                if(w==3)visibility();
                if(w==4&&v.attribution){
                    stopCreditTimer();
                    if(pointingAtLink()||down==ProjectLink)holdCredit=true;
                    else fadeCredit(false);
                }
                if(w==5&&frameTimer)animationFrame(GetTickCount64());
                if(w==7)pollPendingAsyncOps();
                if(w==6) {
                    // 拖拽框选拖到列表顶/底边缘时平滑自动滚动，轻松框选几十上百个进程！
                    if(v.procMarquee) {
                        const Rect tbl=procTableRect(v.logicalH);
                        int step=0;
                        if(v.my<tbl.y+8.f)step=-max(1,int((tbl.y+8.f-v.my)/18.f)+1);
                        else if(v.my>tbl.bottom()-8.f)step=max(1,int((v.my-(tbl.bottom()-8.f))/18.f)+1);
                        if(step) {
                            int prev=v.procScroll;
                            v.procScroll=std::clamp(v.procScroll+step,0,v.scrollLimit(data));
                            if(v.procScroll!=prev) {
                                v.marqueeY0=std::clamp(dragStartContentY-float(v.procScroll)*26.f+tbl.y,tbl.y,tbl.bottom());
                                updateProcMarqueeSelection();
                                refresh();
                            }
                        }
                    } else if(v.startupMarquee) {
                        const Rect tbl=startupTableRect(v.logicalH);
                        int step=0;
                        if(v.my<tbl.y+8.f)step=-max(1,int((tbl.y+8.f-v.my)/18.f)+1);
                        else if(v.my>tbl.bottom()-8.f)step=max(1,int((v.my-(tbl.bottom()-8.f))/18.f)+1);
                        if(step) {
                            int prev=v.startupScroll;
                            v.startupScroll=std::clamp(v.startupScroll+step,0,v.scrollLimit(data));
                            if(v.startupScroll!=prev) {
                                v.marqueeY0=std::clamp(dragStartContentY-float(v.startupScroll)*27.f+tbl.y,tbl.y,tbl.bottom());
                                updateStartupMarqueeSelection();
                                refresh();
                            }
                        }
                    } else {
                        KillTimer(hwnd,6);marqueeTimer=false;
                    }
                }
                return 0;
            case WM_MOUSELEAVE:tracking=false;v.mx=v.my=-1;v.mxPx=v.myPx=-1;resumeExpiry();refresh();return 0;
            case WM_LBUTTONDBLCLK:
                if(inBottomGrip(GET_Y_LPARAM(l))){action(ResetHeight);return 0;}
                point(l);
                if(data.series.empty()||overOverlayPx(lastClientX,lastClientY,v.viewScale))return 0;
                if(v.page==Page::Processes) {
                    const Rect tbl=procTableRect(v.logicalH);
                    if(toPxRect(tbl,v.viewScale).has(lastClientX,lastClientY)) {
                        const int sc=v.clampedProcScroll();v.procScroll=sc;
                        int rIdx=tableRowAtClientY(lastClientY,tbl,26.f,v.viewScale,sc,int(v.procRows.size()));
                        if(rIdx>=0&&size_t(rIdx)<v.procRows.size()) {
                            const auto& row=v.procRows[rIdx];
                            if(row.kind==ProcFlatRow::Kind::Group&&row.childCount>1) {
                                if(v.procExpanded.count(row.groupKey))v.procExpanded.erase(row.groupKey);
                                else v.procExpanded.insert(row.groupKey);
                                rebuildProcRows();refresh();
                            }
                        }
                        return 0;
                    }
                } else if(v.page==Page::Startup) {
                    const Rect tbl=startupTableRect(v.logicalH);
                    if(toPxRect(tbl,v.viewScale).has(lastClientX,lastClientY)) {
                        const int sc=v.clampedStartupScroll();v.startupScroll=sc;
                        int rIdx=tableRowAtClientY(lastClientY,tbl,27.f,v.viewScale,sc,int(v.startupOrder.size()));
                        if(rIdx>=0&&size_t(rIdx)<v.startupOrder.size()) {
                            int idx=v.startupOrder[rIdx];
                            if(idx>=0&&size_t(idx)<v.startupSnap.items.size()) {
                                const auto& it=v.startupSnap.items[idx];
                                // H06：双击逐字段核验与首次按下锁定的完整 StartupItem 身份快照（含 command/uwpRelExe/shortcutVerified）
                                if(!lastStartupDownItem.has_value()||it.id!=lastStartupDownItem->id) {
                                    lastStartupDownItem.reset();
                                    return 0;
                                }
                                auto lockedCopy=*lastStartupDownItem;
                                lastStartupDownItem.reset();
                                auto verifiedSingle=resolveVerifiedStartupTargets(v.startupSnap.items,{lockedCopy},true);
                                if(verifiedSingle.empty()) {
                                    // 若策略锁或权限不足仍给出提示，若身份/命令已变化则安全取消！
                                    if(it.command!=lockedCopy.command||it.uwpRelExe!=lockedCopy.uwpRelExe||
                                       it.entryName!=lockedCopy.entryName||it.source!=lockedCopy.source) {
                                        notify(L"该启动项内容刚刚发生变化，已取消双击切换");
                                        return 0;
                                    }
                                }
                                v.startupSelected={it.id};
                                v.startupAnchorKey=it.id;
                                auto ctx=evaluateStartupContext(v.startupSnap.items,v.startupSelected,v.elevated);
                                ctx.snapshotTargets={lockedCopy};
                                if(it.enabled&&ctx.canDisable)applyStartupToggle(ctx,false);
                                else if(!it.enabled&&ctx.canEnable)applyStartupToggle(ctx,true);
                                else if(ctx.blockedByAdmin)notify(L"系统级启动项需要管理员权限：右键「启动与权限」可开启免 UAC 管理员启动");
                                else if(ctx.blockedByPolicy)notify(L"该启动应用受系统策略或只读编码保护，无法修改");
                            }
                        }
                        return 0;
                    }
                }
                return 0;
            case WM_RBUTTONDOWN:
            case WM_RBUTTONDBLCLK: {
                cancelTablePress();
                point(l);
                if(beginTablePress(lastClientX,lastClientY,v.viewScale)) {
                    SetCapture(hwnd);
                    refresh();return 0;
                }
                break;
            }
            case WM_RBUTTONUP: {
                if(!tablePress)break;
                point(l);
                const Page page=tablePress->page;
                const bool current=sameTablePress(lastClientX,lastClientY,v.viewScale);
                tablePress.reset();
                if(GetCapture()==hwnd)ReleaseCapture();
                if(current&&page==v.page) {
                    if(page==Page::Processes)showProcContextMenu();
                    else showStartupContextMenu();
                } else if(!v.shutdownDeadline&&!v.samplingFailed) {
                    notify(L"右键目标已变化，请重新选择");
                }
                thawTable();return 0;
            }
            case WM_CANCELMODE:
                cancelTablePress();
                break;
            case WM_LBUTTONDOWN: {
                cancelTablePress();
                if(inBottomGrip(GET_Y_LPARAM(l))) {
                    POINT pt{};GetCursorPos(&pt);
                    RECT wr{};GetWindowRect(hwnd,&wr);
                    auto mon=workArea(MonitorFromRect(&wr,MONITOR_DEFAULTTONEAREST));
                    dragW=wr.right-wr.left;
                    dragStartH=wr.bottom-wr.top;
                    dragStartY=pt.y;
                    dragMinH=int(lround(dragW*620./1120.));
                    dragMaxH=max(dragMinH,int(mon.bottom-wr.top));
                    resizingBottom=true;
                    SetCapture(hwnd);
                    SetCursor(LoadCursorW(nullptr,IDC_SIZENS));
                    return 0;
                }
                point(l);down=v.hitClient(lastClientX,lastClientY,v.viewScale,data);
                if(down!=StartupTableArea)lastStartupDownItem.reset();
                if(down==CreditBody){down=None;return 0;}
                if(down==ProcTableArea&&v.page==Page::Processes) {
                    const Rect tbl=procTableRect(v.logicalH);
                    const int sc=v.clampedProcScroll();v.procScroll=sc;
                    const float cScale=v.viewScale;
                    const int rIdx=tableRowAtClientY(lastClientY,tbl,26.f,cScale,sc,int(v.procRows.size()));
                    const bool ctrl=(w&MK_CONTROL)!=0;
                    const bool shift=(w&MK_SHIFT)!=0;
                    if(rIdx>=0&&size_t(rIdx)<v.procRows.size()&&lastClientX<uiRoundPx((tbl.x+24.f)*cScale)) {
                        const auto& row=v.procRows[rIdx];
                        if(row.kind==ProcFlatRow::Kind::Group&&row.childCount>1) {
                            if(v.procExpanded.count(row.groupKey))v.procExpanded.erase(row.groupKey);
                            else v.procExpanded.insert(row.groupKey);
                            rebuildProcRows();refresh();down=None;return 0;
                        }
                    }
                    dragCtrl=ctrl;dragShift=shift;
                    dragDownX=v.mx;dragDownY=v.my;
                    dragStartContentY=(v.my-tbl.y)+float(sc)*26.f;
                    dragStartRowIdx=tableClampedRowAtClientY(lastClientY,tbl,26.f,cScale,sc,int(v.procRows.size()));
                    marqueeBaseSel=v.procSelected;
                    bool selChanged=false;
                    bool explicitSinglePick=false;
                    if(rIdx>=0&&size_t(rIdx)<v.procRows.size()&&v.procRows[rIdx].kind!=ProcFlatRow::Kind::Header&&!v.procRows[rIdx].stale) {
                        const wstring& key=v.procRows[rIdx].selectKey;
                        int anchorIdx=findProcRowByKey(v.procAnchorKey);
                        if(shift&&anchorIdx>=0) {
                            auto before=v.procSelected;
                            if(!ctrl)v.procSelected.clear();
                            int a=min(anchorIdx,rIdx), b=max(anchorIdx,rIdx);
                            for(int i=a;i<=b;i++)if(v.procRows[i].kind!=ProcFlatRow::Kind::Header&&!v.procRows[i].stale)v.procSelected.insert(v.procRows[i].selectKey);
                            selChanged=(v.procSelected!=before);
                        } else if(ctrl) {
                            if(v.procSelected.count(key))v.procSelected.erase(key);
                            else v.procSelected.insert(key);
                            v.procAnchorKey=key;
                            selChanged=true;
                        } else {
                            v.procSelected={key};
                            v.procAnchorKey=key;
                            selChanged=true;
                            explicitSinglePick=true;
                        selectLiveMembers(v.procRows[rIdx]);
                        }
                    } else if(!ctrl) {
                        if(!v.procSelected.empty())selChanged=true;
                        v.procSelected.clear();
                    }
                    // P0-D/H04-A：仅在明确单选、清空选择或用户主动改变集合时更新批量意图；
                    // 按住 Ctrl 点击分类标题/失效行/空白且集合不变时严禁清掉既有批量意图！
                    if(explicitSinglePick||v.procSelected.empty()) {
                        v.procSelectionWasBatch=false;
                        procMarqueeBatchLatch=false;
                    } else if(v.procSelected.size()>1) {
                        v.procSelectionWasBatch=true;
                        procMarqueeBatchLatch=true;
                    } else if(selChanged) {
                        syncProcBatchIntent();
                    }
                    procDragPending=true;
                    setProcFrozen(true);
                    SetCapture(hwnd);
                    refresh();
                    return 0;
                }
                if(down==StartupTableArea&&v.page==Page::Startup) {
                    const Rect tbl=startupTableRect(v.logicalH);
                    const int sc=v.clampedStartupScroll();v.startupScroll=sc;
                    const float cScale=v.viewScale;
                    const int rIdx=tableRowAtClientY(lastClientY,tbl,27.f,cScale,sc,int(v.startupOrder.size()));
                    const bool ctrl=(w&MK_CONTROL)!=0;
                    const bool shift=(w&MK_SHIFT)!=0;
                    dragCtrl=ctrl;dragShift=shift;
                    dragDownX=v.mx;dragDownY=v.my;
                    dragStartContentY=(v.my-tbl.y)+float(sc)*27.f;
                    dragStartRowIdx=tableClampedRowAtClientY(lastClientY,tbl,27.f,cScale,sc,int(v.startupOrder.size()));
                    marqueeBaseSel=v.startupSelected;
                    lastStartupDownItem.reset();
                    if(rIdx>=0&&size_t(rIdx)<v.startupOrder.size()) {
                        int idx=v.startupOrder[rIdx];
                        if(idx>=0&&size_t(idx)<v.startupSnap.items.size()) {
                            const auto& item=v.startupSnap.items[idx];
                            const wstring& id=item.id;
                            lastStartupDownItem=item;
                            int anchorIdx=findStartupRowById(v.startupAnchorKey);
                            if(shift&&anchorIdx>=0) {
                                if(!ctrl)v.startupSelected.clear();
                                int a=min(anchorIdx,rIdx), b=max(anchorIdx,rIdx);
                                for(int i=a;i<=b;i++) {
                                    int k=v.startupOrder[i];
                                    if(k>=0&&size_t(k)<v.startupSnap.items.size())v.startupSelected.insert(v.startupSnap.items[k].id);
                                }
                            } else if(ctrl) {
                                if(v.startupSelected.count(id))v.startupSelected.erase(id);
                                else v.startupSelected.insert(id);
                                v.startupAnchorKey=id;
                            } else {
                                v.startupSelected={id};
                                v.startupAnchorKey=id;
                            }
                        }
                    } else if(!ctrl) {
                        v.startupSelected.clear();
                    }
                    startupDragPending=true;
                    SetCapture(hwnd);
                    refresh();
                    return 0;
                }
                if(down==ProjectLink&&creditFade.active()&&!creditFade.to)credit();
                if(down==None){
                    POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd,&pt);
                    ReleaseCapture();SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pt.x,pt.y));return 0;
                }
                if(down)SetCapture(hwnd);
                return 0;
            }
            case WM_CAPTURECHANGED:
                cancelTablePress();
                if(resizingBottom){resizingBottom=false;recordPosition();mode();refresh();}
                if(procDragPending||startupDragPending||v.procMarquee||v.startupMarquee){stopMarquee();refresh();}
                down=None;resumeExpiry();return 0;
            case WM_LBUTTONUP: {
                if(resizingBottom) {
                    resizingBottom=false;
                    if(GetCapture()==hwnd)ReleaseCapture();
                    recordPosition();mode();refresh();
                    return 0;
                }
                if(procDragPending||startupDragPending||v.procMarquee||v.startupMarquee) {
                    stopMarquee();down=None;
                    if(GetCapture()==hwnd)ReleaseCapture();
                    refresh();
                    return 0;
                }
                point(l);int which=down;down=None;
                if(GetCapture()==hwnd)ReleaseCapture();
                if(which&&which==v.hitClient(lastClientX,lastClientY,v.viewScale,data))action(which);
                resumeExpiry();
                return 0;
            }
            case WM_NCLBUTTONDBLCLK:if(w==HTCAPTION)return 0;break;
            case WM_CONTEXTMENU: {
                // 鼠标右键由按下和松开成对处理。键盘菜单只使用当前选择。
                if(tablePress){cancelTablePress();return 0;}
                if(l==-1&&!data.series.empty()) {
                    if(v.page==Page::Processes&&!v.procSelected.empty()){showProcContextMenu();return 0;}
                    if(v.page==Page::Startup&&!v.startupSelected.empty()){showStartupContextMenu();return 0;}
                }
                POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                if(l==-1)GetCursorPos(&pt);
                ScreenToClient(hwnd,&pt);
                const float k=clientScale();
                if(overOverlayPx(pt.x,pt.y,k))return 0;
                if(!data.series.empty()&&l!=-1&&
                   ((v.page==Page::Processes&&processAt(pt.x,pt.y,k)>=0)||
                    (v.page==Page::Startup&&startupAt(pt.x,pt.y,k))))return 0;
                menu(Menu);return 0;
            }
            case NewSample:
                pollPendingAsyncOps();
                consumeSamples();
                if(deferredShutdownToken) {
                    const auto token=std::exchange(deferredShutdownToken,uint64_t(0));
                    return proc(ExecutePowerOff,WPARAM(token),0);
                }
                return 0;
            case SamplingFailed:
                // P1-1/P1-A：真实硬件采集线程异常退出后，绝不可凭过期死读数继续倒计时或误关机，也不允许演习遮蔽告警条！
                // 1) 立即撤销待执行关机与旧降功耗掩码、清零保护计时；
                // 2) 无条件中止任何演习并清空 shutdownDeadline，保证持续可见琥珀告警条与「重启采集」恢复入口 100% 露出！
                abortPendingShutdown(true);
                pinGuard.resetAllTimings();
                drillMode=0;drillUntil=0;drillShutdownEnd=0;
                v.pinDrillActive=false;v.drillGpu=-1;v.drillPins={};
                v.shutdownDeadline=0;v.shutdownGpu=-1;
                v.samplingFailed=true;
                sendBalloon(L"CornerScope · 硬件采集已中断",
                            L"硬件采集线程发生异常退出，16Pin 自动保护计时已暂停，请点击面板「重启采集」恢复监控。",true);
                refresh();
                return 0;
            case WM_CLOSE:
                // P1-06/R02：判断忙碌延迟关闭前先无阻塞回收已完成异步结果，消灭 PostMessage+Timer 双故障导致误延迟关闭！
                pollPendingAsyncOps();
                // H04/R02：若正在重启桌面资源管理器或写入启动应用，延迟至操作完成后再关闭，防止中途中断！
                if(procAct->explorerRestarting.load()||startupMgr.isApplying()) {
                    closeDeferredForOp=true;
                    notify(procAct->explorerRestarting.load()
                           ? L"正在恢复 Windows 资源管理器，完成后将自动关闭…"
                           : L"正在写入启动应用配置，完成后将自动关闭…");
                    return 0;
                }
                transition(WindowTarget::Closed);return 0;
            case WM_ENDSESSION:
                if(w) {
                    stopProcessMonitor();
                    // 仅在系统确认真实关机（非用户注销 ENDSESSION_LOGOFF 且非重启管理器 ENDSESSION_CLOSEAPP）时落盘 16Pin 关机日志
                    const bool isSystemShutdown=((l&(ENDSESSION_LOGOFF|ENDSESSION_CLOSEAPP))==0);
                    if(isSystemShutdown&&!pendingShutdownLog.empty()&&!opt.shutdownLog.empty()) {
                        CreateDirectoryW(std::filesystem::path(opt.shutdownLog).parent_path().c_str(),nullptr);
                        if(pin_log::append(opt.shutdownLog,pendingShutdownLog))
                            pendingShutdownLog.clear();
                        else OutputDebugStringW(L"CornerScope: unable to save 16Pin record\n");
                    }
                    output.stop();opt.write(v);removeTray();
                } else if(shutdownInFlight.load()||!pendingShutdownLog.empty()) {
                    // 系统关机被用户或其他程序取消（WM_ENDSESSION FALSE）：撤销在途线程、解除锁死并进入受控重试冷却！
                    abortPendingShutdown(true);
                    // 本次尚未收到关机确认，不能清除其他未读记录。
                    pinGuard.onShutdownFailed(GetTickCount64());
                    notify(L"系统关机已被取消，如仍持续高危将在 15 秒后重新触发保护！");
                }
                return 0;
            case WM_DESTROY:
                stopMarquee();
                stopProcessMonitor();
                procAct->alive.store(false);
                if(procActionThread.joinable())procActionThread.join();
                abortPendingShutdown(false);
                maint->alive.store(false);
                if(maint->cancelEv)SetEvent(maint->cancelEv);
                if(shutdownThread.joinable())shutdownThread.join();
                stopCreditTimer();
                if(frameTimer){KillTimer(hwnd,5);frameTimer=false;}
                if(opPollTimer){KillTimer(hwnd,7);opPollTimer=false;}
                if(powerWatch)UnregisterPowerSettingNotification(powerWatch);
                if(live)WTSUnRegisterSessionNotification(hwnd);
                removeTray();
                SetEvent(feed.quit);output.stop();opt.write(v);PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(hwnd,msg,w,l);
    }
    static LRESULT CALLBACK handler(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto app=(App*)GetWindowLongPtrW(w,GWLP_USERDATA);
        if(msg==WM_NCCREATE){
            app=(App*)((CREATESTRUCTW*)lp)->lpCreateParams;app->hwnd=w;
            SetWindowLongPtrW(w,GWLP_USERDATA,(LONG_PTR)app);
        }
        if(!app)return DefWindowProcW(w,msg,wp,lp);
        try {return app->proc(msg,wp,lp);}
        catch(...){PostMessageW(w,WM_CLOSE,0,0);return 0;}
    }
    bool create(HINSTANCE instance) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc=handler;wc.hInstance=instance;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));wc.hIconSm=wc.hIcon;
        wc.lpszClassName=ClassName;wc.style=CS_DBLCLKS;
        if(!RegisterClassExW(&wc))return false;
        if(!CreateWindowExW(WS_EX_APPWINDOW,ClassName,L"CornerScope · 桌面性能监控",
             WS_POPUP|WS_MINIMIZEBOX|WS_SYSMENU,0,0,1120,620,nullptr,nullptr,instance,this))return false;
        const DWORD corner=2;DwmSetWindowAttribute(hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
        applyTheme();
        ChangeWindowMessageFilterEx(hwnd,wakeExistingMsg(),MSGFLT_ALLOW,nullptr);
        ChangeWindowMessageFilterEx(hwnd,taskbarCreatedMsg(),MSGFLT_ALLOW,nullptr);
        position(-1,nullptr,true);return true;
    }
    // P1-B.2/R02：正式消息循环与验证器共用的单轮消息+异步完成事件分发入口
    // 返回值：1=执行一轮正常，0=收到 WM_QUIT，-1=MsgWait 失败
    int pumpOneStep(DWORD timeoutMs,int* quitCode=nullptr) {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
            if(m.message==WM_QUIT) {
                if(quitCode)*quitCode=int(m.wParam);
                return 0;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if(asyncOpDoneEv&&WaitForSingleObject(asyncOpDoneEv,0)==WAIT_OBJECT_0) {
            ResetEvent(asyncOpDoneEv);
            bool wasBusy=startupMgr.isApplying()||procAct->busy.load();
            pollPendingAsyncOps();
            if(wasBusy&&!startupMgr.isApplying()&&!procAct->busy.load())++asyncReapByEventCount;
            return 1;
        }
        DWORD wr=asyncOpDoneEv
            ? MsgWaitForMultipleObjects(1,&asyncOpDoneEv,FALSE,timeoutMs,QS_ALLINPUT)
            : MsgWaitForMultipleObjects(0,nullptr,FALSE,timeoutMs,QS_ALLINPUT);
        if(wr==WAIT_OBJECT_0&&asyncOpDoneEv) {
            ResetEvent(asyncOpDoneEv);
            bool wasBusy=startupMgr.isApplying()||procAct->busy.load();
            pollPendingAsyncOps();
            if(wasBusy&&!startupMgr.isApplying()&&!procAct->busy.load())++asyncReapByEventCount;
            return 1;
        }
        if(wr==WAIT_OBJECT_0+1) {
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
                if(m.message==WM_QUIT) {
                    if(quitCode)*quitCode=int(m.wParam);
                    return 0;
                }
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            return 1;
        }
        if(wr==WAIT_FAILED)return -1;
        return 1;
    }
    int launch() {
        int exitCode=0;
        live=true;
        checkPreviousShutdownLog();
        if(!testing)startMaintenanceAsync(L"refresh-status",false,true);
        powerWatch=RegisterPowerSettingNotification(hwnd,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
        WTSRegisterSessionNotification(hwnd,NOTIFY_FOR_THIS_SESSION);
        credit();transition(WindowTarget::Visible);ShowWindow(hwnd,SW_SHOWNOACTIVATE);UpdateWindow(hwnd);
        visibility();mode();feed.start(hwnd);
        // P1-06/R02：主消息循环通过共用 pumpOneStep 直接监听 asyncOpDoneEv，即使 PostMessageW 与 SetTimer(7) 同时失败也能零延迟自动回收！
        while(pumpOneStep(INFINITE,&exitCode)>0) {}
        return exitCode;
    }
};
#ifdef SCOPE_VERIFY
#include "verify.inl"
#endif
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE power{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION};
    SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof(power));
    int argc=0;LPWSTR* args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(args&&argc==3&&!wcscmp(args[1],L"--pm")) {
        auto h=(HANDLE)_wcstoui64(args[2],nullptr,10);
        LocalFree(args);return PmWorker::run(h);
    }
#ifndef SCOPE_VERIFY
    wstring setupOp, targetSid;
    bool flagElevatedLaunch=false, flagNoAutoElevate=false, flagReplaceExisting=false;
    for(int i=1;args&&i<argc;i++) {
        wstring a=args[i];
        if(a.rfind(L"--setup-op=",0)==0)setupOp=a.substr(11);
        else if(a.rfind(L"--target-sid=",0)==0)targetSid=a.substr(13);
        else if(a==L"--elevated-launch")flagElevatedLaunch=true;
        else if(a==L"--no-auto-elevate")flagNoAutoElevate=true;
        else if(a==L"--replace-existing")flagReplaceExisting=true;
    }
#endif
    int result=1;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
#ifndef SCOPE_VERIFY
    if(!setupOp.empty()) {
        result=startup::runElevatedMaintenanceOp(setupOp,exePath(),targetSid);
        if(args)LocalFree(args);CoUninitialize();return result;
    }
#endif
    try {
#ifdef SCOPE_VERIFY
        if(args&&argc==3&&!wcscmp(args[1],L"--verify-vram")) {
            result=verifyVram(args[2]);
        } else if(argc>=3) {
            App app(true);
            auto level=argc>=4?SensorMode(std::clamp(_wtoi(args[3]),0,int(SensorMode::Paced))):SensorMode::Full;
            if(app.create(instance))result=verify(app,args[1],std::clamp(_wtoi(args[2]),3,900),level);
        }
#else
        const wstring selfExe=exePath();
        bool alreadyExists=false;
        HANDLE marker=startup::createSingleInstanceMutex(alreadyExists);
        if(alreadyExists&&flagReplaceExisting&&startup::isElevated()) {
            // 跨进程互斥原子交接协议（HandoffGate）：
            // 1. 提交前必须先持有有效的旧进程句柄 hOld，拿不到则绝不发起交接（旧实例独活）；
            // 2. 未提交则置位 Abort 退出（旧实例独活）；已提交则等待 hOld 明确退出后持续争取互斥锁，
            //    仅当确认已有另一新窗口接管才退让，彻底消灭固定重试耗尽导致的双退出！
            if(marker){CloseHandle(marker);marker=nullptr;}
            HWND previous=FindWindowW(ClassName,nullptr);
            DWORD oldPid=0;
            if(previous)GetWindowThreadProcessId(previous,&oldPid);
            HANDLE hOld=(oldPid&&oldPid!=GetCurrentProcessId())?OpenProcess(SYNCHRONIZE,FALSE,oldPid):nullptr;
            startup::HandoffGate gate;
            bool committed=false;
            if(previous&&hOld&&gate.create(GetCurrentProcessId())) {
                DWORD_PTR ack=0;
                SendMessageTimeoutW(previous,CloseForHandoff,WPARAM(GetCurrentProcessId()),0,
                                    SMTO_ABORTIFHUNG|SMTO_BLOCK,3000,&ack);
                committed=gate.finalizeNewDecision();
            }
            if(committed) {
                if(WaitForSingleObject(hOld,INFINITE)==WAIT_OBJECT_0) {
                    while(true) {
                        marker=startup::createSingleInstanceMutex(alreadyExists);
                        if(!alreadyExists)break;
                        if(marker){CloseHandle(marker);marker=nullptr;}
                        // 仅当明确确认已有另一个活窗口（非已退出旧 PID 且非自身）正常运行才退让
                        HWND other=FindWindowW(ClassName,nullptr);
                        DWORD otherPid=0;
                        if(other)GetWindowThreadProcessId(other,&otherPid);
                        if(other&&otherPid&&otherPid!=oldPid&&otherPid!=GetCurrentProcessId()) {
                            AllowSetForegroundWindow(ASFW_ANY);
                            PostMessageW(other,wakeExistingMsg(),0,0);
                            break;
                        }
                        Sleep(50);
                    }
                }
            }
            if(hOld)CloseHandle(hOld);
            if(alreadyExists) {
                if(marker)CloseHandle(marker);
                if(args)LocalFree(args);CoUninitialize();return 0;
            }
        }
        if(alreadyExists) {
            HWND previous=FindWindowW(ClassName,nullptr);
            if(previous) {
                AllowSetForegroundWindow(ASFW_ANY);
                PostMessageW(previous,wakeExistingMsg(),0,0);
            }
            if(marker)CloseHandle(marker);
            result=0;
        } else {
            bool handedOff=false;
            if(!startup::isElevated()&&!flagElevatedLaunch&&!flagNoAutoElevate) {
                if(marker){CloseHandle(marker);marker=nullptr;}
                if(startup::triggerElevatedLaunchTask(selfExe)) {
                    handedOff=true;
                    result=0;
                } else {
                    marker=startup::createSingleInstanceMutex(alreadyExists);
                    if(alreadyExists) {
                        HWND previous=FindWindowW(ClassName,nullptr);
                        if(previous){AllowSetForegroundWindow(ASFW_ANY);PostMessageW(previous,wakeExistingMsg(),0,0);}
                        handedOff=true;
                        result=0;
                    }
                }
            }
            if(!handedOff) {
                App app;
                if(app.create(instance))result=app.launch();
                else MessageBoxW(nullptr,L"未能创建桌角窗口。",L"CornerScope",MB_OK|MB_ICONERROR);
            }
            if(marker)CloseHandle(marker);
        }
#endif
    } catch(...) {
#ifndef SCOPE_VERIFY
        MessageBoxW(nullptr,L"初始化失败。请检查 Windows 的图形和字体组件。",L"CornerScope",MB_OK|MB_ICONERROR);
#endif
        result=2;
    }
    if(args)LocalFree(args);CoUninitialize();return result;
}
