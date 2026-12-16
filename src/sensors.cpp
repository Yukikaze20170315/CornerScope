#define INITGUID
#include "model.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <psapi.h>
#include <perflib.h>
#include <unordered_map>
#include <powrprof.h>
#include <devioctl.h>
#include <ntdddisk.h>
#include <ntddvol.h>
#include <d3dkmthk.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <pciprop.h>
#include <numeric>
#include <cstring>
#include <cctype>
#include <utility>

namespace {
struct Handle {
    HANDLE h;
    explicit Handle(HANDLE v):h(v){}
    ~Handle(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    bool valid() const {return h&&h!=INVALID_HANDLE_VALUE;}
    Handle(const Handle&)=delete;
};
template<class T> T bytes(const BYTE* p) {T v{}; memcpy(&v,p,sizeof(v));return v;}
double delta(uint64_t now,uint64_t prev,double dt) {return dt>0&&now>=prev?(now-prev)/dt:NA;}

void inventoryCPU(Hardware& h) {
    SYSTEM_INFO si{}; GetNativeSystemInfo(&si);
    h.threads=min(64u,(unsigned)si.dwNumberOfProcessors);
    wchar_t name[256]{};DWORD len=sizeof(name);
    constexpr auto key=LR"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)";
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key,L"ProcessorNameString",RRF_RT_REG_SZ,nullptr,name,&len)==ERROR_SUCCESS)
        h.cpu=trim(name);
    if(h.cpu.empty())h.cpu=L"CPU";
    h.cpuShort=h.cpu;
    auto cut=h.cpuShort.find(L"-Core Processor");
    if(cut!=wstring::npos){cut=h.cpuShort.rfind(L" ",cut);if(cut!=wstring::npos)h.cpuShort.resize(cut);}
    DWORD n=0;
    GetLogicalProcessorInformation(nullptr,&n);
    vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> topo(n/sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if(n&&GetLogicalProcessorInformation(topo.data(),&n))
        for(auto& x:topo)if(x.Relationship==RelationProcessorCore)h.cores++;
    struct CpuPower { ULONG num,maxMHz,curMHz,limit,maxIdle,idle; };
    vector<CpuPower> power(h.threads);
    if(CallNtPowerInformation(ProcessorInformation,nullptr,0,power.data(),ULONG(power.size()*sizeof(CpuPower)))==0 && !power.empty())
        h.baseMHz=power[0].maxMHz;
    if(!h.baseMHz){len=4; RegGetValueW(HKEY_LOCAL_MACHINE,key,L"~MHz",RRF_RT_REG_DWORD,nullptr,&h.baseMHz,&len);}
}

void inventoryMemory(Hardware& h) {
    ULONGLONG kb=0;
    if(GetPhysicallyInstalledSystemMemory(&kb))h.installed=kb/1024.;
    const UINT n=GetSystemFirmwareTable('RSMB',0,nullptr,0);
    if(n<12||n>16*1024*1024)return;
    vector<BYTE> data(n);
    if(GetSystemFirmwareTable('RSMB',0,data.data(),n)!=n)return;
    for(size_t i=8;i+4<n;) {
        const BYTE* p=data.data()+i;
        unsigned len=p[1];
        if(len<4||i+len>=n||p[0]==127)break;
        size_t end=i+len;
        while(end+1<n&&(data[end]||data[end+1]))end++;
        if(end+1>=n)break;
        if(p[0]==17&&len>=27) {
            auto str=[&](unsigned id)->wstring{
                if(!id)return {};
                auto j=i+len;
                for(unsigned k=1;j<end;k++) {
                    size_t a=j;while(j<end&&data[j])j++;
                    if(k==id)return trim(wide(std::string((char*)data.data()+a,j-a),CP_ACP));
                    j++;
                }
                return {};
            };
            unsigned cap=bytes<WORD>(p+12);
            if(cap&&cap!=0xffff) {
                MemoryStick r;
                r.slot=str(p[17]); if(r.slot.empty())r.slot=str(p[16]);
                r.model=trim(str(p[23])+L" "+str(p[26]));
                if(r.model.empty())r.model=L"DIMM";
                if(len>=34)r.mt=bytes<WORD>(p+32);
                if(!r.mt)r.mt=bytes<WORD>(p+21);
                if(cap==0x7fff&&len>=32)r.gib=(bytes<DWORD>(p+28)&0x7fffffff)/1024.;
                else r.gib=(cap&0x7fff)/(cap&0x8000?1048576.:1024.);
                h.ram.push_back(r);
            }
        }
        i=end+2;
    }
}

void inventoryDisks(Hardware& h) {
    std::map<DWORD,wstring> letters;
    DWORD drives=GetLogicalDrives();
    for(int i=0;i<26;i++)if((drives>>i)&1u) {
        wchar_t letter=wchar_t(L'A'+i);
        auto root=fmt(L"%c:\\",letter);
        if(GetDriveTypeW(root.c_str())!=DRIVE_FIXED)continue;
        Handle v(CreateFileW(fmt(L"\\\\.\\%c:",letter).c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
        DWORD used=0;BYTE out[4096]{};
        if(v.valid()&&DeviceIoControl(v.h,IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0,out,sizeof(out),&used,nullptr)) {
            auto e=reinterpret_cast<const VOLUME_DISK_EXTENTS*>(out);
            for(DWORD j=0;j<e->NumberOfDiskExtents && j<128;j++) {
                auto& dst=letters[e->Extents[j].DiskNumber]; auto mark=fmt(L"%c:",letter);
                if(dst.find(mark)==wstring::npos)dst+=(dst.empty()?L"":L" ")+mark;
            }
        }
    }
    for(unsigned id=0;id<16&&h.disk.size()<8;id++) {
        Handle disk(CreateFileW(fmt(L"\\\\.\\PhysicalDrive%u",id).c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
        if(!disk.valid())continue;
        Disk d;d.index=id;d.drive=letters[id];d.kind=L"磁盘";d.model=fmt(L"磁盘 %u",id);
        if(d.drive.empty())d.drive=L"无盘符";
        DWORD used=0;
        BYTE buffer[4096]{};
        STORAGE_PROPERTY_QUERY q{};q.PropertyId=StorageDeviceProperty;
        if(DeviceIoControl(disk.h,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),buffer,sizeof(buffer),&used,nullptr)) {
            auto desc=reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buffer);
            auto off=desc->ProductIdOffset;
            if(off&&off<used) {
                const char* p=(char*)buffer+off;
                auto model=trim(wide(std::string(p,strnlen(p,used-off)),CP_ACP));
                if(!model.empty())d.model=model;
            }
            switch(desc->BusType) {
                case BusTypeNvme: d.bus=L"NVMe";break;
                case BusTypeSata: case BusTypeAta:d.bus=L"SATA";break;
                case BusTypeUsb:d.bus=L"USB";break;
                case BusTypeScsi:d.bus=L"SCSI";break;
                default:break;
            }
        }
        q.PropertyId=StorageDeviceSeekPenaltyProperty;
        DEVICE_SEEK_PENALTY_DESCRIPTOR seek{};
        if(DeviceIoControl(disk.h,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),&seek,sizeof(seek),&used,nullptr))
            d.kind=seek.IncursSeekPenalty?L"HDD":L"SSD";
        else if(d.bus==L"NVMe"||d.model.find(L"SSD")!=wstring::npos)d.kind=L"SSD";
        if(DeviceIoControl(disk.h,IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,nullptr,0,buffer,sizeof(buffer),&used,nullptr))
            d.bytes=double(reinterpret_cast<DISK_GEOMETRY_EX*>(buffer)->DiskSize.QuadPart);
        h.disk.push_back(d);
    }
}

struct Link {
    NET_LUID id{};
    ULONGLONG tx=0,rx=0;
    bool prev=false;
    void find(Hardware& h) {
        PMIB_IF_TABLE2 t=nullptr;
        if(GetIfTable2Ex(MibIfTableNormal,&t)!=NO_ERROR)return;
        uint64_t best=0; id.Value=0; prev=false;
        for(ULONG i=0;i<t->NumEntries;i++) {
            auto& p=t->Table[i];
            if(!p.InterfaceAndOperStatusFlags.HardwareInterface||p.OperStatus!=IfOperStatusUp||
               (p.Type!=IF_TYPE_ETHERNET_CSMACD&&p.Type!=IF_TYPE_IEEE80211))continue;
            auto score=p.InOctets+p.OutOctets+1;
            if(!id.Value||score>best){best=score;id=p.InterfaceLuid;h.nic=p.Description;h.nicAlias=p.Alias;}
        }
        FreeMibTable(t);
        if(!id.Value){h.nic=L"未连接物理网卡";h.nicAlias=L"";h.nicSpeed=NA;}
    }
    void sample(Sample& s,Hardware& h,double dt) {
        if(!id.Value)find(h);
        if(!id.Value)return;
        MIB_IF_ROW2 row{};row.InterfaceLuid=id;
        if(GetIfEntry2(&row)!=NO_ERROR||row.OperStatus!=IfOperStatusUp){id.Value=0;prev=false;h.nicSpeed=NA;return;}
        h.nicSpeed=double(row.ReceiveLinkSpeed);
        if(prev) {s.up=delta(row.OutOctets,tx,dt);s.down=delta(row.InOctets,rx,dt);}
        tx=row.OutOctets;rx=row.InOctets;prev=true;s.txTotal=double(tx);s.rxTotal=double(rx);
    }
};

struct Counters {
    struct DiskStat {HANDLE handle=INVALID_HANDLE_VALUE;ULONGLONG read=0,write=0;LONGLONG idle=0,time=0;bool valid=false;};
    array<DiskStat,8> disks{};
    uint64_t hits=0,weighted=0;
    LARGE_INTEGER when{},frequency{};
    Counters(){QueryPerformanceFrequency(&frequency);}
    ~Counters(){for(auto& s:disks)if(s.handle!=INVALID_HANDLE_VALUE)CloseHandle(s.handle);}
    // 只读 GET_PERFORMANCE_INFO。不会改变磁盘性能计数器的启用引用数。
    void sample(Sample& s,const Hardware& h) {
        LARGE_INTEGER now{};QueryPerformanceCounter(&now);
        double dt=when.QuadPart?(now.QuadPart-when.QuadPart)/double(frequency.QuadPart):0;when=now;
        if(dt>7.5)dt=0;
        for(size_t i=0;i<h.disk.size();i++) {
            auto& p=disks[i];
            if(p.handle==INVALID_HANDLE_VALUE) {
                auto name=fmt(L"\\\\.\\PhysicalDrive%u",h.disk[i].index);
                p.handle=CreateFileW(name.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                     nullptr,OPEN_EXISTING,0,nullptr);
                if(p.handle==INVALID_HANDLE_VALUE)continue;
            }
            DISK_PERFORMANCE_PARAMETERS in{sizeof(in),DiskPerformanceTypeAllPriority};
            DISK_PERFORMANCE_INFO out{};DWORD n=0;
            if(!DeviceIoControl(p.handle,IOCTL_DISK_GET_PERFORMANCE_INFO,&in,sizeof(in),&out,sizeof(out),&n,nullptr)||
               n<offsetof(DISK_PERFORMANCE_INFO,ReadTime)){p.valid=false;continue;}
            if(p.valid&&dt>0) {
                s.disk[i].read=delta(out.BytesRead.QuadPart,p.read,dt);
                s.disk[i].write=delta(out.BytesWritten.QuadPart,p.write,dt);
                auto elapsed=out.QueryTime.QuadPart-p.time, idle=out.IdleTime.QuadPart-p.idle;
                if(n>=offsetof(DISK_PERFORMANCE_INFO,ReadCount)&&elapsed>0&&idle>=0)
                    s.disk[i].active=std::clamp(100.-100.*idle/elapsed,0.,100.);
            }
            p.idle=out.IdleTime.QuadPart;p.time=out.QueryTime.QuadPart;
            p.read=out.BytesRead.QuadPart;p.write=out.BytesWritten.QuadPart;p.valid=true;
        }
        // 频率分布的处理器记录可能每次换序，按全机命中次数加权，不能按数组下标相减。
        BYTE raw[16384];ULONG size=0;
        if(NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)100,raw,sizeof(raw),&size)<0||
           size<4||size>sizeof(raw))return;
        DWORD cpus=bytes<DWORD>(raw);
        if(cpus!=h.threads||cpus>64||4+4*cpus>size)return;
        uint64_t den=0,num=0;
        for(DWORD k=0;k<cpus;k++) {
            auto off=bytes<DWORD>(raw+4+4*k);
            if(size<8||off>size-8)return;
            auto b=raw+off;auto states=bytes<DWORD>(b+4);
            if(states>(size-off-8)/16)return;
            for(DWORD j=0;j<states;j++) {
                auto item=b+8+16*j;auto count=bytes<uint64_t>(item);
                num+=count*item[8];den+=count;
            }
        }
        if(dt>0&&hits&&den>hits&&num>weighted&&h.baseMHz)
            s.ghz=double(num-weighted)*h.baseMHz/(double(den-hits)*1.e5);
        hits=den;weighted=num;
    }
};

