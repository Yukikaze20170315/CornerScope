#include "ui.h"
#include "readout_help.h"
#include <numeric>

// 基准逻辑宽度为 1120；最小逻辑高度 620，可向下自由拉伸（sx == sy == width/1120）。
namespace {
constexpr float X=263,W=841,RightX=X+W;
const int controls[]={Minimize,Close};

Rect threadRect(int i,bool detail,int count,float y,float h) {
    int cols=count<=8?4:8,rows=max(1,(count+cols-1)/cols);
    float gap=detail?4.f:3.f;
    float bw=(W+gap)/cols,bh=(h+gap)/rows;
    return {X+(i%cols)*bw,y+(i/cols)*bh,bw-gap,bh-gap};
}
const GpuData& sampleGpu(const Sample& s,int idx) {
    if(idx>=0&&size_t(idx)<s.gpus.size())return s.gpus[idx];
    if(idx==0&&s.gpus.empty())return s.gpu;
    static const GpuData empty;
    return empty;
}
Color gpuStroke(const GpuInfo& info,const ThemePalette& pal) {
    if(info.kind==GpuKind::Npu)return pal.npuColor;
    if(info.kind==GpuKind::Integrated)return pal.igpuColor;
    return pal.purple;
}
Color gpuFill(const GpuInfo& info,const ThemePalette& pal) {
    if(info.kind==GpuKind::Npu)return pal.npuFill;
    if(info.kind==GpuKind::Integrated)return pal.igpuFill;
    return pal.gpuFill;
}
Color gpuTitleColor(const GpuInfo& info,const ThemePalette& pal) {
    if(info.kind==GpuKind::Npu)return pal.npuTitle;
    if(info.kind==GpuKind::Integrated)return pal.igpuTitle;
    return pal.gpuTitle;
}
}

Rect overviewLink(){return {8,6,233,31};}
Rect navTabRect(int idx){return {8.f+idx*54.f,6.f,52.f,31.f};}
Rect procHeaderRect(){return {X+4.f,42.f,820.f,28.f};}
Rect procTableRect(float lh){return {X+4.f,71.f,820.f,max(120.f,lh-104.f)};}
Rect startupHeaderRect(){return {X+4.f,42.f,820.f,28.f};}
Rect startupTableRect(float lh){return {X+4.f,71.f,820.f,max(120.f,lh-104.f)};}
Rect startupRefreshRect(){return {956.f,10.f,62.f,20.f};}
Rect procRecoverShellRect(float lh){return {962.f,lh-30.f,124.f,20.f};}
Rect sideRect(int i){return {8,41.f+82*i,233,80};}
Rect controlRect(int i){return {1038.f+38*i,2,37,31};}
Rect homeGpuRect(int i,bool large){
    float dy=large?113.f:55.f,y=large?42.f:330.f;
    return {X+(W+11)/5*(i%5),y+dy*(i/5),(W+11)/5-11,dy-3};
}
Rect detailGpuRect(int i,float lh){
    float extra=max(0.f,lh-620.f);
    float rowH=130.f+extra*0.30f;
    return {X+(W+12)/2*(i%2),43.f+rowH*(i/2),(W-12)/2,rowH-7.f};
}
Rect shutdownCancelRect(float lh){return {798.f,lh-50.f,108.f,30.f};}

vector<int> modulesForGpu(const GpuInfo& info) {
    if(info.kind==GpuKind::Npu) {
        return {WddmCompute,CopyBusy,Shared,GpuTotalLoad};
    }
    if(info.isNvidia) {
        vector<int> m={
            ThreeD,CopyBusy,Dedicated,Shared,Bandwidth,
            Sm,Occupancy,Tensor,Ray,Dram,
            Float32,Float16,Float64,IntMath,Fma,
            Compute,Pixel,Vertex,Flow,Jpg
        };
        // 按该卡实际物理编解码器数量列出（如 5090 为 3+2，5060 Ti 为 1+1；未探测到则保留标准 5 项）
        int ec=info.encCount>0?min(3,info.encCount):3;
        int dc=info.decCount>0?min(2,info.decCount):2;
        for(int i=0;i<ec;i++)m.push_back(Enc1+i);
        for(int i=0;i<dc;i++)m.push_back(Dec1+i);
        return m;
    }
    // 非 NVIDIA 独显或核显：紧凑 8 项（2×4，不显示 NVIDIA 专属 NVENC/NVDEC 名称）
    return {ThreeD,CopyBusy,Dedicated,Shared,
            WddmCompute,MaxEncode,MaxDecode,GpuTotalLoad};
}

double moduleValue(const GpuData& g,int id) {
    switch(id) {
        case ThreeD:return g.graphics;
        case CopyBusy:return g.copy;
        case Dedicated:return g.memory;
        case Shared:return g.shared;
        case Bandwidth:return g.gpm[DramBandwidth];
        case Sm:return g.unit[0];
        case Occupancy:return g.gpm[SmOccupancy];
        case Tensor:return g.unit[2];
        case Ray:return g.unit[3];
        case Dram:return g.unit[7];
        case Float32:return g.gpm[Fp32];
        case Float16:return g.gpm[Fp16];
        case Float64:return g.gpm[Fp64];
        case IntMath:return g.gpm[IntegerPipe];
        case Fma:return g.unit[1];
        case Compute:return g.unit[4];
        case Pixel:return g.unit[5];
        case Vertex:return g.unit[6];
        case Flow:return g.gpm[OpticalFlow];
        case Jpg:return g.gpm[Jpeg];
        case Enc1:case Enc2:case Enc3:return g.enc[id-Enc1];
        case Dec1:case Dec2:return g.dec[id-Dec1];
        case MaxEncode:return *std::max_element(g.enc.begin(),g.enc.end());
        case MaxDecode:return *std::max_element(g.dec.begin(),g.dec.end());
        case WddmCompute:return g.compute;
        case GpuTotalLoad:return g.load;
        default:return NA;
    }
}

SideLayout computeSideLayout(const Hardware& hw,float lh,float sideScroll) {
    SideLayout s;
    s.entries.push_back({Page::Cpu,0,FirstPage+1});
    s.entries.push_back({Page::Ram,0,FirstPage+3});
    const size_t nDisks=min(hw.disk.size(),MaxDisks);
    if(nDisks==0) {
        s.entries.push_back({Page::Disk,0,PickDisk});
    } else {
        for(size_t i=0;i<nDisks;i++)s.entries.push_back({Page::Disk,int(i),PickDisk+int(i)});
    }
    const size_t nNics=min(hw.nics.size(),MaxNics);
    if(nNics==0) {
        s.entries.push_back({Page::Net,0,PickNic});
    } else {
        for(size_t i=0;i<nNics;i++)s.entries.push_back({Page::Net,int(i),PickNic+int(i)});
    }
    const size_t nGpus=min(hw.gpus.size(),MaxGpus);
    if(nGpus==0) {
        s.entries.push_back({Page::Gpu,0,PickGpu});
    } else {
        for(size_t i=0;i<nGpus;i++)s.entries.push_back({Page::Gpu,int(i),PickGpu+int(i)});
    }
    s.viewTop=41.f;
    s.totalH=float(s.entries.size())*82.f;
    float avail=max(82.f,lh-s.viewTop);
    if(s.totalH>avail+1.f) {
        s.scrollable=true;
        s.clipH=max(82.f,avail-18.f);
        float maxScroll=max(0.f,s.totalH-s.clipH);
        float sc=std::clamp(sideScroll,0.f,maxScroll);
        for(size_t i=0;i<s.entries.size();i++) {
            float top=i*82.f-sc;
            float bot=top+80.f;
            if(bot<=16.f)s.hiddenAbove++;
            else if(top>=s.clipH-16.f)s.hiddenBelow++;
        }
    } else {
        s.scrollable=false;
        s.clipH=avail;
    }
    return s;
}

int View::resolvedGpu(const Hardware& hw,int slot) const {
    if(hw.gpus.empty())return 0;
    vector<int> order;
    for(int idx:overviewGpus) {
        if(idx>=0&&size_t(idx)<hw.gpus.size()&&std::find(order.begin(),order.end(),idx)==order.end())
            order.push_back(idx);
    }
    for(int i=0;size_t(i)<hw.gpus.size();i++) {
        if(std::find(order.begin(),order.end(),i)==order.end())order.push_back(i);
    }
    return slot>=0&&size_t(slot)<order.size()?order[slot]:order[0];
}

HomeLayout computeHomeLayout(const Hardware& hw,const View& v,const Sample* latest,float lh) {
    HomeLayout lay;
    vector<int> order;
    for(int idx:v.overviewGpus) {
        if(idx>=0&&size_t(idx)<hw.gpus.size()&&std::find(order.begin(),order.end(),idx)==order.end())
            order.push_back(idx);
    }
    for(int i=0;size_t(i)<hw.gpus.size();i++) {
        if(std::find(order.begin(),order.end(),i)==order.end())order.push_back(i);
    }
    if(order.empty())order.push_back(0);

    auto hasPins=[&](int gi)->bool {
        if(!v.show16Pin)return false;
        if(v.pinDrillActive&&v.drillGpu==gi&&v.drillPins.available)return true;
        if(gi>=0&&size_t(gi)<hw.gpus.size()&&hw.gpus[gi].hasAstral16Pin)return true;
        if(latest&&gi>=0&&size_t(gi)<latest->gpus.size()&&latest->gpus[gi].pins.available)return true;
        return false;
    };
    auto baseHeight=[&](int gi,bool firstSlot)->float {
        if(hw.gpus.empty()||size_t(gi)>=hw.gpus.size())return 300.f;
        const auto& info=hw.gpus[gi];
        bool pin=hasPins(gi);
        if(info.kind==GpuKind::Npu)return 128.f;
        if(!info.isNvidia)return 162.f;
        if(pin)return firstSlot?314.f:314.f;
        return firstSlot?300.f:296.f;
    };

    const bool firstHasPin=hasPins(order[0]);
    const float baseCpu=firstHasPin?259.f:273.f;
    const float gap=firstHasPin?18.f:20.f;
    const float topY=19.f, bottomPad=8.f;

    vector<int> chosen;
    chosen.push_back(order[0]);
    float used=topY+baseCpu+gap+baseHeight(order[0],true)+bottomPad;

    // 只要当前纵向高度足够放下下一个图形/NPU 单元，就自动缩回默认并顺延展开！
    for(size_t k=1;k<order.size();k++) {
        float bh=baseHeight(order[k],false);
        if(used+18.f+bh<=lh+1.f) {
            chosen.push_back(order[k]);
            used+=18.f+bh;
        } else break;
    }

    const float extra=max(0.f,lh-used);
    float totalWeight=baseCpu;
    vector<float> baseHs;
    for(size_t k=0;k<chosen.size();k++) {
        float bh=baseHeight(chosen[k],k==0);
        baseHs.push_back(bh);
        totalWeight+=bh;
    }

    lay.cpuY=topY;
    lay.cpuH=baseCpu+extra*(baseCpu/totalWeight);
    float curY=lay.cpuY+lay.cpuH+gap;
    for(size_t k=0;k<chosen.size();k++) {
        int gi=chosen[k];
        HomeGpuBox box{};
        box.gpuIndex=gi;
        box.slotIndex=int(k);
        box.y=curY;
        box.h=baseHs[k]+extra*(baseHs[k]/totalWeight);
        box.hasPinBar=hasPins(gi);
        if(size_t(gi)<hw.gpus.size()){
            box.modules=modulesForGpu(hw.gpus[gi]);
            box.cols=hw.gpus[gi].isNvidia?5:4;
        } else {
            box.modules.resize(CountGrid);std::iota(box.modules.begin(),box.modules.end(),0);
            box.cols=5;
        }
        lay.gpus.push_back(std::move(box));
        curY+=lay.gpus.back().h+18.f;
    }
    return lay;
}

Rect homeGpuModuleRect(const HomeGpuBox& box,int idx) {
    const int cols=max(1,box.cols);
    const int rows=max(1,(int(box.modules.size())+cols-1)/cols);
    const float gridTop=box.y+(box.hasPinBar?45.f:18.f);
    const float gridBottom=box.y+box.h-6.f;
    const float gridH=max(32.f,gridBottom-gridTop);
    const float colGap=11.f, rowGap=3.f;
    const float cw=(W-colGap*(cols-1))/cols;
    const float ch=(gridH-rowGap*(rows-1))/rows;
    int r=idx/cols, c=idx%cols;
    return {X+c*(cw+colGap),gridTop+r*(ch+rowGap),cw,ch};
}

