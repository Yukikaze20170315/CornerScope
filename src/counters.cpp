// NVIDIA notices apply to the SDK interfaces only. CornerScope code is licensed under AAL.
/*
 * Copyright 1993-2026 NVIDIA Corporation.  All rights reserved.
 *
 * NOTICE TO USER:
 *
 * This source code is subject to NVIDIA ownership rights under U.S. and
 * international Copyright laws.  Users and possessors of this source code
 * are hereby granted a nonexclusive, royalty-free license to use this code
 * in individual and commercial software.
 *
 * NVIDIA MAKES NO REPRESENTATION ABOUT THE SUITABILITY OF THIS SOURCE
 * CODE FOR ANY PURPOSE.  IT IS PROVIDED "AS IS" WITHOUT EXPRESS OR
 * IMPLIED WARRANTY OF ANY KIND.  NVIDIA DISCLAIMS ALL WARRANTIES WITH
 * REGARD TO THIS SOURCE CODE, INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE.
 * IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY SPECIAL, INDIRECT, INCIDENTAL,
 * OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS
 * OF USE, DATA OR PROFITS,  WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
 * OR OTHER TORTIOUS ACTION,  ARISING OUT OF OR IN CONNECTION WITH THE USE
 * OR PERFORMANCE OF THESE LICENSED DELIVERABLES.
 *
 * U.S. Government End Users.   This source code is a "commercial item" as
 * that term is defined at  48 C.F.R. 2.101 (OCT 1995), consisting  of
 * "commercial computer  software"  and "commercial computer software
 * documentation" as such terms are  used in 48 C.F.R. 12.212 (SEPT 1995)
 * and is provided to the U.S. Government only as a commercial end item.
 * Consistent with 48 C.F.R.12.212 and 48 C.F.R. 227.7202-1 through
 * 227.7202-4 (JUNE 1995), all U.S. Government End Users acquire the
 * source code with only those rights set forth herein.
 *
 * Any use of this source code in individual and commercial software must
 * include, in the user documentation and internal comments to the code,
 * the above Disclaimer and U.S. Government End Users Notice.
 */
// CUDA / CUPTI header notice follows.
/*
 * Copyright 2024 NVIDIA Corporation. All rights reserved.
 *
 * NOTICE TO LICENSEE:
 *
 * This source code and/or documentation ("Licensed Deliverables") are
 * subject to NVIDIA intellectual property rights under U.S. and
 * international Copyright laws.
 *
 * These Licensed Deliverables contained herein is PROPRIETARY and
 * CONFIDENTIAL to NVIDIA and is being provided under the terms and
 * conditions of a form of NVIDIA software license agreement by and
 * between NVIDIA and Licensee ("License Agreement") or electronically
 * accepted by Licensee.  Notwithstanding any terms or conditions to
 * the contrary in the License Agreement, reproduction or disclosure
 * of the Licensed Deliverables to any third party without the express
 * written consent of NVIDIA is prohibited.
 *
 * NOTWITHSTANDING ANY TERMS OR CONDITIONS TO THE CONTRARY IN THE
 * LICENSE AGREEMENT, NVIDIA MAKES NO REPRESENTATION ABOUT THE
 * SUITABILITY OF THESE LICENSED DELIVERABLES FOR ANY PURPOSE.  IT IS
 * PROVIDED "AS IS" WITHOUT EXPRESS OR IMPLIED WARRANTY OF ANY KIND.
 * NVIDIA DISCLAIMS ALL WARRANTIES WITH REGARD TO THESE LICENSED
 * DELIVERABLES, INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY,
 * NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE.
 * NOTWITHSTANDING ANY TERMS OR CONDITIONS TO THE CONTRARY IN THE
 * LICENSE AGREEMENT, IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY
 * SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, OR ANY
 * DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
 * WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS
 * ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
 * OF THESE LICENSED DELIVERABLES.
 *
 * U.S. Government End Users.  These Licensed Deliverables are a
 * "commercial item" as that term is defined at 48 C.F.R. 2.101 (OCT
 * 1995), consisting of "commercial computer software" and "commercial
 * computer software documentation" as such terms are used in 48
 * C.F.R. 12.212 (SEPT 1995) and is provided to the U.S. Government
 * only as a commercial end item.  Consistent with 48 C.F.R.12.212 and
 * 48 C.F.R. 227.7202-1 through 227.7202-4 (JUNE 1995), all U.S.
 * Government End Users acquire the Licensed Deliverables with
 * only those rights set forth herein.
 *
 * Any use of this source code in individual and commercial software must
 * include, in the user documentation and internal comments to the code,
 * the above Disclaimer and U.S. Government End Users Notice.
 */
#include "model.h"
#include <cuda.h>
#include <cupti_profiler_host.h>
#include <cupti_profiler_target.h>
#include <cupti_pmsampling.h>
#include <cupti_target.h>

#include <nvml.h>
#include <bcrypt.h>
#include <filesystem>
#pragma comment(lib,"bcrypt.lib")

// 显示进程只收快照。低优先级采集进程通过匿名事件唤醒，支持最多 MaxNvGpus 张 N 卡按需隔离采样。
struct PmWorker::Channel {
    struct Slot {
        int nvmlIndex;
        int gpuIndex;
        ULONGLONG gpmAt, detailAt;
        GpmReadings gpm;
        PmReadings pm;
        GpmIssues gpmIssues;
        CounterIssue pmIssue;
        wchar_t state[128];
    };
    volatile LONG active, serial, intervalMs, level, activeMask;
    volatile LONG64 ping;
    int slotCount;
    HANDLE wake;
    Slot slots[MaxNvGpus];
    void publishSlot(int idx,const wchar_t* status,const GpmReadings& fast,ULONGLONG ft,const PmReadings& deep,ULONGLONG dt,
                     const GpmIssues& gpmIssues={},CounterIssue pmIssue=CounterIssue::None) {
        if(idx<0||idx>=int(MaxNvGpus))return;
        InterlockedIncrement(&serial);
        auto& s=slots[idx];
        s.gpm=fast;s.pm=deep;s.gpmAt=ft;s.detailAt=dt;
        s.gpmIssues=gpmIssues;s.pmIssue=pmIssue;
        wcsncpy_s(s.state,status,_TRUNCATE);
        InterlockedIncrement(&serial);
    }
};

