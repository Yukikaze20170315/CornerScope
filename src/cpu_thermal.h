#pragma once
#include "model.h"
#include <cstring>

// MSI Afterburner Hardware Monitoring v2. The v2 wire format uses fixed
// 260-byte ANSI fields and a 32-bit time_t, including on 64-bit Windows.
namespace cpu_thermal {
struct Header {
    uint32_t signature, version, headerSize, count, stride, lastPoll, gpuCount, gpuStride;
};
static_assert(sizeof(Header)==32);
inline uint64_t unixSeconds() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t(ft.dwHighDateTime)<<32)|ft.dwLowDateTime)/10000000ull-11644473600ull;
}
inline double parse(const BYTE* data,size_t size,uint64_t now) {
    if(!data||size<sizeof(Header))return NA;
    Header h{};
    std::memcpy(&h,data,sizeof(h));
    if(h.signature!=0x4d41484d||(h.version>>16)!=2||
       h.headerSize<sizeof(h)||h.headerSize>size||h.stride<1324||
       !h.count||h.count>4096||h.count>(size-h.headerSize)/h.stride||
       !h.lastPoll||h.lastPoll>now+1||now>uint64_t(h.lastPoll)+10)return NA;
    for(uint32_t i=0;i<h.count;++i) {
        const BYTE* p=data+h.headerSize+size_t(i)*h.stride;
        uint32_t device=0,source=0;
        std::memcpy(&source,p+1320,4);
        if(source!=0x80)continue;
        std::memcpy(&device,p+1316,4);
        // CPU1..N use the same source id. Reject core, GPU and plugin sensors.
        constexpr char label[]="CPU temperature";
        if(device!=UINT32_MAX||std::memcmp(p,label,sizeof(label)))continue;
        BYTE u[4]{};
        std::memcpy(u,p+260,sizeof(u));
        const bool celsius=(u[0]=='C'&&!u[1])||(u[0]==0xb0&&u[1]=='C'&&!u[2])||
                           (u[0]==0xc2&&u[1]==0xb0&&u[2]=='C'&&!u[3]);
        if(!celsius)return NA;
        float value=0;
        std::memcpy(&value,p+1300,sizeof(value));
        if(!std::isfinite(value)||value<=0||value>150)return NA;
        // A row may change independently of the timestamp during a poll.
        // Discard a torn observation rather than retaining an older temperature.
        MemoryBarrier();
        if(std::memcmp(p,label,sizeof(label))||std::memcmp(p+260,u,sizeof(u))||
           std::memcmp(p+1300,&value,sizeof(value))||std::memcmp(p+1316,&device,sizeof(device))||
           std::memcmp(p+1320,&source,sizeof(source))||std::memcmp(data,&h,sizeof(h)))return NA;
        return value;
    }
    return NA;
}
inline double readMapping(HANDLE mapping) {
    auto p=static_cast<const BYTE*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
    if(!p)return NA;
    MEMORY_BASIC_INFORMATION info{};
    double value=NA;
    if(VirtualQuery(p,&info,sizeof(info))&&info.State==MEM_COMMIT&&
       !(info.Protect&(PAGE_NOACCESS|PAGE_GUARD))) {
        value=parse(p,min<size_t>(info.RegionSize,8u<<20),unixSeconds());
    }
    UnmapViewOfFile(p);
    return value;
}
inline double readAfterburner() {
    // Open per sample so the monitor does not keep a stopped producer alive.
    HANDLE mapping=OpenFileMappingW(FILE_MAP_READ,FALSE,L"MAHMSharedMemory");
    if(!mapping)return NA;
    const double value=readMapping(mapping);
    CloseHandle(mapping);
    return value;
}
template<class F> void resolve(Sample& sample,F fallback) {
    if(good(sample.cpuT)&&sample.cpuT>0&&sample.cpuT<=150) {
        sample.cpuThermometer=Sample::CpuThermometer::Aida64;
        return;
    }
    sample.cpuT=fallback();
    sample.cpuThermometer=good(sample.cpuT)?Sample::CpuThermometer::Afterburner:Sample::CpuThermometer::None;
}
inline const wchar_t* sourceName(Sample::CpuThermometer source) {
    if(source==Sample::CpuThermometer::Aida64)return L"AIDA64";
    if(source==Sample::CpuThermometer::Afterburner)return L"MSI Afterburner";
    return L"暂无有效读数";
}
}