struct Cpu {
    vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> prev;
    void sample(Sample& s,unsigned count) {
        vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> now(count);
        ULONG n=0;
        if(NtQuerySystemInformation(SystemProcessorPerformanceInformation,now.data(),ULONG(count*sizeof(now[0])),&n)<0)return;
        if(prev.size()==count) {
            double total=0,busy=0;
            for(size_t i=0;i<count;i++) {
                auto dt=now[i].KernelTime.QuadPart-prev[i].KernelTime.QuadPart+
                        now[i].UserTime.QuadPart-prev[i].UserTime.QuadPart;
                auto idle=now[i].IdleTime.QuadPart-prev[i].IdleTime.QuadPart;
                if(dt<=0||idle<0)continue;
                s.thread[i]=percent(100.*max(0LL,dt-idle)/dt);
                total+=dt;busy+=max(0LL,dt-idle);
            }
            if(total>0)s.cpu=percent(100.*busy/total);
        }
        prev.swap(now);
    }
};

struct Memory {
    vector<BYTE> scratch;
    vector<AppMem> apps;
    int processCount=0;
    void sample(Ram& r) {
        PERFORMANCE_INFORMATION p{sizeof(p)};
        if(!GetPerformanceInfo(&p,sizeof(p)))return;
        processCount=p.ProcessCount;
        const double factor=p.PageSize/MiB;
        r.total=p.PhysicalTotal*factor;r.available=p.PhysicalAvailable*factor;
        r.used=r.total-r.available;r.pct=r.used*100/r.total;
        r.commit=p.CommitTotal*factor;r.limit=p.CommitLimit*factor;
        r.paged=p.KernelPaged*factor;r.nonpaged=p.KernelNonpaged*factor;r.cache=p.SystemCache*factor;
        // SystemMemoryListInformation 的四类可见物理页与任务管理器的内存组合对应。
        struct Lists {
            SIZE_T zero,free,modified,noWrite,bad,standby[8],repurposed[8],modifiedPageFile;
        } list{};
        if(NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)80,&list,sizeof(list),nullptr)>=0) {
            const double dirty=(list.modified+list.noWrite)*factor;
            const double idle=(list.free+list.zero)*factor;
            double cached=std::accumulate(list.standby,list.standby+8,0.)*factor;
            if(dirty<=r.used&&idle+cached<=r.total&&fabs(idle+cached-r.available)<max(512.,r.total*0.02)) {
                r.modified=dirty;r.active=r.used-dirty;r.free=idle;r.standby=cached;
                r.cache=dirty+cached;
            }
        }
    }
    void processes() {
        if(scratch.empty())scratch.resize(2*1024*1024);
        ULONG needed=0;
        NTSTATUS st=0;
        for(int pass=0;pass<3;pass++) {
            st=NtQuerySystemInformation(SystemProcessInformation,scratch.data(),ULONG(scratch.size()),&needed);
            if(st>=0)break;
            if((ULONG)st!=0xc0000004UL||needed>96*1024*1024)return;
            scratch.resize(needed+512*1024);
        }
        if(st<0)return;
        std::map<wstring,AppMem> table;
        for(size_t off=0;off+sizeof(SYSTEM_PROCESS_INFORMATION)<=needed;) {
            auto p=reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(scratch.data()+off);
            if(p->UniqueProcessId&&p->ImageName.Buffer&&p->ImageName.Length) {
                wstring name(p->ImageName.Buffer,p->ImageName.Length/2);
                wstring key=name;
                CharLowerBuffW(key.data(),DWORD(key.size()));
                auto& e=table[key];e.name=name;e.count++;
                // Windows 11 x64 的 WorkingSetPrivateSize 在公开结构的 Reserved1 起始处。
                auto ws=bytes<LONGLONG>(p->Reserved1);
                if(ws>=0&&uint64_t(ws)<=p->WorkingSetSize+MiB)e.ram+=ws/MiB;
                e.commit+=p->PagefileUsage/MiB;
            }
            if(!p->NextEntryOffset)break;
            off+=p->NextEntryOffset;
        }
        apps.clear();
        for(auto& e:table)apps.push_back(std::move(e.second));
        std::sort(apps.begin(),apps.end(),[](const AppMem& a,const AppMem& b){return a.ram>b.ram;});
    }
};

