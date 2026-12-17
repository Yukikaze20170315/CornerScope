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
inline bool elevated() {
    HANDLE token=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return false;
    TOKEN_ELEVATION e{}; DWORD size=0;
    auto ok=GetTokenInformation(token,TokenElevation,&e,sizeof(e),&size);
    CloseHandle(token);
    return ok && e.TokenIsElevated;
}
struct MemoryStick { wstring model, slot; unsigned mt=0; double gib=0; };
struct Disk {
    wstring model, drive, bus, kind;
    unsigned index=0;
    double bytes=0;
};
struct Hardware {
    wstring cpu, gpu, nic, nicAlias, cpuShort;
    unsigned cores=0, threads=0, baseMHz=0;
    double installed=NA, nicSpeed=NA, vramTotal=NA, sharedLimit=NA;
    vector<MemoryStick> ram;
    vector<Disk> disk;
    array<int,3> enc{-1,-1,-1};
    array<int,2> dec{-1,-1};
    unsigned maxGen=0, maxWidth=0;
};
struct AppMem { wstring name; uint32_t count=0; double ram=0, commit=0; };
struct Ram {
    double pct=NA, used=NA, total=NA, available=NA;
    double active=NA, modified=NA, standby=NA, free=NA;
    double commit=NA, limit=NA, paged=NA, nonpaged=NA, cache=NA;
    array<double,2> temp{NA,NA};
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
struct GpuData {
    double load=NA, clock=NA, watts=NA, temp=NA, memTemp=NA, memory=NA, copy=NA, graphics=NA;
    double shared=NA;
    unsigned gen=0, width=0;
    array<double,3> enc{NA,NA,NA};
    array<double,2> dec{NA,NA};
    PmReadings unit;   // SM、FMA、Tensor、RT、CS、PS、VS、DRAM
    GpmReadings gpm;
    ULONGLONG detailAt=0, gpmAt=0;
    int detailMs=500;
    wstring status;
    bool collecting=false,hasGpm=false,workerStarted=false;
    GpuData(){unit.fill(NA);gpm.fill(NA);}
};
struct IO {double read=NA, write=NA, temp=NA, active=NA;};
struct Sample {
    ULONGLONG ms=0;
    int intervalMs=500;
    bool gap=false;
    SYSTEMTIME time{};
    double cpu=NA, ghz=NA, cpuT=NA, pkgW=NA, ccd1=NA, ccd2=NA;
    array<double,64> thread;
    Ram ram;
    GpuData gpu;
    double down=NA, up=NA, rxTotal=NA, txTotal=NA;
    array<IO,8> disk{};
    bool aida=false;
    explicit Sample() {thread.fill(NA);}
};
enum class Page { Home, Cpu, Gpu, Ram, Net, Disk };
constexpr int Pages=6;
constexpr const wchar_t* PageKeys[]={L"overview",L"cpu",L"gpu",L"memory",L"network",L"disks"};
constexpr const wchar_t* PageNames[]={L"总览",L"处理器",L"显卡",L"内存",L"网络",L"磁盘"};
struct Display {
    Hardware hw;
    std::deque<Sample> series;
    vector<AppMem> apps;
    int processes=0;
};
struct Reader {
    struct Impl;
    std::unique_ptr<Impl> p;
    Reader();
    ~Reader();
    Sample sample(bool needApps, SensorMode mode, int intervalMs, bool onlyEngines=false);
    void rest();
    void endDeep();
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
    void poll(GpuData& gpu, SensorMode mode, int intervalMs);
};