namespace {
struct PmError {
    wstring msg;
    CounterIssue issue=CounterIssue::Unavailable;
    bool buffer() const {return issue==CounterIssue::Buffer;}
};
CounterIssue nvIssue(nvmlReturn_t value) {
    switch(value) {
    case NVML_ERROR_NO_PERMISSION:return CounterIssue::Permission;
    case NVML_ERROR_NOT_SUPPORTED:return CounterIssue::Unsupported;
    case NVML_ERROR_DRIVER_NOT_LOADED:return CounterIssue::Driver;
    default:return CounterIssue::Unavailable;
    }
}
template<class T> T getFunc(HMODULE lib,const char* key) {
    auto f=GetProcAddress(lib,key);
    if(!f)throw PmError{L"CUDA 接口不兼容",CounterIssue::Driver};
    return reinterpret_cast<T>(f);
}

// 多卡 NVML GPM 管理器：每张 N 卡各自维护相邻双快照，并记录 PCI BusId 供 CUPTI 精准配对。
struct MultiGpm {
    struct Card {
        nvmlDevice_t device=nullptr;
        nvmlGpmSample_t previous=nullptr,current=nullptr;
        nvmlGpmMetricsGet_t metrics{};
        char pciBusId[64]{};
        bool ready=false;
        GpmIssues issues{};
        ULONGLONG previousMs=0;
        Card(){issues.fill(CounterIssue::Driver);}
        bool check(nvmlReturn_t result) {
            if(result==NVML_SUCCESS)return true;
            issues.fill(nvIssue(result));
            return false;
        }
    };
    HMODULE library=nullptr;
    decltype(&nvmlGpmSampleGet) getSample=nullptr;
    decltype(&nvmlGpmMetricsGet) evaluate=nullptr;
    decltype(&nvmlGpmSampleFree) release=nullptr;
    decltype(&nvmlShutdown) shutdown=nullptr;
    bool initialized=false;
    array<Card,MaxNvGpus> cards{};