// Windows 的 GPU Engine v2 一次返回全部进程和节点。只累加相同 LUID、PID、引擎的时间差，
// 不对各进程的累计值之和求差，进程退出时累计值会从集合中消失。
struct EngineBatch {
    struct Counts { uint64_t ticks=0,stamp=0; };
    HANDLE query=nullptr;
    vector<BYTE> buf;
    std::unordered_map<uint64_t,Counts> prev;
    uint64_t sequence=0;
    wstring prefix;
    ~EngineBatch(){if(query)PerfCloseQueryHandle(query);}
    bool open(LUID luid) {
        if(PerfOpenQueryHandle(nullptr,&query))return false;
        struct Spec {PERF_COUNTER_IDENTIFIER key;WCHAR pattern[4];} spec{};
        spec.key.CounterSetGuid={0x978c167d,0x4764,0x4d9c,{0x98,0x24,0x14,0x74,0x73,0x51,0xdc,0x81}};
        spec.key.Size=sizeof(spec);spec.key.CounterId=1;spec.key.InstanceId=0xffffffff;spec.pattern[0]=L'*';
        if(PerfAddCounters(query,&spec.key,sizeof(spec))||spec.key.Status) {
            PerfCloseQueryHandle(query);query=nullptr;return false;
        }
        prefix=fmt(L"_luid_0x%08X_0x%08X_phys_0_eng_",luid.HighPart,luid.LowPart);
        buf.resize(256*1024);prev.reserve(1200);return true;
    }
    bool read(array<double,128>& load,double dt) {
        load.fill(NA);
        if(!query)return false;
        DWORD size=0;
        auto read=[&](){return PerfQueryCounterData(query,(PPERF_DATA_HEADER)buf.data(),DWORD(buf.size()),&size);};
        auto rc=read();
        if(rc==ERROR_NOT_ENOUGH_MEMORY||rc==ERROR_MORE_DATA||rc==ERROR_INSUFFICIENT_BUFFER) {
            if(size<=buf.size()||size>8u*1024*1024)return false;
            buf.resize(size+64*1024);rc=read();
        }
        if(rc||size>buf.size()||size<sizeof(PERF_DATA_HEADER)+sizeof(PERF_COUNTER_HEADER)+sizeof(PERF_MULTI_INSTANCES))return false;
        auto block=(PERF_COUNTER_HEADER*)(buf.data()+sizeof(PERF_DATA_HEADER));
        if(block->dwStatus||block->dwType!=PERF_MULTIPLE_INSTANCES)return false;
        auto m=(PERF_MULTI_INSTANCES*)(block+1);
        BYTE* cursor=(BYTE*)(m+1);BYTE* end=buf.data()+size;
        ++sequence;bool found=false;
        for(ULONG j=0;j<m->dwInstances;j++) {
            if(size_t(end-cursor)<sizeof(PERF_INSTANCE_HEADER))return false;
            auto inst=(PERF_INSTANCE_HEADER*)cursor;
            if(inst->Size<sizeof(*inst)+2||inst->Size>size_t(end-cursor))return false;
            auto label=(const wchar_t*)(inst+1);
            auto chars=(inst->Size-sizeof(*inst))/2;
            cursor+=inst->Size;
            if(size_t(end-cursor)<sizeof(PERF_COUNTER_DATA))return false;
            auto value=(PERF_COUNTER_DATA*)cursor;
            if(value->dwSize>size_t(end-cursor)||value->dwSize<sizeof(*value)+8||value->dwDataSize!=8)return false;
            cursor+=value->dwSize;
            if(chars<6+prefix.size()||wcsncmp(label,L"pid_",4))continue;
            size_t pos=4;unsigned pid=0;
            while(pos<chars&&label[pos]>=L'0'&&label[pos]<=L'9')pid=pid*10+label[pos++]-L'0';
            if(pos+prefix.size()>=chars||wmemcmp(label+pos,prefix.data(),prefix.size()))continue;
            pos+=prefix.size();
            unsigned id=0;size_t first=pos;
            while(pos<chars&&label[pos]>=L'0'&&label[pos]<=L'9')id=id*10+label[pos++]-L'0';
            if(pos==first||id>=load.size())continue;
            found=true;
            auto& before=prev[(uint64_t(pid)<<8)|id];
            auto t=bytes<uint64_t>((BYTE*)(value+1));
            if(dt>0&&dt<7.5&&before.stamp&&before.stamp+1==sequence&&t>=before.ticks)
                load[id]=percent(max(0.,load[id])+(t-before.ticks)/(dt*100000.));
            else if(dt>0&&sequence>1&&!before.stamp&&t<=dt*1.e7)
                load[id]=percent(max(0.,load[id])+t/(dt*100000.));
            before={t,sequence};
        }
        if(sequence%30==0) {
            for(auto it=prev.begin();it!=prev.end();) {
                if(it->second.stamp!=sequence)it=prev.erase(it);else ++it;
            }
        }
        return found;
    }
};

