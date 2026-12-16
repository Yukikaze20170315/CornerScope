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
 * OR PERFORMANCE OF THIS SOURCE CODE.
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
 * 48 C.F.R. 227.7202-1 through 227.7202-4 (JUNE 1995), all
 * U.S. Government End Users acquire the Licensed Deliverables with
 * only those rights set forth herein.
 *
 * Any use of the Licensed Deliverables in individual and commercial
 * software must include, in the user documentation and internal
 * comments to the code, the above Disclaimer and U.S. Government End
 * Users Notice.
 */
#include "model.h"
#include <cuda.h>
#include <cupti_profiler_host.h>
#include <cupti_profiler_target.h>
#include <cupti_pmsampling.h>
#include <cupti_target.h>

#include <nvml.h>
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")

// 显示进程只收快照。低优先级采集进程通过匿名事件唤醒，不轮询共享内存。
// gpmAt、detailAt 分别标记两种采样的实际时间，旧的稀疏样本不能冒充新点。
struct PmWorker::Channel {
    volatile LONG active,serial,intervalMs,level;
    volatile LONG64 ping;
    HANDLE wake;
    ULONGLONG gpmAt,detailAt;
    GpmReadings gpm;
    PmReadings pm;
    wchar_t state[128];
    void publish(const wchar_t* status,const GpmReadings& fast,ULONGLONG ft,const PmReadings& deep,ULONGLONG dt) {
        InterlockedIncrement(&serial);
        gpm=fast;pm=deep;gpmAt=ft;detailAt=dt;
        wcsncpy_s(state,status,_TRUNCATE);
        InterlockedIncrement(&serial);
    }
};