namespace {
using Fn=std::function<double(const Sample&)>;
bool detailed(int id){return readout::needsPm(id);}
bool directGpm(int id){return id!=Sm&&id!=Tensor&&readout::gpmSlot(id)>=0;}
const wchar_t* helpFor(int id) {
    switch(id) {
        case Ray:return L"光线求交与遍历单元活跃周期";
        case Fma:return L"乘加管线活跃周期，不等同于所有 CUDA 核心的使用率";
        case Float32:return L"非 Tensor 的 FP32 浮点运算活动";
        case Float16:return L"非 Tensor 的 FP16 浮点运算活动";
        case Float64:return L"非 Tensor 的 FP64 浮点运算活动";
        case Occupancy:return L"驻留的线程束相对于理论最大线程束数的占比";
        case Sm:return L"SM 忙碌程度";
        case Tensor:return L"执行 Tensor 运算的活动占比";
        case Dram:return L"显存芯片处于活动状态的周期占比";
        case Bandwidth:return L"显存带宽相对理论峰值的利用率";
        case Compute:case Pixel:case Vertex:return L"对应着色器的线程束驻留周期占比";
        case Flow:return L"NVIDIA 光流加速器";
        case Jpg:return L"硬件 JPEG 解码单元";
        case CopyBusy:return L"最忙的复制引擎";
        case MaxEncode:case MaxDecode:return L"对应视频引擎中最忙一路的利用率";
        case WddmCompute:return L"WDDM 通用计算 / AI 加速引擎";
        case GpuTotalLoad:return L"各硬件引擎中的最高实时负载";
        default:return L"";
    }
}
wstring dash(){return L"—";}
wstring number(double x,int n=0){return good(x)?fmt(L"%.*f",n,x):dash();}
wstring integer(double v) {
    if(!good(v))return dash();
    wstring s=number(v);
    for(int i=int(s.length())-3;i>0;i-=3)s.insert(i,L",");
    return s;
}
wstring percentText(double v,bool precise=false) {
    if(!good(v))return dash();
    if(precise&&v>0&&v<.01)return L"<0.01%";
    return number(v,precise&&v>0&&v<10?2:precise&&v<100&&v>0?1:0)+L"%";
}
wstring unit(double x,const wchar_t* suffix,int decimals=0){return good(x)?number(x,decimals)+suffix:dash();}
wstring temp(double v){return unit(v,L"°C");}
wstring rate(double v) {
    if(!good(v))return dash();
    const wchar_t* suffix[]={L" B/s",L" KB/s",L" MB/s",L" GB/s"};
    int i=0;
    while(v>=1024&&i<3){v/=1024;i++;}
    return unit(v,suffix[i],!i||v>=100?0:v>=10?1:2);
}
wstring volume(double v) {
    if(!good(v))return dash();
    return v>GiB?unit(v/GiB,L" GB",2):unit(v/MiB,L" MB",1);
}
wstring uptime(ULONGLONG ms) {
    auto s=ms/1000;
    return fmt(L"%llu 天 %02u:%02u:%02u",s/86400,unsigned(s/3600%24),unsigned(s/60%60),unsigned(s%60));
}
wstring bus(const GpuData& g,const GpuInfo* info=nullptr) {
    if(info&&info->kind==GpuKind::Npu)return L"MCDM / NPU";
    return g.gen&&g.width?fmt(L"PCIe %u.0 ×%u",g.gen,g.width):dash();
}
double ceiling(double v) {
    if(!good(v)||v<=0)return 1;
    double n=pow(10.,floor(log10(v)));
    for(double factor:{1.,2.,5.,10.})if(v<=n*factor)return n*factor;
    return n*10;
}
Color thermal(double v,Color normal,const ThemePalette& pal,double warn=83.) {
    return v>=warn+8?pal.red:v>=warn?pal.amber:normal;
}

static void drawSamplingFailedOverlay(Canvas& c,const View& v,float lh) {
    Rect box=samplingFailedOverlayRect(lh);
    c.setClip(box);
    c.box(box,0x3B2107,8);
    Rect inner{box.x+1.f,box.y+1.f,box.w-2.f,box.h-2.f};
    c.border(inner,0xF59E0B,7.f,1.5f);
    c.text(L"硬件采集已中断：16Pin 自动保护计时已暂停，请重新启动采集",{box.x+14,box.y,box.w-132,box.h},14,0xFEF3C7,Strong,Left,11);
    Rect btn=samplingRetryRect(lh);
    bool hot=v.mxPx>=0?toPxRect(btn,v.viewScale).has(v.mxPx,v.myPx):btn.has(v.mx,v.my);
    c.box(btn,hot?0xFFFFFF:0xF59E0B,5);
    c.text(L"重启采集",btn,13,hot?0x92400E:0x1C1003,Strong,Center,10);
    c.clearClip();
}

struct Painter {
    Canvas& c;
    const Display& d;
    const View& v;
    const Sample& s;
    const Hardware& hw;
    const ThemePalette& pal;
    float lh;
    wstring hint;
    ReadoutTip issue;
    bool over(Rect r) const {return r.has(v.mx,v.my);}
    bool first() const {return d.series.size()<2||s.gap;}
    const GpuInfo* gpuInfo(int gi) const {
        return gi>=0&&size_t(gi)<hw.gpus.size()?&hw.gpus[gi]:nullptr;
    }
    void explain(ReadoutTip t) {issue=std::move(t);}
    void unavailable(Rect area,readout::SystemItem item) {
        if(over(area))explain(readout::system(item,first()));
    }
    // The summary is a single right-aligned label. Locate the actual text instead
    // of assuming equal-width cells when the values switch to dashes.
    int summaryPart(float end,float y,const wstring& text,const wchar_t* divider=L"     ") {
        if(!over({end-410,y-14,416,28}))return -1;
        const float left=end-c.textWidth(text,17,Number);
        if(v.mx<left-7)return -1;
        const auto step=wcslen(divider);
        const float halfSpace=c.textWidth(divider,17,Number)*.5f;
        int part=0;
        for(auto split=text.find(divider);split!=wstring::npos;split=text.find(divider,split+step)){
            if(v.mx<left+c.textWidth(text.substr(0,split),17,Number)+halfSpace)break;
            ++part;
        }
        return part;
    }
    void memoryTip(const GpuData& g,const GpuInfo* info) {
        if(!good(g.memTemp)){
            explain(readout::graphicsSensor(s,info,false,true,g.memSource));
            return;
        }
        wstring source=g.memSource==VramSource::Aida64?L"AIDA64 共享内存":
            g.memSource==VramSource::Blackwell?L"NVIDIA NVAPI · RTX 50 显存通道":L"NVIDIA NVAPI";
        if(info&&info->pciKnown)source+=fmt(L"  ·  PCI %02X:%02X",info->pciBus,info->pciDev);
        tip(L"显存温度  "+temp(g.memTemp)+L"  ·  "+source);
    }
    void coreTip(const GpuData& g,const GpuInfo* info) {
        if(!good(g.temp))explain(readout::graphicsSensor(s,info,false));
        else tip(L"核心温度  "+temp(g.temp)+(info?L"  ·  "+info->name:L""));
    }
    float hx=0,hy=0;
    vector<D2D1_POINT_2F> points;
    Painter(Canvas& canvas,const Display& data,const View& view):
        c(canvas),d(data),v(view),s(data.series.back()),hw(data.hw),pal(paletteFor(view.darkTheme)),lh(canvas.logicalHeight()){
        points.reserve(d.series.size()+4);
    }
    void txt(float x,float y,float w,float h,const wstring& label,int size,Color col,
             Face f=Normal,Align align=Left,int shrink=0,bool allowEllipsis=false) {
        c.text(label,{x,y,w,h},size,col,f,align,shrink,allowEllipsis);
    }
    void txt(float x,float y,float w,float h,const wstring& label,int size) {
        c.text(label,{x,y,w,h},size,pal.ink,Normal,Left,0);
    }
    void tip(wstring message) {
        hint=std::move(message);hx=v.mx;hy=v.my;
    }
    bool recent(const Sample& t) const{return s.ms>=t.ms&&s.ms-t.ms<=ULONGLONG(v.span)*1000+60;}
    double peak(const Fn& fn) const {
        double n=NA;
        for(auto& t:d.series)if(recent(t))n=max(n,fn(t));
        return n;
    }
    double avg(const Fn& fn) const {
        double sum=0;int count=0;
        for(auto& t:d.series)if(recent(t)){double x=fn(t);if(good(x)){sum+=x;count++;}}
        return count?sum/count:NA;
    }
    void plot(Rect a,const Fn& fn,const wstring& label,Color stroke,Color fill,double top=100,
              int columns=8,int rows=10,int id=-1,bool thumb=false,const wstring& suffix=L"%",double low=0,int gpuIdx=0) {
        bool hot=a.has(v.mx,v.my);
        if(!good(top)||top<=low)top=low+1;
        points.clear();
        const auto span=ULONGLONG(v.span)*1000;
        float nearDist=10000,nearX=0,nearY=0;
        double nearVal=NA;
        ULONGLONG last=0,through=0,nearTime=0;
        int nearStep=500,lastStep=0;
        float lastX=0,lastY=0;
        bool connected=false;
        auto position=[&](ULONGLONG ms){
            return a.x+a.w*(1.f-float(s.ms-min(s.ms,ms))/float(span));
        };
        auto add=[&](float x,float y){
            if(!connected&&!points.empty())points.push_back({0,-1});
            points.push_back({x,y});connected=true;
        };
        auto finish=[&](){
            if(last&&through>last&&s.ms-through<=span){
                if(!connected)add(a.x,lastY);
                add(position(through),lastY);
            }
            last=0;connected=false;
        };
        for(const auto& t:d.series) {
            if(t.ms>s.ms||s.ms-t.ms>span+12000)continue;
            const auto& tg=sampleGpu(t,gpuIdx);
            bool slow=detailed(id)||(id==Sm&&!good(tg.gpm[SmActive]))||
                      (id==Tensor&&!good(tg.gpm[TensorPipe]));
            ULONGLONG ms=slow?tg.detailAt:(directGpm(id)||id==Sm||id==Tensor)?tg.gpmAt:t.ms;
            int step=slow?tg.detailMs:t.intervalMs;
            int plotStep=slow?tg.detailMs:(t.actualElapsedMs>0?t.actualElapsedMs:t.intervalMs);
            if(t.gap)finish();
            double value=fn(t);
            if(!good(value)||!ms||ms>t.ms+1000||t.ms>ms+step+900){finish();continue;}
            if(ms==last){through=t.ms;continue;}
            int cadence=max(lastStep,plotStep);
            if(last&&(ms<last||ms-last>ULONGLONG(cadence)+std::clamp(cadence/2,550,1000)))finish();
            float x=position(ms);
            float y=a.bottom()-a.h*float(std::clamp((value-low)/(top-low),0.,1.));
            if(x>=a.x) {
                if(last&&lastX<a.x&&x>a.x)
                    add(a.x,lastY+(y-lastY)*(a.x-lastX)/(x-lastX));
                add(x,y);
                if(hot&&fabsf(x-v.mx)<nearDist){
                    nearDist=fabsf(x-v.mx);nearX=x;nearY=y;nearVal=value;nearTime=ms;nearStep=step;
                }
            }
            last=ms;lastStep=plotStep;lastX=x;lastY=y;through=t.ms;
        }
        finish();
        c.area(a,points,stroke,fill,columns,rows,hot);
        if(points.empty()&&!thumb&&a.w>105) {
            const wchar_t* empty=L"等待数据";
            if(id>=0&&(detailed(id)||directGpm(id)||id==Sm||id==Tensor)) {
                if(v.activeMode()==SensorMode::Windows)empty=L"采样已关";
                else if(detailed(id)&&v.activeMode()==SensorMode::Gpm)empty=L"全项模式可用";
                else if(d.series.size()>3)empty=L"暂无读数";
            }
            c.text(empty,a,11,pal.quiet,Normal,Center);
        }
        if(hot&&!thumb&&(points.empty()||!good(fn(s)))) {
            if(id>=0)explain(readout::module(id,gpuInfo(gpuIdx),sampleGpu(s,gpuIdx),v,first()));
            else {
                using I=readout::SystemItem;
                auto item=v.page==Page::Disk?I::DiskIo:v.page==Page::Net?I::Network:
                    v.page==Page::Ram?I::Memory:I::Cpu;
                explain(readout::system(item,first()&&!(item==I::Network&&hw.nics.empty())));
            }
        } else if(!thumb&&good(nearVal)&&nearDist<max(5.f,1.1f*a.w*nearStep/float(span))) {
            c.line(nearX,a.y,nearX,a.bottom(),stroke,1,.75f);
            c.dot(nearX,nearY,3.2f,pal.bg);c.dot(nearX,nearY,2.2f,stroke);
            auto val=suffix==L"/s"?rate(nearVal):suffix==L"%"?percentText(nearVal,true):
                     suffix==L"MB"?integer(nearVal)+L" MB":number(nearVal,2)+suffix;
            auto ago=s.ms-min(s.ms,nearTime);
            tip((ago>=100?fmt(L"%.1f 秒前",ago/1000.):wstring(L"当前"))+L"    "+label+L"    "+val);
        } else if(hot&&!thumb&&!points.empty()){
            tip(L"此处没有历史样本 · 启动、暂停或切换采集后，曲线将从新样本继续");
        }
    }
    void legend(float x,float y,float limit,const wstring& name,int size,Color ink,Face face,int smallest=10) {
        float tw=min(limit,c.textWidth(name,size,face)+2);
        c.box({x-5,y-9,tw+10,18},pal.bg);
        txt(x,y-12,tw,24,name,size,ink,face,Left,smallest);
    }
    void group(Rect r,Color edge,Color bg) {
        c.box(r,bg,5);
        c.border({r.x+.5f,r.y+.5f,r.w-1,r.h-1},edge,5);
        c.line(r.x+5,r.y+1.5f,r.right()-5,r.y+1.5f,pal.groupShine,1,.36f);
    }
    void group(Rect r) {group(r,pal.groupEdge,pal.bg);}
    // 绘制主分组框及顶线标题；可选在型号后绘制多卡自选按钮并返回其位置
    Rect mainGroup(float y,float bottom,const wstring& title,const wstring& model,const wstring& metrics,
                   Color color,bool buttons=false,bool showSwitcher=false,const wstring& badge=L"",Color badgeBg=0,Color badgeInk=0){
        group({X-9,y,W+18,bottom-y});
        auto left=X+3;
        float titleWidth=c.textWidth(title,21,Number)+12;
        float maxEnd=buttons?1023.f:RightX-1;
        float valWidth=min(c.textWidth(metrics,17,Number)+5,buttons?321.f:398.f);
        float badgeW=badge.empty()?0.f:(c.textWidth(badge,11,Strong)+14.f);
        float swW=showSwitcher?72.f:0.f;
        float extraW=(badgeW>0?badgeW+6:0)+(swW>0?swW+6:0);
        float maxName=max(40.f,maxEnd-valWidth-left-titleWidth-13-extraW);
        float nameWidth=min(maxName,c.textWidth(model,14,Number)+4);
        c.box({left-5,y-13,titleWidth+nameWidth+extraW+10,26},pal.bg);
        txt(left,y-16,titleWidth,32,title,21,pal.ink,Number);
        txt(left+titleWidth,y-12,nameWidth,25,model,14,pal.plain,Number,Left,10);
        float cursor=left+titleWidth+nameWidth+6;
        if(badgeW>0) {
            c.box({cursor,y-9,badgeW,18},badgeBg,3);
            txt(cursor,y-9,badgeW,18,badge,11,badgeInk,Strong,Center,9);
            cursor+=badgeW+6;
        }
        Rect swRect{};
        if(showSwitcher) {
            swRect={cursor,y-10,swW,20};
            bool hot=swRect.has(v.mx,v.my);
            c.box(swRect,hot?pal.switchHotBg:pal.switchBg,4);
            c.border(swRect,hot?pal.cyan:pal.switchBd,4);
            txt(swRect.x,swRect.y,swRect.w,swRect.h,L"切换 GPU ▾",11,hot?pal.switchHotInk:pal.plain,Strong,Center,9);
            if(hot)tip(L"点击更换此槽位显示的显卡 / 核显 / NPU");
        }
        c.box({maxEnd-valWidth-6,y-11,valWidth+11,22},pal.bg);
        txt(maxEnd-valWidth,y-14,valWidth,28,metrics,17,color,Number,Right,11);
        return swRect;
    }

    // 夜神专属 16Pin 针脚电流紧凑条（固定高度 24px，四档安全配色：绿/黄/红/深红黑；M11：复用统一 PinPower::evaluate）
    void pinBar(int gi,float x,float y,float w,bool detailedBar=false) {
        const auto& p=effectivePins(gi);
        const bool alertsOnly=v.pinCfg.autoShutdown&&!v.pinDrillActive&&
            (!p.trustedNative||!sampleGpu(s,gi).identity.controlReady());
        const float h=detailedBar?28.f:24.f;
        const PinEval pe=p.evaluate(v.pinCfg);
        const PinLevel lv=pe.valid?pe.level:PinLevel::Safe;
        Color barBg=pal.pinSafeBg, barBd=pal.pinSafeBd, badgeBg=pal.pinSafeBadgeBg,
              badgeInk=pal.pinSafeBadgeInk, statusInk=pal.pinSafeStatusInk;
        wstring statusText=L"等待 16Pin 读数";
        if(pe.valid) {
            double avgV=0;int vc=0;
            for(double vv:p.volts)if(good(vv)){avgV+=vv;vc++;}
            const auto voltage=vc==int(PinCount)?fmt(L"%.2fV",avgV/vc):dash();
            if(lv==PinLevel::Critical) {
                barBg=0x2D070B;barBd=0xFF3B30;badgeBg=0xE52521;badgeInk=0xFFFFFF;statusInk=0xFF8A80;
                statusText=pe.openCircuit?fmt(L"P%d高危 · P%d疑似虚接",pe.maxPin+1,pe.minPin+1):
                    fmt(L"高危 P%d %.2fA",pe.maxPin+1,pe.maxAmps);
            } else if(lv==PinLevel::Risk) {
                barBg=pal.pinRiskBg;barBd=pal.pinRiskBd;badgeBg=pal.pinRiskBadgeBg;badgeInk=pal.pinRiskBadgeInk;statusInk=pal.pinRiskStatusInk;
                // M11：区分单虚接、单过流与“虚接且过流”组合故障，与通知文案完全统一
                if(pe.openCircuit&&pe.maxAmps>=v.pinCfg.riskAmps)
                    statusText=fmt(L"P%d过流 · P%d疑似虚接",pe.maxPin+1,pe.minPin+1);
                else if(pe.openCircuit)statusText=fmt(L"P%d疑似虚接 %.2fA",pe.minPin+1,pe.minAmps);
                else statusText=fmt(L"过流 P%d %.2fA",pe.maxPin+1,pe.maxAmps);
            } else if(lv==PinLevel::Warm) {
                barBg=pal.pinWarmBg;barBd=pal.pinWarmBd;badgeBg=pal.pinWarmBadgeBg;badgeInk=pal.pinWarmBadgeInk;statusInk=pal.pinWarmStatusInk;
                statusText=fmt(L"%.1fA · %s · 偏高",good(p.totalAmps)?p.totalAmps:0.,voltage.c_str());
            } else {
                statusText=fmt(L"%.1fA · %s · 正常",good(p.totalAmps)?p.totalAmps:0.,voltage.c_str());
            }
        }
        c.box({x,y,w,h},barBg,4);
        c.border({x+.5f,y+.5f,w-1,h-1},barBd,4);
        const float badgeW=102.f;
        c.box({x+5,y+3,badgeW,h-6},badgeBg,3);
        txt(x+5,y+3,badgeW,h-6,alertsOnly?L"16Pin 仅提醒":L"16Pin 针脚电流",11,badgeInk,Strong,Center,9);

        const float statusW=detailedBar?154.f:136.f;
        const float pinsX=x+badgeW+11.f;
        const float pinsW=w-badgeW-statusW-20.f;
        const float gap=4.f;
        const float cw=(pinsW-gap*5)/6.f;

        for(int i=0;i<int(PinCount);i++) {
            float cx=pinsX+i*(cw+gap);
            Rect cell{cx,y+2.5f,cw,h-5.f};
            double amp=p.available?p.amps[i]:NA;
            double volt=p.available?p.volts[i]:NA;
            bool pinCrit=good(amp)&&amp>=v.pinCfg.criticalAmps;
            bool pinOpen=good(amp)&&good(p.totalAmps)&&p.totalAmps>=v.pinCfg.openCircuitTotalAmps&&amp<v.pinCfg.openCircuitPinAmps;
            bool pinRisk=good(amp)&&!pinCrit&&(amp>=v.pinCfg.riskAmps||pinOpen);
            bool pinWarm=good(amp)&&!pinCrit&&!pinRisk&&amp>=v.pinCfg.warmAmps;

            Color cBg=lv==PinLevel::Critical?0x451016:pal.pinSafeCellBg;
            Color cBd=lv==PinLevel::Critical?0x7D272E:pal.pinSafeCellBd;
            Color pCol=lv==PinLevel::Critical?0xF2B8BC:pal.pinSafePinInk;
            Color vCol=lv==PinLevel::Critical?0xFFFFFF:pal.pinSafeValInk;
            Color fillCol=pal.pinSafeFill;
            if(pinCrit){cBg=0x6E0B14;cBd=0xFF453A;pCol=0xFFD2CE;vCol=0xFFFFFF;fillCol=0xFF453A;}
            else if(pinRisk){cBg=pal.pinRiskCellBg;cBd=pal.pinRiskCellBd;pCol=pal.pinRiskPinInk;vCol=pal.pinRiskValInk;fillCol=pal.pinRiskFill;}
            else if(pinWarm){cBg=pal.pinWarmCellBg;cBd=pal.pinWarmCellBd;pCol=pal.pinWarmPinInk;vCol=pal.pinWarmValInk;fillCol=pal.pinWarmFill;}

            c.box(cell,cBg,3);
            c.border({cell.x+.5f,cell.y+.5f,cell.w-1,cell.h-1},cBd,3);
            txt(cell.x+4,cell.y,22,cell.h-4,fmt(L"P%d",i+1),10,pCol,Strong,Left,8);
            wstring aStr=good(amp)?fmt(L"%.2fA",amp):dash();
            txt(cell.x+24,cell.y,cell.w-28,cell.h-4,aStr,11,vCol,Number,Right,9);
            float trackW=cell.w-8.f;
            float frac=good(amp)?float(std::clamp(amp/v.pinCfg.riskAmps,0.,1.)):0.f;
            c.box({cell.x+4,cell.bottom()-4.f,trackW,2.2f},lv==PinLevel::Critical?0x5C1D24:pal.pinSafeTrack,1);
            if(frac>0.01f)c.box({cell.x+4,cell.bottom()-4.f,max(2.f,trackW*frac),2.2f},fillCol,1);

            if(cell.has(v.mx,v.my)) {
                wstring detail=fmt(L"12V-2x6 Pin %d    %s",i+1,good(amp)?fmt(L"%.2f A",amp).c_str():L"—");
                if(good(volt))detail+=fmt(L"   ·   %.3f V",volt);
                if(good(amp)&&good(volt))detail+=fmt(L"   ·   %.1f W",amp*volt);
                detail+=fmt(L"   (黄≥%.1fA / 红≥%.1fA / 高危≥%.1fA)",v.pinCfg.warmAmps,v.pinCfg.riskAmps,v.pinCfg.criticalAmps);
                tip(detail);
            }
        }
        txt(x+w-statusW-4,y+2,statusW,h-4,statusText,11,statusInk,Strong,Right,9);
        if(over({x,y,w,h})) {
            bool volts=std::all_of(p.volts.begin(),p.volts.end(),good);
            if(!pe.valid||!volts)explain(readout::pins(pe.valid));
            else if(!p.trustedNative&&!v.pinDrillActive)
                explain({L"16Pin 备用读数",L"未取得经过验证的原生针脚读数。仅显示和提醒。",L"AIDA64 共享内存",
                         L"检查夜神板卡和 NVIDIA NVAPI I²C 驱动。备用读数不会触发自动降功耗或关机。"});
        }
    }