struct Gpu {
    LUID luid{};
    int graphics=-1;
    vector<UINT> copies, segments, sharedSegments;
    std::map<unsigned,LONGLONG> last;
    EngineBatch engines;
    DEVINST pci=0;
    DWORD generation=0,lanes=0;
    ULONGLONG checked=0;
    DWORD link(const DEVPROPKEY& key) const {
        DEVPROPTYPE type=0;DWORD v=0;ULONG len=sizeof(v);
        return pci&&CM_Get_DevNode_PropertyW(pci,&key,&type,(PBYTE)&v,&len,0)==CR_SUCCESS&&
               type==DEVPROP_TYPE_UINT32?v:0;
    }
    void start(Hardware& h) {
        // WDDM 维护各节点运行时间。显示进程无需初始化 NVIDIA 的驱动分析库。
        D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME req{};
        for(DWORD i=0;i<48;i++) {
            DISPLAY_DEVICEW display{sizeof(display)};
            if(!EnumDisplayDevicesW(nullptr,i,&display,0))break;
            if(!wcsstr(display.DeviceID,L"VEN_10DE")||!(display.StateFlags&DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))continue;
            wcscpy_s(req.DeviceName,display.DeviceName);
            if(D3DKMTOpenAdapterFromGdiDisplayName(&req)!=0)continue;
            luid=req.AdapterLuid;h.gpu=display.DeviceString;
            vector<wchar_t> devices(32768);
            if(CM_Get_Device_ID_ListW(L"PCI",devices.data(),ULONG(devices.size()),
                  CM_GETIDLIST_FILTER_ENUMERATOR|CM_GETIDLIST_FILTER_PRESENT)==CR_SUCCESS) {
                for(auto id=devices.data();*id;id+=wcslen(id)+1) {
                    if(_wcsnicmp(display.DeviceID,id,21)!=0)continue;
                    DEVINST node=0;
                    if(CM_Locate_DevNodeW(&node,id,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS)continue;
                    pci=node;
                    h.maxGen=link(DEVPKEY_PciDevice_MaxLinkSpeed);
                    h.maxWidth=link(DEVPKEY_PciDevice_MaxLinkWidth);
                    if(h.maxGen&&h.maxWidth)break;
                    pci=0;
                }
            }
            D3DKMT_SEGMENTSIZEINFO size{};
            D3DKMT_QUERYADAPTERINFO args{req.hAdapter,KMTQAITYPE_GETSEGMENTSIZE,&size,sizeof(size)};
            if(!D3DKMTQueryAdapterInfo(&args)&&size.DedicatedVideoMemorySize){
                h.vramTotal=size.DedicatedVideoMemorySize/MiB;
                if(size.SharedSystemMemorySize)h.sharedLimit=size.SharedSystemMemorySize/MiB;
            }
            break;
        }
        if(h.gpu.empty()){h.gpu=L"GPU";return;}
        D3DKMT_QUERYSTATISTICS q{};q.AdapterLuid=luid;q.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;
        if(D3DKMTQueryStatistics(&q)==0) {
            auto nodes=q.QueryResult.AdapterInformation.NodeCount;
            auto nSeg=q.QueryResult.AdapterInformation.NbSegments;
            size_t a=0,b=0;
            for(UINT i=0;i<nodes&&i<128;i++) {
                D3DKMT_NODEMETADATA md{};md.NodeOrdinalAndAdapterIndex=i;
                D3DKMT_QUERYADAPTERINFO info{req.hAdapter,KMTQAITYPE_NODEMETADATA,&md,sizeof(md)};
                if(D3DKMTQueryAdapterInfo(&info))continue;
                switch(md.NodeData.EngineType) {
                    case DXGK_ENGINE_TYPE_3D: if(graphics<0)graphics=int(i);break;
                    case DXGK_ENGINE_TYPE_VIDEO_ENCODE: if(a<h.enc.size())h.enc[a++]=int(i);break;
                    case DXGK_ENGINE_TYPE_VIDEO_DECODE: if(b<h.dec.size())h.dec[b++]=int(i);break;
                    case DXGK_ENGINE_TYPE_COPY:copies.push_back(i);break;
                    default:break;
                }
            }
            for(UINT i=0;i<nSeg&&i<64;i++) {
                q.Type=D3DKMT_QUERYSTATISTICS_SEGMENT;q.QuerySegment.SegmentId=i;
                if(!D3DKMTQueryStatistics(&q))
                    (q.QueryResult.SegmentInformation.Aperture?sharedSegments:segments).push_back(i);
            }
        }
        D3DKMT_CLOSEADAPTER close{req.hAdapter};D3DKMTCloseAdapter(&close);
        engines.open(luid);
    }
    void sample(GpuData& g,Hardware& hw,double dt) {
        D3DKMT_QUERYSTATISTICS q{}; q.AdapterLuid=luid;q.Type=D3DKMT_QUERYSTATISTICS_NODE;
        array<double,128> loads{};
        const bool batched=engines.read(loads,dt);
        auto read=[&](int id)->double {
            if(id<0)return NA;
            if(batched)return loads[id];
            q.QueryNode.NodeId=id;
            if(D3DKMTQueryStatistics(&q)!=0){last.erase(id);return NA;}
            if(id==graphics&&q.QueryResult.NodeInformation.NodePerfData.Frequency)
                g.clock=q.QueryResult.NodeInformation.NodePerfData.Frequency/1.e6;
            auto now=q.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
            auto it=last.find(id);
            // 与 Windows GPU Engine 性能计数器相同，100 ns 单位的调度运行时间差。
            double v=(it!=last.end()&&dt>0&&now>=it->second)?percent((now-it->second)/(dt*100000.)):NA;
            last[id]=now;return v;
        };
        g.graphics=read(graphics);
        for(size_t i=0;i<g.enc.size();i++)g.enc[i]=read(hw.enc[i]);
        for(size_t i=0;i<g.dec.size();i++)g.dec[i]=read(hw.dec[i]);
        for(auto i:copies)g.copy=max(g.copy,read(i));
        auto resident=[&](const vector<UINT>& ids,double capacity) {
            if(ids.empty())return NA;
            double used=0;
            for(auto id:ids) {
                q.Type=D3DKMT_QUERYSTATISTICS_SEGMENT;q.QuerySegment.SegmentId=id;
                if(D3DKMTQueryStatistics(&q)!=0)return NA;
                used+=q.QueryResult.SegmentInformation.BytesResident/MiB;
            }
            return used<=capacity+1?used:NA;
        };
        g.memory=resident(segments,hw.vramTotal);
        g.shared=resident(sharedSegments,hw.sharedLimit);
        g.load=batched?*std::max_element(loads.begin(),loads.end()):max(g.graphics,g.copy);
        for(auto x:g.enc)g.load=max(g.load,x);
        for(auto x:g.dec)g.load=max(g.load,x);
        auto time=GetTickCount64();
        if(!checked||time-checked>9000) {
            generation=link(DEVPKEY_PciDevice_CurrentLinkSpeed);
            lanes=link(DEVPKEY_PciDevice_CurrentLinkWidth);
            checked=time;
        }
        g.gen=generation;g.width=lanes;
    }
};

std::string field(const std::string& xml,const char* tag,size_t begin,size_t limit) {
    auto p=xml.find("<"+std::string(tag)+">",begin);
    if(p==std::string::npos||p>=limit)return {};
    p+=strlen(tag)+2;
    auto e=xml.find("</"+std::string(tag)+">",p);
    return e==std::string::npos||e>limit?std::string():xml.substr(p,e-p);
}
wstring cleanModel(wstring s) {
    s.erase(std::remove_if(s.begin(),s.end(),[](wchar_t c){return !iswalnum(c);}),s.end());
    if(!s.empty())CharUpperBuffW(s.data(),DWORD(s.size()));
    return s;
}
void readAida(Sample& s,const Hardware& h) {
    // 每次重新打开映射，AIDA64 退出时旧读数不会因为读端持有句柄而残留。
    Handle source(OpenFileMappingW(FILE_MAP_READ,FALSE,L"AIDA64_SensorValues"));
    if(!source.valid())return;
    auto p=(const char*)MapViewOfFile(source.h,FILE_MAP_READ,0,0,0);
    if(!p)return;
    MEMORY_BASIC_INFORMATION info{};std::string xml;
    if(VirtualQuery(p,&info,sizeof(info))) {
        auto cap=min<size_t>(info.RegionSize,1<<20);
        auto n=strnlen(p,cap);
        if(n<cap)xml.assign(p,n);
    }
    UnmapViewOfFile(p);
    if(xml.empty())return;
    size_t pos=0;
    while((pos=xml.find("<id>",pos))!=std::string::npos) {
        auto end=xml.find("<id>",pos+4); if(end==std::string::npos)end=xml.size();
        auto id=field(xml,"id",pos,end),v=field(xml,"value",pos,end);
        auto start=pos;pos=end;
        if(v.empty()||id.empty())continue;
        std::replace(v.begin(),v.end(),',','.');
        char* tail=nullptr;double x=strtod(v.c_str(),&tail);
        if(tail==v.c_str()||!good(x)||(*tail && !isspace((unsigned char)*tail)))continue;
        s.aida=true;
        if(id[0]=='T'&&(x<=0||x>150))continue;
        if(id=="TCPU"||(id=="TCPUDIO"&&!good(s.cpuT)))s.cpuT=x;
        else if(id=="TCCD1")s.ccd1=x;
        else if(id=="TCCD2")s.ccd2=x;
        else if(id=="PCPUPKG")s.pkgW=x;
        else if(id=="TDIMMTS2")s.ram.temp[0]=x;
        else if(id=="TDIMMTS4")s.ram.temp[1]=x;
        else if(id=="TGPU1")s.gpu.temp=x;
        else if(id=="TGPU1MEM")s.gpu.memTemp=x;
        else if(id=="SGPU1CLK")s.gpu.clock=x;
        else if(id=="PGPU1"&&!good(s.gpu.watts))s.gpu.watts=x;
        else if(id.rfind("THDD",0)==0&&id.find("TS")==std::string::npos) {
            // AIDA 的 HDD 顺序与 Windows 磁盘号无关。不同型号严格匹配，避免串盘。
            auto key=cleanModel(wide(field(xml,"label",start,end),CP_ACP));
            for(size_t i=0;i<h.disk.size();i++)if(!key.empty()&&cleanModel(h.disk[i].model)==key)s.disk[i].temp=x;
        }
    }
}
}

