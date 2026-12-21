#define INITGUID
#include "model.h"
#include "cpu_thermal.h"
#include "vram_thermal.h"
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
#include <dxcore.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <emi.h>
#include <pciprop.h>
#include <nvml.h>
#include <wrl/client.h>
#include <numeric>
#include <set>
#include <cstring>
#include <cctype>
#include <utility>

using Microsoft::WRL::ComPtr;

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
inline uint64_t luidKey(LUID l){return (uint64_t(uint32_t(l.HighPart))<<32)|uint32_t(l.LowPart);}

void inventoryCPU(Hardware& h) {
    SYSTEM_INFO si{}; GetNativeSystemInfo(&si);
    h.threads=min(64u,(unsigned)si.dwNumberOfProcessors);
    wchar_t name[256]{};DWORD len=sizeof(name);
    constexpr auto key=LR"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)";
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key,L"ProcessorNameString",RRF_RT_REG_SZ,nullptr,name,&len)==ERROR_SUCCESS)
        h.cpu=trim(name);
    if(h.cpu.empty())h.cpu=L"CPU";
    h.isAmdCpu=(h.cpu.find(L"AMD")!=wstring::npos||h.cpu.find(L"Ryzen")!=wstring::npos||h.cpu.find(L"EPYC")!=wstring::npos);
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
    for(unsigned id=0;id<24&&h.disk.size()<MaxDisks;id++) {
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

struct Links {
    struct Entry {
        NET_LUID id{};
        ULONGLONG tx=0,rx=0;
        bool prev=false;
    };
    vector<Entry> list;
    ULONGLONG scannedAt=0;
    void find(Hardware& h) {
        PMIB_IF_TABLE2 t=nullptr;
        if(GetIfTable2Ex(MibIfTableNormal,&t)!=NO_ERROR)return;
        struct Cand { NET_LUID id; wstring desc, alias; bool wifi; double speed; uint64_t score; };
        vector<Cand> cands;
        for(ULONG i=0;i<t->NumEntries;i++) {
            auto& p=t->Table[i];
            if(!p.InterfaceAndOperStatusFlags.HardwareInterface||p.OperStatus!=IfOperStatusUp||
               (p.Type!=IF_TYPE_ETHERNET_CSMACD&&p.Type!=IF_TYPE_IEEE80211))continue;
            cands.push_back({p.InterfaceLuid,p.Description,p.Alias,p.Type==IF_TYPE_IEEE80211,
                             double(p.ReceiveLinkSpeed),p.InOctets+p.OutOctets+1});
        }
        FreeMibTable(t);
        // M10：保持既有在线网卡的原始槽位顺序，不再按实时流量重排导致历史曲线串卡或切换跳卡；仅新出现的网卡按稳定规则追加。
        std::map<uint64_t,Cand> upByLuid;
        for(const auto& c:cands)upByLuid[c.id.Value]=c;
        vector<Cand> ordered;
        std::map<uint64_t,Entry> old;
        for(const auto& e:list) {
            old[e.id.Value]=e;
            auto it=upByLuid.find(e.id.Value);
            if(it!=upByLuid.end()){ordered.push_back(it->second);upByLuid.erase(it);}
        }
        vector<Cand> added;
        for(auto& kv:upByLuid)added.push_back(kv.second);
        std::sort(added.begin(),added.end(),[](const Cand& a,const Cand& b){
            if(a.wifi!=b.wifi)return !a.wifi;
            if(a.speed!=b.speed)return a.speed>b.speed;
            return a.id.Value<b.id.Value;
        });
        for(auto& c:added)if(ordered.size()<MaxNics)ordered.push_back(std::move(c));
        if(ordered.size()>MaxNics)ordered.resize(MaxNics);
        list.clear();h.nics.clear();
        for(auto& c:ordered) {
            Entry e{}; e.id=c.id;
            auto it=old.find(c.id.Value);
            if(it!=old.end())e=it->second;
            list.push_back(e);
            h.nics.push_back({c.desc,c.alias,c.id.Value,c.wifi,c.speed});
        }
        scannedAt=GetTickCount64();
        h.syncLegacyPrimary();
    }
    void reset(){for(auto& e:list)e.prev=false;}
    void sample(Sample& s,Hardware& h,double dt) {
        auto now=GetTickCount64();
        if(list.empty()||now-scannedAt>15000)find(h);
        bool lost=false;
        for(size_t i=0;i<list.size()&&i<h.nics.size()&&i<MaxNics;i++) {
            auto& e=list[i];
            s.nics[i].luid=e.id.Value;
            MIB_IF_ROW2 row{};row.InterfaceLuid=e.id;
            if(GetIfEntry2(&row)!=NO_ERROR||row.OperStatus!=IfOperStatusUp){e.prev=false;lost=true;continue;}
            h.nics[i].speed=double(row.ReceiveLinkSpeed);
            if(e.prev) {
                s.nics[i].up=delta(row.OutOctets,e.tx,dt);
                s.nics[i].down=delta(row.InOctets,e.rx,dt);
            }
            e.tx=row.OutOctets;e.rx=row.InOctets;e.prev=true;
            s.nics[i].txTotal=double(e.tx);s.nics[i].rxTotal=double(e.rx);
        }
        if(lost)scannedAt=0;
        if(!h.nics.empty()) {
            h.nicSpeed=h.nics[0].speed;
            s.up=s.nics[0].up;s.down=s.nics[0].down;
            s.txTotal=s.nics[0].txTotal;s.rxTotal=s.nics[0].rxTotal;
        }
    }
};

struct Counters {
    struct DiskStat {HANDLE handle=INVALID_HANDLE_VALUE;ULONGLONG read=0,write=0;LONGLONG idle=0,time=0;bool valid=false;};
    array<DiskStat,MaxDisks> disks{};
    uint64_t hits=0,weighted=0;
    LARGE_INTEGER when{},frequency{};
    Counters(){QueryPerformanceFrequency(&frequency);}
    ~Counters(){for(auto& s:disks)if(s.handle!=INVALID_HANDLE_VALUE)CloseHandle(s.handle);}
    void sample(Sample& s,const Hardware& h) {
        LARGE_INTEGER now{};QueryPerformanceCounter(&now);
        double dt=when.QuadPart?(now.QuadPart-when.QuadPart)/double(frequency.QuadPart):0;when=now;
        if(dt>7.5)dt=0;
        for(size_t i=0;i<h.disk.size()&&i<MaxDisks;i++) {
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

// Windows 10/11 原生 EMI (Energy Metering Interface) CPU 封装功耗直读：
// 零第三方驱动、不依赖 AIDA64，启动时枚举一次句柄，运行期单次 DeviceIoControl 仅 ~16 us。
struct EmiPower {
    struct Chan {
        USHORT index=0;
        ULONGLONG prevEnergy=0, prevTime=0;
        bool hasPrev=false;
    };
    struct Meter {
        HANDLE handle=INVALID_HANDLE_VALUE;
        USHORT version=0;
        USHORT channelCount=0;
        vector<Chan> channels;
        vector<BYTE> buf;
    };
    vector<Meter> meters;
    EmiPower() {
        GUID emiGuid=GUID_DEVICE_ENERGY_METER;
        ULONG len=0;
        if(CM_Get_Device_Interface_List_SizeW(&len,&emiGuid,nullptr,
                                              CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS||len<=1)return;
        vector<wchar_t> list(len);
        if(CM_Get_Device_Interface_ListW(&emiGuid,nullptr,list.data(),len,
                                         CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS)return;
        std::set<wstring> seenPaths;
        for(const wchar_t* p=list.data();*p;p+=wcslen(p)+1) {
            wstring devPath=p;
            for(auto& ch:devPath)ch=towlower(ch);
            if(!seenPaths.insert(devPath).second)continue;
            HANDLE h=CreateFileW(p,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
            if(h==INVALID_HANDLE_VALUE)continue;
            EMI_VERSION ver{};DWORD ret=0;
            EMI_METADATA_SIZE msz{};
            bool kept=false;
            if(DeviceIoControl(h,IOCTL_EMI_GET_VERSION,nullptr,0,&ver,sizeof(ver),&ret,nullptr)&&
               (ver.EmiVersion==EMI_VERSION_V1||ver.EmiVersion==EMI_VERSION_V2)&&
               DeviceIoControl(h,IOCTL_EMI_GET_METADATA_SIZE,nullptr,0,&msz,sizeof(msz),&ret,nullptr)&&
               msz.MetadataSize>=sizeof(EMI_METADATA_V1)&&msz.MetadataSize<=65536u) {
                vector<BYTE> meta(msz.MetadataSize);
                if(DeviceIoControl(h,IOCTL_EMI_GET_METADATA,nullptr,0,meta.data(),msz.MetadataSize,&ret,nullptr)&&
                   ret>=sizeof(EMI_METADATA_V1)) {
                    auto isPkgName=[](const wstring& n){
                        if(n.size()<4)return false;
                        return _wcsicmp(n.c_str()+n.size()-4,L"_PKG")==0;
                    };
                    if(ver.EmiVersion==EMI_VERSION_V2&&ret>=offsetof(EMI_METADATA_V2,Channels)) {
                        auto* m2=reinterpret_cast<const EMI_METADATA_V2*>(meta.data());
                        const BYTE* cur=reinterpret_cast<const BYTE*>(m2->Channels);
                        const BYTE* end=meta.data()+ret;
                        Meter m{};
                        m.handle=h;m.version=EMI_VERSION_V2;m.channelCount=m2->ChannelCount;
                        for(USHORT c=0;c<m2->ChannelCount&&cur+offsetof(EMI_CHANNEL_V2,ChannelName)<=end;c++) {
                            auto* ch=reinterpret_cast<const EMI_CHANNEL_V2*>(cur);
                            const size_t step=EMI_CHANNEL_V2_LENGTH(ch->ChannelNameSize);
                            if(!step||cur+step>end)break;
                            if(ch->MeasurementUnit==EmiMeasurementUnitPicowattHours&&ch->ChannelNameSize>=sizeof(wchar_t)) {
                                size_t chars=ch->ChannelNameSize/sizeof(wchar_t);
                                wstring name(ch->ChannelName,chars);
                                while(!name.empty()&&name.back()==L'\0')name.pop_back();
                                if(isPkgName(name)) {
                                    m.channels.push_back({c,0,0,false});
                                }
                            }
                            cur+=step;
                        }
                        if(!m.channels.empty()) {
                            m.buf.resize(size_t(m2->ChannelCount)*sizeof(EMI_CHANNEL_MEASUREMENT_DATA));
                            meters.push_back(std::move(m));
                            kept=true;
                        }
                    } else if(ver.EmiVersion==EMI_VERSION_V1) {
                        auto* m1=reinterpret_cast<const EMI_METADATA_V1*>(meta.data());
                        size_t off=offsetof(EMI_METADATA_V1,MeteredHardwareName);
                        if(m1->MeasurementUnit==EmiMeasurementUnitPicowattHours&&off+m1->MeteredHardwareNameSize<=ret&&
                           m1->MeteredHardwareNameSize>=sizeof(wchar_t)) {
                            wstring name(m1->MeteredHardwareName,m1->MeteredHardwareNameSize/sizeof(wchar_t));
                            while(!name.empty()&&name.back()==L'\0')name.pop_back();
                            if(isPkgName(name)) {
                                Meter m{};
                                m.handle=h;m.version=EMI_VERSION_V1;m.channelCount=1;
                                m.channels.push_back({0,0,0,false});
                                m.buf.resize(sizeof(EMI_CHANNEL_MEASUREMENT_DATA));
                                meters.push_back(std::move(m));
                                kept=true;
                            }
                        }
                    }
                }
            }
            if(!kept)CloseHandle(h);
        }
    }
    ~EmiPower(){for(auto& m:meters)if(m.handle!=INVALID_HANDLE_VALUE)CloseHandle(m.handle);}
    EmiPower(const EmiPower&)=delete;
    EmiPower& operator=(const EmiPower&)=delete;
    void reset(){for(auto& m:meters)for(auto& ch:m.channels)ch.hasPrev=false;}
    void sample(Sample& s) {
        if(meters.empty())return;
        double sum=0;bool any=false;
        for(auto& m:meters) {
            DWORD ret=0;
            if(!DeviceIoControl(m.handle,IOCTL_EMI_GET_MEASUREMENT,nullptr,0,
                                m.buf.data(),DWORD(m.buf.size()),&ret,nullptr)) {
                for(auto& ch:m.channels)ch.hasPrev=false;
                continue;
            }
            auto* data=reinterpret_cast<const EMI_CHANNEL_MEASUREMENT_DATA*>(m.buf.data());
            for(auto& ch:m.channels) {
                const size_t need=size_t(ch.index+1)*sizeof(EMI_CHANNEL_MEASUREMENT_DATA);
                if(ret<need){ch.hasPrev=false;continue;}
                const ULONGLONG e=data[ch.index].AbsoluteEnergy;
                const ULONGLONG t=data[ch.index].AbsoluteTime;
                if(ch.hasPrev&&t>ch.prevTime&&e>=ch.prevEnergy) {
                    const ULONGLONG dt=t-ch.prevTime;
                    // 丢弃超过 15 秒的休眠/暂停跨度；1 pWh / 100ns = 0.036 W
                    if(dt>=50000ull&&dt<=150000000ull) {
                        const double w=double(e-ch.prevEnergy)*0.036/double(dt);
                        if(w>=0.0&&w<=2000.0){sum+=w;any=true;}
                    }
                }
                ch.prevEnergy=e;ch.prevTime=t;ch.hasPrev=true;
            }
        }
        if(any&&!good(s.pkgW)){s.pkgW=sum;s.pkgFromEmi=true;}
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

// 单次 PerfQueryCounterData 系统调用同时解析全部 GPU、核显与 NPU 的引擎占用，多卡零翻倍开销。
struct MultiEngineBatch {
    struct Counts { uint64_t ticks=0,stamp=0; };
    HANDLE query=nullptr;
    vector<BYTE> buf;
    std::unordered_map<uint64_t,Counts> prev;
    std::unordered_map<uint64_t,size_t> luidToGpu;
    uint64_t sequence=0;
    ~MultiEngineBatch(){if(query)PerfCloseQueryHandle(query);}
    bool open(const vector<GpuInfo>& gpus) {
        if(gpus.empty())return false;
        if(PerfOpenQueryHandle(nullptr,&query))return false;
        struct Spec {PERF_COUNTER_IDENTIFIER key;WCHAR pattern[4];} spec{};
        spec.key.CounterSetGuid={0x978c167d,0x4764,0x4d9c,{0x98,0x24,0x14,0x74,0x73,0x51,0xdc,0x81}};
        spec.key.Size=sizeof(spec);spec.key.CounterId=1;spec.key.InstanceId=0xffffffff;spec.pattern[0]=L'*';
        if(PerfAddCounters(query,&spec.key,sizeof(spec))||spec.key.Status) {
            PerfCloseQueryHandle(query);query=nullptr;return false;
        }
        luidToGpu.clear();
        for(size_t i=0;i<gpus.size();i++)luidToGpu[luidKey(gpus[i].luid)]=i;
        buf.resize(256*1024);prev.reserve(1600);return true;
    }
    static bool parseHex32(const wchar_t* s,size_t len,size_t& pos,uint32_t& out) {
        if(pos+2>=len||s[pos]!=L'0'||(s[pos+1]!=L'x'&&s[pos+1]!=L'X'))return false;
        pos+=2;uint32_t v=0;size_t start=pos;
        while(pos<len) {
            wchar_t c=s[pos];
            if(c>=L'0'&&c<=L'9')v=(v<<4)|uint32_t(c-L'0');
            else if(c>=L'A'&&c<=L'F')v=(v<<4)|uint32_t(c-L'A'+10);
            else if(c>=L'a'&&c<=L'f')v=(v<<4)|uint32_t(c-L'a'+10);
            else break;
            ++pos;
        }
        out=v;return pos>start;
    }
    bool read(vector<array<double,128>>& loads,vector<bool>& seen,double dt) {
        for(auto& a:loads)a.fill(NA);
        seen.assign(loads.size(),false);
        if(!query)return false;
        DWORD size=0;
        auto pull=[&](){return PerfQueryCounterData(query,(PPERF_DATA_HEADER)buf.data(),DWORD(buf.size()),&size);};
        auto rc=pull();
        if(rc==ERROR_NOT_ENOUGH_MEMORY||rc==ERROR_MORE_DATA||rc==ERROR_INSUFFICIENT_BUFFER) {
            if(size<=buf.size()||size>12u*1024*1024)return false;
            buf.resize(size+64*1024);rc=pull();
        }
        if(rc||size>buf.size()||size<sizeof(PERF_DATA_HEADER)+sizeof(PERF_COUNTER_HEADER)+sizeof(PERF_MULTI_INSTANCES))return false;
        auto block=(PERF_COUNTER_HEADER*)(buf.data()+sizeof(PERF_DATA_HEADER));
        if(block->dwStatus||block->dwType!=PERF_MULTIPLE_INSTANCES)return false;
        auto m=(PERF_MULTI_INSTANCES*)(block+1);
        BYTE* cursor=(BYTE*)(m+1);BYTE* end=buf.data()+size;
        ++sequence;bool any=false;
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
            if(chars<34||wcsncmp(label,L"pid_",4))continue;
            size_t pos=4;unsigned pid=0;
            while(pos<chars&&label[pos]>=L'0'&&label[pos]<=L'9')pid=pid*10+label[pos++]-L'0';
            if(pos+6>=chars||wcsncmp(label+pos,L"_luid_",6))continue;
            pos+=6;
            uint32_t hi=0,lo=0;
            if(!parseHex32(label,chars,pos,hi)||pos>=chars||label[pos++]!=L'_'||!parseHex32(label,chars,pos,lo))continue;
            auto itGpu=luidToGpu.find((uint64_t(hi)<<32)|lo);
            if(itGpu==luidToGpu.end())continue;
            size_t gIdx=itGpu->second;
            if(pos+12>=chars||wcsncmp(label+pos,L"_phys_",6))continue;
            pos+=6;
            while(pos<chars&&label[pos]>=L'0'&&label[pos]<=L'9')++pos;
            if(pos+5>=chars||wcsncmp(label+pos,L"_eng_",5))continue;
            pos+=5;
            unsigned id=0;size_t first=pos;
            while(pos<chars&&label[pos]>=L'0'&&label[pos]<=L'9')id=id*10+label[pos++]-L'0';
            if(pos==first||id>=128)continue;
            seen[gIdx]=true;any=true;
            uint64_t key=(uint64_t(gIdx&7)<<40)|(uint64_t(pid)<<8)|id;
            auto& before=prev[key];
            auto t=bytes<uint64_t>((BYTE*)(value+1));
            if(dt>0&&dt<7.5&&before.stamp&&before.stamp+1==sequence&&t>=before.ticks)
                loads[gIdx][id]=percent(max(0.,loads[gIdx][id])+(t-before.ticks)/(dt*100000.));
            else if(dt>0&&sequence>1&&!before.stamp&&t<=dt*1.e7)
                loads[gIdx][id]=percent(max(0.,loads[gIdx][id])+t/(dt*100000.));
            before={t,sequence};
        }
        if(sequence%30==0) {
            for(auto it=prev.begin();it!=prev.end();) {
                if(it->second.stamp!=sequence)it=prev.erase(it);else ++it;
            }
        }
        return any;
    }
};

// NVIDIA 轻量原生遥测（NVML 多卡温度/功耗/频率 + NVAPI I2C 夜神 16Pin 六针电流电压直读）
struct NvTelemetry {
    HMODULE nvmlLib=nullptr;
    bool nvmlReady=false;
    vector<nvmlDevice_t> nvmlDevs;
    decltype(&nvmlShutdown) fnNvmlShutdown=nullptr;
    decltype(&nvmlDeviceGetTemperature) fnNvmlTemp=nullptr;
    decltype(&nvmlDeviceGetPowerUsage) fnNvmlPower=nullptr;
    decltype(&nvmlDeviceGetClockInfo) fnNvmlClock=nullptr;
    decltype(&nvmlDeviceGetUUID) fnNvmlUuid=nullptr;
#ifndef SCOPE_VERIFY
    decltype(&nvmlDeviceGetPowerManagementLimitConstraints) fnNvmlPwrLimits=nullptr;
    decltype(&nvmlDeviceSetPowerManagementLimit) fnNvmlSetPwrLimit=nullptr;
#endif

    // NVAPI 动态查询函数表（无需额外 SDK 头文件/静态库）
    HMODULE nvapiLib=nullptr;
    bool nvapiReady=false;
    using FnQi=void*(__cdecl*)(uint32_t);
    using FnInit=int(__cdecl*)();
    using FnUnload=int(__cdecl*)();
    using FnEnumGpus=int(__cdecl*)(void**,uint32_t*);
    using FnGetBusId=int(__cdecl*)(void*,uint32_t*);
    using FnGetPciId=int(__cdecl*)(void*,uint32_t*,uint32_t*,uint32_t*,uint32_t*);
    using FnI2CReadEx=int(__cdecl*)(void*,void*,void*);
    FnUnload fnNvUnload=nullptr;
    FnI2CReadEx fnI2CReadEx=nullptr;
    vram::Api memoryApi;
    vector<vram::Reader> memoryReaders;
    struct AstralHandle {
        void* nvapiGpu=nullptr;
        uint8_t portId=1;
        uint8_t addr7=0x2B;
        bool valid=false;
    };
    vector<AstralHandle> astral; // 按 Hardware::gpus 下标对齐

    struct NV_I2C_INFO_V3 {
        uint32_t version;
        uint32_t displayMask;
        uint8_t bIsDDCPort;
        uint8_t i2cDevAddress;
        uint8_t* pbI2cRegAddress;
        uint32_t regAddrSize;
        uint8_t* pbData;
        uint32_t cbSize;
        uint32_t i2cSpeed;
        uint32_t i2cSpeedKhz;
        uint8_t portId;
        uint32_t bIsPortIdSet;
    };

    bool i2cRead(void* gpu,uint8_t port,uint8_t addr7,uint8_t reg,uint8_t* out,uint32_t sz) const {
        if(!fnI2CReadEx||!gpu)return false;
        NV_I2C_INFO_V3 info{};
        info.version=uint32_t(sizeof(NV_I2C_INFO_V3))|(3u<<16);
        info.displayMask=0;
        info.bIsDDCPort=0;
        info.i2cDevAddress=uint8_t(addr7<<1);
        info.pbI2cRegAddress=&reg;
        info.regAddrSize=1;
        info.pbData=out;
        info.cbSize=sz;
        info.i2cSpeed=0xFFFFu;
        info.i2cSpeedKhz=0;
        info.portId=port;
        info.bIsPortIdSet=1;
        uint32_t unk[2]={1,0};
        return fnI2CReadEx(gpu,&info,unk)==0;
    }

    void init(vector<GpuInfo>& gpus) {
        astral.assign(gpus.size(),{});
        // Keep the Windows PCI coordinates before any NVML display fallback
        // can supply an address for an adapter with incomplete identity.
        vector<vram::Pci> windowsPci;
        for(const auto& g:gpus)windowsPci.push_back(vram::windowsAddress(g));
        memoryReaders.assign(gpus.size(),{});
        // 1. 初始化 NVML 并按 PCI Bus/Device 精确映射到 GpuInfo
        nvmlLib=LoadLibraryExW(L"nvml.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(nvmlLib) {
            auto fnInit=reinterpret_cast<decltype(&nvmlInit_v2)>(GetProcAddress(nvmlLib,"nvmlInit_v2"));
            auto fnCount=reinterpret_cast<decltype(&nvmlDeviceGetCount_v2)>(GetProcAddress(nvmlLib,"nvmlDeviceGetCount_v2"));
            auto fnByIdx=reinterpret_cast<decltype(&nvmlDeviceGetHandleByIndex_v2)>(GetProcAddress(nvmlLib,"nvmlDeviceGetHandleByIndex_v2"));
            auto fnPci=reinterpret_cast<decltype(&nvmlDeviceGetPciInfo_v3)>(GetProcAddress(nvmlLib,"nvmlDeviceGetPciInfo_v3"));
            fnNvmlShutdown=reinterpret_cast<decltype(fnNvmlShutdown)>(GetProcAddress(nvmlLib,"nvmlShutdown"));
            fnNvmlTemp=reinterpret_cast<decltype(fnNvmlTemp)>(GetProcAddress(nvmlLib,"nvmlDeviceGetTemperature"));
            fnNvmlPower=reinterpret_cast<decltype(fnNvmlPower)>(GetProcAddress(nvmlLib,"nvmlDeviceGetPowerUsage"));
            fnNvmlClock=reinterpret_cast<decltype(fnNvmlClock)>(GetProcAddress(nvmlLib,"nvmlDeviceGetClockInfo"));
            fnNvmlUuid=reinterpret_cast<decltype(fnNvmlUuid)>(GetProcAddress(nvmlLib,"nvmlDeviceGetUUID"));
#ifndef SCOPE_VERIFY
            fnNvmlPwrLimits=reinterpret_cast<decltype(fnNvmlPwrLimits)>(GetProcAddress(nvmlLib,"nvmlDeviceGetPowerManagementLimitConstraints"));
            fnNvmlSetPwrLimit=reinterpret_cast<decltype(fnNvmlSetPwrLimit)>(GetProcAddress(nvmlLib,"nvmlDeviceSetPowerManagementLimit"));
#endif
            if(fnInit&&fnCount&&fnByIdx&&fnPci&&fnNvmlShutdown&&fnInit()==NVML_SUCCESS) {
                nvmlReady=true;
                unsigned int n=0;
                if(fnCount(&n)==NVML_SUCCESS&&n>0) {
                    nvmlDevs.resize(n,nullptr);
                    for(unsigned int k=0;k<n;k++) {
                        nvmlDevice_t d=nullptr;
                        if(fnByIdx(k,&d)!=NVML_SUCCESS)continue;
                        nvmlDevs[k]=d;
                        nvmlPciInfo_t pci{};
                        if(fnPci(d,&pci)!=NVML_SUCCESS)continue;
                        uint32_t devId=(pci.pciDeviceId>>16)&0xFFFFu;
                        uint32_t venId=pci.pciDeviceId&0xFFFFu;
                        // H05：严格按已确认的 PCI Bus+Device+DeviceId+SubsysId 一对一匹配；
                        // 已知 PCI 地址若冲突直接拒绝；无验证兜底绝不置位 nvmlVerified！
                        int matched=-1;
                        bool verified=false;
                        for(size_t i=0;i<gpus.size();i++) {
                            if(!gpus[i].isNvidia||gpus[i].nvmlIndex>=0)continue;
                            if(gpus[i].pciKnown&&gpus[i].pciBus==pci.bus&&gpus[i].pciDev==pci.device&&
                               (!gpus[i].deviceId||gpus[i].deviceId==devId)&&
                               (!gpus[i].subsysId||gpus[i].subsysId==pci.pciSubSystemId)){
                                matched=int(i);verified=true;break;
                            }
                        }
                        if(matched<0) {
                            int cand=-1, cnt=0;
                            for(size_t i=0;i<gpus.size();i++) {
                                if(!gpus[i].isNvidia||gpus[i].nvmlIndex>=0||gpus[i].pciKnown)continue;
                                if(gpus[i].vendorId==venId&&gpus[i].deviceId==devId&&
                                   gpus[i].subsysId&&gpus[i].subsysId==pci.pciSubSystemId){
                                    cand=int(i);++cnt;
                                }
                            }
                            if(cnt==1){matched=cand;verified=true;}
                        }
                        if(matched<0&&n==1) {
                            int nvCnt=0, sole=-1;
                            for(size_t i=0;i<gpus.size();i++) {
                                if(!gpus[i].isNvidia||gpus[i].nvmlIndex>=0)continue;
                                if(gpus[i].pciKnown&&(gpus[i].pciBus!=pci.bus||gpus[i].pciDev!=pci.device))continue;
                                sole=int(i);++nvCnt;
                            }
                            // 仅有 1 张卡且无 PCI 冲突时允许挂接读取显示指标，但未经完整身份核对不置位 nvmlVerified
                            if(nvCnt==1){matched=sole;verified=false;}
                        }
                        if(matched>=0) {
                            gpus[matched].nvmlIndex=int(k);
                            gpus[matched].cudaIndex=int(k);
                            gpus[matched].nvmlVerified=verified;
                            if(verified&&fnNvmlUuid) {
                                auto& id=gpus[matched].nvmlUuid;
                                if(fnNvmlUuid(d,id.data(),unsigned(id.size()))!=NVML_SUCCESS)id.fill(0);
                            }
                            if(!gpus[matched].pciKnown){gpus[matched].pciBus=pci.bus;gpus[matched].pciDev=pci.device;gpus[matched].pciKnown=true;}
                            if(!gpus[matched].subsysId)gpus[matched].subsysId=pci.pciSubSystemId;
                        }
                    }
                }
            }
        }
        // 2. 初始化 NVAPI 探测华硕夜神 ROG Astral 16Pin (ITE IT8915 @ I2C 0x2B, reg 0x21 == 0x89)
        nvapiLib=LoadLibraryExW(L"nvapi64.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(nvapiLib) {
            auto qi=reinterpret_cast<FnQi>(GetProcAddress(nvapiLib,"nvapi_QueryInterface"));
            if(qi) {
                auto fnInit=reinterpret_cast<FnInit>(qi(0x0150E828u));
                fnNvUnload=reinterpret_cast<FnUnload>(qi(0xD22BDD7Eu));
                auto fnEnum=reinterpret_cast<FnEnumGpus>(qi(0xE5AC921Fu));
                auto fnBus=reinterpret_cast<FnGetBusId>(qi(0x1BE0B8E5u));
                auto fnSlot=reinterpret_cast<FnGetBusId>(qi(0x2A0A350Fu));
                auto fnPci=reinterpret_cast<FnGetPciId>(qi(0x2DDFB66Eu));
                fnI2CReadEx=reinterpret_cast<FnI2CReadEx>(qi(0x4D7B0709u));
                if(fnInit&&fnEnum&&fnBus&&fnPci&&fnInit()==0) {
                    nvapiReady=true;
                    memoryApi.load(qi);
                    void* handles[64]{}; uint32_t cnt=0;
                    if(fnEnum(handles,&cnt)==0&&cnt>0&&cnt<=64) {
                        vector<vram::Physical> physical;
                        for(uint32_t k=0;k<cnt&&k<64;k++) {
                            uint32_t bus=0,dev=0,sub=0,rev=0,ext=0;
                            if(fnBus(handles[k],&bus)!=0||fnPci(handles[k],&dev,&sub,&rev,&ext)!=0)continue;
                            uint32_t slot=0;
                            if(fnSlot&&(dev&0xFFFFu)==0x10deu&&fnSlot(handles[k],&slot)==0)
                                physical.push_back({{bus,slot,dev>>16,sub,true},handles[k]});
                            // 只对华硕子系统卡 (0x1043) 探测 IT8915 0x2B，避免触碰其他厂商陌生 I2C 芯片
                            if(!fnI2CReadEx||(sub&0xFFFFu)!=0x1043u)continue;
                            uint32_t devId=(dev>>16)&0xFFFFu;
                            // NVAPI 这里仅提供总线号。两个同型号目标不能依靠枚举顺序来区分。
                            int target=-1;
                            unsigned matches=0;
                            for(size_t i=0;i<gpus.size();i++) {
                                const auto& g=gpus[i];
                                if(!g.isNvidia||!g.pciKnown||g.pciBus!=bus||
                                   (g.deviceId&&g.deviceId!=devId)||(g.subsysId&&g.subsysId!=sub))continue;
                                target=int(i);++matches;
                            }
                            if(matches!=1||target<0||astral[target].valid)continue;
                            bool ambiguous=false;
                            for(uint32_t j=0;j<cnt&&j<64;j++) if(j!=k) {
                                uint32_t b=0,d=0,s=0,r=0,e=0;
                                if(fnBus(handles[j],&b)==0&&b==bus&&fnPci(handles[j],&d,&s,&r,&e)==0&&
                                   d==dev&&s==sub){ambiguous=true;break;}
                            }
                            if(ambiguous)continue;
                            for(uint8_t port:{uint8_t(1),uint8_t(0),uint8_t(2)}) {
                                uint8_t chipId[2]{};
                                if(i2cRead(handles[k],port,0x2B,0x21,chipId,2)&&chipId[0]==0x89) {
                                    uint8_t test[24]{};
                                    if(i2cRead(handles[k],port,0x2B,0x80,test,24)) {
                                        astral[target]={handles[k],port,0x2B,true};
                                        gpus[target].hasAstral16Pin=true;
                                        break;
                                    }
                                }
                            }
                        }
                        for(size_t i=0;i<gpus.size();++i)
                            memoryReaders[i].bind(memoryApi,vram::resolve(windowsPci,i,physical),gpus[i].name);
                    }
                }
            }
        }
    }

    void sample(vector<GpuData>& out,const vector<GpuInfo>& infos,ULONGLONG nowMs,uint32_t vramMask) {
        for(size_t i=0;i<infos.size()&&i<out.size();i++) {
            auto& g=out[i];
            int ni=infos[i].nvmlIndex;
            if(nvmlReady&&ni>=0&&size_t(ni)<nvmlDevs.size()&&nvmlDevs[ni]) {
                unsigned int val=0;
                if(fnNvmlTemp&&fnNvmlTemp(nvmlDevs[ni],NVML_TEMPERATURE_GPU,&val)==NVML_SUCCESS&&val>0&&val<150)
                    g.temp=double(val);
                if(fnNvmlPower&&fnNvmlPower(nvmlDevs[ni],&val)==NVML_SUCCESS&&val>0&&val<2000000)
                    g.watts=val/1000.;
                if(fnNvmlClock&&fnNvmlClock(nvmlDevs[ni],NVML_CLOCK_GRAPHICS,&val)==NVML_SUCCESS&&val>0)
                    g.clock=double(val);
            }
            if(infos[i].isNvidia&&infos[i].kind!=GpuKind::Npu&&i<memoryReaders.size()) {
                if(i>=MaxGpus||!(vramMask&(1u<<i)))g.memSource=VramSource::Pending;
                else if(!nvapiReady)g.memSource=VramSource::Unsupported;
                else memoryReaders[i].sample(memoryApi,g);
            }
            if(i<astral.size()&&astral[i].valid) {
                uint8_t raw[24]{};
                if(i2cRead(astral[i].nvapiGpu,astral[i].portId,astral[i].addr7,0x80,raw,24)) {
                    PinPower p{};
                    double sumA=0,sumW=0,mx=0;int worst=0;bool sane=true;
                    for(int slot=0;slot<6;slot++) {
                        uint16_t mv=(uint16_t(raw[slot*4])<<8)|raw[slot*4+1];
                        uint16_t ma=(uint16_t(raw[slot*4+2])<<8)|raw[slot*4+3];
                        // 硬件顺序 slot 0..5 对应 Pin 6..1（已与 AIDA64 逐毫伏/毫安对准验证）
                        int pinIdx=5-slot;
                        double v=mv/1000., a=ma/1000.;
                        if(v<5.0||v>16.0||a>40.0){sane=false;break;}
                        p.volts[pinIdx]=v;
                        p.amps[pinIdx]=a;
                        sumA+=a;sumW+=v*a;
                        if(a>=mx){mx=a;worst=pinIdx;}
                    }
                    if(sane) {
                        p.available=true;p.trustedNative=true;p.totalAmps=sumA;p.totalWatts=sumW;
                        p.worstPin=worst;p.at=nowMs;
                        g.pins=p;
                    }
                }
            }
        }
    }

#ifndef SCOPE_VERIFY
    bool throttlePower(int gpuIndex,const vector<GpuInfo>& infos,const std::function<bool()>& authorized) const {
        if(!nvmlReady||!fnNvmlPwrLimits||!fnNvmlSetPwrLimit)return false;
        if(gpuIndex<0||size_t(gpuIndex)>=infos.size())return false;
        if(!infos[gpuIndex].nvmlVerified)return false; // H05：仅允许对一对一精确验证身份的卡执行降功耗墙
        int ni=infos[gpuIndex].nvmlIndex;
        if(ni<0||size_t(ni)>=nvmlDevs.size()||!nvmlDevs[ni])return false;
        // 重新读取即将写入的 NVML 句柄的硬件标识，无法匹配时不写。
        array<char,96> id{};
        if(!fnNvmlUuid||!infos[gpuIndex].nvmlUuid[0]||
           fnNvmlUuid(nvmlDevs[ni],id.data(),unsigned(id.size()))!=NVML_SUCCESS||
           id!=infos[gpuIndex].nvmlUuid)return false;
        unsigned int minMw=0,maxMw=0;
        if(fnNvmlPwrLimits(nvmlDevs[ni],&minMw,&maxMw)!=NVML_SUCCESS||!minMw)return false;
        // 授权检查紧邻实际写入。驱动查询可能阻塞，不在查询期间持有 UI 锁。
        return authorized&&authorized()&&fnNvmlSetPwrLimit(nvmlDevs[ni],minMw)==NVML_SUCCESS;
    }
#endif

    ~NvTelemetry() {
        if(nvapiReady&&fnNvUnload)fnNvUnload();
        if(nvapiLib)FreeLibrary(nvapiLib);
        if(nvmlReady&&fnNvmlShutdown)fnNvmlShutdown();
        if(nvmlLib)FreeLibrary(nvmlLib);
    }
};

struct GpuManager {
    struct DevState {
        LUID luid{};
        int graphics=-1;
        vector<UINT> copies, computes, segments, sharedSegments;
        std::map<unsigned,LONGLONG> last;
        DEVINST pci=0;
        DWORD generation=0,lanes=0;
        ULONGLONG checked=0;
    };
    vector<DevState> devs;
    MultiEngineBatch batch;
    vector<array<double,128>> batchLoads;
    vector<bool> batchSeen;
    NvTelemetry nv;

    static DWORD pciProp(DEVINST node,const DEVPROPKEY& key) {
        DEVPROPTYPE type=0;DWORD v=0;ULONG len=sizeof(v);
        return node&&CM_Get_DevNode_PropertyW(node,&key,&type,(PBYTE)&v,&len,0)==CR_SUCCESS&&
               type==DEVPROP_TYPE_UINT32?v:0;
    }
    static void bindPciNode(GpuInfo& info,DevState& st,vector<DEVINST>& usedNodes) {
        if(!info.vendorId||!info.deviceId)return;
        auto needle=fmt(L"PCI\\VEN_%04X&DEV_%04X",info.vendorId,info.deviceId);
        vector<wchar_t> devices(65536);
        if(CM_Get_Device_ID_ListW(L"PCI",devices.data(),ULONG(devices.size()),
              CM_GETIDLIST_FILTER_ENUMERATOR|CM_GETIDLIST_FILTER_PRESENT)!=CR_SUCCESS)return;
        struct Cand { DEVINST node; DWORD bus, devNum; bool hasAddr; };
        vector<Cand> cands;
        for(auto id=devices.data();*id;id+=wcslen(id)+1) {
            if(_wcsnicmp(id,needle.c_str(),needle.size())!=0)continue;
            if(info.subsysId) {
                auto subNeedle=fmt(L"SUBSYS_%08X",info.subsysId);
                if(!wcsstr(id,subNeedle.c_str()))continue;
            }
            DEVINST node=0;
            if(CM_Locate_DevNodeW(&node,id,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS)continue;
            if(std::find(usedNodes.begin(),usedNodes.end(),node)!=usedNodes.end())continue;
            DEVPROPTYPE t=0;DWORD bus=0,addr=0;ULONG sz=sizeof(bus);
            bool hasBus=(CM_Get_DevNode_PropertyW(node,&DEVPKEY_Device_BusNumber,&t,(PBYTE)&bus,&sz,0)==CR_SUCCESS);
            sz=sizeof(addr);
            bool hasAddr=(CM_Get_DevNode_PropertyW(node,&DEVPKEY_Device_Address,&t,(PBYTE)&addr,&sz,0)==CR_SUCCESS);
            unsigned devNum=(addr>>16)&0xFFFFu;
            if(info.pciKnown) {
                // H05：已由 D3DKMT(LUID) 精确获知 PCI Bus/Device 时，必须严格一致才绑定！
                if(!hasBus||!hasAddr||bus!=info.pciBus||devNum!=info.pciDev)continue;
                usedNodes.push_back(node);
                st.pci=node;
                info.maxGen=pciProp(node,DEVPKEY_PciDevice_MaxLinkSpeed);
                info.maxWidth=pciProp(node,DEVPKEY_PciDevice_MaxLinkWidth);
                return;
            }
            cands.push_back({node,bus,devNum,hasBus&&hasAddr});
        }
        // D3DKMT 未提供 PCI 地址时，只有全系统存在唯一匹配节点才允许绑定并标记 pciKnown；存在多张同型号卡歧义时禁止错绑！
        if(!info.pciKnown&&cands.size()==1) {
            const auto& c=cands[0];
            usedNodes.push_back(c.node);
            st.pci=c.node;
            info.maxGen=pciProp(c.node,DEVPKEY_PciDevice_MaxLinkSpeed);
            info.maxWidth=pciProp(c.node,DEVPKEY_PciDevice_MaxLinkWidth);
            if(c.hasAddr){info.pciBus=c.bus;info.pciDev=c.devNum;info.pciKnown=true;}
        }
    }

    void inspectAdapter(GpuInfo& info,DevState& st) {
        st.luid=info.luid;
        D3DKMT_OPENADAPTERFROMLUID open{};open.AdapterLuid=info.luid;
        if(D3DKMTOpenAdapterFromLuid(&open)!=0)return;
        // H05：直接按 LUID 从内核查询精确 PCI Bus/Device（同型号多卡也能 100% 一对一绑定）
        D3DKMT_ADAPTERADDRESS addr{};
        D3DKMT_QUERYADAPTERINFO qaAddr{open.hAdapter,KMTQAITYPE_ADAPTERADDRESS,&addr,sizeof(addr)};
        if(D3DKMTQueryAdapterInfo(&qaAddr)==0) {
            info.pciBus=addr.BusNumber;
            info.pciDev=addr.DeviceNumber;
            info.pciKnown=true;
        }
        D3DKMT_SEGMENTSIZEINFO size{};
        D3DKMT_QUERYADAPTERINFO args{open.hAdapter,KMTQAITYPE_GETSEGMENTSIZE,&size,sizeof(size)};
        if(!D3DKMTQueryAdapterInfo(&args)) {
            if(size.DedicatedVideoMemorySize)info.vramTotal=size.DedicatedVideoMemorySize/MiB;
            if(size.SharedSystemMemorySize)info.sharedLimit=size.SharedSystemMemorySize/MiB;
        }
        D3DKMT_QUERYSTATISTICS q{};q.AdapterLuid=info.luid;q.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;
        if(D3DKMTQueryStatistics(&q)==0) {
            auto nodes=q.QueryResult.AdapterInformation.NodeCount;
            auto nSeg=q.QueryResult.AdapterInformation.NbSegments;
            size_t a=0,b=0;
            for(UINT i=0;i<nodes&&i<128;i++) {
                D3DKMT_NODEMETADATA md{};md.NodeOrdinalAndAdapterIndex=i;
                D3DKMT_QUERYADAPTERINFO qm{open.hAdapter,KMTQAITYPE_NODEMETADATA,&md,sizeof(md)};
                if(D3DKMTQueryAdapterInfo(&qm))continue;
                switch(md.NodeData.EngineType) {
                    case DXGK_ENGINE_TYPE_3D:
                        if(st.graphics<0){st.graphics=int(i);info.graphicsNode=int(i);}break;
                    case DXGK_ENGINE_TYPE_VIDEO_ENCODE:
                        if(a<info.enc.size())info.enc[a++]=int(i);break;
                    case DXGK_ENGINE_TYPE_VIDEO_DECODE:
                        if(b<info.dec.size())info.dec[b++]=int(i);break;
                    case DXGK_ENGINE_TYPE_VIDEO_CODEC:
                        if(a<info.enc.size())info.enc[a++]=int(i);
                        if(b<info.dec.size())info.dec[b++]=int(i);
                        break;
                    case DXGK_ENGINE_TYPE_COPY:
                        st.copies.push_back(i);break;
                    case DXGK_ENGINE_TYPE_OTHER:
                    case DXGK_ENGINE_TYPE_VIDEO_PROCESSING:
                        st.computes.push_back(i);
                        if(info.computeNode<0)info.computeNode=int(i);
                        break;
                    default:break;
                }
            }
            info.encCount=int(a);info.decCount=int(b);
            for(UINT i=0;i<nSeg&&i<64;i++) {
                q.Type=D3DKMT_QUERYSTATISTICS_SEGMENT;q.QuerySegment.SegmentId=i;
                if(!D3DKMTQueryStatistics(&q))
                    (q.QueryResult.SegmentInformation.Aperture?st.sharedSegments:st.segments).push_back(i);
            }
        }
        D3DKMT_CLOSEADAPTER close{open.hAdapter};D3DKMTCloseAdapter(&close);
    }

    void enumerateViaDxCore(vector<GpuInfo>& out) {
        HMODULE mod=LoadLibraryExW(L"dxcore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!mod)return;
        // M07：确保所有 DXCore COM 对象（factory/list/adapter）在 FreeLibrary(mod) 之前全部析构！
        {
            using FnCreate=HRESULT(WINAPI*)(REFIID,void**);
            auto fnCreate=reinterpret_cast<FnCreate>(GetProcAddress(mod,"DXCoreCreateAdapterFactory"));
            ComPtr<IDXCoreAdapterFactory> factory;
            if(fnCreate&&SUCCEEDED(fnCreate(__uuidof(IDXCoreAdapterFactory),reinterpret_cast<void**>(factory.GetAddressOf())))) {
                // L05：微软官方 DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU {D46140C4-ADD7-451B-9E56-06FE8C3B58ED}
                static constexpr GUID AttrNpu={0xd46140c4,0xadd7,0x451b,{0x9e,0x56,0x06,0xfe,0x8c,0x3b,0x58,0xed}};
                std::map<uint64_t,size_t> seen;
                auto scan=[&](const GUID& attr,bool explicitNpuPass,bool computePass) {
                    ComPtr<IDXCoreAdapterList> list;
                    if(FAILED(factory->CreateAdapterList(1,&attr,__uuidof(IDXCoreAdapterList),reinterpret_cast<void**>(list.GetAddressOf()))))
                        return;
                    uint32_t count=list->GetAdapterCount();
                    for(uint32_t i=0;i<count&&out.size()<MaxGpus;i++) {
                        ComPtr<IDXCoreAdapter> ad;
                        if(FAILED(list->GetAdapter(i,__uuidof(IDXCoreAdapter),reinterpret_cast<void**>(ad.GetAddressOf()))))continue;
                        bool isHw=false;
                        if(FAILED(ad->GetProperty(DXCoreAdapterProperty::IsHardware,&isHw))||!isHw)continue;
                        LUID luid{};
                        if(FAILED(ad->GetProperty(DXCoreAdapterProperty::InstanceLuid,&luid)))continue;
                        uint64_t lk=luidKey(luid);
                        if(seen.count(lk))continue;
                        DXCoreHardwareID hid{};
                        if(FAILED(ad->GetProperty(DXCoreAdapterProperty::HardwareID,&hid)))continue;
                        if(hid.vendorID==0x1414u||hid.vendorID==0)continue;
                        size_t descSize=0;
                        wstring desc;
                        if(SUCCEEDED(ad->GetPropertySize(DXCoreAdapterProperty::DriverDescription,&descSize))&&descSize>1&&descSize<512) {
                            std::string s(descSize,'\0');
                            if(SUCCEEDED(ad->GetProperty(DXCoreAdapterProperty::DriverDescription,descSize,s.data()))) {
                                s.resize(strnlen(s.c_str(),s.size()));
                                desc=trim(wide(s,CP_UTF8));
                            }
                        }
                        if(desc.empty())desc=explicitNpuPass?L"NPU":L"GPU";
                        if(desc.find(L"Virtual Display")!=wstring::npos||desc.find(L"OrayIdd")!=wstring::npos||
                           desc.find(L"Parsec")!=wstring::npos||desc.find(L"GameViewer")!=wstring::npos||
                           desc.find(L"MuMu")!=wstring::npos||desc.find(L"Basic Render")!=wstring::npos)continue;
                        bool isIntegrated=false;
                        bool hasIntegratedProp=SUCCEEDED(ad->GetProperty(DXCoreAdapterProperty::IsIntegrated,&isIntegrated));
                        uint64_t dedMem=0,shMem=0;
                        ad->GetProperty(DXCoreAdapterProperty::DedicatedAdapterMemory,&dedMem);
                        ad->GetProperty(DXCoreAdapterProperty::SharedSystemMemory,&shMem);
                        GpuInfo g{};
                        g.name=desc;g.luid=luid;
                        g.vendorId=hid.vendorID;g.deviceId=hid.deviceID;g.subsysId=hid.subSysID;
                        g.isNvidia=(hid.vendorID==0x10DEu);
                        if(dedMem)g.vramTotal=dedMem/MiB;
                        if(shMem)g.sharedLimit=shMem/MiB;
                        bool nameIsNpu=desc.find(L"NPU")!=wstring::npos||desc.find(L"AI Boost")!=wstring::npos||
                                       desc.find(L"IPU Device")!=wstring::npos||desc.find(L"Neural")!=wstring::npos;
                        bool attrIsNpu=explicitNpuPass||(ad->IsAttributeSupported(AttrNpu)!=false);
                        // M10：明确集成属性优先，DXCore IsIntegrated 查询失败一律保留 GpuKind::Unknown，绝不靠厂商或显存猜测为独显
                        if(attrIsNpu||nameIsNpu||(computePass&&!g.isNvidia&&dedMem==0&&hasIntegratedProp&&isIntegrated))g.kind=GpuKind::Npu;
                        else if(hasIntegratedProp&&isIntegrated)g.kind=GpuKind::Integrated;
                        else if(hasIntegratedProp&&!isIntegrated)g.kind=GpuKind::Discrete;
                        else g.kind=GpuKind::Unknown;
                        seen[lk]=out.size();
                        out.push_back(std::move(g));
                    }
                };
                scan(AttrNpu,true,false);
                scan(DXCORE_ADAPTER_ATTRIBUTE_D3D12_GRAPHICS,false,false);
                scan(DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE,false,true);
            }
        }
        FreeLibrary(mod);
    }

    void enumerateFallbackGdi(vector<GpuInfo>& out) {
        std::map<uint64_t,bool> seen;
        for(DWORD i=0;i<48&&out.size()<MaxGpus;i++) {
            DISPLAY_DEVICEW display{sizeof(display)};
            if(!EnumDisplayDevicesW(nullptr,i,&display,0))break;
            if(!(display.StateFlags&DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))continue;
            D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME req{};
            wcscpy_s(req.DeviceName,display.DeviceName);
            if(D3DKMTOpenAdapterFromGdiDisplayName(&req)!=0)continue;
            LUID luid=req.AdapterLuid;
            D3DKMT_CLOSEADAPTER cl{req.hAdapter};D3DKMTCloseAdapter(&cl);
            if(seen[luidKey(luid)])continue;
            seen[luidKey(luid)]=true;
            GpuInfo g{};g.name=display.DeviceString;g.luid=luid;
            g.isNvidia=(wcsstr(display.DeviceID,L"VEN_10DE")!=nullptr);
            g.vendorId=g.isNvidia?0x10DEu:wcsstr(display.DeviceID,L"VEN_1002")?0x1002u:wcsstr(display.DeviceID,L"VEN_8086")?0x8086u:0;
            // M10：GDI 回退路径缺乏 DXCore IsIntegrated 属性，一律标 GpuKind::Unknown 绝不凭厂商猜测为独显
            g.kind=GpuKind::Unknown;
            out.push_back(std::move(g));
        }
    }

    void start(Hardware& h) {
        h.gpus.clear();devs.clear();
        enumerateViaDxCore(h.gpus);
        if(h.gpus.empty())enumerateFallbackGdi(h.gpus);
        // M09：严格弱序排序（离散 128 MiB 分桶 + 名称 + LUID），杜绝 std::stable_sort 比较器未定义行为！
        std::stable_sort(h.gpus.begin(),h.gpus.end(),[](const GpuInfo& a,const GpuInfo& b){
            if(a.kind!=b.kind)return int(a.kind)<int(b.kind);
            if(a.isNvidia!=b.isNvidia)return a.isNvidia;
            int64_t ba=good(a.vramTotal)?int64_t(a.vramTotal/128.):0;
            int64_t bb=good(b.vramTotal)?int64_t(b.vramTotal/128.):0;
            if(ba!=bb)return ba>bb;
            if(a.name!=b.name)return a.name<b.name;
            return luidKey(a.luid)<luidKey(b.luid);
        });
        devs.resize(h.gpus.size());
        vector<DEVINST> usedPci;
        int gpuIdx=0,npuIdx=0;
        for(size_t i=0;i<h.gpus.size();i++) {
            auto& info=h.gpus[i];
            if(info.kind==GpuKind::Npu)info.shortLabel=fmt(L"NPU %d",npuIdx++);
            else info.shortLabel=fmt(L"GPU %d",gpuIdx++);
            // 先 inspectAdapter 通过 LUID 获取精确 PCI Bus/Device，再 bindPciNode 精确关联 PCIe 链路属性
            inspectAdapter(info,devs[i]);
            bindPciNode(info,devs[i],usedPci);
        }
        nv.init(h.gpus);
        // 若某张夜神卡已测出 16Pin 监测芯片且名字仍是通用 "NVIDIA GeForce RTX 5090"，保留通用型号但在界面标夜神徽标
        batch.open(h.gpus);
        batchLoads.resize(h.gpus.size());
        batchSeen.resize(h.gpus.size(),false);
        h.syncLegacyPrimary();
    }

    void sample(Sample& s,Hardware& h,double dt,uint32_t vramMask=0) {
        s.gpus.resize(h.gpus.size());
        batch.read(batchLoads,batchSeen,dt);
        auto time=GetTickCount64();
        for(size_t idx=0;idx<h.gpus.size();idx++) {
            auto& info=h.gpus[idx];
            auto& st=devs[idx];
            auto& g=s.gpus[idx];
            D3DKMT_QUERYSTATISTICS q{};q.AdapterLuid=info.luid;q.Type=D3DKMT_QUERYSTATISTICS_NODE;
            const bool batched=batchSeen[idx];
            auto readNode=[&](int id)->double {
                if(id<0)return NA;
                if(batched)return batchLoads[idx][id];
                q.QueryNode.NodeId=id;
                if(D3DKMTQueryStatistics(&q)!=0){st.last.erase(id);return NA;}
                if(id==st.graphics&&q.QueryResult.NodeInformation.NodePerfData.Frequency)
                    g.clock=q.QueryResult.NodeInformation.NodePerfData.Frequency/1.e6;
                auto now=q.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
                auto it=st.last.find(id);
                double v=(it!=st.last.end()&&dt>0&&now>=it->second)?percent((now-it->second)/(dt*100000.)):NA;
                st.last[id]=now;return v;
            };
            g.graphics=readNode(st.graphics);
            for(size_t i=0;i<g.enc.size();i++)g.enc[i]=readNode(info.enc[i]);
            for(size_t i=0;i<g.dec.size();i++)g.dec[i]=readNode(info.dec[i]);
            for(auto i:st.copies)g.copy=max(g.copy,readNode(int(i)));
            for(auto i:st.computes)g.compute=max(g.compute,readNode(int(i)));

            auto resident=[&](const vector<UINT>& ids,double capacity) {
                if(ids.empty())return NA;
                double used=0;
                for(auto id:ids) {
                    q.Type=D3DKMT_QUERYSTATISTICS_SEGMENT;q.QuerySegment.SegmentId=id;
                    if(D3DKMTQueryStatistics(&q)!=0)return NA;
                    used+=q.QueryResult.SegmentInformation.BytesResident/MiB;
                }
                return (!good(capacity)||used<=capacity+1)?used:NA;
            };
            g.memory=resident(st.segments,info.vramTotal);
            g.shared=resident(st.sharedSegments,info.sharedLimit);

            if(batched) {
                g.load=*std::max_element(batchLoads[idx].begin(),batchLoads[idx].end());
            } else {
                g.load=max(max(g.graphics,g.copy),g.compute);
            }
            for(auto x:g.enc)g.load=max(g.load,x);
            for(auto x:g.dec)g.load=max(g.load,x);
            if(info.kind==GpuKind::Npu&&!good(g.load)&&good(g.compute))g.load=g.compute;

            if(!st.checked||time-st.checked>9000) {
                st.generation=pciProp(st.pci,DEVPKEY_PciDevice_CurrentLinkSpeed);
                st.lanes=pciProp(st.pci,DEVPKEY_PciDevice_CurrentLinkWidth);
                st.checked=time;
            }
            g.gen=st.generation;g.width=st.lanes;

            // M08：非 NVIDIA 卡（A 卡 / I 卡 / 核显）经 WDDM 原生读取温度（单位 0.1°C）；
            // 注：D3DKMT_ADAPTER_PERFDATA::Power 单位为 0.1%（功耗占比而非瓦特），不误写入 watts，保留 AIDA64 真实瓦数回退。
            if(!info.isNvidia) {
                D3DKMT_OPENADAPTERFROMLUID open{};open.AdapterLuid=info.luid;
                if(D3DKMTOpenAdapterFromLuid(&open)==0) {
                    D3DKMT_ADAPTER_PERFDATA perf{};
                    D3DKMT_QUERYADAPTERINFO qa{open.hAdapter,KMTQAITYPE_ADAPTERPERFDATA,&perf,sizeof(perf)};
                    if(D3DKMTQueryAdapterInfo(&qa)==0) {
                        if(perf.Temperature>0&&perf.Temperature<1500)g.temp=perf.Temperature/10.;
                    }
                    D3DKMT_CLOSEADAPTER cl{open.hAdapter};D3DKMTCloseAdapter(&cl);
                }
            }
        }
        nv.sample(s.gpus,h.gpus,time,vramMask);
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
void parseAidaXml(Sample& s,const Hardware& h,const std::string& xml);
void readAida(Sample& s,const Hardware& h) {
    Handle source(OpenFileMappingW(FILE_MAP_READ,FALSE,L"AIDA64_SensorValues"));
    if(!source.valid()) {
        const auto error=GetLastError();
        s.aidaState=error==ERROR_FILE_NOT_FOUND?AidaState::Missing:
            error==ERROR_ACCESS_DENIED?AidaState::Denied:AidaState::Unreadable;
        return;
    }
    auto p=(const char*)MapViewOfFile(source.h,FILE_MAP_READ,0,0,0);
    if(!p){s.aidaState=GetLastError()==ERROR_ACCESS_DENIED?AidaState::Denied:AidaState::Unreadable;return;}
    MEMORY_BASIC_INFORMATION info{};std::string xml;bool readable=false;
    if(VirtualQuery(p,&info,sizeof(info))) {
        auto cap=min<size_t>(info.RegionSize,1<<20);
        auto n=strnlen(p,cap);
        if(n<cap){xml.assign(p,n);readable=true;}
    }
    UnmapViewOfFile(p);
    if(!readable){s.aidaState=AidaState::Unreadable;return;}
    parseAidaXml(s,h,xml);
}

void parseAidaXml(Sample& s,const Hardware& h,const std::string& xml) {
    s.aidaState=xml.empty()?AidaState::Empty:AidaState::NoValues;
    if(xml.empty())return;
    // AIDA64 的序号不保证与 Windows/NVML 顺序一致。多卡时只接受唯一的完整型号匹配，
    // 不猜测“GPU1”等通用标签。NPU 不接收 GPU 传感器数据。
    size_t gpuCount=0,onlyGpu=0;
    for(size_t i=0;i<h.gpus.size();i++)if(h.gpus[i].kind!=GpuKind::Npu){++gpuCount;onlyGpu=i;}
    auto gpuFor=[&](char ordinal,size_t start,size_t end)->size_t {
        const size_t missing=s.gpus.size();
        if(ordinal<'1'||ordinal>'9'||!gpuCount||h.gpus.size()!=missing)return missing;
        if(gpuCount==1)return ordinal=='1'?onlyGpu:missing;
        const auto key=cleanModel(wide(field(xml,"label",start,end),CP_ACP));
        if(key.empty())return missing;
        size_t target=missing;
        for(size_t i=0;i<missing;i++) {
            if(h.gpus[i].kind==GpuKind::Npu||key!=cleanModel(h.gpus[i].name))continue;
            if(target!=missing)return missing;
            target=i;
        }
        return target;
    };
    array<array<double,PinCount>,MaxGpus> aidaPinA{}, aidaPinV{};
    for(auto& a:aidaPinA)a.fill(NA);
    for(auto& v:aidaPinV)v.fill(NA);
    size_t pos=0;
    while((pos=xml.find("<id>",pos))!=std::string::npos) {
        auto end=xml.find("<id>",pos+4); if(end==std::string::npos)end=xml.size();
        auto id=field(xml,"id",pos,end),v=field(xml,"value",pos,end);
        auto start=pos;pos=end;
        if(id.empty())continue;
        const bool isCpu=id=="TCPU"||id=="TCPUDIO";
        if(v.empty()){if(isCpu)s.aidaCpuInvalid=true;continue;}
        std::replace(v.begin(),v.end(),',','.');
        char* tail=nullptr;double x=strtod(v.c_str(),&tail);
        const bool parsed=tail!=v.c_str();
        while(*tail&&isspace(static_cast<unsigned char>(*tail)))++tail;
        if(!parsed||!good(x)||*tail) {
            if(isCpu)s.aidaCpuInvalid=true;
            continue;
        }
        s.aida=true;s.aidaState=AidaState::Ready;
        if(isCpu){cpu_thermal::record(s,id=="TCPUDIO",x);continue;}
        if(id[0]=='T'&&(x<=0||x>150))continue;
        if(id=="TCCD1")s.ccd1=x;
        else if(id=="TCCD2")s.ccd2=x;
        else if(id=="PCPUPKG")s.pkgW=x;
        else if(id=="PPSUOUT"&&x>=5.0&&x<=5000.0){s.psuW=x;s.psuSource=PowerSource::PsuOutput;}
        else if(id=="PPSUIN"&&x>=5.0&&x<=5000.0&&s.psuSource!=PowerSource::PsuOutput){s.psuW=x;s.psuSource=PowerSource::PsuInput;}
        else if(id=="PPSU"&&x>=5.0&&x<=5000.0&&s.psuSource==PowerSource::None){s.psuW=x;s.psuSource=PowerSource::PsuGeneric;}
        else if(id=="TDIMMTS1")s.ram.temp[0]=x;
        else if(id=="TDIMMTS2")s.ram.temp[good(s.ram.temp[0])?1:0]=x;
        else if(id=="TDIMMTS3")s.ram.temp[2]=x;
        else if(id=="TDIMMTS4")s.ram.temp[good(s.ram.temp[1])?3:1]=x;
        else if(id.size()>=5&&id.rfind("TGPU",0)==0&&isdigit((unsigned char)id[4])) {
            size_t gi=gpuFor(id[4],start,end);
            if(gi<s.gpus.size()) {
                if(id.size()==5&&!good(s.gpus[gi].temp))s.gpus[gi].temp=x;
                else if(id.substr(5)=="MEM"&&!good(s.gpus[gi].memTemp)){
                    s.gpus[gi].memTemp=x;
                    s.gpus[gi].memSource=VramSource::Aida64;
                }
            } else if(gpuCount>1) {
                if(id.size()==5)s.unassignedGpuT=true;
                else if(id.substr(5)=="MEM")s.unassignedVramT=true;
            }
        } else if(id.size()>=8&&id.rfind("SGPU",0)==0&&isdigit((unsigned char)id[4])&&id.substr(5)=="CLK") {
            size_t gi=gpuFor(id[4],start,end);
            if(gi<s.gpus.size()&&!good(s.gpus[gi].clock))s.gpus[gi].clock=x;
        } else if(id.size()==5&&id.rfind("PGPU",0)==0&&isdigit((unsigned char)id[4])) {
            size_t gi=gpuFor(id[4],start,end);
            if(gi<s.gpus.size()&&!good(s.gpus[gi].watts))s.gpus[gi].watts=x;
            else if(gi>=s.gpus.size()&&gpuCount>1)s.unassignedGpuW=true;
        } else if(id.size()==7&&(id[0]=='C'||id[0]=='V')&&id.compare(1,3,"GPU")==0&&
                  isdigit((unsigned char)id[4])&&id[5]=='P'&&id[6]>='1'&&id[6]<='6') {
            size_t gi=gpuFor(id[4],start,end);size_t pi=size_t(id[6]-'1');
            if(gi<s.gpus.size()&&gi<MaxGpus&&pi<PinCount) {
                if(id[0]=='C')aidaPinA[gi][pi]=x;else aidaPinV[gi][pi]=x;
            }
        } else if(id.rfind("THDD",0)==0&&id.find("TS")==std::string::npos) {
            s.aidaDiskTemps=true;
            auto key=cleanModel(wide(field(xml,"label",start,end),CP_ACP));
            if(key.empty())continue;
            // A model label alone cannot identify either member of an identical pair.
            size_t found=MaxDisks;
            for(size_t i=0;i<h.disk.size()&&i<MaxDisks;i++) {
                if(cleanModel(h.disk[i].model)!=key)continue;
                auto& disk=s.disk[i];
                if(found!=MaxDisks||good(disk.temp)||disk.ambiguousTemp) {
                    if(found!=MaxDisks){
                        s.disk[found].temp=NA;
                        s.disk[found].ambiguousTemp=true;
                    }
                    disk.temp=NA;disk.ambiguousTemp=true;
                } else disk.temp=x;
                found=i;
            }
        }
    }
    // H06：若某张 GPU 未能走原生 I2C 读到 16Pin，但 AIDA64 提供了合理范围内的 CGPUxP1..6，仅作显示与提醒回退（trustedNative=false，绝不触发自动降功耗/关机）。
    for(size_t gi=0;gi<s.gpus.size()&&gi<MaxGpus;gi++) {
        if(s.gpus[gi].pins.available)continue;
        // 每一针均已单独核对目标。多卡环境下还要求该卡具有对应板卡特征。
        if(gpuCount>1&&!(gi<h.gpus.size()&&(h.gpus[gi].hasAstral16Pin||(h.gpus[gi].subsysId&0xFFFFu)==0x1043u)))continue;
        bool allA=std::all_of(aidaPinA[gi].begin(),aidaPinA[gi].end(),[](double a){return good(a)&&a<=40.0;});
        if(!allA)continue;
        bool saneV=true;
        for(double v:aidaPinV[gi])if(good(v)&&(v<5.0||v>16.0)){saneV=false;break;}
        if(!saneV)continue;
        PinPower p{};p.available=true;p.trustedNative=false;p.amps=aidaPinA[gi];p.volts=aidaPinV[gi];
        double sumA=0,sumW=0,mx=0;int worst=0;
        for(size_t k=0;k<PinCount;k++) {
            double a=p.amps[k], v=good(p.volts[k])?p.volts[k]:12.0;
            sumA+=a;sumW+=a*v;
            if(a>=mx){mx=a;worst=int(k);}
        }
        p.totalAmps=sumA;p.totalWatts=sumW;p.worstPin=worst;p.at=s.ms;
        s.gpus[gi].pins=p;
    }
}
}

#ifdef SCOPE_VERIFY
void verifyParseAidaXml(Sample& sample,const Hardware& hw,const std::string& xml) {
    parseAidaXml(sample,hw,xml);
}
#endif

struct Reader::Impl {
    Hardware hw;
    Links nics;
    Cpu cpu;
    GpuManager gpus;
    Memory mem;
    PmWorker pm;
    Counters counters;
    EmiPower emi;
    LARGE_INTEGER prev{},frequency{};
    ULONGLONG appTick=0;
    Impl() {
        QueryPerformanceFrequency(&frequency);
        inventoryCPU(hw);inventoryMemory(hw);inventoryDisks(hw);
        nics.find(hw);gpus.start(hw);
    }
    Sample get(bool withApps,SensorMode mode,int intervalMs,bool onlyEngines,uint32_t gpuActiveMask,uint32_t vramMask) {
        LARGE_INTEGER now{};QueryPerformanceCounter(&now);
        double dt=prev.QuadPart?(now.QuadPart-prev.QuadPart)/double(frequency.QuadPart):0;prev=now;
        if(dt>7.5){dt=0;cpu.prev.clear();appTick=0;}
        Sample s; s.ms=GetTickCount64();GetLocalTime(&s.time);
        if(onlyEngines){
            gpus.sample(s,hw,dt);
            pm.poll(s.gpus,hw.gpus,mode,intervalMs,gpuActiveMask);
            if(!s.gpus.empty())s.gpu=s.gpus[0];
            cpu.prev.clear();nics.reset();appTick=0;
            return s;
        }
        counters.sample(s,hw);cpu.sample(s,hw.threads);mem.sample(s.ram);
        nics.sample(s,hw,dt);gpus.sample(s,hw,dt,vramMask);readAida(s,hw);emi.sample(s);
        if(withApps&&(!appTick||s.ms-appTick>=4750)){mem.processes();appTick=s.ms;}
        if(!withApps&&appTick){
            appTick=0;vector<BYTE>().swap(mem.scratch);vector<AppMem>().swap(mem.apps);
        }
        pm.poll(s.gpus,hw.gpus,mode,intervalMs,gpuActiveMask);
        if(!s.gpus.empty())s.gpu=s.gpus[0];
        return s;
    }
};
Reader::Reader():p(new Impl){}
Reader::~Reader()=default;
Sample Reader::sample(bool a,SensorMode mode,int intervalMs,bool minimal,uint32_t gpuActiveMask,uint32_t vramMask){
    return p->get(a,mode,intervalMs,minimal,gpuActiveMask,vramMask);
}
void Reader::endDeep(){vector<GpuData> unused;p->pm.poll(unused,p->hw.gpus,SensorMode::Windows,500,0);}
void Reader::rest(){
    endDeep();p->prev.QuadPart=0;p->counters.when.QuadPart=0;p->appTick=0;
    p->cpu.prev.clear();p->nics.reset();p->emi.reset();
    vector<BYTE>().swap(p->mem.scratch);vector<AppMem>().swap(p->mem.apps);
}
#ifdef SCOPE_VERIFY
namespace {
    std::mutex verifyPowerMutex;
    VerifyPowerCall powerProbe;
}
VerifyPowerCall verifyPowerCalls() {
    std::lock_guard<std::mutex> lock(verifyPowerMutex);
    return powerProbe;
}
#endif
bool Reader::throttleGpuPower(int gpuIndex,const GpuIdentity& expected,uint64_t generation,
                              const std::function<bool()>& authorized) {
#ifdef SCOPE_VERIFY
    // 在硬件入口记录每次调用，包括失败尝试。此目标不编译 NVML 写入代码。
    std::lock_guard<std::mutex> lock(verifyPowerMutex);
    powerProbe={powerProbe.calls+1,generation,gpuIndex,expected};
    return false;
#else
    if(!generation||!expected.controlReady()||gpuIndex<0||size_t(gpuIndex)>=p->hw.gpus.size()||
       !(p->hw.gpus[gpuIndex].identity()==expected))return false;
    return p->gpus.nv.throttlePower(gpuIndex,p->hw.gpus,authorized);
#endif
}
const Hardware& Reader::hardware()const{return p->hw;}
const vector<AppMem>& Reader::applications()const{return p->mem.apps;}
int Reader::processes()const{return p->mem.processCount;}