namespace {
struct PmError { wstring msg; bool buffer=false; };
template<class T> T getFunc(HMODULE lib,const char* key) {
    auto f=GetProcAddress(lib,key);
    if(!f)throw PmError{L"CUDA 接口不兼容"};
    return reinterpret_cast<T>(f);
}
// GPM 以相邻快照的实际间隔为准。只读现有驱动计数，不切换全局流式采集状态。
struct ManagementCounters {
    HMODULE library=nullptr;
    nvmlDevice_t device=nullptr;
    nvmlGpmSample_t previous=nullptr,current=nullptr;
    nvmlGpmMetricsGet_t metrics{};
    decltype(&nvmlGpmSampleGet) getSample=nullptr;
    decltype(&nvmlGpmMetricsGet) evaluate=nullptr;
    decltype(&nvmlGpmSampleFree) release=nullptr;
    decltype(&nvmlShutdown) shutdown=nullptr;
    bool initialized=false,ready=false;
    ULONGLONG previousMs=0;
    bool open(){
        library=LoadLibraryExW(L"nvml.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!library)return false;
        auto init=reinterpret_cast<decltype(&nvmlInit_v2)>(GetProcAddress(library,"nvmlInit_v2"));
        auto getDevice=reinterpret_cast<decltype(&nvmlDeviceGetHandleByIndex_v2)>(GetProcAddress(library,"nvmlDeviceGetHandleByIndex_v2"));
        auto support=reinterpret_cast<decltype(&nvmlGpmQueryDeviceSupport)>(GetProcAddress(library,"nvmlGpmQueryDeviceSupport"));
        auto alloc=reinterpret_cast<decltype(&nvmlGpmSampleAlloc)>(GetProcAddress(library,"nvmlGpmSampleAlloc"));
        shutdown=reinterpret_cast<decltype(shutdown)>(GetProcAddress(library,"nvmlShutdown"));
        getSample=reinterpret_cast<decltype(getSample)>(GetProcAddress(library,"nvmlGpmSampleGet"));
        evaluate=reinterpret_cast<decltype(evaluate)>(GetProcAddress(library,"nvmlGpmMetricsGet"));
        release=reinterpret_cast<decltype(release)>(GetProcAddress(library,"nvmlGpmSampleFree"));
        if(!init||!getDevice||!support||!alloc||!getSample||!evaluate||!shutdown||!release||init()!=NVML_SUCCESS)return false;
        initialized=true;
        nvmlGpmSupport_t cap{NVML_GPM_SUPPORT_VERSION};
        if(getDevice(0,&device)!=NVML_SUCCESS||support(device,&cap)!=NVML_SUCCESS||!cap.isSupportedDevice||
           alloc(&previous)!=NVML_SUCCESS||alloc(&current)!=NVML_SUCCESS)return false;
        constexpr unsigned int ids[]={NVML_GPM_METRIC_SM_UTIL,NVML_GPM_METRIC_SM_OCCUPANCY,NVML_GPM_METRIC_INTEGER_UTIL,
            NVML_GPM_METRIC_ANY_TENSOR_UTIL,NVML_GPM_METRIC_DRAM_BW_UTIL,NVML_GPM_METRIC_FP64_UTIL,NVML_GPM_METRIC_FP32_UTIL,
            NVML_GPM_METRIC_FP16_UTIL,NVML_GPM_METRIC_NVJPG_0_UTIL,NVML_GPM_METRIC_NVOFA_0_UTIL};
        static_assert(_countof(ids)==GpmCount);
        metrics.version=NVML_GPM_METRICS_GET_VERSION;
        metrics.numMetrics=GpmCount;
        for(size_t i=0;i<GpmCount;i++)metrics.metrics[i].metricId=ids[i];
        if(getSample(device,previous)==NVML_SUCCESS)previousMs=GetTickCount64();
        return ready=true;
    }
    bool sample(GpmReadings& out) {
        out.fill(NA);
        if(!ready||getSample(device,current)!=NVML_SUCCESS){previousMs=0;return false;}
        auto now=GetTickCount64();
        bool valid=false;
        metrics.sample1=previous;metrics.sample2=current;
        if(previousMs&&now-previousMs>100&&now-previousMs<9000&&evaluate(&metrics)==NVML_SUCCESS){
            for(size_t j=0;j<GpmCount;j++){
                const auto& r=metrics.metrics[j];
                if(r.nvmlReturn==NVML_SUCCESS&&good(r.value)&&r.value<=101.){
                    out[j]=percent(r.value);valid=true;
                }
            }
        }
        std::swap(previous,current);previousMs=now;
        return valid;
    }
    ~ManagementCounters(){
        if(previous)release(previous);
        if(current)release(current);
        if(initialized)shutdown();
        if(library)FreeLibrary(library);
    }
};
#define PARAM(T,x) T##_Params x={T##_Params_STRUCT_SIZE}
#define FN(n) auto n=getFunc<decltype(&::n)>(lib,#n)
#define CALL(n,x) do { FN(n); check(n(&x)); } while(0)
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
struct Sampler {
    HMODULE lib=nullptr;
    CUpti_PmSampling_Object* pm=nullptr;
    CUpti_Profiler_Host_Object* host=nullptr;
    bool initialized=false, running=false;
    vector<uint8_t> availability, config, image;
    static constexpr size_t dims=PmCount;
    void check(CUptiResult r) {
        if(r==CUPTI_SUCCESS)return;
        if(r==CUPTI_ERROR_INSUFFICIENT_PRIVILEGES)
            throw PmError{L"硬件计数器需管理员权限"};
        if(r==CUPTI_ERROR_HARDWARE_BUSY)
            throw PmError{L"计数器正被占用"};
        if(r==CUPTI_ERROR_NOT_SUPPORTED)throw PmError{L"此驱动不支持性能采样"};
        if(r==CUPTI_ERROR_OUT_OF_MEMORY)throw PmError{L"计数器缓存不足",true};
        throw PmError{fmt(L"CUPTI 错误 %d",int(r))};
    }
    void clearImage() {
        PARAM(CUpti_PmSampling_CounterDataImage_Initialize,p);
        p.pPmSamplingObject=pm; p.counterDataSize=image.size(); p.pCounterData=image.data();
        CALL(cuptiPmSamplingCounterDataImageInitialize,p);
    }
    // Verify the two app-local files from NVIDIA's 13.2.75 archive once per
    // worker. Keep both inputs open without write sharing through the loads.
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
    static HMODULE loadLibrary() {
        auto exe=exePath();auto folder=exe.substr(0,exe.find_last_of(L"\\/")+1)+L"runtime\\";
        LocalFile host(folder+L"nvperf_host.dll");
        if(host.handle!=INVALID_HANDLE_VALUE){
            LocalFile cupti(folder+L"cupti64_2026.1.1.dll");
            if(!host.matches(28580976,"549c362448c0438116579fdc538e9dae4104ac9f0dd4cef2ad166e2d72dabc21")||
               !cupti.matches(2951792,"f712563ce77c27b9219f0cc82d18ab39a1abdd734a1669c10d69b3a94fc6630b"))
                throw PmError{L"本地 NVIDIA 组件校验失败，请重新解压发行包"};
            SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
            AddDllDirectory(folder.c_str());
            if(!LoadLibraryExW(host.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))
                throw PmError{L"无法加载 nvperf_host，请检查 VC++ x64 运行库"};
            return LoadLibraryExW(cupti.path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        wchar_t buf[2048]{};
        DWORD len=GetEnvironmentVariableW(L"CUDA_PATH_V13_2",buf,_countof(buf));
        wstring path=(len&&len<_countof(buf))?buf:LR"(C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.2)";
        path+=LR"(\extras\CUPTI\lib64)";
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
        AddDllDirectory(path.c_str());
        return LoadLibraryExW((path+L"\\cupti64_2026.1.1.dll").c_str(),nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    void open() {
        // 加载引用和 DLL 搜索目录属于隔离进程，驱动暂时忙时重试不会叠加引用。
        static auto drv=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!drv||getFunc<decltype(&cuInit)>(drv,"cuInit")(0)!=CUDA_SUCCESS)throw PmError{L"未连接 CUDA 驱动"};
        static auto api=loadLibrary();lib=api;
        if(!lib)throw PmError{L"缺少 CUPTI，请查看使用说明中的 NVIDIA 设置"};
        PARAM(CUpti_Profiler_Initialize,init);
        CALL(cuptiProfilerInitialize,init);
        initialized=true;
        PARAM(CUpti_Profiler_DeviceSupported,support);
        support.api=CUPTI_PROFILER_PM_SAMPLING; CALL(cuptiProfilerDeviceSupported,support);
        if(support.isSupported!=CUPTI_PROFILER_CONFIGURATION_SUPPORTED)throw PmError{L"显卡不支持 PM 采样"};
        PARAM(CUpti_Device_GetChipName,chip); CALL(cuptiDeviceGetChipName,chip);
        PARAM(CUpti_PmSampling_GetCounterAvailability,a);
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
                throw PmError{L"缺少设备级计数器"};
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
        if(passes.numOfPasses!=1)throw PmError{L"设备无法同时采集这八项"};
    }
    // 仅 Stop 仍会让这台机器的 GPU 保持较高功耗。每次短采样后必须 Disable。
    void enable(bool large) {
        PARAM(CUpti_PmSampling_Enable,en);
        CALL(cuptiPmSamplingEnable,en); pm=en.pPmSamplingObject;
        PARAM(CUpti_PmSampling_SetConfig,p);
        p.pPmSamplingObject=pm; p.pConfig=config.data(); p.configSize=config.size();
        p.triggerMode=CUPTI_PM_SAMPLING_TRIGGER_MODE_GPU_TIME_INTERVAL;
        p.samplingInterval=3000000; p.hardwareBufferSize=(large?8:4)*1024*1024;
        p.hwBufferAppendMode=CUPTI_PM_SAMPLING_HARDWARE_BUFFER_APPEND_MODE_KEEP_OLDEST;
        CALL(cuptiPmSamplingSetConfig,p);
        // 每个新采样对象均需建立计数器数据布局，仅复用存储空间。
        PARAM(CUpti_PmSampling_GetCounterDataSize,ds);
        ds.pPmSamplingObject=pm; ds.pMetricNames=metrics; ds.numMetrics=dims; ds.maxSamples=large?32:16;
        CALL(cuptiPmSamplingGetCounterDataSize,ds);
        image.resize(ds.counterDataSize);
        clearImage();
        PARAM(CUpti_PmSampling_Start,start); start.pPmSamplingObject=pm;
        CALL(cuptiPmSamplingStart,start); running=true;
    }
    int read(array<double,PmCount>& sums) {
        PARAM(CUpti_PmSampling_Stop,end);end.pPmSamplingObject=pm;
        CALL(cuptiPmSamplingStop,end);running=false;
        PARAM(CUpti_PmSampling_DecodeData,decode);
        decode.pPmSamplingObject=pm; decode.pCounterDataImage=image.data(); decode.counterDataImageSize=image.size();
        CALL(cuptiPmSamplingDecodeData,decode);
        PARAM(CUpti_PmSampling_Disable,release);release.pPmSamplingObject=pm;
        CALL(cuptiPmSamplingDisable,release);pm=nullptr;
        if(decode.overflow||decode.decodeStopReason==CUPTI_PM_SAMPLING_DECODE_STOP_REASON_COUNTER_DATA_FULL)
            throw PmError{L"计数器缓存不足",true};
        PARAM(CUpti_PmSampling_GetCounterDataInfo,info);
        info.pCounterDataImage=image.data(); info.counterDataImageSize=image.size();
        CALL(cuptiPmSamplingGetCounterDataInfo,info);
        FN(cuptiProfilerHostEvaluateToGpuValues);
        int valid=0;
        for(size_t i=0;i<info.numCompletedSamples;i++) {
            double v[PmCount]{};
            PARAM(CUpti_Profiler_Host_EvaluateToGpuValues,ev);
            ev.pHostObject=host; ev.pCounterDataImage=image.data(); ev.counterDataImageSize=image.size();
            ev.rangeIndex=i; ev.numMetrics=dims; ev.ppMetricNames=metrics; ev.pMetricValues=v;
            check(cuptiProfilerHostEvaluateToGpuValues(&ev));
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
            if(initialized) {PARAM(CUpti_Profiler_DeInitialize,p); FN(cuptiProfilerDeInitialize); cuptiProfilerDeInitialize(&p);}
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
    int result=0;
    MEMORY_PRIORITY_INFORMATION priority{MEMORY_PRIORITY_LOW};
    SetProcessInformation(GetCurrentProcess(),ProcessMemoryPriority,&priority,sizeof(priority));
    GpmReadings fast;fast.fill(NA);PmReadings deep;deep.fill(NA);
    ULONGLONG ft=0,dt=0;
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    try {
        ManagementCounters management;
        bool hardware=management.open();
        std::unique_ptr<Sampler> sampler;
        wstring reason;
        ULONGLONG retry=0;
        unsigned nextDetail=0;
        bool large=level==SensorMode::Burst;
        int currentInterval=0;
        for(unsigned i=0;c->active;) {
            auto ping=ULONGLONG(InterlockedCompareExchange64(&c->ping,0,0));
            auto intervalMs=std::clamp(int(c->intervalMs),500,5000);
            if(currentInterval!=intervalMs){currentInterval=intervalMs;nextDetail=i;}
            auto period=detailPeriodMs(level,intervalMs);
            auto now=GetTickCount64();
            if(now>ping+12000)break;
            const bool need=level>=SensorMode::Full;
            if(need&&!sampler&&now>=retry) {
                try {
                    auto fresh=std::make_unique<Sampler>();fresh->open();sampler=std::move(fresh);reason.clear();
                } catch(const PmError& e) {reason=e.msg;retry=GetTickCount64()+60000;}
            }
            // 在下一次系统刷新前完成采样。半秒档缩小相位扰动，确保相邻 GPM 快照间隔足够长。
            const auto lead=min(245,intervalMs/3)+int((i*137)%min(210,intervalMs/12));
            const auto target=ping+intervalMs-lead;
            now=GetTickCount64();
            if(now<target&&WaitForSingleObject(wake,DWORD(target-now))==WAIT_OBJECT_0)continue;
            if(!c->active)break;
            GpmReadings recent;
            if(management.sample(recent)){fast=recent;ft=GetTickCount64();}
            if(sampler&&i>=nextDetail) {
                nextDetail=i+max(1,period/intervalMs);
                try {
                    PmReadings sum{};
                    sampler->enable(large);
                    auto start=GetTickCount64();
                    LARGE_INTEGER due{};due.QuadPart=level==SensorMode::Burst?-520000:-130000;
                    if(timer&&SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE))WaitForSingleObject(timer,150);
                    else Sleep(level==SensorMode::Burst?52:13);
                    auto end=GetTickCount64();
                    int n=sampler->read(sum);
                    if(n&&end-start<140) {
                        for(size_t j=0;j<PmCount;j++)deep[j]=percent(sum[j]/n);
                        dt=(start+end)/2;reason.clear();
                    } else {
                        // 本帧没有完整计数区间。保留上次原始时间，由读取端按有效期判断。
                        reason=L"等候下一组样本";
                    }
                } catch(const PmError& err) {
                    sampler.reset();deep.fill(NA);dt=0;
                    reason=err.msg;
                    if(err.buffer&&!large){large=true;retry=0;nextDetail=i+1;}
                    else retry=GetTickCount64()+30000;
                }
            }
            if(!c->active)break;
            wstring label;
            if(need&&!reason.empty())label=reason;
            else if(!hardware)label=dt?L"仅 CUPTI，GPM 不可用":L"驱动未提供 GPM";
            else if(!ft)label=L"等待 GPM 快照";
            else label=need?L"GPM + CUPTI":L"GPM";
            c->publish(label.c_str(),fast,ft,deep,dt);
            ++i;
            if(!c->active)break;
            if(ULONGLONG(InterlockedCompareExchange64(&c->ping,0,0))==ping &&
                WaitForSingleObject(wake,12000)!=WAIT_OBJECT_0)break;
        }
    } catch(...) {
        fast.fill(NA);deep.fill(NA);c->publish(L"计数器采样中断",fast,0,deep,0);result=4;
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
    if(process){WaitForSingleObject(process,800);CloseHandle(process);process=nullptr;}
    if(mapping){CloseHandle(mapping);mapping=nullptr;}
    if(wake){CloseHandle(wake);wake=nullptr;}
}
PmWorker::~PmWorker(){stop();}
void PmWorker::poll(GpuData& gpu,SensorMode requested,int intervalMs) {
    if(requested!=mode){stop();mode=requested;failed=false;why.clear();retryAfter=0;}
    if(mode==SensorMode::Windows){gpu.status=L"Windows";return;}
    if(failed&&GetTickCount64()<retryAfter){gpu.status=why;return;}
    gpu.detailMs=detailPeriodMs(requested,intervalMs);
    if(!view) {
        failed=false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr);
        wake=CreateEventW(&sa,FALSE,FALSE,nullptr);
        if(mapping&&wake)view=(Channel*)MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(Channel));
        if(view) {
            view->active=1;view->level=int(requested);view->intervalMs=intervalMs;
            view->ping=GetTickCount64();view->wake=wake;
            view->publish(L"正在连接计数器",gpu.gpm,0,gpu.unit,0);
            auto path=exePath();auto cmd=fmt(L"\"%s\" --pm %llu",path.c_str(),(unsigned long long)mapping);
            STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);PROCESS_INFORMATION pi{};
            SIZE_T n=0;InitializeProcThreadAttributeList(nullptr,1,0,&n);
            vector<BYTE> attrs(n);si.lpAttributeList=(PPROC_THREAD_ATTRIBUTE_LIST)attrs.data();
            if(InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&n)){
                HANDLE handles[]={mapping,wake};
                if(UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                     handles,sizeof(handles),nullptr,nullptr)&&CreateProcessW(path.c_str(),cmd.data(),nullptr,nullptr,TRUE,
                     CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,nullptr,nullptr,&si.StartupInfo,&pi)){
                    process=pi.hProcess;CloseHandle(pi.hThread);gpu.workerStarted=true;
                }
                DeleteProcThreadAttributeList(si.lpAttributeList);
            }
        }
        if(!process){stop();failed=true;retryAfter=GetTickCount64()+30000;gpu.status=why=L"无法启动计数器";return;}
        gpu.status=L"正在连接计数器";return;
    }
    bool exited=WaitForSingleObject(process,0)==WAIT_OBJECT_0;
    gpu.status=L"正在采样";
    for(int attempt=0;attempt<5;attempt++) {
        LONG serial=InterlockedCompareExchange(&view->serial,0,0);
        if(serial&1)continue;
        auto ft=view->gpmAt,dt=view->detailAt;
        GpmReadings fast=view->gpm;PmReadings deep=view->pm;
        wchar_t note[128]{};std::copy_n(view->state,127,note);
        if(InterlockedCompareExchange(&view->serial,0,0)!=serial)continue;
        gpu.status=note;
        auto now=GetTickCount64();
        const auto slack=ULONGLONG(std::clamp(intervalMs/2,350,900));
        if(!exited&&dt&&now>=dt&&now-dt<ULONGLONG(gpu.detailMs)+slack){
            gpu.unit=deep;gpu.collecting=true;gpu.detailAt=dt;
        }
        if(!exited&&ft&&now>=ft&&now-ft<ULONGLONG(intervalMs)+slack){
            gpu.gpm=fast;gpu.gpmAt=ft;gpu.hasGpm=true;
            if(good(fast[SmActive]))gpu.unit[0]=fast[SmActive];
            if(good(fast[TensorPipe]))gpu.unit[2]=fast[TensorPipe];
        }
        break;
    }
    if(exited){
        failed=true;why=gpu.status=L"计数器退出，稍后重试";retryAfter=GetTickCount64()+30000;
        stop();return;
    }
    InterlockedExchange(&view->intervalMs,intervalMs);
    InterlockedExchange64(&view->ping,GetTickCount64());SetEvent(wake);
}