struct Reader::Impl {
    Hardware hw;
    Link nic;
    Cpu cpu;
    Gpu gpu;
    Memory mem;
    PmWorker pm;
    Counters counters;
    LARGE_INTEGER prev{},frequency{};
    ULONGLONG appTick=0;
    Impl() {
        QueryPerformanceFrequency(&frequency);
        inventoryCPU(hw);inventoryMemory(hw);inventoryDisks(hw);
        nic.find(hw);gpu.start(hw);
    }
    Sample get(bool withApps,SensorMode mode,int intervalMs,bool onlyEngines) {
        LARGE_INTEGER now{};QueryPerformanceCounter(&now);
        double dt=prev.QuadPart?(now.QuadPart-prev.QuadPart)/double(frequency.QuadPart):0;prev=now;
        if(dt>7.5){dt=0;cpu.prev.clear();appTick=0;}
        Sample s; s.ms=GetTickCount64();GetLocalTime(&s.time);
        if(onlyEngines){
            gpu.sample(s.gpu,hw,dt);
            pm.poll(s.gpu,mode,intervalMs);
            cpu.prev.clear();nic.prev=false;appTick=0;
            return s;
        }
        counters.sample(s,hw);cpu.sample(s,hw.threads);mem.sample(s.ram);
        nic.sample(s,hw,dt);gpu.sample(s.gpu,hw,dt);readAida(s,hw);
        if(withApps&&(!appTick||s.ms-appTick>=4750)){mem.processes();appTick=s.ms;}
        if(!withApps&&appTick){
            appTick=0;vector<BYTE>().swap(mem.scratch);vector<AppMem>().swap(mem.apps);
        }
        pm.poll(s.gpu,mode,intervalMs);
        return s;
    }
};
Reader::Reader():p(new Impl){}
Reader::~Reader()=default;
Sample Reader::sample(bool a,SensorMode mode,int intervalMs,bool minimal){return p->get(a,mode,intervalMs,minimal);}
void Reader::endDeep(){GpuData unused;p->pm.poll(unused,SensorMode::Windows,500);}
void Reader::rest(){
    endDeep();p->prev.QuadPart=0;p->counters.when.QuadPart=0;p->appTick=0;
    p->cpu.prev.clear();p->nic.prev=false;
    vector<BYTE>().swap(p->mem.scratch);vector<AppMem>().swap(p->mem.apps);
}
const Hardware& Reader::hardware()const{return p->hw;}
const vector<AppMem>& Reader::applications()const{return p->mem.apps;}
int Reader::processes()const{return p->mem.processCount;}