    bool open(const int* nvmlIndices,int count){
        library=LoadLibraryExW(L"nvml.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!library)return false;
        auto init=reinterpret_cast<decltype(&nvmlInit_v2)>(GetProcAddress(library,"nvmlInit_v2"));
        auto getDevice=reinterpret_cast<decltype(&nvmlDeviceGetHandleByIndex_v2)>(GetProcAddress(library,"nvmlDeviceGetHandleByIndex_v2"));
        auto getPci=reinterpret_cast<decltype(&nvmlDeviceGetPciInfo_v3)>(GetProcAddress(library,"nvmlDeviceGetPciInfo_v3"));
        auto support=reinterpret_cast<decltype(&nvmlGpmQueryDeviceSupport)>(GetProcAddress(library,"nvmlGpmQueryDeviceSupport"));
        auto alloc=reinterpret_cast<decltype(&nvmlGpmSampleAlloc)>(GetProcAddress(library,"nvmlGpmSampleAlloc"));
        shutdown=reinterpret_cast<decltype(shutdown)>(GetProcAddress(library,"nvmlShutdown"));
        getSample=reinterpret_cast<decltype(getSample)>(GetProcAddress(library,"nvmlGpmSampleGet"));
        evaluate=reinterpret_cast<decltype(evaluate)>(GetProcAddress(library,"nvmlGpmMetricsGet"));
        release=reinterpret_cast<decltype(release)>(GetProcAddress(library,"nvmlGpmSampleFree"));
        if(!init||!getDevice||!support||!alloc||!getSample||!evaluate||!shutdown||!release)return false;
        auto result=init();
        if(result!=NVML_SUCCESS){
            for(auto& card:cards)card.check(result);
            return false;
        }
        initialized=true;
        constexpr unsigned int ids[]={NVML_GPM_METRIC_SM_UTIL,NVML_GPM_METRIC_SM_OCCUPANCY,NVML_GPM_METRIC_INTEGER_UTIL,
            NVML_GPM_METRIC_ANY_TENSOR_UTIL,NVML_GPM_METRIC_DRAM_BW_UTIL,NVML_GPM_METRIC_FP64_UTIL,NVML_GPM_METRIC_FP32_UTIL,
            NVML_GPM_METRIC_FP16_UTIL,NVML_GPM_METRIC_NVJPG_0_UTIL,NVML_GPM_METRIC_NVOFA_0_UTIL};
        static_assert(_countof(ids)==GpmCount);
        bool any=false;
        for(int s=0;s<count&&s<int(MaxNvGpus);s++) {
            int ni=nvmlIndices[s];
            if(ni<0)continue;
            auto& c=cards[s];
            if(!c.check(getDevice(unsigned(ni),&c.device)))continue;
            if(getPci) {
                nvmlPciInfo_t pci{};
                if(getPci(c.device,&pci)==NVML_SUCCESS)strncpy_s(c.pciBusId,pci.busId,_TRUNCATE);
            }
            nvmlGpmSupport_t cap{NVML_GPM_SUPPORT_VERSION};
            if(!c.check(support(c.device,&cap)))continue;
            if(!cap.isSupportedDevice){c.issues.fill(CounterIssue::Unsupported);continue;}
            if(!c.check(alloc(&c.previous))||!c.check(alloc(&c.current)))continue;
            c.issues.fill(CounterIssue::Waiting);
            c.metrics.version=NVML_GPM_METRICS_GET_VERSION;
            c.metrics.numMetrics=GpmCount;
            for(size_t i=0;i<GpmCount;i++)c.metrics.metrics[i].metricId=ids[i];
            if(c.check(getSample(c.device,c.previous)))c.previousMs=GetTickCount64();
            c.ready=true;any=true;
        }
        return any;
    }
    bool sample(int slot,GpmReadings& out) {
        out.fill(NA);
        if(slot<0||slot>=int(MaxNvGpus)||!cards[slot].ready)return false;
        auto& c=cards[slot];
        if(!c.check(getSample(c.device,c.current))){c.previousMs=0;return false;}
        c.issues.fill(CounterIssue::Waiting);
        auto now=GetTickCount64();
        bool valid=false;
        c.metrics.sample1=c.previous;c.metrics.sample2=c.current;
        if(c.previousMs&&now-c.previousMs>100&&now-c.previousMs<9000&&c.check(evaluate(&c.metrics))){
            for(size_t j=0;j<GpmCount;j++){
                const auto& r=c.metrics.metrics[j];
                if(r.nvmlReturn==NVML_SUCCESS&&good(r.value)&&r.value<=101.){
                    out[j]=percent(r.value);valid=true;c.issues[j]=CounterIssue::None;
                } else c.issues[j]=nvIssue(r.nvmlReturn);
            }
        }
        std::swap(c.previous,c.current);c.previousMs=now;
        return valid;
    }
    ~MultiGpm(){
        for(auto& c:cards){
            if(c.previous)release(c.previous);
            if(c.current)release(c.current);
        }
        if(initialized)shutdown();
        if(library)FreeLibrary(library);
    }
};

#define PARAM(T,x) T##_Params x={T##_Params_STRUCT_SIZE}
#define FN(n) auto n=getFunc<decltype(&::n)>(lib,#n)
#define CALL(n,x) do { FN(n); checkCupti(n(&x)); } while(0)
const char* metrics[]={
    "sm__cycles_active.avg.pct_of_peak_sustained_elapsed",
    "sm__pipe_fma_cycles_active_realtime.avg.pct_of_peak_sustained_elapsed",
    "sm__pipe_tensor_cycles_active_realtime.avg.pct_of_peak_sustained_elapsed",
    "rtcore__cycles_executed.avg.pct_of_peak_sustained_elapsed",
    "sm__cycles_active_shader_cs.avg.pct_of_peak_sustained_elapsed",
    "sm__cycles_active_shader_ps.avg.pct_of_peak_sustained_elapsed",
    "sm__cycles_active_shader_vs.avg.pct_of_peak_sustained_elapsed",
    "dram__cycles_active.avg.pct_of_peak_sustained_elapsed"
};
static_assert(_countof(metrics)==PmCount);

void checkCupti(CUptiResult r) {
    if(r==CUPTI_SUCCESS)return;
    if(r==CUPTI_ERROR_INSUFFICIENT_PRIVILEGES)
        throw PmError{L"硬件计数器需管理员权限",CounterIssue::Permission};
    if(r==CUPTI_ERROR_HARDWARE_BUSY)
        throw PmError{L"计数器正被占用",CounterIssue::Busy};
    if(r==CUPTI_ERROR_NOT_SUPPORTED)throw PmError{L"此驱动不支持性能采样",CounterIssue::Unsupported};
    if(r==CUPTI_ERROR_OUT_OF_MEMORY)throw PmError{L"计数器缓存不足",CounterIssue::Buffer};
    throw PmError{fmt(L"CUPTI 错误 %d",int(r))};
}

struct CuptiRuntime {
    HMODULE drv=nullptr, lib=nullptr;
    bool initialized=false;
    struct LocalFile {
        wstring path;
        HANDLE handle;
        explicit LocalFile(wstring name):path(std::move(name)),
            handle(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)) {}
        LocalFile(const LocalFile&)=delete;
        LocalFile& operator=(const LocalFile&)=delete;
        ~LocalFile(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);}
        bool matches(DWORD size,const char* expected) const {
            LARGE_INTEGER actual{};
            if(handle==INVALID_HANDLE_VALUE||!GetFileSizeEx(handle,&actual)||actual.QuadPart!=size)return false;
            HANDLE map=CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr);
            if(!map)return false;
            auto bytes=static_cast<PUCHAR>(MapViewOfFile(map,FILE_MAP_READ,0,0,size));
            CloseHandle(map);
            if(!bytes)return false;
            BYTE digest[32]{};
            auto status=BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes,size,digest,sizeof(digest));
            UnmapViewOfFile(bytes);
            if(status<0)return false;
            const char* hex="0123456789abcdef";
            for(auto v:digest)if(*expected++!=hex[v>>4]||*expected++!=hex[v&15])return false;
            return *expected==0;
        }
    };
    static HMODULE loadFromCuptiDir(const wstring& dir) {
        std::error_code ec;
        if(!std::filesystem::is_directory(dir,ec))return nullptr;
        vector<wstring> dlls;
        for(const auto& entry:std::filesystem::directory_iterator(dir,ec)) {
            if(!entry.is_regular_file(ec))continue;
            auto name=entry.path().filename().wstring();
            if(name.size()>=12&&_wcsnicmp(name.c_str(),L"cupti64_",8)==0&&
               _wcsicmp(name.c_str()+name.size()-4,L".dll")==0)
                dlls.push_back(entry.path().wstring());
        }
        if(dlls.empty())return nullptr;
        std::sort(dlls.begin(),dlls.end(),[](const wstring& a,const wstring& b){
            auto fa=std::filesystem::path(a).filename().wstring();
            auto fb=std::filesystem::path(b).filename().wstring();
            bool a13=_wcsicmp(fa.c_str(),L"cupti64_13.dll")==0;
            bool b13=_wcsicmp(fb.c_str(),L"cupti64_13.dll")==0;
            if(a13!=b13)return a13;
            return a>b;
        });
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
        AddDllDirectory(dir.c_str());
        for(const auto& dll:dlls) {
            if(auto mod=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32))
                return mod;
        }
        return nullptr;
    }
    static HMODULE loadLibrary() {
        auto exe=exePath();auto folder=exe.substr(0,exe.find_last_of(L"\\/")+1)+L"runtime\\";
        LocalFile host(folder+L"nvperf_host.dll");
        if(host.handle!=INVALID_HANDLE_VALUE){
            LocalFile cupti135(folder+L"cupti64_13.dll");
            if(cupti135.handle!=INVALID_HANDLE_VALUE) {
                if(!host.matches(30650480,"93386bd9180c838e84636f5588c4ac1567efa3d1922cf1de477b692edc17b498")||
                   !cupti135.matches(3490416,"30bb0a83a716d2f6316c9e17900a09f1cff06f2dd44d0be739e6c3d482595e9e"))
                    throw PmError{L"本地 NVIDIA 组件校验失败，请重新解压发行包",CounterIssue::Integrity};
                SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
                AddDllDirectory(folder.c_str());
                if(!LoadLibraryExW(host.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))
                    throw PmError{L"无法加载 nvperf_host，请检查 VC++ x64 运行库",CounterIssue::Runtime};
                return LoadLibraryExW(cupti135.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            }
            LocalFile cupti132(folder+L"cupti64_2026.1.1.dll");
            if(!host.matches(28580976,"549c362448c0438116579fdc538e9dae4104ac9f0dd4cef2ad166e2d72dabc21")||
               !cupti132.matches(2951792,"f712563ce77c27b9219f0cc82d18ab39a1abdd734a1669c10d69b3a94fc6630b"))
                throw PmError{L"本地 NVIDIA 组件校验失败，请重新解压发行包",CounterIssue::Integrity};
            SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
            AddDllDirectory(folder.c_str());
            if(!LoadLibraryExW(host.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))
                throw PmError{L"无法加载 nvperf_host，请检查 VC++ x64 运行库",CounterIssue::Runtime};
            return LoadLibraryExW(cupti132.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        std::error_code ec;
        vector<std::pair<int,wstring>> versioned;
        const wstring cudaRoot=LR"(C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA)";
        if(std::filesystem::is_directory(cudaRoot,ec)) {
            for(const auto& entry:std::filesystem::directory_iterator(cudaRoot,ec)) {
                if(!entry.is_directory(ec))continue;
                auto name=entry.path().filename().wstring();
                if(name.size()>=4&&_wcsnicmp(name.c_str(),L"v13.",4)==0) {
                    int minor=_wtoi(name.c_str()+4);
                    versioned.push_back({minor,entry.path().wstring()});
                }
            }
            std::sort(versioned.begin(),versioned.end(),[](const auto& a,const auto& b){return a.first>b.first;});
        }
        vector<wstring> roots;
        for(auto& item:versioned)roots.push_back(std::move(item.second));
        for(const wchar_t* env:{L"CUDA_PATH",L"CUDA_PATH_V13_5",L"CUDA_PATH_V13_2"}) {
            wchar_t buf[2048]{};
            DWORD len=GetEnvironmentVariableW(env,buf,_countof(buf));
            if(len&&len<_countof(buf))roots.push_back(buf);
        }
        roots.push_back(LR"(C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.5)");
        roots.push_back(LR"(C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.2)");
        for(const auto& root:roots) {
            if(auto mod=loadFromCuptiDir(root+LR"(\extras\CUPTI\lib\x64)"))return mod;
            if(auto mod=loadFromCuptiDir(root+LR"(\extras\CUPTI\lib64)"))return mod;
        }
        return nullptr;
    }
    void ensure() {
        if(!drv) {
            drv=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!drv||getFunc<decltype(&cuInit)>(drv,"cuInit")(0)!=CUDA_SUCCESS)throw PmError{L"未连接 CUDA 驱动",CounterIssue::Driver};
        }
        if(!lib) {
            lib=loadLibrary();
            if(!lib)throw PmError{L"缺少 CUPTI，请查看使用说明中的 NVIDIA 设置",CounterIssue::Runtime};
        }
        if(!initialized) {
            PARAM(CUpti_Profiler_Initialize,init);
            FN(cuptiProfilerInitialize);
            checkCupti(cuptiProfilerInitialize(&init));
            initialized=true;
        }
    }
    // M06：已知 PCI BusId 但匹配失败（如 CUDA_VISIBLE_DEVICES 隐藏该卡）必须直接拒绝采样，严禁回退 CUDA 0 串卡！
    int resolveCudaDevice(const char* pciBusId,int slotCount) const {
        if(!drv)return -1;
        if(pciBusId&&pciBusId[0]) {
            auto byPci=reinterpret_cast<decltype(&cuDeviceGetByPCIBusId)>(GetProcAddress(drv,"cuDeviceGetByPCIBusId"));
            if(!byPci)return -1;
            CUdevice dev=0;
            if(byPci(&dev,pciBusId)==CUDA_SUCCESS)return int(dev);
            if(strlen(pciBusId)>12&&strncmp(pciBusId,"0000",4)==0&&byPci(&dev,pciBusId+4)==CUDA_SUCCESS)return int(dev);
            return -1;
        }
        auto getCount=reinterpret_cast<decltype(&cuDeviceGetCount)>(GetProcAddress(drv,"cuDeviceGetCount"));
        int cuTotal=0;
        if(slotCount==1&&getCount&&getCount(&cuTotal)==CUDA_SUCCESS&&cuTotal==1)return 0;
        return -1;
    }
    ~CuptiRuntime() {
        if(lib&&initialized) {
            try {
                PARAM(CUpti_Profiler_DeInitialize,p);
                FN(cuptiProfilerDeInitialize);
                cuptiProfilerDeInitialize(&p);
            } catch(...) {}
        }
    }
};

struct Sampler {
    HMODULE lib=nullptr;
    CUpti_PmSampling_Object* pm=nullptr;
    CUpti_Profiler_Host_Object* host=nullptr;
    bool running=false;
    int deviceIndex=0;
    vector<uint8_t> availability, config, image;
    static constexpr size_t dims=PmCount;
    static constexpr uint64_t IntervalNs=3000000ULL;
    void clearImage() {
        PARAM(CUpti_PmSampling_CounterDataImage_Initialize,p);
        p.pPmSamplingObject=pm; p.counterDataSize=image.size(); p.pCounterData=image.data();
        CALL(cuptiPmSamplingCounterDataImageInitialize,p);
    }
    // 持久启用并一次性配置指定显卡的 HWPM 硬件缓冲区，禁止循环内重复 SetConfig / Disable。
    void open(CuptiRuntime& rt,int devIdx,bool large) {
        rt.ensure();
        lib=rt.lib;
        deviceIndex=devIdx;
        PARAM(CUpti_Profiler_DeviceSupported,support);
        support.cuDevice=size_t(devIdx);
        support.api=CUPTI_PROFILER_PM_SAMPLING; CALL(cuptiProfilerDeviceSupported,support);
        if(support.isSupported!=CUPTI_PROFILER_CONFIGURATION_SUPPORTED)throw PmError{L"显卡不支持 PM 采样",CounterIssue::Unsupported};
        PARAM(CUpti_Device_GetChipName,chip);
        chip.deviceIndex=size_t(devIdx);
        CALL(cuptiDeviceGetChipName,chip);
        PARAM(CUpti_PmSampling_GetCounterAvailability,a);
        a.deviceIndex=size_t(devIdx);
        CALL(cuptiPmSamplingGetCounterAvailability,a);
        availability.resize(a.counterAvailabilityImageSize);
        a.pCounterAvailabilityImage=availability.data();
        CALL(cuptiPmSamplingGetCounterAvailability,a);
        PARAM(CUpti_Profiler_Host_Initialize,h);
        h.pChipName=chip.pChipName; h.pCounterAvailabilityImage=availability.data();
        h.profilerType=CUPTI_PROFILER_TYPE_PM_SAMPLING; CALL(cuptiProfilerHostInitialize,h);
        host=h.pHostObject;
        for(size_t i=0;i<dims;i++) {
            PARAM(CUpti_Profiler_Host_GetMetricProperties,pr);
            pr.pHostObject=host; pr.pMetricName=metrics[i];
            CALL(cuptiProfilerHostGetMetricProperties,pr);
            if(pr.metricCollectionScope!=CUPTI_METRIC_COLLECTION_SCOPE_DEVICE)
                throw PmError{L"缺少设备级计数器",CounterIssue::Unsupported};
        }
        PARAM(CUpti_Profiler_Host_ConfigAddMetrics,add);
        add.pHostObject=host; add.ppMetricNames=metrics; add.numMetrics=dims;
        CALL(cuptiProfilerHostConfigAddMetrics,add);
        PARAM(CUpti_Profiler_Host_GetConfigImageSize,sz);
        sz.pHostObject=host; CALL(cuptiProfilerHostGetConfigImageSize,sz);
        config.resize(sz.configImageSize);
        PARAM(CUpti_Profiler_Host_GetConfigImage,cfg);
        cfg.pHostObject=host; cfg.configImageSize=config.size(); cfg.pConfigImage=config.data();
        CALL(cuptiProfilerHostGetConfigImage,cfg);
        PARAM(CUpti_Profiler_Host_GetNumOfPasses,passes);
        passes.configImageSize=config.size(); passes.pConfigImage=config.data();
        CALL(cuptiProfilerHostGetNumOfPasses,passes);
        if(passes.numOfPasses!=1)throw PmError{L"设备无法同时采集这八项",CounterIssue::Unsupported};

        PARAM(CUpti_PmSampling_Enable,en);
        en.deviceIndex=size_t(devIdx);
        CALL(cuptiPmSamplingEnable,en); pm=en.pPmSamplingObject;
        PARAM(CUpti_PmSampling_SetConfig,p);
        p.pPmSamplingObject=pm; p.pConfig=config.data(); p.configSize=config.size();
        p.triggerMode=CUPTI_PM_SAMPLING_TRIGGER_MODE_GPU_TIME_INTERVAL;
        p.samplingInterval=IntervalNs; p.hardwareBufferSize=(large?16:4)*1024*1024;
        p.hwBufferAppendMode=CUPTI_PM_SAMPLING_HARDWARE_BUFFER_APPEND_MODE_KEEP_OLDEST;
        CALL(cuptiPmSamplingSetConfig,p);
        PARAM(CUpti_PmSampling_GetCounterDataSize,ds);
        ds.pPmSamplingObject=pm; ds.pMetricNames=metrics; ds.numMetrics=dims; ds.maxSamples=large?64:32;
        CALL(cuptiPmSamplingGetCounterDataSize,ds);
        image.resize(ds.counterDataSize);
        clearImage();
    }
    void start() {
        PARAM(CUpti_PmSampling_Start,st); st.pPmSamplingObject=pm;
        CALL(cuptiPmSamplingStart,st); running=true;
    }
    void stopOnly() {
        if(!running||!pm)return;
        PARAM(CUpti_PmSampling_Stop,end); end.pPmSamplingObject=pm;
        CALL(cuptiPmSamplingStop,end); running=false;
    }
    // M03：把 Stop 与 Decode 拆离，确保多卡在 13 ms 到期时先全部同步 Stop，再各自解码，窗口绝不互相叠加！
    int decode(array<double,PmCount>& sums) {
        if(running)stopOnly();
        clearImage();
        PARAM(CUpti_PmSampling_DecodeData,decode);
        decode.pPmSamplingObject=pm; decode.pCounterDataImage=image.data(); decode.counterDataImageSize=image.size();
        CALL(cuptiPmSamplingDecodeData,decode);
        if(decode.overflow||decode.decodeStopReason==CUPTI_PM_SAMPLING_DECODE_STOP_REASON_COUNTER_DATA_FULL)
            throw PmError{L"计数器缓存不足",CounterIssue::Buffer};
        PARAM(CUpti_PmSampling_GetCounterDataInfo,info);
        info.pCounterDataImage=image.data(); info.counterDataImageSize=image.size();
        CALL(cuptiPmSamplingGetCounterDataInfo,info);
        FN(cuptiProfilerHostEvaluateToGpuValues);
        FN(cuptiPmSamplingCounterDataGetSampleInfo);
        constexpr uint64_t loNs=IntervalNs/2, hiNs=IntervalNs+IntervalNs/2;
        int valid=0;
        for(size_t i=0;i<info.numCompletedSamples;i++) {
            PARAM(CUpti_PmSampling_CounterData_GetSampleInfo,si);
            si.pPmSamplingObject=pm; si.pCounterDataImage=image.data();
            si.counterDataImageSize=image.size(); si.sampleIndex=i;
            if(cuptiPmSamplingCounterDataGetSampleInfo(&si)!=CUPTI_SUCCESS||
               si.endTimestamp<=si.startTimestamp)continue;
            const uint64_t dur=si.endTimestamp-si.startTimestamp;
            if(dur<loNs||dur>hiNs)continue;
            double v[PmCount]{};
            PARAM(CUpti_Profiler_Host_EvaluateToGpuValues,ev);
            ev.pHostObject=host; ev.pCounterDataImage=image.data(); ev.counterDataImageSize=image.size();
            ev.rangeIndex=i; ev.numMetrics=dims; ev.ppMetricNames=metrics; ev.pMetricValues=v;
            checkCupti(cuptiProfilerHostEvaluateToGpuValues(&ev));
            if(!std::all_of(v,v+PmCount,good))continue;
            for(size_t j=0;j<dims;j++)sums[j]+=v[j];
            valid++;
        }
        return valid;
    }
    ~Sampler() {
        if(!lib)return;
        try {
            if(running) {PARAM(CUpti_PmSampling_Stop,p); p.pPmSamplingObject=pm; FN(cuptiPmSamplingStop); cuptiPmSamplingStop(&p);}
            if(pm) {PARAM(CUpti_PmSampling_Disable,p); p.pPmSamplingObject=pm; FN(cuptiPmSamplingDisable); cuptiPmSamplingDisable(&p);}
            if(host) {PARAM(CUpti_Profiler_Host_Deinitialize,p); p.pHostObject=host; FN(cuptiProfilerHostDeinitialize); cuptiProfilerHostDeinitialize(&p);}
        } catch(...) {}
    }
};
#undef FN
#undef PARAM
#undef CALL
}

