#pragma once
#include "model.h"

// This reader owns no DLLs. Handles and entry points belong to the NVAPI
// session in NvTelemetry and are discarded when the hardware reader is rebuilt.
namespace vram {
using U32=uint32_t;
using Query=void*(__cdecl*)(U32);
struct Pci {
    U32 bus=0,slot=0,device=0,subsystem=0;
    bool valid=false;
};
struct Physical {
    Pci pci;
    void* handle=nullptr;
};
inline Pci windowsAddress(const GpuInfo& info) {
    return {info.pciBus,info.pciDev,info.deviceId,info.subsysId,
        info.isNvidia&&info.kind!=GpuKind::Npu&&info.vendorId==0x10de&&
        info.pciKnown&&info.deviceId!=0};
}
inline bool sameAddress(const Pci& a,const Pci& b) {
    return a.valid&&b.valid&&a.bus==b.bus&&a.slot==b.slot;
}
inline void* resolve(const vector<Pci>& adapters,size_t index,const vector<Physical>& devices) {
    if(index>=adapters.size()||!adapters[index].valid)return nullptr;
    const auto& key=adapters[index];
    for(size_t i=0;i<adapters.size();++i)
        if(i!=index&&sameAddress(key,adapters[i]))return nullptr;
    const Physical* match=nullptr;
    for(const auto& d:devices) {
        if(!sameAddress(key,d.pci))continue;
        if(match)return nullptr;
        match=&d;
    }
    if(!match||match->pci.device!=key.device||
       (key.subsystem&&key.subsystem!=match->pci.subsystem))return nullptr;
    return match->handle;
}

// NV_GPU_THERMAL_SETTINGS_V2, NV_GPU_ARCH_INFO_V2 and the optional
// driver-specific temperature block have different layouts.
struct Standard {
    U32 version=sizeof(Standard)|(2u<<16),count=0;
    struct Sensor {int controller,minimum,maximum,current,target;} sensors[3]{};
};
struct Architecture {
    U32 version=sizeof(Architecture)|(2u<<16),family=0,implementation=0,revision=0;
};
struct Channels {
    U32 version=sizeof(Channels)|(2u<<16),mask=1u<<2;
    int32_t reserved[8]{},temperatures[32]{};
};
static_assert(sizeof(Standard)==68&&sizeof(Architecture)==16&&sizeof(Channels)==168);
static_assert(offsetof(Channels,temperatures)==40);
inline bool plausible(double value) {return good(value)&&value>0&&value<150;}
inline double reportedMemory(const Standard& data) {
    if(data.version!=(sizeof(data)|(2u<<16))||data.count>3)return NA;
    double memory=NA;
    for(U32 i=0;i<data.count;i++){
        const auto& sensor=data.sensors[i];
        // NVAPI_THERMAL_TARGET_MEMORY only. GPU core and thresholds are unrelated.
        if(sensor.target==2&&plausible(sensor.current))memory=max(memory,double(sensor.current));
    }
    return memory;
}
inline double blackwellMemory(const Channels& data) {
    if(data.version!=(sizeof(data)|(2u<<16))||!(data.mask&(1u<<2)))return NA;
    const double celsius=data.temperatures[2]/256.;
    return plausible(celsius)?celsius:NA;
}
struct Api {
    using StandardFn=int(__cdecl*)(void*,U32,Standard*);
    using ArchFn=int(__cdecl*)(void*,Architecture*);
    using ChannelsFn=int(__cdecl*)(void*,Channels*);
    StandardFn standard=nullptr;
    ArchFn architecture=nullptr;
    ChannelsFn channels=nullptr;
    void load(Query qi) {
        standard=reinterpret_cast<StandardFn>(qi(0xe3640a56u));
        architecture=reinterpret_cast<ArchFn>(qi(0xd8265d24u));
        channels=reinterpret_cast<ChannelsFn>(qi(0x65fe3aadu));
    }
};
struct Reader {
    enum class Path { Unbound, First, Standard, Blackwell, Unsupported };
    void* handle=nullptr;
    Path path=Path::Unbound;
    bool rtx50=false;
    void bind(const Api& api,void* physical,const wstring& model) {
        *this={};
        if(!physical)return;
        handle=physical;path=Path::First;
        // Channel numbers vary across generations. The non-public extension
        // is restricted to the verified GB20x family and GeForce RTX 50 line.
        Architecture arch{};
        rtx50=api.channels&&api.architecture&&model.find(L"GeForce RTX 50")!=wstring::npos&&
              api.architecture(handle,&arch)==0&&arch.family==0x1b0u;
    }
    void sample(const Api& api,GpuData& g) {
        if(!handle){g.memSource=VramSource::Unmatched;return;}
        if(path==Path::Unsupported){g.memSource=VramSource::Unsupported;return;}
        if(path==Path::First||path==Path::Standard) {
            if(api.standard) {
                Standard data{};
                const int rc=api.standard(handle,15u,&data); // NVAPI_THERMAL_TARGET_ALL
                double value=rc==0?reportedMemory(data):NA;
                if(good(value)) {
                    path=Path::Standard;g.memTemp=value;g.memSource=VramSource::Nvapi;return;
                }
                if(path==Path::Standard||(!rtx50&&rc!=0&&rc!=-104)){
                    g.memSource=VramSource::Failed;return;
                }
            }
            path=rtx50?Path::Blackwell:Path::Unsupported;
        }
        if(path==Path::Blackwell&&api.channels) {
            Channels data{};
            const int rc=api.channels(handle,&data);
            double value=rc==0?blackwellMemory(data):NA;
            if(good(value)){g.memTemp=value;g.memSource=VramSource::Blackwell;return;}
            if(rc!=-104){g.memSource=VramSource::Failed;return;}
            path=Path::Unsupported; // NVAPI_NOT_SUPPORTED
        }
        g.memSource=VramSource::Unsupported;
    }
};
}