    void windowControls() {
        c.box({1026,0,85,34},pal.bg);
        for(int i=0;i<2;i++) {
            Rect r=controlRect(i);bool hot=r.has(v.mx,v.my);
            if(hot){c.box(r,i?pal.winCloseHover:pal.winMinHover,3);tip(i?L"关闭":L"最小化");}
            c.icon(controls[i],r.x+8,r.y+5,i&&hot?pal.winCloseIconHot:pal.plain);
        }
    }
    void overviewRow(){
        auto r=overviewLink();
        const Page tabPages[]={Page::Home,Page::Processes,Page::Startup};
        const wchar_t* tabLabels[]={L"总览",L"进程",L"启动"};
        const auto& pg=sampleGpu(s,v.resolvedGpu(hw,0));
        bool nvCard=hw.gpus.empty()||hw.gpus[v.resolvedGpu(hw,0)].isNvidia;
        bool warn=(nvCard&&d.series.size()>2&&((v.activeMode()>=SensorMode::Full&&!pg.collecting)||
                  (v.activeMode()>=SensorMode::Gpm&&!pg.hasGpm)));

        for(int i=0;i<3;i++) {
            Rect tr=navTabRect(i);
            bool active=(v.page==tabPages[i]);
            bool hot=tr.has(v.mx,v.my);
            if(active||hot)c.box(tr,active?pal.ovActiveBg:pal.ovHoverBg,5);
            if(active)c.box({tr.x+8,tr.bottom()-3.f,tr.w-16,2.5f},pal.cyan,1.2f);
            txt(tr.x,tr.y,tr.w,tr.h-1.f,tabLabels[i],14,active?pal.ovActiveInk:pal.ink,Strong,Center,11);
            if(hot) {
                if(i==0) {
                    wstring state=warn?pg.status:
                        wstring(v.pmAllowed?L"加长采样":ProfileLabels[int(v.profile)])+L"，每 "+intervalText(v.activeIntervalMs())+L"更新";
                    if(warn&&!v.elevated&&pg.status.find(L"管理员")!=wstring::npos)
                        tip(state+L"   ·   右键「启动与权限」可一次授权永久免 UAC");
                    else
                        tip(state+L"   ·   右键设置   ·   底边可向下拉伸");
                } else if(i==1) {
                    tip(L"进程管理（含真实物理显存 VRAM、三大分类、拖拽框选；切离自动休眠零开销）");
                } else {
                    tip(L"启动应用管理（与 Windows 原版任务管理器双向实时同步）");
                }
            }
        }

        const auto pw=s.totalPower(&hw);
        Rect pwrRect{};
        if(good(pw.watts)) {
            wstring pStr=fmt(L"%.0f W",pw.watts);
            float pW=std::clamp(c.textWidth(pStr,12,Number)+12.f,44.f,66.f);
            pwrRect={r.right()-pW,r.y+6.f,pW,19.f};
            bool pHot=pwrRect.has(v.mx,v.my);
            c.box(pwrRect,pHot?pal.switchHotBg:pal.switchBg,4);
            c.border(pwrRect,pHot?pal.cyan:pal.switchBd,4);
            txt(pwrRect.x,pwrRect.y,pwrRect.w,pwrRect.h,pStr,12,pHot?pal.switchHotInk:pal.ink,Number,Center,9);
        } else {
            Rect wr={r.right()-58.f,r.y+6.f,58.f,19.f};
            txt(wr.x,wr.y,wr.w,wr.h,warn?L"采样受限":L"— W",11,warn?pal.amber:pal.quiet,Normal,Right,9);
            if(over(wr)) {
                if(warn)explain(readout::module(!pg.hasGpm?Sm:Ray,gpuInfo(v.resolvedGpu(hw,0)),pg,v,first()));
                else explain(readout::package(s));
            }
        }
        if(pwrRect.w>0&&pwrRect.has(v.mx,v.my)) {
            if(pw.fromPsu()) {
                const wchar_t* tag=pw.source==PowerSource::PsuOutput?L"电源直流输出实测":
                                   pw.source==PowerSource::PsuInput?L"电源交流输入实测":L"数字电源实测";
                tip(fmt(L"%s整机功耗 %.0f W",tag,pw.watts));
            } else {
                wstring parts;
                if(pw.hasCpu)parts+=fmt(L"CPU %.0f W%s",pw.cpuW,s.pkgFromEmi?L" (EMI)":L"");
                for(size_t i=0;i<s.gpus.size();i++) {
                    if(!good(s.gpus[i].watts)||s.gpus[i].watts<0)continue;
                    if(pw.hasCpu&&i<hw.gpus.size()&&hw.gpus[i].kind!=GpuKind::Discrete)continue;
                    if(!parts.empty())parts+=L" + ";
                    wstring gLabel=i<hw.gpus.size()?hw.gpus[i].shortLabel:fmt(L"GPU %zu",i);
                    parts+=fmt(L"%s %.0f W",gLabel.c_str(),s.gpus[i].watts);
                }
                if(pw.hasCpu)
                    tip(fmt(L"核心总功耗 %.0f W = %s   ·   不含主板/外设与电源效率损耗",pw.watts,parts.c_str()));
                else
                    tip(fmt(L"仅显卡合计 %.0f W（%s，未读到 CPU 功耗）",pw.watts,parts.c_str()));
                if(!pw.hasCpu) {
                    auto t=readout::package(s);
                    t.title=L"仅统计 GPU 功耗";
                    explain(std::move(t));
                } else {
                    for(size_t i=0;i<hw.gpus.size();i++)if(hw.gpus[i].kind==GpuKind::Discrete&&
                        (i>=s.gpus.size()||!good(s.gpus[i].watts))){
                        auto t=readout::graphicsSensor(s,&hw.gpus[i],true);
                        t.title=L"未计入 "+hw.gpus[i].shortLabel+L" 的功耗";
                        explain(std::move(t));break;
                    }
                }
            }
        }
    }
    void sidebar(){
        overviewRow();
        auto sl=computeSideLayout(hw,lh,v.sideScroll);
        auto hl=computeHomeLayout(hw,v,&s,lh);
        uint32_t visGpus=hl.visibleMask();
        const bool multiGpu=hw.gpus.size()>1;
        auto bandwidth=[](double bytes){
            if(!good(bytes))return dash();
            double k=bytes*.008;
            if(k>=1000000)return unit(k/1000000,L" Gbps",2);
            if(k>=1000)return unit(k/1000,L" Mbps",k>=10000?1:2);
            return unit(k,L" Kbps",1);
        };

        float maxScroll=max(0.f,sl.totalH-sl.clipH);
        float sc=sl.scrollable?std::clamp(v.sideScroll,0.f,maxScroll):0.f;

        if(sl.scrollable)c.setClip({0,sl.viewTop,243,sl.clipH});
        for(size_t i=0;i<sl.entries.size();i++) {
            const auto& e=sl.entries[i];
            float y=sl.viewTop+float(i)*82.f-sc;
            if(y+80.f<sl.viewTop||y>sl.viewTop+sl.clipH)continue;
            Rect r{8,y,233,80};
            float x=r.x+9;
            bool selected=false;
            if(e.page==Page::Cpu)selected=v.page==Page::Cpu;
            else if(e.page==Page::Ram)selected=v.page==Page::Ram;
            else if(e.page==Page::Disk)selected=v.page==Page::Disk&&(v.focusDisk<0||v.focusDisk==e.subIndex);
            else if(e.page==Page::Net)selected=v.page==Page::Net&&v.activeNic==e.subIndex;
            else if(e.page==Page::Gpu)selected=v.page==Page::Gpu&&v.activeGpu==e.subIndex;

            bool inOv=(e.page==Page::Gpu&&multiGpu&&v.page==Page::Home&&((visGpus>>e.subIndex)&1u));
            bool hot=r.has(v.mx,v.my)&&v.my>=sl.viewTop&&v.my<sl.viewTop+sl.clipH;
            Color back=selected?pal.sideSelBg:hot?pal.sideHotBg:inOv?pal.sideInOvBg:pal.bg;
            Color edge=selected?pal.sideSelEdge:hot?pal.sideHotEdge:inOv?pal.sideInOvEdge:pal.sideEdge;
            auto panel=Rect{r.x,y+11,r.w,68};
            group(panel,edge,back);

            wstring label,model,reading,aux;
            Color col=pal.cyan,fill=pal.cpuFill;
            Fn f;double maximum=100,heat=NA;
            if(e.page==Page::Cpu) {
                label=L"CPU";model=hw.cpu;heat=s.cpuT;
                reading=percentText(s.cpu)+L"    "+unit(s.ghz,L" GHz",2);
                f=[](auto& a){return a.cpu;};
            } else if(e.page==Page::Ram) {
                label=L"内存";col=pal.blue;fill=pal.memFill;
                if(!hw.ram.empty())model=hw.ram[0].model;
                for(double rt:s.ram.temp)heat=max(heat,rt);
                reading=number(s.ram.used/1024,1)+L" / "+unit(s.ram.total/1024,L" GB",1)+L"  ("+percentText(s.ram.pct)+L")";
                f=[](auto& a){return a.ram.pct;};
            } else if(e.page==Page::Disk) {
                int k=e.subIndex;col=pal.green;fill=pal.driveFill;
                if(k>=int(hw.disk.size())){
                    txt(x,y+10,212,50,L"无物理磁盘",13,pal.quiet);
                    if(hot)explain(readout::system(readout::SystemItem::Storage));
                    continue;
                }
                auto& z=hw.disk[k];heat=s.disk[k].temp;
                label=fmt(L"磁盘 %u (%s)",z.index,z.drive.c_str());model=z.model;
                reading=z.kind+L" ("+z.bus+L")    "+percentText(s.disk[k].active);
                f=[k](auto& a){return a.disk[k].active;};
            } else if(e.page==Page::Net) {
                int k=e.subIndex;col=pal.rose;fill=pal.netFill;
                if(k<int(hw.nics.size())) {
                    label=hw.nics[k].wifi?L"WLAN":(hw.nics.size()>1?fmt(L"以太网 %d",k+1):wstring(L"以太网"));
                    model=hw.nics[k].name;aux=hw.nics[k].alias;
                    uint64_t luid=hw.nics[k].luid;
                    f=[k,luid](auto& a){
                        if(luid&&a.nics[k].luid&&a.nics[k].luid!=luid)return NA;
                        return good(a.nics[k].up)&&good(a.nics[k].down)?a.nics[k].up+a.nics[k].down:NA;
                    };
                } else {
                    label=L"以太网";model=hw.nic;aux=hw.nicAlias;
                    f=[](auto& a){return good(a.up)&&good(a.down)?a.up+a.down:NA;};
                }
                maximum=ceiling(peak(f));
            } else if(e.page==Page::Gpu) {
                int k=e.subIndex;
                const auto& g=sampleGpu(s,k);
                if(k<int(hw.gpus.size())) {
                    const auto& info=hw.gpus[k];
                    label=info.shortLabel;model=info.name;
                    if(info.kind==GpuKind::Integrated&&model.find(L"核显")==wstring::npos)model+=L" (核显)";
                    col=gpuStroke(info,pal);fill=gpuFill(info,pal);
                } else {
                    label=L"GPU 0";model=hw.gpu;col=pal.purple;fill=pal.gpuFill;
                }
                heat=g.temp;
                double memVal=good(g.memory)?g.memory:g.shared;
                reading=percentText(g.load)+L"    "+unit(memVal/1024,L" GB",1);
                f=[k](auto& a){return sampleGpu(a,k).load;};
            }
            legend(x+1,y+11,213,model,12,selected?pal.sideSelTitle:pal.sideTitle,Number,9);
            plot({x,y+25,58,44},f,label,col,fill,maximum,5,4,-1,true);
            if(inOv) {
                float lw=min(82.f,c.textWidth(label,14,Strong)+2);
                txt(x+68,y+21,lw,24,label,14,pal.ink,Strong,Left,11);
                c.box({x+68+lw+4,y+25,28,15},fill,3);
                txt(x+68+lw+4,y+25,28,15,L"总览",10,col,Strong,Center,8);
            } else {
                txt(x+68,y+(e.page==Page::Net?18:21),105,24,label,15,pal.ink,Strong,Left,11);
            }
            txt(x+167,y+(e.page==Page::Net?18:21),48,24,e.page==Page::Net?aux:temp(heat),13,
                e.page==Page::Net?pal.plain:thermal(heat,pal.muted,pal),Number,Right,10);
            if(e.page==Page::Net){
                double up=e.subIndex<int(MaxNics)&&e.subIndex<int(hw.nics.size())?s.nics[e.subIndex].up:s.up;
                double dn=e.subIndex<int(MaxNics)&&e.subIndex<int(hw.nics.size())?s.nics[e.subIndex].down:s.down;
                txt(x+68,y+39,148,17,L"发送   "+bandwidth(up),12,pal.netUpTxt,Normal,Left,9);
                txt(x+68,y+55,148,17,L"接收   "+bandwidth(dn),12,pal.netDnTxt,Normal,Left,9);
            } else txt(x+68,y+46,148,23,reading,14,pal.plain,Number,Left,10);
            if(hot&&v.my<y+22)tip(model);
            if(hot) {
                using I=readout::SystemItem;
                const bool graph=v.mx<x+65&&v.my>=y+24;
                const bool bottom=v.my>=y+45&&!graph;
                const bool missingGraph=graph&&(!good(f(s))||points.empty());
                const bool tempArea=v.mx>=x+162&&v.my>=y+20&&v.my<y+46;
                if(e.page==Page::Cpu){
                    if(tempArea&&!good(heat))explain(readout::cpuTemp(s));
                    else if(missingGraph||(bottom&&!good(s.cpu)))explain(readout::system(I::Cpu,first()));
                    else if(bottom&&!good(s.ghz))explain(readout::system(I::Speed,first()));
                } else if(e.page==Page::Ram){
                    if(tempArea&&!good(heat))explain(readout::dimm(s));
                    else if(v.my<y+22&&(model.empty()||model.find(L"Unknown")!=wstring::npos))explain(readout::system(I::Firmware));
                    else if(missingGraph||(bottom&&(!good(s.ram.used)||!good(s.ram.total)||!good(s.ram.pct))))explain(readout::system(I::Memory));
                } else if(e.page==Page::Disk){
                    if(tempArea&&!good(heat))explain(readout::driveTemp(s,s.disk[e.subIndex]));
                    else if(missingGraph||(bottom&&!good(s.disk[e.subIndex].active)))explain(readout::system(I::DiskIo,first()));
                    else if(bottom&&hw.disk[e.subIndex].bus.empty())explain(readout::system(I::Storage));
                } else if(e.page==Page::Net){
                    if(missingGraph||hw.nics.empty()||(!graph&&v.my>=y+39&&!good(f(s))))
                        explain(readout::system(I::Network,first()&&!hw.nics.empty()));
                } else if(e.page==Page::Gpu){
                    const auto& g=sampleGpu(s,e.subIndex);
                    if(tempArea&&!good(heat))explain(readout::graphicsSensor(s,gpuInfo(e.subIndex),false));
                    else if(missingGraph||(bottom&&!good(g.load)))explain(readout::wddm(L"GPU 利用率",first()));
                    else if(bottom&&!good(g.memory)&&!good(g.shared))explain(readout::wddm(L"显存"));
                }
            }
        }
        if(sl.scrollable) {
            c.clearClip();
            // 极细滚动条
            float trackH=sl.clipH-6.f;
            float thumbH=max(30.f,trackH*(sl.clipH/sl.totalH));
            float thumbY=sl.viewTop+3.f+(maxScroll>0?(trackH-thumbH)*(sc/maxScroll):0.f);
            c.box({244,sl.viewTop+3.f,4,trackH},pal.scrollTrack,2);
            c.box({244,thumbY,4,thumbH},pal.scrollThumb,2);
            // 底部防溢出提示条
            Rect foot{8,lh-17.f,233,15};
            c.box(foot,pal.sideFootBg,4);
            c.border(foot,pal.sideFootBd,4);
            wstring msg=sl.hiddenBelow>0?fmt(L"▼ 下方还有 %d 项设备（滚轮/拉伸展开）",sl.hiddenBelow):
                        sl.hiddenAbove>0?fmt(L"▲ 上方还有 %d 项设备（滚轮上翻）",sl.hiddenAbove):
                                         L"滚轮浏览全部设备 · 底边向下拉伸";
            txt(foot.x+4,foot.y,foot.w-8,foot.h,msg,10,pal.sideFootInk,Strong,Center,8);
        }
    }
    void title(const wstring& name,const wstring& model,const wstring& right,Color tint) {
        mainGroup(19,lh-8.f,name,model,right,tint,true);
    }
    void metric(float x,float y,float w,const wstring& label,const wstring& value,Color col,int size=24) {
        txt(x,y,w,20,label,13,pal.muted,Normal,Left,10);
        txt(x,y+19,w,34,value,size,col,Number,Left,13);
    }
    void metric(float x,float y,float w,const wstring& label,const wstring& value,int size=24) {
        metric(x,y,w,label,value,pal.ink,size);
    }
    // Fit the text with the same GDI font and scale as the live chart. Keep
    // English identifiers together and never cover the cursor or window edges.
    void drawIssue() {
        const float maxText=390.f;
        vector<std::pair<int,wstring>> rows;
        float width=300;
        auto split=[&](int field,const wstring& value){
            auto token=[](wchar_t c){return (c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
                (c>=L'0'&&c<=L'9')||c==L'-'||c==L'_'||c==L'.';};
            for(size_t from=0;from<value.size();) {
                const size_t end=min(value.find(L'\n',from),value.size());
                if(end==from){++from;continue;}
                size_t left=from+1,right=end;
                if(c.textWidth(value.substr(from,end-from),13,Normal)<=maxText)left=right;
                while(left<right){
                    auto mid=(left+right+1)/2;
                    if(c.textWidth(value.substr(from,mid-from),13,Normal)<=maxText)left=mid;
                    else right=mid-1;
                }
                auto stop=left;
                if(stop<end){
                    while(stop>from&&token(value[stop])&&token(value[stop-1]))--stop;
                    if(stop==from)stop=left;
                    if(stop>from+1&&wcschr(L"，。！？、」）…",value[stop]))--stop;
                    if(stop>from+1&&value[stop-1]==L'「')--stop;
                }
                auto row=value.substr(from,stop-from);
                width=max(width,c.textWidth(row,13,Normal)+73);
                rows.emplace_back(field,std::move(row));
                from=value.find_first_not_of(L" \n",stop);
            }
        };
        split(0,issue.reason);split(1,issue.source);split(2,issue.action);
        width=max(width,c.textWidth(issue.title,15,Strong)+42);
        const float height=55+20.f*rows.size();
        const float ceiling=v.attribution?creditBoundsFor(lh).y-8.f:lh-8.f;
        float x=std::clamp(v.mx-22.f,8.f,1112.f-width);
        float y=v.my+22.f;
        if(y+height>ceiling)y=v.my-height-15.f;
        y=std::clamp(y,8.f,max(8.f,ceiling-height));
        issue.bounds={x,y,width,height};
        c.box({x,y+3,width,height},0x000000,7,.12f);
        c.box(issue.bounds,pal.tipBg,7);c.border(issue.bounds,pal.tipBd,7);
        const Color accent=v.darkTheme?0x75D5FF:0x92E1FF;
        c.box({x+14,y+11,3,15},accent,1);
        txt(x+25,y+5,width-36,26,issue.title,15,pal.tipInk,Strong);
        c.line(x+14,y+34,x+width-14,y+34,pal.tipBd,1);
        const wchar_t* keys[]={L"原因",L"来源",L"操作"};
        int prev=-1;
        float top=y+38;
        for(const auto& row:rows) {
            if(row.first!=prev) {
                if(prev>=0)top+=4;
                txt(x+14,top,38,20,keys[row.first],12,accent,Strong);
                prev=row.first;
            }
            txt(x+54,top,width-66,20,row.second,13,pal.tipInk);
            top+=20;
        }
    }
    void overlay() {
        if(v.samplingFailed) {
            drawSamplingFailedOverlay(c,v,lh);
            return;
        }
        if(v.shutdownDeadline) {
            auto now=GetTickCount64();
            unsigned remSec=v.shutdownDeadline>now?unsigned((v.shutdownDeadline-now+999)/1000):0;
            Rect box=shutdownOverlayRect(lh);
            // L03：硬件裁剪 + 内缩 1px 描边，确保全部红色边框与抗锯齿像素严格落在 toPxRect(box, scale) 命中区内零溢出！
            c.setClip(box);
            c.box(box,0x3A080D,8);
            Rect inner{box.x+1.f,box.y+1.f,box.w-2.f,box.h-2.f};
            c.border(inner,0xFF3B30,7.f,1.5f);
            int dispGpu=max(0,v.shutdownGpu);
            wstring txtMsg=v.pinDrillActive
                ? fmt(L"【演习·不关机】GPU %d · Pin %d 模拟 %.2fA，%u 秒后结束演习",dispGpu,v.shutdownPin+1,v.shutdownAmps,remSec)
                : fmt(L"高危过流！GPU %d · Pin %d 达 %.2fA，%u 秒后降功耗并关机",dispGpu,v.shutdownPin+1,v.shutdownAmps,remSec);
            txt(box.x+14,box.y,box.w-132,box.h,txtMsg,14,0xFFFFFF,Strong,Left,11);
            Rect btn=shutdownCancelRect(lh);
            bool hot=v.mxPx>=0?toPxRect(btn,v.viewScale).has(v.mxPx,v.myPx):btn.has(v.mx,v.my);
            c.box(btn,hot?0xFFFFFF:0xFF3B30,5);
            txt(btn.x,btn.y,btn.w,btn.h,L"取消关机",13,hot?0xB92323:0xFFFFFF,Strong,Center,10);
            c.clearClip();
            return;
        }
        if(!v.banner.empty()) {
            auto w=min(854.f,40.f+float(v.banner.size())*15);
            c.box({560-w/2,lh-62.f,w,45},pal.tipBg,9);c.border({560-w/2,lh-62.f,w,45},pal.tipBd,9);
            txt(573-w/2,lh-59.f,w-26,39,v.banner,15,pal.tipInk,Normal,Center,11);return;
        }
        if(hint.empty())return;
        float w=34;for(auto k:hint)w+=k>255?13.5f:8.1f;
        w=std::clamp(w,92.f,653.f);
        float flipY=(v.page==Page::Processes||v.page==Page::Startup)?115.f:62.f;
        float x=std::clamp(hx-w/2,8.f,1112-w),y=hy<flipY?hy+24:hy-53;
        c.box({x,y,w,36},pal.tipBg,7);c.border({x,y,w,36},pal.tipBd,7);
        txt(x+9,y+1,w-18,34,hint,13,pal.tipInk,Normal,Center,10,true);
    }
    void processorPlots(bool detail,float topY,float gridH) {
        int n=int(hw.threads);
        for(int i=0;i<n;i++){
            Rect b=threadRect(i,detail,n,topY,gridH);
            auto label=fmt(L"逻辑处理器 %d",i);
            plot(b,[i](const Sample& q){return q.thread[i];},label,pal.cyan,pal.cpuFill,100,6,10);
            bool hot=b.has(v.mx,v.my);
            if(detail&&i==v.focusThread)c.border({b.x+.5f,b.y+.5f,b.w-1,b.h-1},pal.cyan,0,1.5f);
            if(v.cpuLabels||hot){
                auto text=hot?fmt(L"%d   %s",i,percentText(s.thread[i]).c_str()):percentText(s.thread[i]);
                txt(b.x+4,b.y+1,b.w-9,min(19.f,b.h-2),text,detail?13:11,pal.cpuThreadTxt,Number,Right,9);
            }
        }
    }
    void modulePlot(Rect cell,int id,int gpuIdx,bool big=false,bool choose=false) {
        float labelHeight=big?23.f:17.f;
        bool isMem=id==Dedicated||id==Shared;
        const GpuInfo* info=gpuIdx>=0&&size_t(gpuIdx)<hw.gpus.size()?&hw.gpus[gpuIdx]:nullptr;
        const auto& g=sampleGpu(s,gpuIdx);
        double vramCap=info?info->vramTotal:hw.vramTotal;
        double sharedCap=info?info->sharedLimit:hw.sharedLimit;
        double top=id==Dedicated?vramCap:id==Shared?sharedCap:100.;
        double current=moduleValue(g,id);
        wstring name=ModuleNames[id];
        wstring val=percentText(current,true);
        if(isMem){
            auto p=good(current)&&top>0?percent(current*100/top):NA;
            val=big?unit(current/1024,L" GB",2)+L" / "+unit(top/1024,L" GB",1)+L"   "+percentText(p,true):
                    percentText(p,true);
        }
        Color stroke=info?gpuStroke(*info,pal):pal.purple;
        Color fill=info?gpuFill(*info,pal):pal.gpuFill;
        Color valCol=info?gpuTitleColor(*info,pal):pal.gpuVal;
        auto x=cell.x,y=cell.y,w=cell.w;
        Rect head{x,y,w,labelHeight};
        bool hot=head.has(v.mx,v.my);
        if(hot)c.box(head,pal.modHeadHot,2);
        float offset=0;
        if(choose){
            c.line(x+1,y+10,x+5,y+14,pal.muted,1);
            c.line(x+5,y+14,x+9,y+10,pal.muted,1);offset=14;
        }
        float valueW=big?(isMem?225.f:95.f):54.f;
        txt(x+offset,y,w-valueW-offset,labelHeight,name,big?14:12,hot?stroke:pal.plain,Normal,Left,9);
        txt(x+w-valueW,y,valueW-1,labelHeight,val,big?14:12,hot?stroke:valCol,Number,Right,9);
        if(hot){
            wstring htip=helpFor(id);
            if(htip.empty())htip=name;
            if(isMem)htip=integer(current)+L" / "+integer(top)+L" MB";
            if(detailed(id)){
                if(g.detailAt&&s.ms>=g.detailAt)
                    htip+=fmt(L"   ·   %.1f 秒前采集",(s.ms-g.detailAt)/1000.);
                else if(v.activeMode()<SensorMode::Full)htip+=L"   ·   切到全项常开可采集";
                else htip+=L"   ·   "+g.status;
            }
            tip(choose?L"点击更换模块   ·   "+htip:htip);
        }
        plot({x,y+labelHeight,w,max(10.f,cell.h-labelHeight)},
             [id,gpuIdx](const Sample& q){return moduleValue(sampleGpu(q,gpuIdx),id);},
             name,stroke,fill,top,big?12:8,big?10:6,id,false,isMem?L"MB":L"%",0,gpuIdx);
        if(over(cell)&&(!good(current)||(isMem&&!(top>0))||points.empty()))
            explain(readout::module(id,info,g,v,first()));
    }
    const PinPower& effectivePins(int gi) const {
        if(v.pinDrillActive&&v.drillGpu==gi&&v.drillPins.available)return v.drillPins;
        return sampleGpu(s,gi).pins;
    }
    void home() {
        auto hl=computeHomeLayout(hw,v,&s,lh);
        auto meta=percentText(s.cpu)+L"     "+unit(s.ghz,L" GHz",2)+L"     "+temp(s.cpuT);
        mainGroup(hl.cpuY,hl.cpuY+hl.cpuH,L"CPU",hw.cpu,meta,pal.cpuTitle,true);
        const int cpuPart=summaryPart(1023.f,hl.cpuY,meta);
        if(cpuPart==0&&!good(s.cpu))explain(readout::system(readout::SystemItem::Cpu,first()));
        if(cpuPart==1&&!good(s.ghz))explain(readout::system(readout::SystemItem::Speed,first()));
        if(cpuPart==2&&!good(s.cpuT))explain(readout::cpuTemp(s));
        processorPlots(false,hl.cpuY+20.f,max(80.f,hl.cpuH-30.f));

        v.switcherRects.fill({});
        const bool multiGpu=hw.gpus.size()>1;
        for(const auto& box:hl.gpus) {
            int gi=box.gpuIndex;
            const auto& g=sampleGpu(s,gi);
            const GpuInfo* info=size_t(gi)<hw.gpus.size()?&hw.gpus[gi]:nullptr;
            wstring titleStr=multiGpu?(info?info->shortLabel:fmt(L"GPU %d",gi)):wstring(L"GPU");
            wstring modelStr=info?info->name:hw.gpu;
            const bool showMemory=!info||info->kind!=GpuKind::Npu;
            wstring metricsStr=percentText(g.load)+L"　"+unit(g.watts,L" W");
            if(showMemory)metricsStr+=L"　核心 "+temp(g.temp)+L"　显存 "+temp(g.memTemp);
            else metricsStr+=L"　"+temp(g.temp);
            wstring badge;Color bBg=0,bInk=0;
            if(box.hasPinBar){badge=L"夜神 16Pin";bBg=pal.badgeAstralBg;bInk=pal.badgeAstralInk;}
            else if(info&&info->kind==GpuKind::Integrated){badge=L"核显";bBg=pal.igpuFill;bInk=pal.igpuTitle;}
            else if(info&&info->kind==GpuKind::Npu){badge=L"NPU";bBg=pal.npuFill;bInk=pal.npuTitle;}
            Rect sw=mainGroup(box.y,box.y+box.h,titleStr,modelStr,metricsStr,
                      info?gpuTitleColor(*info,pal):pal.gpuTitle,false,multiGpu,badge,bBg,bInk);
            const int part=summaryPart(RightX-1,box.y,metricsStr,L"　");
            if(part==0&&!good(g.load))explain(readout::wddm(L"GPU 利用率",first()));
            if(part==1&&!good(g.watts))explain(readout::graphicsSensor(s,info,true));
            if(part==2)coreTip(g,info);
            if(part==3&&showMemory)memoryTip(g,info);
            if(multiGpu&&box.slotIndex>=0&&size_t(box.slotIndex)<MaxGpus)v.switcherRects[box.slotIndex]=sw;
            if(box.hasPinBar)pinBar(gi,X,box.y+16.f,W,false);
            for(int i=0;i<int(box.modules.size());i++) {
                modulePlot(homeGpuModuleRect(box,i),box.modules[i],gi);
            }
        }
    }
    void cpu() {
        const float bottomY=lh-8.f;
        const float footerH=152.f;
        const float gridTop=79.f;
        const float gridH=max(260.f,bottomY-footerH-gridTop);
        const float footY=gridTop+gridH;
        mainGroup(19,bottomY,L"CPU",hw.cpu,fmt(L"%u 核心    %u 线程",hw.cores,hw.threads),pal.cpuTitle,true);
        txt(X,44,490,23,fmt(L"%d 秒内的利用率 %%    ·    %u 个逻辑处理器",v.span,hw.threads),13,pal.muted);
        txt(X+W-186,44,185,23,L"100%",13,pal.muted,Number,Right);
        processorPlots(true,gridTop,gridH);
        txt(X,footY+4,124,21,fmt(L"%d 秒前",v.span),12,pal.muted);
        txt(X+W-140,footY+4,139,21,L"现在",12,pal.muted,Normal,Right);
        metric(X,footY+34,111,L"利用率",percentText(s.cpu,true),pal.ink,25);
        metric(X+120,footY+34,130,L"速度",unit(s.ghz,L" GHz",2),pal.ink,25);
        metric(X+258,footY+34,92,L"温度",temp(s.cpuT),thermal(s.cpuT,pal.ink,pal),25);
        metric(X,footY+96,226,L"正常运行时间",uptime(s.ms),pal.ink,20);
        metric(X+258,footY+96,106,L"封装功耗",unit(s.pkgW,L" W"),pal.ink,20);
        if(!good(s.cpu))unavailable({X,footY+34,111,54},readout::SystemItem::Cpu);
        if(!good(s.ghz))unavailable({X+120,footY+34,130,54},readout::SystemItem::Speed);
        if(!good(s.cpuT)&&over({X+258,footY+34,92,54}))explain(readout::cpuTemp(s));
        if(!good(s.pkgW)&&over({X+258,footY+96,106,54}))explain(readout::package(s));
        if(!hw.baseMHz)unavailable({X+370,footY+31,204,27},readout::SystemItem::Speed);
        if(hw.isAmdCpu&&(!good(s.ccd1)||!good(s.ccd2))&&over({X+370,footY+118,204,27}))
            explain(readout::aida(s,L"CCD 温度",L"TCCD1 / TCCD2",L"对应 CCD 温度",
                L"没有收到全部 CCD 温度。单 CCD 处理器不会有第二组读数。"));
        if(!good(s.cpu))unavailable({X+566,footY+27,275,28},readout::SystemItem::Cpu);
        const wstring k3=hw.isAmdCpu?L"CCD 1 / 2":L"物理核数";
        const wstring v3=hw.isAmdCpu?(temp(s.ccd1)+L" / "+temp(s.ccd2)):to_wstring(hw.cores);
        const wstring keys[]={L"基准速度",L"内核 / 线程",L"进程",k3};
        const wstring vals[]={hw.baseMHz?unit(hw.baseMHz/1000.,L" GHz",2):dash(),fmt(L"%u / %u",hw.cores,hw.threads),
             to_wstring(d.processes),v3};
        for(int i=0;i<4;i++){
            txt(X+370,footY+31.f+i*29,89,27,keys[i],13,pal.muted);
            txt(X+456,footY+31.f+i*29,115,27,vals[i],14,pal.plain,Number,Left,11);
        }
        float a=X+566;
        txt(a,footY+27,200,25,L"总负载",14,pal.plain);
        txt(a+188,footY+27,86,25,percentText(s.cpu,true),15,pal.cyan,Number,Right);
        plot({a,footY+55,274,90},[](const Sample& z){return z.cpu;},L"CPU 总负载",pal.cyan,pal.cpuFill,100,12,10);
    }
    void gpu() {
        int gi=std::clamp(v.activeGpu,0,max(0,int(hw.gpus.size())-1));
        const GpuInfo* info=size_t(gi)<hw.gpus.size()?&hw.gpus[gi]:nullptr;
        const auto& g=sampleGpu(s,gi);
        const float bottomY=lh-8.f;
        const bool hasPin=v.show16Pin&&((info&&info->hasAstral16Pin)||effectivePins(gi).available);
        wstring titleStr=info?info->shortLabel:wstring(L"GPU");
        wstring modelStr=info?info->name:hw.gpu;
        mainGroup(19,bottomY,titleStr,modelStr,bus(g,info),info?gpuTitleColor(*info,pal):pal.gpuTitle,true);
        if((!info||info->kind!=GpuKind::Npu)&&(!g.gen||!g.width))
            unavailable({945,5,82,28},readout::SystemItem::Pcie);
        if(v.gpuGrid){
            HomeGpuBox fake{};
            fake.gpuIndex=gi;fake.y=19.f;fake.h=bottomY-19.f;fake.hasPinBar=hasPin;fake.cols=5;
            fake.modules=info?modulesForGpu(*info):vector<int>{ThreeD,CopyBusy,Dedicated,Shared,Bandwidth,Sm,Occupancy,Tensor,Ray,Dram,Float32,Float16,Float64,IntMath,Fma,Compute,Pixel,Vertex,Flow,Jpg,Enc1,Enc2,Enc3,Dec1,Dec2};
            if(hasPin)pinBar(gi,X,40.f,W,true);
            float gTop=hasPin?74.f:42.f;
            int rows=max(1,(int(fake.modules.size())+4)/5);
            float dy=(bottomY-8.f-gTop)/rows;
            for(int i=0;i<int(fake.modules.size());i++) {
                Rect cell{X+(W+11)/5*(i%5),gTop+dy*(i/5),(W+11)/5-11,dy-4};
                modulePlot(cell,fake.modules[i],gi);
            }
            return;
        }
        float extra=max(0.f,lh-620.f);
        float pinReserve=hasPin?34.f:0.f;
        float topY=43.f;
        float rH=130.f+extra*0.30f;
        for(int i=0;i<4;i++) {
            Rect cell{X+(W+12)/2*(i%2),topY+rH*(i/2),(W-12)/2,rH-7.f};
            const bool fixed=v.fixedGpuSlot(hw,i);
            modulePlot(cell,fixed?int(WddmCompute):v.slots[i],gi,true,!fixed);
        }
        float memTop=topY+2*rH+9.f;
        float memH=max(64.f,82.f+extra*0.18f-pinReserve*0.5f);
        modulePlot({X,memTop,W,memH},Dedicated,gi,true);
        modulePlot({X,memTop+memH+7.f,W,memH},Shared,gi,true);
        float footY=memTop+2*memH+12.f;
        txt(X,footY,200,21,fmt(L"%d 秒前",v.span),12,pal.muted);
        txt(X+W-117,footY,116,21,L"现在",12,pal.muted,Normal,Right);
        if(hasPin) {
            pinBar(gi,X,footY+22.f,W,true);
            footY+=32.f;
        }
        float statY=max(footY+26.f,bottomY-95.f);
        metric(X,statY,119,L"利用率",percentText(g.load,true),pal.ink,23);
        metric(X+123,statY,144,L"专用显存",unit(g.memory/1024,L" GB",2),pal.ink,23);
        metric(X+279,statY,151,L"共享显存",good(g.shared)?integer(g.shared)+L" MB":dash(),pal.ink,23);
        metric(X+431,statY,122,L"板卡功耗",unit(g.watts,L" W"),pal.ink,23);
        metric(X+574,statY,110,L"核心温度",temp(g.temp),thermal(g.temp,pal.ink,pal),23);
        metric(X+714,statY,120,L"显存温度",temp(g.memTemp),thermal(g.memTemp,pal.ink,pal),23);
        if(over({X,statY-2,119,58})){
            if(good(g.load))tip(L"Windows 报告的最忙引擎占用率");
            else explain(readout::wddm(L"GPU 利用率",first()));
        }
        if(!good(g.memory)&&over({X+123,statY,144,54}))explain(readout::wddm(L"专用显存"));
        if(!good(g.shared)&&over({X+279,statY,151,54}))explain(readout::wddm(L"共享显存"));
        if(!good(g.watts)&&over({X+431,statY,122,54}))explain(readout::graphicsSensor(s,info,true));
        if(over({X+574,statY,110,54}))coreTip(g,info);
        if(over({X+714,statY,120,54}))memoryTip(g,info);
        if(info&&info->isNvidia&&over({X,bottomY-32.f,510,28})){
            if(v.activeMode()>=SensorMode::Full&&!g.collecting)explain(readout::module(Ray,info,g,v,first()));
            else if(v.activeMode()>=SensorMode::Gpm&&!g.hasGpm)explain(readout::module(Occupancy,info,g,v,first()));
        }
        wstring infoLine=g.status;
        if(g.collecting)infoLine+=L"    ·    光追与着色器每 "+intervalText(g.detailMs)+L"采集";
        txt(X,bottomY-32.f,510,28,infoLine,13,pal.muted,Normal,Left,10);
        txt(X+511,bottomY-32.f,W-511,28,L"点击上方图表名称可更换监控模块",13,pal.muted,Normal,Right,10);
    }
    void memory() {
        const auto& m=s.ram;
        const float bottomY=lh-8.f;
        const float extra=max(0.f,lh-620.f);
        wstring model=hw.ram.empty()?L"物理内存":hw.ram[0].model;
        unsigned speed=hw.ram.empty()?0:hw.ram[0].mt;
        title(L"内存",model,unit(hw.installed/1024,L" GB")+L"   /   "+(speed?fmt(L"%u MT/s",speed):dash()),pal.blue);
        using I=readout::SystemItem;
        if(!speed||!good(hw.installed))unavailable({798,5,228,28},I::Firmware);
        const float chartH=177.f+min(90.f,extra*0.25f);
        for(int i=0;i<2;i++) {
            float bx=X+426*i,x=bx+16;
            group({bx,57,415,chartH});
            Color tint=i?pal.cyan:pal.blue;
            legend(x,57,175,i?L"已用物理内存":L"内存使用率",15,pal.plain,Strong);
            txt(x+184,68,199,30,i?integer(m.used)+L" MB":unit(m.pct,L"%",2),21,tint,Number,Right);
            Fn f=i?Fn([](auto& a){return a.ram.used;}):Fn([](auto& a){return a.ram.pct;});
            if(!good(f(s)))unavailable({bx,49,415,55},I::Memory);
            double range=i?max(256.,m.total*.0025):100.;
            double low=i?max(0.,floor((m.used-range*.5)/64)*64):0,high=i?low+range:100;
            if(i) {
                double mn=m.used,mx=m.used;
                for(auto& z:d.series)if(recent(z)&&good(f(z))){mn=min(mn,f(z));mx=max(mx,f(z));}
                low=max(0.,floor((mn-range*.33)/64)*64);high=min(m.total,max(low+range,ceil((mx+range*.33)/64)*64));
            }
            plot({x,104,383,chartH-83.f},f,i?L"已用内存":L"内存使用率",tint,i?pal.cpuFill:pal.memFill,high,12,10,-1,false,i?L"MB":L"%",low);
            txt(x,57+chartH-32.f,383,22,i?integer(low)+L" – "+integer(high)+L" MB":L"0 – 100%",12,pal.muted);
        }
        float compY=57+chartH+21.f;
        group({X,compY,W,118});
        legend(X+16,compY,154,L"内存组合",15,pal.plain,Strong);
        txt(X+144,compY+9,685,27,L"可用  "+integer(m.available)+L" MB      已提交  "+integer(m.commit)+L" / "+integer(m.limit)+
            L" MB      硬件保留  "+integer(good(hw.installed)&&good(m.total)?hw.installed-m.total:NA)+L" MB",13,pal.plain,Normal,Right,10);
        double parts[]={m.active,m.modified,m.standby,m.free};
        const wchar_t* titles[]={L"使用中",L"已修改",L"备用",L"空闲"};
        if(!good(m.available)||!good(m.commit)||!good(m.limit)||!good(m.total))
            unavailable({X+144,compY+9,685,27},I::Memory);
        else if(!good(hw.installed)||hw.installed<m.total)unavailable({X+595,compY+9,234,27},I::Firmware);
        if(!good(m.cache)||!good(m.paged)||!good(m.nonpaged))unavailable({X+17,compY+89,812,23},I::Memory);
        const Color colors[]={pal.blue,pal.rose,pal.memStandby,pal.memFree};
        float start=X+17;
        for(int i=0;i<4;i++) {
            float x=X+17+203*i;
            if(good(parts[i])&&m.total>0) {
                float width=float(parts[i]/m.total*812);
                c.box({start,compY+42,max(1.f,width-2),11},colors[i],2);
                start+=width;
            }
            c.dot(x+4,compY+71,3.5f,colors[i]);
            txt(x+15,compY+58,191,26,titles[i]+wstring(L"  ")+integer(parts[i])+L" MB",14,pal.plain);
            if(!good(parts[i])) {
                unavailable({x,compY+58,203,26},I::Memory);
                unavailable({X+17,compY+40,812,15},I::Memory);
            }
        }
        txt(X+17,compY+89,812,23,L"已缓存  "+integer(m.cache)+L" MB       分页池  "+integer(m.paged)+L" MB       非分页池  "+
            integer(m.nonpaged)+L" MB",13,pal.muted);

        float botTop=compY+141.f;
        float botH=max(205.f,bottomY-11.f-botTop);
        group({X,botTop,295,botH});
        legend(X+16,botTop,130,L"内存条",15,pal.plain,Strong);
        txt(X+165,botTop+4,114,29,fmt(L"%zu 条已安装",hw.ram.size()),13,pal.muted,Normal,Right);
        size_t maxSticks=min<size_t>(hw.ram.size(),size_t(max(2,int((botH-36)/78))));
        if(!maxSticks) {
            txt(X+16,botTop+41,263,23,L"未读取到内存条规格",13,pal.muted);
            unavailable({X,botTop,295,botH},I::Firmware);
        }
        for(size_t i=0;i<maxSticks;i++) {
            auto& stick=hw.ram[i];float y=botTop+36.f+78*i;
            if(i)c.line(X+16,y-4,X+279,y-4,pal.frame);
            txt(X+16,y,204,25,L"DIMM "+to_wstring(i+1)+L"  ·  "+unit(stick.gib,L" GB"),15,pal.plain,Strong);
            double dt=i<4?m.temp[i]:NA;
            txt(X+192,y,87,25,temp(dt),18,thermal(dt,pal.blue,pal,65),Number,Right);
            txt(X+16,y+22,263,24,stick.model,14,pal.ink,Number,Left,10);
            txt(X+16,y+44,263,23,stick.slot+(stick.mt?fmt(L"   /   %u MT/s",stick.mt):L"   /   —"),12,pal.muted,Normal,Left,10);
            if(!good(dt)&&over({X+192,y,87,25})) {
                if(i<4)explain(readout::dimm(s));
                else explain({L"内存条温度",L"此版本最多映射四个内存温度传感器。",L"AIDA64 传感器",
                    L"请在 AIDA64 的「计算机 → 传感器」页查看其他内存条。"});
            } else if((stick.mt==0||stick.slot.empty()||stick.model.empty()||stick.model==L"DIMM"||
                       stick.model.find(L"Unknown")!=wstring::npos)&&over({X+16,y+22,263,46}))
                explain(readout::system(I::Firmware));
        }
        float bx=X+307,x=bx+16;
        group({bx,botTop,534,botH});
        legend(x,botTop,150,L"应用占用",15,pal.plain,Strong);
        int visibleRows=max(5,int((botH-75)/26));
        const int n=int(d.apps.size()),offset=std::clamp(v.scroll,0,max(0,n-visibleRows));
        txt(x+194,botTop+5,310,25,n?fmt(L"%d – %d / %d    ·    滚轮翻阅",offset+1,min(n,offset+visibleRows),n):L"读取中",12,pal.muted,Normal,Right);
        if(!n)unavailable({x,botTop,504,botH},I::Processes);
        txt(x,botTop+37,171,23,L"进程名",13,pal.muted);
        txt(x+171,botTop+37,57,23,L"进程数",12,pal.muted,Normal,Right);
        txt(x+229,botTop+37,138,23,v.byCommit?L"专用工作集":L"专用工作集 ↓",13,v.byCommit?pal.muted:pal.amber,Normal,Right);
        txt(x+368,botTop+37,130,23,v.byCommit?L"提交量 ↓":L"提交量",13,v.byCommit?pal.amber:pal.muted,Normal,Right);
        c.line(x,botTop+62,x+500,botTop+62,pal.frame);
        vector<const AppMem*> rows;
        for(auto& entry:d.apps)rows.push_back(&entry);
        if(v.byCommit)std::stable_sort(rows.begin(),rows.end(),[](auto a,auto b){return a->commit>b->commit;});
        for(int i=0;i<visibleRows&&offset+i<n;i++) {
            auto& p=*rows[offset+i];float y=botTop+65.f+i*26;
            if(Rect{x,y,500,26}.has(v.mx,v.my)){c.box({x-4,y,506,26},pal.hover,4);tip(p.name+L"    "+to_wstring(p.count)+L" 个进程");}
            txt(x,y,178,26,p.name,14,pal.plain,Normal,Left,10);
            txt(x+182,y,46,26,to_wstring(p.count),13,pal.muted,Number,Right);
            txt(x+232,y,135,26,integer(p.ram)+L" MB",14,v.byCommit?pal.plain:pal.ink,Number,Right);
            txt(x+368,y,130,26,integer(p.commit)+L" MB",14,v.byCommit?pal.ink:pal.plain,Number,Right);
        }
        if(n>visibleRows) {
            float barH=float(visibleRows*26);
            float h=max(12.f,barH*visibleRows/n);
            c.box({x+509,botTop+65,4,barH},pal.frame,2);
            c.box({x+509,botTop+65+(barH-h)*offset/(n-visibleRows),4,h},pal.quiet,2);
        }
    }
    void net() {
        int ni=std::clamp(v.activeNic,0,max(0,int(hw.nics.size())-1));
        wstring name=size_t(ni)<hw.nics.size()?hw.nics[ni].name:hw.nic;
        wstring alias=size_t(ni)<hw.nics.size()?hw.nics[ni].alias:hw.nicAlias;
        double spd=size_t(ni)<hw.nics.size()?hw.nics[ni].speed:hw.nicSpeed;
        uint64_t targetLuid=size_t(ni)<hw.nics.size()?hw.nics[ni].luid:0;
        title(L"网络",name,alias+L"   /   "+(spd>0?unit(spd/1e9,L" Gbps",1):dash()),pal.blue);
        if(!targetLuid||!good(spd)||spd==0)unavailable({X,5,760,28},readout::SystemItem::Network);
        const float cardH=(lh-8.f-57.f-24.f-12.f)/2.f;
        for(int i=0;i<2;i++) {
            float y=57.f+(cardH+24.f)*i,x=X+20;
            group({X,y,W,cardH});
            Color tint=i?pal.rose:pal.blue;
            auto label=i?L"上传":L"下载";
            Fn fn=[i,ni,targetLuid](const Sample& a){
                // M10：全部网卡均已断开（targetLuid==0）时不拿 0 LUID 拼接历史旧网卡数据
                if(!targetLuid)return NA;
                if(ni<int(MaxNics)) {
                    if(a.nics[ni].luid&&a.nics[ni].luid!=targetLuid)return NA;
                    return i?a.nics[ni].up:a.nics[ni].down;
                }
                return NA;
            };
            double peakV=peak(fn),top=ceiling(max(1024.,peakV)/1024)*1024;
            legend(x,y,170,i?L"发送  /  上传":L"接收  /  下载",16,tint,Strong);
            txt(x,y+19,110,25,L"当前速率",14,pal.muted);
            txt(x,y+46,235,52,rate(fn(s)),34,pal.ink,Number,Left,25);
            txt(x,y+113,89,25,L"区间峰值",13,pal.muted);
            txt(x+88,y+111,138,29,rate(peakV),17,pal.plain,Number,Right);
            txt(x,y+148,89,25,L"区间平均",13,pal.muted);
            txt(x+88,y+146,138,29,rate(avg(fn)),17,pal.plain,Number,Right);
            txt(x,y+183,89,25,L"网卡累计",13,pal.muted);
            double tot=ni<int(MaxNics)?(i?s.nics[ni].txTotal:s.nics[ni].rxTotal):(i?s.txTotal:s.rxTotal);
            txt(x+88,y+181,138,29,volume(tot),17,pal.plain,Number,Right);
            if(over({x,y+10,235,202})&&
               ((!good(fn(s))&&v.my<y+109)||(!good(peakV)&&v.my<y+180)||(!good(tot)&&v.my>=y+180)))
                explain(readout::system(readout::SystemItem::Network,first()&&targetLuid));
            c.line(x+250,y+21,x+250,y+cardH-26,pal.frame);
            float gx=x+275;
            txt(gx,y+12,250,25,L"实时速率",13,pal.muted);
            txt(gx+272,y+12,258,25,rate(top),13,tint,Number,Right);
            plot({gx,y+45,530,max(80.f,cardH-94.f)},fn,label,tint,i?pal.netFill:pal.memFill,top,16,10,-1,false,L"/s");
            txt(gx,y+cardH-43,140,24,fmt(L"%d 秒前",v.span),12,pal.muted);
            txt(gx+420,y+cardH-43,110,24,L"现在",12,pal.muted,Normal,Right);
        }
    }
    void disks() {
        title(L"磁盘",fmt(L"%zu 块物理磁盘",hw.disk.size()),L"读取    /    写入",pal.green);
        if(hw.disk.empty()){
            txt(X,220,W,60,L"未检测到物理磁盘",20,pal.muted,Normal,Center);
            unavailable({X,36,W,lh-48},readout::SystemItem::Storage);return;
        }
        int perPage=max(3,int((lh-66.f)/188.f));
        int first=std::clamp(v.scroll,0,max(0,int(hw.disk.size())-perPage));
        for(int i=0;i<perPage&&first+i<int(hw.disk.size());i++) {
            int k=first+i;
            auto& disk=hw.disk[k];auto& a=s.disk[k];float x=X+17,y=59+i*188.f;
            group({X,y,W,166},v.focusDisk==k?pal.diskFocusEdge:pal.groupEdge,pal.bg);
            legend(x,y,500,disk.model,17,pal.plain,Number,11);
            txt(x,y+22,260,31,fmt(L"磁盘 %u   ·   %s",disk.index,disk.drive.c_str()),18,pal.ink,Strong);
            txt(x+263,y+20,75,32,temp(a.temp),21,thermal(a.temp,pal.green,pal,63),Number,Right);
            if(!good(a.temp)&&over({x+263,y+20,75,32}))explain(readout::driveTemp(s,a));
            if(disk.bytes<=0||disk.bus.empty()||disk.kind==L"磁盘")
                unavailable({x,y+64,336,32},readout::SystemItem::Storage);
            if(disk.bytes<=0)unavailable({x,y+109,160,25},readout::SystemItem::Storage);
            if(!good(a.active))unavailable({x+145,y+109,191,25},readout::SystemItem::DiskIo);
            const auto cap=disk.bytes<=0?dash():disk.bytes>=1e12?unit(disk.bytes/1e12,L" TB",2):unit(disk.bytes/1e9,L" GB",1);
            txt(x,y+67,336,27,disk.kind+L"  /  "+disk.bus+L"  ·  "+cap,15,pal.plain,Strong);
            txt(x,y+109,336,25,(disk.bytes>0?integer(disk.bytes/MiB):dash())+L" MB      活动时间  "+percentText(a.active,true),13,pal.muted,Number);
            c.line(x+350,y+18,x+350,y+145,pal.frame);
            for(int j=0;j<2;j++) {
                float ax=x+368+j*226;
                auto f=[=](const Sample& t){return j?t.disk[k].write:t.disk[k].read;};
                Color color=j?pal.amber:pal.green;
                auto label=j?L"写入":L"读取";
                txt(ax,y+12,68,30,label,14,color,Strong);
                txt(ax+64,y+10,144,33,rate(f(s)),19,pal.ink,Number,Right,14);
                auto peakV=peak(f);
                if(!good(f(s)))unavailable({ax,y+10,208,38},readout::SystemItem::DiskIo);
                if(!good(peakV))unavailable({ax,y+125,209,26},readout::SystemItem::DiskIo);
                double high=ceiling(max(1024.,peakV)/1024)*1024;
                plot({ax,y+48,208,74},f,disk.drive+L" "+label,color,j?pal.writeFill:pal.driveFill,high,10,7,-1,false,L"/s");
                txt(ax,y+127,209,24,L"峰值  "+rate(peakV),12,pal.muted);
            }
        }
    }
#ifndef SCOPE_BUILDER
    void processes() {
        const float bottomY=lh-8.f;
        const auto& snap=v.procSnap;
        wstring modelStr=snap.atMs
            ? fmt(L"%d 个进程  ·  %s%s",snap.totalProcesses,
                  snap.etwActive?L"内核 ETW 实时":L"系统 I/O",
                  v.procFrozen?L"  ·  顺序已冻结":L"")
            : L"正在读取本机进程列表…";
        // M10：整卡去重物理显存仅统计已确认独显；全部独显有读数才标“整卡显存”，仅部分有读数标“部分显存”
        double cardVramMB=0.0;
        int totalDiscrete=0, readableDiscrete=0;
        for(size_t i=0;i<hw.gpus.size();i++) {
            if(hw.gpus[i].kind!=GpuKind::Discrete)continue;
            ++totalDiscrete;
            if(i<s.gpus.size()&&good(s.gpus[i].memory)) {
                cardVramMB+=s.gpus[i].memory;
                ++readableDiscrete;
            }
        }
        wstring vramSummary;
        if(totalDiscrete>0&&readableDiscrete==totalDiscrete)
            vramSummary=fmt(L"整卡显存 %.1f GB",cardVramMB/1024.0);
        else if(totalDiscrete>0&&readableDiscrete>0)
            vramSummary=fmt(L"部分显存 %.1f GB",cardVramMB/1024.0);
        else if(totalDiscrete>0&&snap.vramSupported&&good(snap.totalVramMB))
            vramSummary=fmt(L"显存 %.1f GB",snap.totalVramMB/1024.0);
        else
            vramSummary=L"显存 —";
        wstring summary=fmt(L"CPU %s   内存 %s   %s",
                            percentText(s.cpu).c_str(),percentText(s.ram.pct).c_str(),vramSummary.c_str());
        mainGroup(19,bottomY,L"进程",modelStr,summary,pal.cyan,true);
        if(over({706,5,319,28})) {
            if(!good(s.cpu))explain(readout::system(readout::SystemItem::Cpu,first()));
            else if(!good(s.ram.pct))explain(readout::system(readout::SystemItem::Memory));
            else if(totalDiscrete==0||readableDiscrete!=totalDiscrete) {
                auto t=readout::vram(totalDiscrete>0);
                if(readableDiscrete>0)t.reason=L"部分独立显卡未返回整卡显存用量，合计只包含有读数的卡。";
                else if(totalDiscrete&&snap.vramSupported)t.reason=L"无法取得整卡数据，当前显示进程专用显存合计。";
                explain(std::move(t));
            }
        }

        static constexpr float ColW[ProcColCount]={246.f,62.f,86.f,84.f,84.f,62.f,88.f,108.f};
        static constexpr const wchar_t* ColTitle[ProcColCount]={
            L"进程名",L"CPU",L"内存",L"磁盘",L"网络",L"GPU",L"GPU 显存",L"GPU 引擎"
        };
        static constexpr Align ColAlign[ProcColCount]={
            Left,Right,Right,Right,Right,Right,Right,Left
        };

        const Rect hdr=procHeaderRect();
        const Rect tbl=procTableRect(lh);
        auto columnIssue=[&](int col,const ProcFlatRow* row) {
            if(!snap.atMs){explain(readout::system(readout::SystemItem::Processes));return;}
            if(row&&row->stale){
                explain({L"已结束的进程",L"选择期间列表已冻结，这一行不再更新。",L"Windows 进程快照",
                    L"释放鼠标和 Ctrl 并取消选择，等待下一次刷新。"});
            } else if((col==3||col==4)&&!snap.etwActive)explain(readout::perProcess(col==3,v.elevated));
            else if(col==4&&row&&!good(row->netBps))
                explain({L"进程网络速率",L"本轮没有可用于计算速率的事件区间。",L"Windows 内核事件跟踪 (ETW)",
                    L"等待下一轮采集，或重新打开「进程」页。"});
            else if(col==6&&(!snap.vramSupported||(row&&!good(row->vramMB))))explain(readout::vram(totalDiscrete>0));
            else if((col==5||col==7)&&!snap.enginesReady)explain(readout::wddm(L"进程 GPU 引擎"));
            else if(col==7&&row&&row->gpuEngine.empty())tip(L"Windows 未报告达到 0.05% 的活动引擎，空闲时留空");
            else if(col==2&&row&&!good(row->memMB))explain(readout::system(readout::SystemItem::Memory));
        };
        c.box(hdr,pal.tblHeadBg,4);
        c.line(hdr.x,hdr.bottom(),hdr.right(),hdr.bottom(),pal.frame,1);

        float cx=hdr.x;
        for(int col=0;col<ProcColCount;col++) {
            Rect hr{cx,hdr.y,ColW[col],hdr.h};
            bool sorted=(int(v.procSortCol)==col);
            bool hot=v.mxPx>=0?toPxRect(hr,v.viewScale).has(v.mxPx,v.myPx):hr.has(v.mx,v.my);
            if(hot)c.box(hr,pal.hover,3);
            wstring label=ColTitle[col];
            if(sorted)label+=v.procSortAsc?L" ▲":L" ▼";
            float padL=(col==0)?8.f:(col==7?12.f:4.f);
            float padR=(col==0||col==7)?8.f:6.f;
            txt(hr.x+padL,hr.y,hr.w-padL-padR,hr.h,label,12,
                sorted?pal.cyan:(hot?pal.ink:pal.muted),Strong,ColAlign[col],9);
            if(hot) {
                if(col==6)tip(L"点击排序 · 仅显示显卡本地物理 VRAM 实际驻留量（不含共享系统内存）");
                else tip(L"点击按「"+wstring(ColTitle[col])+L"」排序（点击「进程名」恢复三大类分组）");
                columnIssue(col,nullptr);
            }
            cx+=ColW[col];
        }

        const auto& rows=v.procRows;
        constexpr float RowH=26.f;
        const int visibleRows=max(1,int(floorf(tbl.h/RowH)));
        const int totalRows=int(rows.size());
        const int offset=v.clampedProcScroll();

        auto fmtMB=[](double mb)->wstring {
            if(!good(mb))return L"—";
            if(mb>=1024.0)return fmt(L"%.2f GB",mb/1024.0);
            if(mb>=100.0)return fmt(L"%.0f MB",mb);
            if(mb>=0.05)return fmt(L"%.1f MB",mb);
            return L"0 MB";
        };
        auto fmtDisk=[](double bps)->wstring {
            double mbs=bps/MiB;
            if(mbs>=100.0)return fmt(L"%.0f MB/s",mbs);
            if(mbs>=0.05)return fmt(L"%.1f MB/s",mbs);
            return L"0 MB/s";
        };
        auto fmtNet=[](double bps)->wstring {
            if(!good(bps))return L"—";
            double mbps=bps*8.0/1e6;
            if(mbps>=100.0)return fmt(L"%.0f Mbps",mbps);
            if(mbps>=0.05)return fmt(L"%.1f Mbps",mbps);
            return L"0 Mbps";
        };
        auto heatColor=[&](double val,double t1,double t2,double t3)->Color {
            if(val>=t3)return pal.heatHigh;
            if(val>=t2)return pal.heatMid;
            if(val>=t1)return pal.heatLow;
            return 0u;
        };

        c.setClip(tbl);
        if(rows.empty()) {
            txt(tbl.x,tbl.y+tbl.h*0.35f,tbl.w,28,snap.atMs?L"暂无进程数据":L"正在采集本机进程快照…",14,pal.muted,Normal,Center);
            unavailable(tbl,readout::SystemItem::Processes);
        } else {
            for(int i=0;i<visibleRows+1&&offset+i<totalRows;i++) {
                const auto& row=rows[offset+i];
                Rect rr{tbl.x,tbl.y+i*RowH,tbl.w,RowH};
                if(rr.y>=tbl.bottom())break;

                if(row.kind==ProcFlatRow::Kind::Header) {
                    c.box(rr,pal.tblCatBg,3);
                    txt(rr.x+10.f,rr.y,rr.w-20.f,rr.h,row.name,12,pal.tblCatInk,Strong,Left,10);
                    continue;
                }

                const bool selected=v.procSelected.count(row.selectKey)>0;
                const bool blockedByOv=v.overlayAt(v.mxPx>=0?v.mxPx:uiRoundPx(v.mx*v.viewScale),
                                                   v.mxPx>=0?v.myPx:uiRoundPx(v.my*v.viewScale),
                                                   v.viewScale,true);
                const bool hot=!v.procMarquee&&!blockedByOv&&
                    (v.mxPx>=0
                        ? (toPxRect(tbl,v.viewScale).has(v.mxPx,v.myPx)&&
                           tableRowAtClientY(v.myPx,tbl,RowH,v.viewScale,offset,totalRows)==(offset+i))
                        : (rr.has(v.mx,v.my)&&tbl.has(v.mx,v.my)));
                if(selected) {
                    c.box(rr,pal.tblSelBg,2);
                    c.box({rr.x,rr.y+2.f,2.5f,rr.h-4.f},pal.tblSelBd,1);
                } else if(hot) {
                    c.box(rr,pal.tblHotBg,2);
                } else if((offset+i)&1) {
                    c.box(rr,pal.tblStripe,0);
                }

                // 数值列微热力色块（选中行优先保持统一选中蓝底）
                if(!selected&&!row.stale) {
                    float hx=rr.x+ColW[0];
                    Color hc[6]={
                        heatColor(row.cpuPct,5.0,20.0,50.0),
                        heatColor(row.memMB,300.0,1024.0,3072.0),
                        heatColor(row.diskBps,2.0*MiB,20.0*MiB,100.0*MiB),
                        good(row.netBps)?heatColor(row.netBps*8.0/1e6,1.0,20.0,100.0):0u,
                        heatColor(row.gpuPct,5.0,20.0,50.0),
                        good(row.vramMB)?heatColor(row.vramMB,200.0,1024.0,3072.0):0u
                    };
                    for(int k=0;k<6;k++) {
                        if(hc[k])c.box({hx+1.f,rr.y+1.f,ColW[k+1]-2.f,rr.h-2.f},hc[k],2);
                        hx+=ColW[k+1];
                    }
                }

                // 第 0 列：展开/折叠三角 + 图标 + 名称 + 子进程数
                float nx=rr.x+6.f;
                if(row.kind==ProcFlatRow::Kind::Child) {
                    nx+=18.f;
                } else if(row.childCount>1) {
                    float ax=nx+3.f, ay=rr.y+rr.h*0.5f;
                    Color ac=selected?pal.tblSelBd:pal.muted;
                    if(row.expanded) {
                        c.line(ax,ay-2.f,ax+4.f,ay+2.5f,ac,1.5f);
                        c.line(ax+4.f,ay+2.5f,ax+8.f,ay-2.f,ac,1.5f);
                    } else {
                        c.line(ax+2.f,ay-4.f,ax+6.5f,ay,ac,1.5f);
                        c.line(ax+6.5f,ay,ax+2.f,ay+4.f,ac,1.5f);
                    }
                    nx+=14.f;
                } else {
                    nx+=14.f;
                }

                if(row.hasIcon) {
                    c.drawRgba16(nx,rr.y+(rr.h-15.f)*0.5f,row.icon.data(),15.f);
                } else {
                    c.box({nx+2.f,rr.y+7.f,11.f,11.f},pal.frame,2);
                }
                nx+=20.f;

                wstring dispName=row.name;
                if(row.kind==ProcFlatRow::Kind::Group&&row.childCount>1)dispName+=fmt(L" (%d)",row.childCount);
                if(row.stale)dispName+=L" [已退出]";
                float nameW=max(20.f,(rr.x+ColW[0])-nx-4.f);
                txt(nx,rr.y,nameW,rr.h,dispName,13,(row.isProtected||row.stale)?pal.muted:pal.ink,
                    Normal,Left,0,true);

                // 第 1..7 列
                float vx=rr.x+ColW[0];
                txt(vx+4.f,rr.y,ColW[1]-8.f,rr.h,fmt(L"%.1f%%",row.cpuPct),12,
                    row.cpuPct>=0.05?pal.ink:pal.quiet,Number,Right,9);
                vx+=ColW[1];
                txt(vx+4.f,rr.y,ColW[2]-8.f,rr.h,fmtMB(row.memMB),12,
                    row.memMB>=1.0?pal.ink:pal.quiet,Number,Right,9);
                vx+=ColW[2];
                txt(vx+4.f,rr.y,ColW[3]-8.f,rr.h,fmtDisk(row.diskBps),12,
                    row.diskBps>=50*1024?pal.ink:pal.quiet,Number,Right,9);
                vx+=ColW[3];
                txt(vx+4.f,rr.y,ColW[4]-8.f,rr.h,fmtNet(row.netBps),12,
                    (good(row.netBps)&&row.netBps>=6250)?pal.ink:pal.quiet,Number,Right,9);
                vx+=ColW[4];
                txt(vx+4.f,rr.y,ColW[5]-8.f,rr.h,snap.enginesReady?fmt(L"%.1f%%",row.gpuPct):dash(),12,
                    row.gpuPct>=0.05?pal.purple:pal.quiet,Number,Right,9);
                vx+=ColW[5];
                txt(vx+4.f,rr.y,ColW[6]-8.f,rr.h,fmtMB(row.vramMB),12,
                    (good(row.vramMB)&&row.vramMB>=0.5)?pal.gpuTitle:pal.quiet,Number,Right,9);
                vx+=ColW[6];
                txt(vx+12.f,rr.y,ColW[7]-16.f,rr.h,row.gpuEngine,11,pal.plain,Normal,Left,0,true);

                if(hot) {
                    wstring info=dispName;
                    if(row.kind==ProcFlatRow::Kind::Child||row.childCount==1)info+=fmt(L"  [PID %lu]",row.pid);
                    if(good(row.vramMB)&&row.vramMB>=0.1)info+=fmt(L"  ·  独显本地物理显存 %.1f MB",row.vramMB);
                    if(!row.exePath.empty())info+=L"  ·  "+row.exePath;
                    else if(row.isProtected)info+=L"  ·  系统受保护进程";
                    tip(info);
                    float left=rr.x;
                    for(int col=0;col<ProcColCount;++col){
                        left+=ColW[col];
                        if(v.mx<left){columnIssue(col,&row);break;}
                    }
                }
            }
        }

        // 鼠标拖拽框选半透明选框
        if(v.procMarquee) {
            float x0=min(v.marqueeX0,v.marqueeX1), x1=max(v.marqueeX0,v.marqueeX1);
            float y0=min(v.marqueeY0,v.marqueeY1), y1=max(v.marqueeY0,v.marqueeY1);
            Rect mr{x0,y0,max(2.f,x1-x0),max(2.f,y1-y0)};
            c.box(mr,pal.tblMarqueeFill,2,0.20f);
            c.border(mr,pal.tblMarqueeBd,2,1.f);
        }
        c.clearClip();

        // 右侧精细滚动条
        if(totalRows>visibleRows) {
            float barX=tbl.right()+4.f, barH=tbl.h-4.f;
            float thumbH=max(24.f,barH*float(visibleRows)/float(totalRows));
            float frac=float(offset)/float(max(1,totalRows-visibleRows));
            c.box({barX,tbl.y+2.f,5.f,barH},pal.scrollTrack,2.5f);
            c.box({barX,tbl.y+2.f+(barH-thumbH)*frac,5.f,thumbH},pal.scrollThumb,2.5f);
        }

        // 底部状态条
        float footY=bottomY-22.f;
        c.line(tbl.x,footY-3.f,tbl.right(),footY-3.f,pal.frame,1);
        wstring leftFoot=v.procSelected.empty()
            ? L"左键单击 / Ctrl 多选 / 拖拽框选批量选中  ·  右键操作  ·  按住 Ctrl 冻结顺序"
            : fmt(L"已选 %zu 项  ·  右键可执行展开、结束任务/重启或打开文件位置",v.procSelected.size());
        txt(tbl.x+2.f,footY,520.f,19.f,leftFoot,11,pal.muted,Normal,Left,9);
        if(v.explorerNeedsRecovery) {
            Rect recBtn=procRecoverShellRect(lh);
            bool rHot=v.mxPx>=0?toPxRect(recBtn,v.viewScale).has(v.mxPx,v.myPx):recBtn.has(v.mx,v.my);
            c.box(recBtn,rHot?pal.pinRiskBadgeBg:pal.pinWarmBg,4);
            c.border(recBtn,pal.pinRiskBd,4);
            txt(recBtn.x,recBtn.y,recBtn.w,recBtn.h,L"恢复桌面外壳",11,rHot?pal.pinRiskBadgeInk:pal.pinRiskStatusInk,Strong,Center,9);
            if(rHot)tip(L"使用已验证的安全非提权令牌重新恢复 Windows 桌面外壳 (explorer.exe)");
        } else {
            wstring rightFoot=snap.etwActive
                ? L"按需采集中 · 切离本页自动休眠"
                : v.elevated?L"ETW 未就绪 · 磁盘为系统 I/O":L"普通权限 · 网络需管理员，磁盘为系统 I/O";
            if(!snap.etwActive&&over({tbl.right()-290.f,footY,290.f,19.f}))
                explain(readout::perProcess(false,v.elevated));
            txt(tbl.right()-290.f,footY,290.f,19.f,rightFoot,11,snap.etwActive?pal.quiet:pal.amber,Normal,Right,9);
        }
    }

    void startupApps() {
        const float bottomY=lh-8.f;
        const auto& snap=v.startupSnap;
        int onCnt=0, offCnt=0;
        for(const auto& it:snap.items){if(it.enabled)++onCnt;else ++offCnt;}
        wstring modelStr=snap.loading
            ? L"正在扫描本机开机自启项…"
            : fmt(L"共 %zu 项  ·  已启用 %d  ·  已禁用 %d  ·  与任务管理器互通（切入/刷新同步）",snap.items.size(),onCnt,offCnt);
        mainGroup(19,bottomY,L"启动应用",modelStr,L"",pal.green,true);

        // 右上角刷新按钮（避开右上角最小化/关闭按钮 1038..1112，放于 952..1016）
        Rect refBtn=startupRefreshRect();
        bool refHot=v.mxPx>=0?toPxRect(refBtn,v.viewScale).has(v.mxPx,v.myPx):refBtn.has(v.mx,v.my);
        c.box(refBtn,refHot?pal.switchHotBg:pal.switchBg,4);
        c.border(refBtn,refHot?pal.cyan:pal.switchBd,4);
        txt(refBtn.x,refBtn.y,refBtn.w,refBtn.h,snap.loading?L"扫描中":L"刷新",11,refHot?pal.switchHotInk:pal.plain,Strong,Center,9);
        if(refHot)tip(L"重新扫描注册表、启动文件夹和微软商店开机自启应用");

        static constexpr float ColW[StartupColCount]={230.f,160.f,80.f,110.f,240.f};
        static constexpr const wchar_t* ColTitle[StartupColCount]={
            L"名称",L"发布者",L"状态",L"来源",L"路径 / 位置"
        };
        static constexpr Align ColAlign[StartupColCount]={Left,Left,Center,Left,Left};

        const Rect hdr=startupHeaderRect();
        const Rect tbl=startupTableRect(lh);
        c.box(hdr,pal.tblHeadBg,4);
        c.line(hdr.x,hdr.bottom(),hdr.right(),hdr.bottom(),pal.frame,1);

        float cx=hdr.x;
        for(int col=0;col<StartupColCount;col++) {
            Rect hr{cx,hdr.y,ColW[col],hdr.h};
            bool sorted=(int(v.startupSortCol)==col);
            bool hot=v.mxPx>=0?toPxRect(hr,v.viewScale).has(v.mxPx,v.myPx):hr.has(v.mx,v.my);
            if(hot)c.box(hr,pal.hover,3);
            wstring label=ColTitle[col];
            if(sorted)label+=v.startupSortAsc?L" ▲":L" ▼";
            txt(hr.x+6.f,hr.y,hr.w-12.f,hr.h,label,12,sorted?pal.cyan:(hot?pal.ink:pal.muted),Strong,ColAlign[col],9);
            if(hot)tip(L"点击按「"+wstring(ColTitle[col])+L"」排序");
            cx+=ColW[col];
        }

        constexpr float RowH=27.f;
        const int visibleRows=max(1,int(floorf(tbl.h/RowH)));
        const int totalRows=int(v.startupOrder.size());
        const int offset=v.clampedStartupScroll();

        c.setClip(tbl);
        if(totalRows==0) {
            txt(tbl.x,tbl.y+tbl.h*0.35f,tbl.w,28,
                snap.loading?L"正在扫描开机启动项…":L"未发现开机启动应用",14,pal.muted,Normal,Center);
            unavailable(tbl,readout::SystemItem::Startup);
        } else {
            for(int i=0;i<visibleRows+1&&offset+i<totalRows;i++) {
                int idx=v.startupOrder[offset+i];
                if(idx<0||size_t(idx)>=snap.items.size())continue;
                const auto& it=snap.items[idx];
                Rect rr{tbl.x,tbl.y+i*RowH,tbl.w,RowH};
                if(rr.y>=tbl.bottom())break;

                const bool selected=v.startupSelected.count(it.id)>0;
                const bool blockedByOv=v.overlayAt(v.mxPx>=0?v.mxPx:uiRoundPx(v.mx*v.viewScale),
                                                   v.mxPx>=0?v.myPx:uiRoundPx(v.my*v.viewScale),
                                                   v.viewScale,true);
                const bool hot=!v.startupMarquee&&!blockedByOv&&
                    (v.mxPx>=0
                        ? (toPxRect(tbl,v.viewScale).has(v.mxPx,v.myPx)&&
                           tableRowAtClientY(v.myPx,tbl,RowH,v.viewScale,offset,totalRows)==(offset+i))
                        : (rr.has(v.mx,v.my)&&tbl.has(v.mx,v.my)));
                if(selected) {
                    c.box(rr,pal.tblSelBg,2);
                    c.box({rr.x,rr.y+2.f,2.5f,rr.h-4.f},pal.tblSelBd,1);
                } else if(hot) {
                    c.box(rr,pal.tblHotBg,2);
                } else if((offset+i)&1) {
                    c.box(rr,pal.tblStripe,0);
                }

                float nx=rr.x+8.f;
                if(it.hasIcon)c.drawRgba16(nx,rr.y+(rr.h-15.f)*0.5f,it.icon.data(),15.f);
                else c.box({nx+2.f,rr.y+7.f,11.f,11.f},pal.frame,2);
                nx+=20.f;

                txt(nx,rr.y,ColW[0]-32.f,rr.h,it.name,13,it.enabled?pal.ink:pal.muted,Normal,Left,0,true);
                float vx=rr.x+ColW[0];
                txt(vx+6.f,rr.y,ColW[1]-12.f,rr.h,it.publisher.empty()?L"—":it.publisher,12,pal.plain,Normal,Left,0,true);
                vx+=ColW[1];

                // 状态胶囊
                Rect pill{vx+10.f,rr.y+4.f,ColW[2]-20.f,rr.h-8.f};
                c.box(pill,it.enabled?pal.statusOnBg:pal.statusOffBg,4);
                wstring stText=it.policyLocked?(it.enabled?L"策略启用":L"策略禁用"):(it.enabled?L"已启用":L"已禁用");
                txt(pill.x,pill.y,pill.w,pill.h,stText,11,it.enabled?pal.statusOnInk:pal.statusOffInk,Strong,Center,9);
                vx+=ColW[2];

                txt(vx+6.f,rr.y,ColW[3]-12.f,rr.h,startupSourceLabel(it.source),12,pal.muted,Normal,Left,0,true);
                vx+=ColW[3];

                wstring loc=!it.exePath.empty()?it.exePath:it.command;
                txt(vx+6.f,rr.y,ColW[4]-12.f,rr.h,loc.empty()?dash():loc,11,pal.quiet,Normal,Left,0,true);

                if(hot) {
                    wstring detail=it.name+L"  ["+stText+L"]  ·  "+(it.command.empty()?it.exePath:it.command);
                    if(it.needsAdmin&&!v.elevated)detail+=L"  （系统级项，修改需管理员权限）";
                    tip(detail);
                    const float publisherX=rr.x+ColW[0], stateX=publisherX+ColW[1];
                    if(v.mx>=publisherX&&v.mx<stateX&&it.publisher.empty())
                        explain({L"启动项发布者",L"没有可读的公司名称。文件可能没有填写此字段。",
                            L"应用文件版本信息 / Windows 应用包",
                            L"检查原文件「属性 → 详细信息」或应用包信息。无需安装监控软件。"});
                    else if(v.mx>=stateX&&v.mx<stateX+ColW[2]&&it.policyLocked)
                        explain({L"启动状态受限",L"系统策略限制了此项，或无法可靠确认它的状态。",
                            L"Windows StartupApproved / 应用启动任务",
                            L"点击「刷新」重新核对。若仍受限制，请检查应用设置和系统策略。"});
                    else if(v.mx>=vx&&(!it.pathValid||loc.empty()||!it.shortcutVerified))
                        explain({L"启动项目标",L"未能确认目标路径或快捷方式，当前可能只显示启动命令。",
                            L"Windows 启动目录 / 注册表 / 应用清单",
                            L"检查快捷方式和应用安装位置，再点击「刷新」。"});
                }
            }
        }
        if(v.startupMarquee) {
            float x0=min(v.marqueeX0,v.marqueeX1), x1=max(v.marqueeX0,v.marqueeX1);
            float y0=min(v.marqueeY0,v.marqueeY1), y1=max(v.marqueeY0,v.marqueeY1);
            Rect mr{x0,y0,max(2.f,x1-x0),max(2.f,y1-y0)};
            c.box(mr,pal.tblMarqueeFill,2,0.20f);
            c.border(mr,pal.tblMarqueeBd,2,1.f);
        }
        c.clearClip();

        if(totalRows>visibleRows) {
            float barX=tbl.right()+4.f, barH=tbl.h-4.f;
            float thumbH=max(24.f,barH*float(visibleRows)/float(totalRows));
            float frac=float(offset)/float(max(1,totalRows-visibleRows));
            c.box({barX,tbl.y+2.f,5.f,barH},pal.scrollTrack,2.5f);
            c.box({barX,tbl.y+2.f+(barH-thumbH)*frac,5.f,thumbH},pal.scrollThumb,2.5f);
        }

        float footY=bottomY-22.f;
        c.line(tbl.x,footY-3.f,tbl.right(),footY-3.f,pal.frame,1);
        wstring leftFoot=v.startupSelected.empty()
            ? L"双击或右键启用/禁用 · 支持 Ctrl 多选与拖拽框选 · 禁用不删除原启动项"
            : fmt(L"已选 %zu 项 · 右键可批量启用/禁用或打开文件位置",v.startupSelected.size());
        txt(tbl.x+2.f,footY,560.f,19.f,leftFoot,11,pal.muted,Normal,Left,9);
        txt(tbl.right()-240.f,footY,240.f,19.f,L"零轮询 · 按需扫描",11,pal.quiet,Normal,Right,9);
    }
#endif
};
}

bool View::fixedGpuSlot(const Hardware& hw,int slot)const {
    if(slot!=0||hw.gpus.empty())return false;
    const int index=std::clamp(activeGpu,0,int(hw.gpus.size())-1);
    return hw.gpus[index].kind==GpuKind::Npu;
}
bool View::overlayAt(int px,int py,float scale,bool hasSamples)const {
    if(scale<=0.f)scale=1.f;
    if(samplingFailed)return toPxRect(samplingFailedOverlayRect(logicalH),scale).has(px,py);
    if(shutdownDeadline&&hasSamples)return toPxRect(shutdownOverlayRect(logicalH),scale).has(px,py);
    return attribution&&toPxRect(creditBoundsFor(logicalH),scale).has(px,py);
}
int View::hitClient(int px,int py,float scale,const Display& d)const {
    if(scale<=0.f)scale=1.f;
    const bool ready=!d.series.empty();
    if(overlayAt(px,py,scale,ready)) {
        if(samplingFailed)
            return toPxRect(samplingRetryRect(logicalH),scale).has(px,py)?RetrySampling:CreditBody;
        if(shutdownDeadline&&ready)
            return toPxRect(shutdownCancelRect(logicalH),scale).has(px,py)?AbortPinShutdown:CreditBody;
        return toPxRect(projectLinkBoundsFor(logicalH),scale).has(px,py)?ProjectLink:CreditBody;
    }
    for(int i=0;i<2;i++)if(toPxRect(controlRect(i),scale).has(px,py))return controls[i];
    // 未收到首帧时，只有实际画出的窗口按钮和浮层可点击。空白区域留给拖动。
    if(!ready)return None;
    if(toPxRect(navTabRect(0),scale).has(px,py))return FirstPage+int(Page::Home);
    if(toPxRect(navTabRect(1),scale).has(px,py))return FirstPage+int(Page::Processes);
    if(toPxRect(navTabRect(2),scale).has(px,py))return FirstPage+int(Page::Startup);

#ifndef SCOPE_BUILDER
    if(page==Page::Processes) {
        if(explorerNeedsRecovery&&toPxRect(procRecoverShellRect(logicalH),scale).has(px,py))
            return ProcCtxRecoverShell;
        Rect hdr=procHeaderRect();
        if(toPxRect(hdr,scale).has(px,py)) {
            static constexpr float ColW[ProcColCount]={246.f,62.f,86.f,84.f,84.f,62.f,88.f,108.f};
            float cx=hdr.x;
            for(int col=0;col<ProcColCount;col++) {
                if(toPxRect({cx,hdr.y,ColW[col],hdr.h},scale).has(px,py))return ProcColSortBase+col;
                cx+=ColW[col];
            }
        }
        if(toPxRect(procTableRect(logicalH),scale).has(px,py))return ProcTableArea;
    } else if(page==Page::Startup) {
        if(toPxRect(startupRefreshRect(),scale).has(px,py))return StartupRefreshBtn;
        Rect hdr=startupHeaderRect();
        if(toPxRect(hdr,scale).has(px,py)) {
            static constexpr float ColW[StartupColCount]={230.f,160.f,80.f,110.f,240.f};
            float cx=hdr.x;
            for(int col=0;col<StartupColCount;col++) {
                if(toPxRect({cx,hdr.y,ColW[col],hdr.h},scale).has(px,py))return StartupColSortBase+col;
                cx+=ColW[col];
            }
        }
        if(toPxRect(startupTableRect(logicalH),scale).has(px,py))return StartupTableArea;
    }
#endif

    const float x=px/scale, y=py/scale;
    auto sl=computeSideLayout(d.hw,logicalH,sideScroll);
    if(x>=8&&x<241&&y>=sl.viewTop&&y<sl.viewTop+sl.clipH) {
        float sc=sl.scrollable?std::clamp(sideScroll,0.f,max(0.f,sl.totalH-sl.clipH)):0.f;
        int idx=int((y-sl.viewTop+sc)/82.f);
        if(idx>=0&&size_t(idx)<sl.entries.size())return sl.entries[idx].actionId;
    }
    if(page==Page::Home) {
        const Sample* latest=d.series.empty()?nullptr:&d.series.back();
        auto hl=computeHomeLayout(d.hw,*this,latest,logicalH);
        int threads=d.hw.threads?int(d.hw.threads):32;
        for(int i=0;i<threads;i++) {
            if(threadRect(i,false,threads,hl.cpuY+20.f,max(80.f,hl.cpuH-30.f)).has(x,y))
                return FocusThread+i;
        }
        const bool multiGpu=d.hw.gpus.size()>1;
        for(const auto& box:hl.gpus) {
            if(multiGpu&&box.slotIndex>=0&&size_t(box.slotIndex)<MaxGpus) {
                const Rect& sw=switcherRects[box.slotIndex];
                if(sw.w>0&&sw.h>0&&sw.has(x,y))return PickOverviewGpu+box.slotIndex;
            }
            for(int i=0;i<int(box.modules.size());i++) {
                if(homeGpuModuleRect(box,i).has(x,y))
                    return FocusModule+box.gpuIndex*ModuleCount+box.modules[i];
            }
        }
    } else if(page==Page::Cpu) {
        int threads=d.hw.threads?int(d.hw.threads):32;
        float gridH=max(260.f,(logicalH-8.f)-152.f-79.f);
        for(int i=0;i<threads;i++)if(threadRect(i,true,threads,79.f,gridH).has(x,y))return FocusThread+i;
    } else if(page==Page::Gpu) {
        if(!gpuGrid)for(int i=0;i<4;i++) {
            auto a=detailGpuRect(i,logicalH);a.h=23;
            if(!fixedGpuSlot(d.hw,i)&&a.has(x,y))return PickSlot+i;
        }
    } else if(page==Page::Ram) {
        float extra=max(0.f,logicalH-620.f);
        float chartH=177.f+min(90.f,extra*0.25f);
        float botTop=57.f+chartH+21.f+141.f;
        if(Rect{806,botTop+32,144,32}.has(x,y))return SortRam;
        if(Rect{950,botTop+32,145,32}.has(x,y))return SortCommit;
        if(Rect{1079,botTop+65,20,130}.has(x,y))return y<botTop+130?ScrollUp:ScrollDown;
    }
    return None;
}

int View::hit(float x,float y,const Display& d)const {
    float sc=viewScale>0.f?viewScale:1.f;
    return hitClient(uiRoundPx(x*sc),uiRoundPx(y*sc),sc,d);
}
int View::hit(float x,float y)const {
    Display dummy;dummy.hw.threads=32;dummy.hw.disk.resize(3);dummy.hw.nics.resize(1);dummy.hw.gpus.resize(1);
    return hit(x,y,dummy);
}
int View::procScrollLimit() const {
#ifndef SCOPE_BUILDER
    Rect tbl=procTableRect(logicalH);
    int vis=max(1,int(floorf(tbl.h/26.f)));
    return max(0,int(procRows.size())-vis);
#else
    return 0;
#endif
}
int View::startupScrollLimit() const {
#ifndef SCOPE_BUILDER
    Rect tbl=startupTableRect(logicalH);
    int vis=max(1,int(floorf(tbl.h/27.f)));
    return max(0,int(startupOrder.size())-vis);
#else
    return 0;
#endif
}
int View::clampedProcScroll() const {
#ifndef SCOPE_BUILDER
    return std::clamp(procScroll,0,procScrollLimit());
#else
    return 0;
#endif
}
int View::clampedStartupScroll() const {
#ifndef SCOPE_BUILDER
    return std::clamp(startupScroll,0,startupScrollLimit());
#else
    return 0;
#endif
}
int View::scrollLimit(const Display& d) const {
    if(page==Page::Ram) {
        float extra=max(0.f,logicalH-620.f);
        float chartH=177.f+min(90.f,extra*0.25f);
        float botTop=57.f+chartH+21.f+141.f;
        float botH=max(205.f,(logicalH-8.f)-11.f-botTop);
        int rows=max(5,int((botH-75)/26));
        return max(0,int(d.apps.size())-rows);
    }
    if(page==Page::Disk) {
        int perPage=max(3,int((logicalH-66.f)/188.f));
        return max(0,int(d.hw.disk.size())-perPage);
    }
#ifndef SCOPE_BUILDER
    if(page==Page::Processes)return procScrollLimit();
    if(page==Page::Startup)return startupScrollLimit();
#endif
    return 0;
}
float View::sideScrollLimit(const Display& d) const {
    auto sl=computeSideLayout(d.hw,logicalH,sideScroll);
    return sl.scrollable?max(0.f,sl.totalH-sl.clipH):0.f;
}
GpuRequests View::gpuRequests(const Display& d,bool visible) const {
    if(d.hw.gpus.empty())return {};
    uint32_t m=0;
    if(page==Page::Gpu)m=1u<<std::clamp(activeGpu,0,int(d.hw.gpus.size())-1);
    else if(page==Page::Home) {
        const Sample* latest=d.series.empty()?nullptr:&d.series.back();
        m=computeHomeLayout(d.hw,*this,latest,logicalH).visibleMask();
    } else m=1u<<resolvedGpu(d.hw,0);
    // SensorPanel output may request another counter slot. It never consumes
    // VRAM temperatures, so use the visible card set before that expansion.
    const auto memory=visible&&(page==Page::Home||(page==Page::Gpu&&!gpuGrid))?m:0u;
    // M04：仅当开启 AIDA64 增强输出时才额外显式纳入主 N 卡，否则允许核显/NPU 页面下 N 卡掩码为 0
    if(bridge) {
        for(size_t i=0;i<d.hw.gpus.size()&&i<MaxGpus;i++)if(d.hw.gpus[i].isNvidia){m|=(1u<<i);break;}
    }
    return {m,memory};
}

void render(Canvas& c,const Display& d,const View& v,ReadoutTip* shown) {
    if(shown)*shown={};
    const float lh=c.logicalHeight();
    const auto& pal=paletteFor(v.darkTheme);
    auto credit=[&](){
        c.flushText();
        const auto cb=creditBoundsFor(lh);
        const auto lb=projectLinkBoundsFor(lh);
        if(v.blendingCredit)c.startPatch(cb);
        c.box(cb,0x102940,10);
        if(!c.authorAvatar(cb.x+54,cb.y+48,70))c.icon(0,cb.x+43,cb.y+37,0x80E4F1);
        const float x=lb.x;
        c.text(L"盗版の雪風酱（Yukikaze20170315）",{x,cb.y+7,780-x,29},19,0xFFFFFF,Strong,Left,15);
        c.text(L"项目维护者 / CornerScope project maintainer",{x,cb.y+37,780-x,22},13,0xDBEAF4,Normal,Left,11);
        const bool hot=lb.has(v.mx,v.my);
        const Color link=hot?0xFFFFFF:0x80E4F1;
        c.text(ProjectUrl,{x,cb.y+60,lb.w,25},14,link,Number,Left,11);
        c.line(x,cb.y+83,x+min(lb.w,c.textWidth(ProjectUrl,14,Number)),cb.y+83,link,1,hot?1.f:.65f);
        if(v.blendingCredit)c.finishPatch();
    };
    if(d.series.empty()) {
        c.text(v.samplingFailed?L"硬件采集启动失败，请点击下方按钮重试":L"正在读取本机传感器…",
               {0,0,1120,lh},17,pal.plain,Normal,Center);
        // 空帧态同样绘制右上角最小化/关闭按钮；异常时走独立零 Sample 依赖告警绘制函数，绝不解引用空 series！
        c.box({1026,0,85,34},pal.bg);
        for(int i=0;i<2;i++) {
            Rect r=controlRect(i);bool hot=r.has(v.mx,v.my);
            if(hot)c.box(r,i?pal.winCloseHover:pal.winMinHover,3);
            c.icon(controls[i],r.x+8,r.y+5,i&&hot?pal.winCloseIconHot:pal.plain);
        }
        if(v.samplingFailed) {
            c.flushText();
            drawSamplingFailedOverlay(c,v,lh);
        } else if(v.attribution)credit();
        return;
    }
    Painter paint(c,d,v);
    paint.sidebar();
    switch(v.page) {
        case Page::Home:paint.home();break;
        case Page::Cpu:paint.cpu();break;
        case Page::Gpu:paint.gpu();break;
        case Page::Ram:paint.memory();break;
        case Page::Net:paint.net();break;
        case Page::Disk:paint.disks();break;
#ifndef SCOPE_BUILDER
        case Page::Processes:paint.processes();break;
        case Page::Startup:paint.startupApps();break;
#endif
    }
    paint.windowControls();
    // 底边拉伸手柄提示（任意页面底边居中可见，鼠标靠近底边 10px 高亮提示）
    {
        bool gripHot=v.my>=lh-10.f&&v.my<=lh+2.f&&v.mx>=0&&v.mx<=1120.f;
        float gw=gripHot?76.f:48.f;
        c.box({560.f-gw*0.5f,lh-4.5f,gw,3.f},gripHot?pal.cyan:pal.gripIdle,1.5f);
    }
    // M12/P1-A：高危倒计时与采集异常持续告警浮层优先于署名与普通提示条，绝不被遮挡
    if(v.samplingFailed||v.shutdownDeadline){c.flushText();paint.overlay();}
    else if(paint.issue&&(!v.attribution||!creditBoundsFor(lh).has(v.mx,v.my))&&v.banner.empty()) {
        c.flushText();paint.drawIssue();
        if(shown)*shown=paint.issue;
        if(v.attribution)credit();
    } else if(v.attribution)credit();
    else if(!paint.hint.empty()||!v.banner.empty()){c.flushText();paint.overlay();}
}