int PmWorker::run(HANDLE h) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    auto c=(Channel*)MapViewOfFile(h,FILE_MAP_WRITE,0,0,sizeof(Channel));
    if(!c)return 2;
    auto wake=c->wake;
    auto level=SensorMode(c->level);
    int slotCount=std::clamp(c->slotCount,0,int(MaxNvGpus));
    int nvmlIndices[MaxNvGpus]{};
    for(int s=0;s<slotCount;s++)nvmlIndices[s]=c->slots[s].nvmlIndex;

    int result=0;
    MEMORY_PRIORITY_INFORMATION priority{MEMORY_PRIORITY_LOW};
    SetProcessInformation(GetCurrentProcess(),ProcessMemoryPriority,&priority,sizeof(priority));

    struct SlotState {
        GpmReadings fast;
        PmReadings deep;
        ULONGLONG ft=0, dt=0, retry=0, idleSince=0;
        std::unique_ptr<Sampler> sampler;
        wstring reason;
        CounterIssue issue=CounterIssue::Waiting;
        bool large=false;
        SlotState(){fast.fill(NA);deep.fill(NA);}
    };

    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    // M01：确保 CuptiRuntime 与 MultiGpm 先于 st 声明（从而逆序析构时所有 Sampler 先于 cuptiProfilerDeInitialize 释放！）
    try {
        MultiGpm management;
        management.open(nvmlIndices,slotCount);
        CuptiRuntime rt;
        array<SlotState,MaxNvGpus> st{};
        for(int s=0;s<slotCount;s++)st[s].large=(level==SensorMode::Burst);
        try {
            unsigned nextDetail=0;
            int currentInterval=0;
            constexpr ULONGLONG IdleReleaseMs=8000ull; // M05：离开视野 8 秒后再释放持久会话，防止边界反复拖动重配 HWPM
            for(unsigned i=0;c->active;) {
                auto ping=ULONGLONG(InterlockedCompareExchange64(&c->ping,0,0));
                auto intervalMs=std::clamp(int(c->intervalMs),500,5000);
                // M04：允许 activeMask == 0（用户仅查看核显/A卡/I卡/NPU 时绝不强开 N 卡 CUPTI）
                uint32_t mask=uint32_t(InterlockedCompareExchange(&c->activeMask,0,0));
                if(currentInterval!=intervalMs){currentInterval=intervalMs;nextDetail=i;}
                auto period=detailPeriodMs(level,intervalMs);
                auto now=GetTickCount64();
                if(now>ping+12000)break;
                const bool need=level>=SensorMode::Full;

                // M05：处理离开视野卡片的延迟释放（8 秒内返回直接复用，超出 8 秒才释放恢复省电）
                for(int s=0;s<slotCount;s++) {
                    bool want=need&&((mask>>s)&1u);
                    if(want) {
                        st[s].idleSince=0;
                    } else {
                        if(st[s].sampler) {
                            if(!st[s].idleSince)st[s].idleSince=now;
                            if(!need||now-st[s].idleSince>=IdleReleaseMs) {
                                st[s].sampler.reset();st[s].deep.fill(NA);st[s].dt=0;st[s].reason.clear();st[s].issue=CounterIssue::Waiting;st[s].idleSince=0;
                            }
                        } else {
                            st[s].deep.fill(NA);st[s].dt=0;st[s].reason.clear();st[s].issue=CounterIssue::Waiting;st[s].idleSince=0;
                        }
                    }
                }

                const auto lead=min(245,intervalMs/3)+int((i*137)%min(210,intervalMs/12));
                const auto target=ping+intervalMs-lead;
                now=GetTickCount64();
                if(now<target&&WaitForSingleObject(wake,DWORD(target-now))==WAIT_OBJECT_0)continue;
                if(!c->active)break;

                // M04：严格仅采集 activeMask 内可见 N 卡的 GPM（离开视野进入 8 秒延迟的闲置卡不再继续轮询 GPM）
                for(int s=0;s<slotCount;s++) {
                    if(!((mask>>s)&1u))continue;
                    GpmReadings recent;
                    if(management.sample(s,recent)){st[s].fast=recent;st[s].ft=GetTickCount64();}
                }

                // 2. M03：所有已就绪且当前可见的 N 卡同步 Start -> 共享单次 13 ms -> 全部先 Stop 并记精确起止 -> 再依次 Decode
                if(i>=nextDetail) {
                    nextDetail=i+max(1,period/intervalMs);
                    bool started[MaxNvGpus]{};
                    ULONGLONG startMs[MaxNvGpus]{}, stopMs[MaxNvGpus]{};
                    int startedAny=0;
                    for(int s=0;s<slotCount;s++) {
                        bool want=need&&((mask>>s)&1u);
                        if(!want||!st[s].sampler)continue;
                        try { startMs[s]=GetTickCount64(); st[s].sampler->start(); started[s]=true; startedAny++; }
                        catch(const PmError& err) {
                            st[s].sampler.reset();st[s].deep.fill(NA);st[s].dt=0;st[s].reason=err.msg;st[s].issue=err.issue;
                            st[s].retry=GetTickCount64()+30000;
                        }
                    }
                    if(startedAny>0) {
                        LARGE_INTEGER due{};due.QuadPart=level==SensorMode::Burst?-520000:-130000;
                        if(timer&&SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)) {
                            HANDLE waits[]={wake,timer};
                            for(;;) {
                                auto wr=WaitForMultipleObjects(2,waits,FALSE,150);
                                if(wr==WAIT_OBJECT_0) {
                                    if(!c->active)break;
                                    continue;
                                }
                                break;
                            }
                        } else Sleep(level==SensorMode::Burst?52:13);
                        // 无论是否退出，立刻先停所有已启动卡并记录每张卡独立 stopMs
                        for(int s=0;s<slotCount;s++) {
                            if(!started[s]||!st[s].sampler)continue;
                            try { st[s].sampler->stopOnly(); stopMs[s]=GetTickCount64(); }
                            catch(const PmError& err) {
                                started[s]=false;st[s].sampler.reset();st[s].deep.fill(NA);st[s].dt=0;
                                st[s].reason=err.msg;st[s].issue=err.issue;st[s].retry=GetTickCount64()+30000;
                            }
                        }
                        if(!c->active)break;
                        for(int s=0;s<slotCount;s++) {
                            if(!started[s]||!st[s].sampler)continue;
                            try {
                                PmReadings sum{};
                                int n=st[s].sampler->decode(sum);
                                if(n&&stopMs[s]>=startMs[s]&&stopMs[s]-startMs[s]<140) {
                                    for(size_t j=0;j<PmCount;j++)st[s].deep[j]=percent(sum[j]/n);
                                    st[s].dt=(startMs[s]+stopMs[s])/2;st[s].reason.clear();st[s].issue=CounterIssue::None;
                                } else {
                                    st[s].reason=L"等候下一组样本";st[s].issue=CounterIssue::Waiting;
                                }
                            } catch(const PmError& err) {
                                st[s].sampler.reset();st[s].deep.fill(NA);st[s].dt=0;st[s].reason=err.msg;st[s].issue=err.issue;
                                if(err.buffer()&&!st[s].large){st[s].large=true;st[s].retry=0;nextDetail=i+1;}
                                else st[s].retry=GetTickCount64()+30000;
                            }
                        }
                    }
                }
                if(!c->active)break;

                // 3. 立即发布所有卡本轮数据（确保已就绪主卡零延迟交付，绝不被副卡初始化拖慢）
                for(int s=0;s<slotCount;s++) {
                    const bool want=need&&((mask>>s)&1u);
                    const bool hw=management.cards[s].ready;
                    wstring label;
                    if(want&&!st[s].reason.empty())label=st[s].reason;
                    else if(!hw)label=st[s].dt?L"仅 CUPTI，GPM 不可用":L"驱动未提供 GPM";
                    else if(!st[s].ft)label=L"等待 GPM 快照";
                    else label=want?L"GPM + CUPTI":L"GPM";
                    c->publishSlot(s,label.c_str(),st[s].fast,st[s].ft,st[s].deep,st[s].dt,
                               management.cards[s].issues,st[s].issue);
                }

                // 4. M02：在已就绪卡发布完毕后，再按需为尚未就绪的可见卡建持久会话（每轮最多初始化 1 张新卡，避免多卡同时卡顿）
                now=GetTickCount64();
                for(int s=0;s<slotCount&&c->active;s++) {
                    bool want=need&&((mask>>s)&1u);
                    if(!want||st[s].sampler||now<st[s].retry)continue;
                    try {
                        rt.ensure();
                        int cuDev=rt.resolveCudaDevice(management.cards[s].pciBusId,slotCount);
                        if(cuDev<0)throw PmError{L"CUDA PCI 映射校验失败",CounterIssue::Mapping};
                        auto fresh=std::make_unique<Sampler>();
                        fresh->open(rt,cuDev,st[s].large);
                        st[s].sampler=std::move(fresh);
                        st[s].reason.clear();st[s].issue=CounterIssue::Waiting;
                        nextDetail=i+1; // 下一帧立即采集新就绪卡
                    } catch(const PmError& e) {
                        st[s].reason=e.msg;st[s].issue=e.issue;st[s].retry=GetTickCount64()+60000;
                    }
                    break;
                }

                ++i;
                if(!c->active)break;
                if(ULONGLONG(InterlockedCompareExchange64(&c->ping,0,0))==ping &&
                    WaitForSingleObject(wake,12000)!=WAIT_OBJECT_0)break;
            }
        } catch(...) {
            for(int s=0;s<slotCount;s++) {
                GpmReadings f;f.fill(NA);PmReadings d;d.fill(NA);
                c->publishSlot(s,L"计数器采样中断",f,0,d,0);
            }
            result=4;
        }
        // M01：在 rt 作用域结束前显式释放所有 Sampler，双保险保证清理顺序正确！
        for(int s=0;s<slotCount;s++)st[s].sampler.reset();
    } catch(...) {
        result=4;
    }
    if(timer)CloseHandle(timer);
    UnmapViewOfFile(c);CloseHandle(wake);CloseHandle(h);
    return result;
}

void PmWorker::stop() {
    if(view) {
        InterlockedExchange(&view->active,0);
        if(wake)SetEvent(wake);
        UnmapViewOfFile(view);view=nullptr;
    }
    if(process){
        if(WaitForSingleObject(process,5000)!=WAIT_OBJECT_0){
            TerminateProcess(process,1);
            WaitForSingleObject(process,1500);
        }
        CloseHandle(process);process=nullptr;
    }
    if(job){CloseHandle(job);job=nullptr;}
    if(mapping){CloseHandle(mapping);mapping=nullptr;}
    if(wake){CloseHandle(wake);wake=nullptr;}
}
PmWorker::~PmWorker(){stop();}

void PmWorker::poll(vector<GpuData>& gpus,const vector<GpuInfo>& infos,SensorMode requested,int intervalMs,uint32_t gpuActiveMask) {
    if(requested!=mode){stop();mode=requested;failed=false;why.clear();retryAfter=0;}
    // 构建本次系统内所有 NVIDIA 卡的槽位映射
    int slotToGpu[MaxNvGpus]{};
    int slotToNvml[MaxNvGpus]{};
    int nvCount=0;
    uint32_t slotMask=0;
    for(size_t i=0;i<infos.size()&&nvCount<int(MaxNvGpus);i++) {
        if(!infos[i].isNvidia||infos[i].nvmlIndex<0)continue;
        slotToGpu[nvCount]=int(i);
        slotToNvml[nvCount]=infos[i].nvmlIndex;
        if((gpuActiveMask>>i)&1u)slotMask|=(1u<<nvCount);
        ++nvCount;
    }
    if(!nvCount||mode==SensorMode::Windows){
        for(size_t i=0;i<gpus.size();i++)gpus[i].status=infos[i].isNvidia?L"Windows":L"WDDM";
        if(mode==SensorMode::Windows)stop();
        return;
    }
    // M04：未启动子进程且当前无任何可见 NVIDIA 卡（如仅看核显/A卡/I卡/NPU）时延迟启动，绝不空启 PM 子进程！
    if(!view&&!slotMask) {
        for(int s=0;s<nvCount;s++)if(size_t(slotToGpu[s])<gpus.size())gpus[slotToGpu[s]].status=L"按需待机";
        return;
    }
    auto unavailable=[&](const wstring& message){
        for(int s=0;s<nvCount;s++)if(size_t(slotToGpu[s])<gpus.size()){
            auto& g=gpus[slotToGpu[s]];
            g.status=message;g.pmIssue=CounterIssue::Worker;g.gpmIssues.fill(CounterIssue::Worker);
        }
    };
    if(failed&&GetTickCount64()<retryAfter){
        unavailable(why);
        return;
    }
    for(int s=0;s<nvCount;s++)if(size_t(slotToGpu[s])<gpus.size())
        gpus[slotToGpu[s]].detailMs=detailPeriodMs(requested,intervalMs);

    if(!view) {
        failed=false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr);
        wake=CreateEventW(&sa,FALSE,FALSE,nullptr);
        if(mapping&&wake)view=(Channel*)MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Channel));
        if(view) {
            ZeroMemory(view,sizeof(Channel));
            view->active=1;view->level=int(requested);view->intervalMs=intervalMs;
            view->activeMask=LONG(slotMask);
            view->slotCount=nvCount;
            view->ping=GetTickCount64();view->wake=wake;
            for(int s=0;s<nvCount;s++) {
                view->slots[s].nvmlIndex=slotToNvml[s];
                view->slots[s].gpuIndex=slotToGpu[s];
                GpmReadings ef;ef.fill(NA);PmReadings ed;ed.fill(NA);
                view->publishSlot(s,L"正在连接计数器",ef,0,ed,0);
            }
            auto path=exePath();auto cmd=fmt(L"\"%s\" --pm %llu",path.c_str(),(unsigned long long)mapping);
            STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);PROCESS_INFORMATION pi{};
            SIZE_T n=0;InitializeProcThreadAttributeList(nullptr,1,0,&n);
            vector<BYTE> attrs(n);si.lpAttributeList=(PPROC_THREAD_ATTRIBUTE_LIST)attrs.data();
            if(InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&n)){
                HANDLE handles[]={mapping,wake};
                if(UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                     handles,sizeof(handles),nullptr,nullptr)&&CreateProcessW(path.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                     CREATE_NO_WINDOW|CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,
                     nullptr,nullptr,&si.StartupInfo,&pi)){
                    job=CreateJobObjectW(nullptr,nullptr);
                    if(job){
                        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
                        limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                        if(!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,sizeof(limit))||
                           !AssignProcessToJobObject(job,pi.hProcess)){
                            CloseHandle(job);job=nullptr;
                        }
                    }
                    ResumeThread(pi.hThread);
                    process=pi.hProcess;CloseHandle(pi.hThread);
                    if(!gpus.empty())gpus[0].workerStarted=true;
                }
                DeleteProcThreadAttributeList(si.lpAttributeList);
            }
        }
        if(!process){
            stop();failed=true;retryAfter=GetTickCount64()+30000;why=L"无法启动计数器";
            unavailable(why);
            return;
        }
        for(int s=0;s<nvCount;s++)if(size_t(slotToGpu[s])<gpus.size())gpus[slotToGpu[s]].status=L"正在连接计数器";
        return;
    }

    bool exited=WaitForSingleObject(process,0)==WAIT_OBJECT_0;
    for(int attempt=0;attempt<5;attempt++) {
        LONG serial=InterlockedCompareExchange(&view->serial,0,0);
        if(serial&1)continue;
        Channel::Slot copy[MaxNvGpus]{};
        for(int s=0;s<nvCount;s++)copy[s]=view->slots[s];
        if(InterlockedCompareExchange(&view->serial,0,0)!=serial)continue;
        auto now=GetTickCount64();
        const auto slack=ULONGLONG(std::clamp(intervalMs/2,350,900));
        for(int s=0;s<nvCount;s++) {
            int gi=slotToGpu[s];
            if(gi<0||size_t(gi)>=gpus.size())continue;
            auto& g=gpus[gi];
            g.status=copy[s].state[0]?wstring(copy[s].state):wstring(L"正在采样");
            g.gpmIssues=copy[s].gpmIssues;
            g.pmIssue=copy[s].pmIssue;
            if(!exited&&copy[s].detailAt&&now>=copy[s].detailAt&&now-copy[s].detailAt<ULONGLONG(g.detailMs)+slack){
                g.unit=copy[s].pm;g.collecting=true;g.detailAt=copy[s].detailAt;
            } else if(copy[s].detailAt&&g.pmIssue==CounterIssue::None)g.pmIssue=CounterIssue::Expired;
            if(!exited&&copy[s].gpmAt&&now>=copy[s].gpmAt&&now-copy[s].gpmAt<ULONGLONG(intervalMs)+slack){
                g.gpm=copy[s].gpm;g.gpmAt=copy[s].gpmAt;g.hasGpm=true;
                if(good(copy[s].gpm[SmActive]))g.unit[0]=copy[s].gpm[SmActive];
                if(good(copy[s].gpm[TensorPipe]))g.unit[2]=copy[s].gpm[TensorPipe];
            } else if(copy[s].gpmAt) {
                for(auto& issue:g.gpmIssues)if(issue==CounterIssue::None)issue=CounterIssue::Expired;
            }
        }
        break;
    }
    if(exited){
        failed=true;why=L"计数器退出，稍后重试";retryAfter=GetTickCount64()+30000;
        unavailable(why);
        stop();return;
    }
    InterlockedExchange(&view->intervalMs,intervalMs);
    InterlockedExchange(&view->activeMask,LONG(slotMask));
    InterlockedExchange64(&view->ping,GetTickCount64());SetEvent(wake);
}
