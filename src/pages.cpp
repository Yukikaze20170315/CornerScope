#include "ui.h"
#include <numeric>

// 固定的逻辑画布在 100% 下是 1120 × 620，首次启动映射到 1328 × 735。
namespace {
constexpr float X=263,W=841,RightX=X+W;
constexpr int Rows=5;
const int controls[]={Minimize,Close};
constexpr Color CpuFill=0xC1ECFA,GpuFill=0xE5D0FF,MemFill=0xC8DFFF,DriveFill=0xE3F1CD,NetFill=0xFDDBE6;
Rect threadRect(int i,bool detail,int count) {
    int cols=count<=8?4:8,rows=max(1,(count+cols-1)/cols);
    float h=detail?377.f:243.f,y=detail?79.f:39.f,gap=detail?4.f:3.f;
    float bw=(W+gap)/cols,bh=(h+gap)/rows;
    return {X+(i%cols)*bw,y+(i/cols)*bh,bw-gap,bh-gap};
}
}
Rect overviewLink(){return {8,6,233,31};}
Rect sideRect(int i){return {8,41.f+82*i,233,80};}
Rect controlRect(int i){return {1038.f+38*i,2,37,31};}
Rect homeGpuRect(int i,bool large){
    float dy=large?113.f:55.f,y=large?42.f:330.f;
    return {X+(W+11)/5*(i%5),y+dy*(i/5),(W+11)/5-11,dy-3};
}
Rect detailGpuRect(int i){return {X+(W+12)/2*(i%2),43+130.f*(i/2),(W-12)/2,123};}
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
        default:return NA;
    }
}
namespace {
using Fn=std::function<double(const Sample&)>;
bool detailed(int id){return id==Ray||id==Dram||id==Fma||id==Compute||id==Pixel||id==Vertex;}
bool directGpm(int id){return id==Bandwidth||id==Occupancy||id==Float32||id==Float16||id==Float64||
                            id==IntMath||id==Flow||id==Jpg;}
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
wstring clockText(SYSTEMTIME t){return fmt(L"%02u:%02u:%02u",t.wHour,t.wMinute,t.wSecond);}
wstring uptime(ULONGLONG ms) {
    auto s=ms/1000;
    return fmt(L"%llu 天 %02u:%02u:%02u",s/86400,unsigned(s/3600%24),unsigned(s/60%60),unsigned(s%60));
}
wstring bus(const GpuData& g) {
    return g.gen&&g.width?fmt(L"PCIe %u.0 ×%u",g.gen,g.width):dash();
}
double diskIO(const Sample& s){
    double n=0;bool seen=false;
    for(auto& d:s.disk) {if(good(d.read)){n+=d.read;seen=true;}if(good(d.write)){n+=d.write;seen=true;}}
    return seen?n:NA;
}
double ceiling(double v) {
    if(!good(v)||v<=0)return 1;
    double n=pow(10.,floor(log10(v)));
    for(double factor:{1.,2.,5.,10.})if(v<=n*factor)return n*factor;
    return n*10;
}
Color thermal(double v,Color normal,double warn=83.) {
    return v>=warn+8?Red:v>=warn?Amber:normal;
}
struct Painter {
    Canvas& c;
    const Display& d;
    const View& v;
    const Sample& s;
    const Hardware& hw;
    wstring hint;
    float hx=0,hy=0;
    vector<D2D1_POINT_2F> points;
    Painter(Canvas& canvas,const Display& data,const View& view):
        c(canvas),d(data),v(view),s(data.series.back()),hw(data.hw){points.reserve(d.series.size()+4);}
    void txt(float x,float y,float w,float h,const wstring& label,int size,Color col=Ink,
             Face f=Normal,Align align=Left,int shrink=0) {
        c.text(label,{x,y,w,h},size,col,f,align,shrink);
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
    // 样本按真实时刻定位。左右边界只裁剪或延展图形，读数、悬停和统计始终指向实测样本。
    void plot(Rect a,const Fn& fn,const wstring& label,Color stroke,Color fill,double top=100,
              int columns=8,int rows=10,int id=-1,bool thumb=false,const wstring& suffix=L"%",double low=0) {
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
            // 在下次采集到来之前，当前的有效值一直显示到这一帧的时间线右端。
            // 已过期、已关闭或休眠后的读数不能跨越断点。
            if(last&&through>last&&s.ms-through<=span){
                if(!connected)add(a.x,lastY);
                add(position(through),lastY);
            }
            last=0;connected=false;
        };
        for(const auto& t:d.series) {
            // 额外读取左边界外一个最长采样周期及抖动余量，避免滚动时左侧周期性缺一截。
            if(t.ms>s.ms||s.ms-t.ms>span+12000)continue;
            bool slow=detailed(id)||(id==Sm&&!good(t.gpu.gpm[SmActive]))||
                      (id==Tensor&&!good(t.gpu.gpm[TensorPipe]));
            ULONGLONG ms=slow?t.gpu.detailAt:(directGpm(id)||id==Sm||id==Tensor)?t.gpu.gpmAt:t.ms;
            int step=slow?t.gpu.detailMs:t.intervalMs;
            if(t.gap)finish();
            double value=fn(t);
            if(!good(value)||!ms||ms>t.ms+1000||t.ms>ms+step+900){finish();continue;}
            if(ms==last){through=t.ms;continue;}
            int cadence=max(lastStep,step);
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
            last=ms;lastStep=step;lastX=x;lastY=y;through=t.ms;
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
            c.text(empty,a,11,Quiet,Normal,Center);
        }
        if(!thumb&&good(nearVal)&&nearDist<max(5.f,1.1f*a.w*nearStep/float(span))) {
            c.line(nearX,a.y,nearX,a.bottom(),stroke,1,.75f);
            c.dot(nearX,nearY,3.2f,Bg);c.dot(nearX,nearY,2.2f,stroke);
            auto val=suffix==L"/s"?rate(nearVal):suffix==L"%"?percentText(nearVal,true):
                     suffix==L"MB"?integer(nearVal)+L" MB":number(nearVal,2)+suffix;
            auto ago=s.ms-min(s.ms,nearTime);
            tip((ago>=100?fmt(L"%.1f 秒前",ago/1000.):wstring(L"当前"))+L"    "+label+L"    "+val);
        }
    }
    // 分组名称占据边线上实际需要的宽度。设备名始终在所属图表上方。
    void legend(float x,float y,float limit,const wstring& name,int size,Color ink,Face face,Color bg=Bg,int smallest=10) {
        float tw=min(limit,c.textWidth(name,size,face)+2);
        c.box({x-5,y-9,tw+10,18},bg);
        txt(x,y-12,tw,24,name,size,ink,face,Left,smallest);
    }
    void group(Rect r,Color edge=0xCCD4DD,Color bg=Bg) {
        c.box(r,bg,5);
        c.border({r.x+.5f,r.y+.5f,r.w-1,r.h-1},edge,5);
        c.line(r.x+5,r.y+1.5f,r.right()-5,r.y+1.5f,0xDDE3EA,1,.36f);
    }
    void mainGroup(float y,float bottom,const wstring& title,const wstring& model,const wstring& metrics,
                   Color color,bool buttons=false){
        group({X-9,y,W+18,bottom-y});
        auto left=X+3;
        float titleWidth=c.textWidth(title,21,Number)+12;
        float maxEnd=buttons?1023.f:RightX-1;
        float valWidth=min(c.textWidth(metrics,17,Number)+5,321.f);
        float nameWidth=min(maxEnd-valWidth-left-titleWidth-13,c.textWidth(model,14,Number)+4);
        c.box({left-5,y-13,titleWidth+nameWidth+10,26},Bg);
        txt(left,y-16,titleWidth,32,title,21,Ink,Number);
        txt(left+titleWidth,y-12,nameWidth,25,model,14,Plain,Number,Left,11);
        c.box({maxEnd-valWidth-6,y-11,valWidth+11,22},Bg);
        txt(maxEnd-valWidth,y-14,valWidth,28,metrics,17,color,Number,Right,12);
    }
    void windowControls() {
        c.box({1026,0,85,34},Bg);
        for(int i=0;i<2;i++) {
            Rect r=controlRect(i);bool hot=r.has(v.mx,v.my);
            if(hot){c.box(r,i?0xC42B1C:0xE4EAF2,3);tip(i?L"关闭":L"最小化");}
            c.icon(controls[i],r.x+8,r.y+5,i&&hot?Bg:Plain);
        }
    }
    void overviewRow(){
        auto r=overviewLink();
        bool active=v.page==Page::Home;
        if(active||r.has(v.mx,v.my))c.box(r,active?0xE7F2FC:0xF1F4F8,5);
        if(active)c.box({r.x,r.y+5,3,r.h-10},Cyan,1.5f);
        c.icon(0,r.x+10,r.y+5,active?Cyan:Muted);
        txt(r.x+40,r.y,70,31,L"总览",15,active?0x005D90:Ink,Strong);
        bool warn=(!s.aida||(d.series.size()>2&&((v.activeMode()>=SensorMode::Full&&!s.gpu.collecting)||
                         (v.activeMode()>=SensorMode::Gpm&&!s.gpu.hasGpm))));
        auto now=GetTickCount64();
        wstring right=warn?(!s.aida?L"未接入温度":L"采样受限"):v.pmAllowed?
            fmt(L"加长 %u 秒",unsigned(v.pmUntil>now?(v.pmUntil-now+999)/1000:0)):
            v.bridge?wstring(L"原生输出中"):fmt(L"最近 %d 秒",v.span);
        txt(r.x+105,r.y,117,31,right,12,warn?Amber:Muted,Normal,Right,10);
        if(r.has(v.mx,v.my)) {
            wstring state=warn?(!s.aida?L"检查 AIDA64 共享内存":s.gpu.status):
                wstring(v.pmAllowed?L"加长采样":ProfileLabels[int(v.profile)])+L"，每 "+intervalText(v.activeIntervalMs())+L"更新";
            tip(state+L"   ·   右键设置");
        }
    }
    void sidebar(){
        overviewRow();
        auto bandwidth=[](double bytes){
            if(!good(bytes))return dash();
            double k=bytes*.008;
            if(k>=1000000)return unit(k/1000000,L" Gbps",2);
            if(k>=1000)return unit(k/1000,L" Mbps",k>=10000?1:2);
            return unit(k,L" Kbps",1);
        };
        for(int i=0;i<7;i++) {
            Rect r=sideRect(i);float x=r.x+9,y=r.y;
            bool selected=(i==0&&v.page==Page::Cpu)||(i==1&&v.page==Page::Ram)||
               (i==5&&v.page==Page::Net)||(i==6&&v.page==Page::Gpu)||
               (i>=2&&i<=4&&v.page==Page::Disk&&(v.focusDisk<0||v.focusDisk==i-2));
            Color back=selected?0xEEF6FF:r.has(v.mx,v.my)?0xF4F8FC:Bg;
            auto panel=Rect{r.x,y+11,r.w,68};
            group(panel,selected?0x4093CC:r.has(v.mx,v.my)?0x8EADC1:0xC7D1DA,back);
            wstring label,model,reading,aux;
            Color col=Cyan,fill=CpuFill;
            Fn f;double maximum=100,heat=NA;
            if(i==0) {
                label=L"CPU";model=hw.cpu;heat=s.cpuT;
                reading=percentText(s.cpu)+L"    "+unit(s.ghz,L" GHz",2);
                f=[](auto& a){return a.cpu;};
            } else if(i==1) {
                label=L"内存";col=Blue;fill=MemFill;
                if(!hw.ram.empty())model=hw.ram[0].model;
                heat=max(s.ram.temp[0],s.ram.temp[1]);
                reading=number(s.ram.used/1024,1)+L" / "+unit(s.ram.total/1024,L" GB",1)+L"  ("+percentText(s.ram.pct)+L")";
                f=[](auto& a){return a.ram.pct;};
            } else if(i<5) {
                int k=i-2;col=Green;fill=DriveFill;
                if(k>=int(hw.disk.size())){txt(x,y+10,212,50,L"无物理磁盘",13,Quiet);continue;}
                auto& z=hw.disk[k];heat=s.disk[k].temp;
                label=fmt(L"磁盘 %u (%s)",z.index,z.drive.c_str());model=z.model;
                reading=z.kind+L" ("+z.bus+L")    "+percentText(s.disk[k].active);
                f=[k](auto& a){return a.disk[k].active;};
            } else if(i==5) {
                label=L"以太网";model=hw.nic;aux=hw.nicAlias;col=Rose;fill=NetFill;
                f=[](auto& a){return good(a.up)&&good(a.down)?a.up+a.down:NA;};
                maximum=ceiling(peak(f));
            } else {
                label=L"GPU 0";model=hw.gpu;col=Purple;fill=GpuFill;heat=s.gpu.temp;
                reading=percentText(s.gpu.load)+L"    "+unit(s.gpu.memory/1024,L" GB",1);
                f=[](auto& a){return a.gpu.load;};
            }
            legend(x+1,y+11,213,model,12,selected?0x075D9C:0x314E65,Number);
            plot({x,y+25,58,44},f,label,col,fill,maximum,5,4,-1,true);
            txt(x+68,y+(i==5?18:21),105,24,label,15,Ink,Strong,Left,12);
            txt(x+167,y+(i==5?18:21),48,24,i==5?aux:temp(heat),13,i==5?Plain:thermal(heat,Muted),Number,Right,11);
            if(i==5){
                txt(x+68,y+39,148,17,L"发送   "+bandwidth(s.up),12,0xA12251,Normal,Left,10);
                txt(x+68,y+55,148,17,L"接收   "+bandwidth(s.down),12,0x175989,Normal,Left,10);
            } else txt(x+68,y+46,148,23,reading,14,Plain,Number,Left,11);
            if(r.has(v.mx,v.my)&&v.my<y+22)tip(model);
        }
    }
    void title(const wstring& name,const wstring& model,const wstring& right,Color tint) {
        mainGroup(19,612,name,model,right,tint,true);
    }
    void metric(float x,float y,float w,const wstring& label,const wstring& value,Color col=Ink,int size=24) {
        txt(x,y,w,20,label,13,Muted);
        txt(x,y+19,w,34,value,size,col,Number,Left,14);
    }
    void overlay() {
        if(!v.banner.empty()) {
            auto w=min(854.f,40.f+float(v.banner.size())*15);
            c.box({560-w/2,558,w,45},0x293745,9);c.border({560-w/2,558,w,45},0x43586B,9);
            txt(573-w/2,561,w-26,39,v.banner,15,0xFFFFFF,Normal,Center,12);return;
        }
        if(hint.empty())return;
        float w=34;for(auto k:hint)w+=k>255?13.5f:8.1f;
        w=std::clamp(w,92.f,653.f);
        float x=std::clamp(hx-w/2,8.f,1112-w),y=hy<62?hy+24:hy-53;
        c.box({x,y,w,36},0x28384A,7);c.border({x,y,w,36},0x425971,7);
        txt(x+9,y+1,w-18,34,hint,13,0xFFFFFF,Normal,Center,11);
    }
    void processorPlots(bool detail) {
        int n=int(hw.threads);
        for(int i=0;i<n;i++){
            Rect b=threadRect(i,detail,n);
            auto label=fmt(L"逻辑处理器 %d",i);
            plot(b,[i](const Sample& q){return q.thread[i];},label,Cyan,CpuFill,100,6,10);
            bool hot=b.has(v.mx,v.my);
            if(detail&&i==v.focusThread)c.border({b.x+.5f,b.y+.5f,b.w-1,b.h-1},Cyan,0,1.5f);
            if(v.cpuLabels||hot){
                auto text=hot?fmt(L"%d   %s",i,percentText(s.thread[i]).c_str()):percentText(s.thread[i]);
                // 数字直接叠在网格上，避免逐图添加工具栏挤占曲线面积。
                txt(b.x+4,b.y+1,b.w-9,min(19.f,b.h-2),text,detail?13:11,0x084F73,Number,Right,9);
            }
        }
    }
    void modulePlot(Rect cell,int id,bool big=false,bool choose=false) {
        float labelHeight=big?23.f:18.f;
        bool isMem=id==Dedicated||id==Shared;
        double top=id==Dedicated?hw.vramTotal:id==Shared?hw.sharedLimit:100.;
        double current=moduleValue(s.gpu,id);
        wstring name=ModuleNames[id];
        wstring val=percentText(current,true);
        if(isMem){
            auto p=good(current)&&top>0?current*100/top:NA;
            val=big?unit(current/1024,L" GB",2)+L" / "+unit(top/1024,L" GB",1)+L"   "+percentText(p,true):
                    percentText(p,true);
        }
        auto x=cell.x,y=cell.y,w=cell.w;
        Rect head{x,y,w,labelHeight};
        bool hot=head.has(v.mx,v.my);
        if(hot)c.box(head,0xF1ECFC,2);
        float offset=0;
        if(choose){
            c.line(x+1,y+10,x+5,y+14,Muted,1);
            c.line(x+5,y+14,x+9,y+10,Muted,1);offset=14;
        }
        float valueW=big?(isMem?225.f:95.f):54.f;
        txt(x+offset,y,w-valueW-offset,labelHeight,name,big?14:12,hot?Purple:Plain,Normal,Left,10);
        txt(x+w-valueW,y,valueW-1,labelHeight,val,big?14:12,hot?Purple:0x462A71,Number,Right,10);
        if(hot){
            wstring hint=helpFor(id);
            if(hint.empty())hint=name;
            if(isMem)hint=integer(current)+L" / "+integer(top)+L" MB";
            if(detailed(id)){
                if(s.gpu.detailAt&&s.ms>=s.gpu.detailAt)
                    hint+=fmt(L"   ·   %.1f 秒前采集",(s.ms-s.gpu.detailAt)/1000.);
                else if(v.activeMode()<SensorMode::Full)hint+=L"   ·   切到全项常开可采集";
                else hint+=L"   ·   "+s.gpu.status;
            }
            tip(choose?L"点击更换模块   ·   "+hint:hint);
        }
        plot({x,y+labelHeight,w,cell.h-labelHeight},[id](const Sample& q){return moduleValue(q.gpu,id);},
             name,Purple,GpuFill,top,big?12:8,big?10:6,id,false,isMem?L"MB":L"%");
    }
    void home() {
        // 同屏容纳本机 32 个逻辑处理器与全部 GPU 分项，二者共享相同的历史时间轴。
        auto meta=percentText(s.cpu)+L"     "+unit(s.ghz,L" GHz",2)+L"     "+temp(s.cpuT);
        mainGroup(19,292,L"CPU",hw.cpu,meta,0x006F99,true);
        processorPlots(false);
        auto gpu=percentText(s.gpu.load)+L"     "+unit(s.gpu.watts,L" W")+L"     "+temp(s.gpu.temp);
        mainGroup(312,612,L"GPU",hw.gpu,gpu,0x6925B8);
        for(int i=0;i<CountGrid;i++)modulePlot(homeGpuRect(i),i);
    }
    void cpu() {
        mainGroup(19,612,L"CPU",hw.cpu,fmt(L"%u 核心    %u 线程",hw.cores,hw.threads),0x006F99,true);
        txt(X,44,490,23,fmt(L"%d 秒内的利用率 %%    ·    %u 个逻辑处理器",v.span,hw.threads),13,Muted);
        txt(X+W-186,44,185,23,L"100%",13,Muted,Number,Right);
        processorPlots(true);
        txt(X,460,124,21,fmt(L"%d 秒前",v.span),12,Muted);
        txt(X+W-140,460,139,21,L"现在",12,Muted,Normal,Right);
        metric(X,490,111,L"利用率",percentText(s.cpu,true),Ink,25);
        metric(X+120,490,130,L"速度",unit(s.ghz,L" GHz",2),Ink,25);
        metric(X+258,490,92,L"温度",temp(s.cpuT),thermal(s.cpuT,Ink),25);
        metric(X,552,226,L"正常运行时间",uptime(s.ms),Ink,20);
        metric(X+258,552,106,L"封装功耗",unit(s.pkgW,L" W"),Ink,20);
        const wstring keys[]={L"基准速度",L"内核 / 线程",L"进程",L"CCD 1 / 2"};
        const wstring vals[]={unit(hw.baseMHz/1000.,L" GHz",2),fmt(L"%u / %u",hw.cores,hw.threads),
             to_wstring(d.processes),temp(s.ccd1)+L" / "+temp(s.ccd2)};
        for(int i=0;i<4;i++){
            txt(X+370,487.f+i*29,89,27,keys[i],13,Muted);
            txt(X+456,487.f+i*29,115,27,vals[i],14,Plain,Number,Left,11);
        }
        float a=X+566;
        txt(a,483,200,25,L"总负载",14,Plain);
        txt(a+188,483,86,25,percentText(s.cpu,true),15,Cyan,Number,Right);
        plot({a,511,274,90},[](const Sample& z){return z.cpu;},L"CPU 总负载",Cyan,CpuFill,100,12,10);
    }
    void gpu() {
        const auto& g=s.gpu;
        mainGroup(19,612,L"GPU",hw.gpu,bus(g),0x6925B8,true);
        if(v.gpuGrid){
            for(int i=0;i<CountGrid;i++)modulePlot(homeGpuRect(i,true),i);
            return;
        }
        for(int i=0;i<4;i++)modulePlot(detailGpuRect(i),v.slots[i],true,true);
        modulePlot({X,312,W,82},Dedicated,true);
        modulePlot({X,401,W,82},Shared,true);
        txt(X,486,200,21,fmt(L"%d 秒前",v.span),12,Muted);
        txt(X+W-117,486,116,21,L"现在",12,Muted,Normal,Right);
        metric(X,517,119,L"利用率",percentText(g.load,true),Ink,23);
        metric(X+123,517,144,L"专用显存",unit(g.memory/1024,L" GB",2),Ink,23);
        metric(X+279,517,151,L"共享显存",integer(g.shared)+L" MB",Ink,23);
        metric(X+431,517,122,L"板卡功耗",unit(g.watts,L" W"),Ink,23);
        metric(X+574,517,110,L"核心温度",temp(g.temp),thermal(g.temp,Ink),23);
        metric(X+714,517,120,L"显存温度",temp(g.memTemp),thermal(g.memTemp,Ink),23);
        if(Rect{X,515,119,58}.has(v.mx,v.my))tip(L"Windows 报告的最忙引擎占用率");
        wstring info=g.status;
        if(g.collecting)info+=L"    ·    光追与着色器每 "+intervalText(g.detailMs)+L"采集";
        txt(X,580,510,28,info,13,Muted,Normal,Left,11);
        txt(X+511,580,W-511,28,L"点击上方图表名称可更换监控模块",13,Muted,Normal,Right);
    }
    void memory() {
        const auto& m=s.ram;
        wstring model=hw.ram.empty()?L"物理内存":hw.ram[0].model;
        unsigned speed=hw.ram.empty()?0:hw.ram[0].mt;
        title(L"内存",model,unit(hw.installed/1024,L" GB")+L"   /   "+(speed?fmt(L"%u MT/s",speed):dash()),Blue);
        for(int i=0;i<2;i++) {
            float bx=X+426*i,x=bx+16;
            group({bx,57,415,177});
            Color tint=i?Cyan:Blue;
            legend(x,57,175,i?L"已用物理内存":L"内存使用率",15,Plain,Strong);
            txt(x+184,68,199,30,i?integer(m.used)+L" MB":unit(m.pct,L"%",2),21,tint,Number,Right);
            Fn f=i?Fn([](auto& a){return a.ram.used;}):Fn([](auto& a){return a.ram.pct;});
            double range=i?max(256.,m.total*.0025):100.;
            double low=i?max(0.,floor((m.used-range*.5)/64)*64):0,high=i?low+range:100;
            if(i) {
                double mn=m.used,mx=m.used;
                for(auto& z:d.series)if(recent(z)&&good(f(z))){mn=min(mn,f(z));mx=max(mx,f(z));}
                low=max(0.,floor((mn-range*.33)/64)*64);high=min(m.total,max(low+range,ceil((mx+range*.33)/64)*64));
            }
            plot({x,104,383,94},f,i?L"已用内存":L"内存使用率",tint,i?CpuFill:MemFill,high,12,10,-1,false,i?L"MB":L"%",low);
            txt(x,202,383,22,i?integer(low)+L" – "+integer(high)+L" MB":L"0 – 100%",12,Muted);
        }
        group({X,255,W,118});
        legend(X+16,255,154,L"内存组合",15,Plain,Strong);
        txt(X+144,264,685,27,L"可用  "+integer(m.available)+L" MB      已提交  "+integer(m.commit)+L" / "+integer(m.limit)+
            L" MB      硬件保留  "+integer(hw.installed-m.total)+L" MB",13,Plain,Normal,Right,11);
        double parts[]={m.active,m.modified,m.standby,m.free};
        const wchar_t* titles[]={L"使用中",L"已修改",L"备用",L"空闲"};
        const Color colors[]={Blue,Rose,0x4DA1BD,0xA8B9CA};
        float start=X+17;
        for(int i=0;i<4;i++) {
            float x=X+17+203*i;
            if(good(parts[i])&&m.total>0) {
                float width=float(parts[i]/m.total*812);
                c.box({start,297,max(1.f,width-2),11},colors[i],2);
                start+=width;
            }
            c.dot(x+4,326,3.5f,colors[i]);
            txt(x+15,313,191,26,titles[i]+wstring(L"  ")+integer(parts[i])+L" MB",14,Plain);
        }
        txt(X+17,344,812,23,L"已缓存  "+integer(m.cache)+L" MB       分页池  "+integer(m.paged)+L" MB       非分页池  "+
            integer(m.nonpaged)+L" MB",13,Muted);
        group({X,396,295,205});
        legend(X+16,396,130,L"内存条",15,Plain,Strong);
        txt(X+165,400,114,29,fmt(L"%zu 条已安装",hw.ram.size()),13,Muted,Normal,Right);
        for(size_t i=0;i<min<size_t>(2,hw.ram.size());i++) {
            auto& stick=hw.ram[i];float y=432.f+78*i;
            if(i)c.line(X+16,y-4,X+279,y-4,Frame);
            txt(X+16,y,204,25,L"DIMM "+to_wstring(i?4:2)+L"  ·  "+unit(stick.gib,L" GB"),15,Plain,Strong);
            txt(X+192,y,87,25,temp(m.temp[i]),18,thermal(m.temp[i],Blue,65),Number,Right);
            txt(X+16,y+22,263,24,stick.model,14,Ink,Number,Left,11);
            txt(X+16,y+44,263,23,stick.slot+fmt(L"   /   %u MT/s",stick.mt),12,Muted,Normal,Left,11);
        }
        float bx=X+307,x=bx+16;
        group({bx,396,534,205});
        legend(x,396,150,L"应用占用",15,Plain,Strong);
        const int n=int(d.apps.size()),offset=std::clamp(v.scroll,0,max(0,n-Rows));
        txt(x+194,401,310,25,n?fmt(L"%d – %d / %d    ·    滚轮翻阅",offset+1,min(n,offset+Rows),n):L"读取中",12,Muted,Normal,Right);
        txt(x,433,171,23,L"进程名",13,Muted);
        txt(x+171,433,57,23,L"进程数",12,Muted,Normal,Right);
        txt(x+229,433,138,23,v.byCommit?L"专用工作集":L"专用工作集 ↓",13,v.byCommit?Muted:Amber,Normal,Right);
        txt(x+368,433,130,23,v.byCommit?L"提交量 ↓":L"提交量",13,v.byCommit?Amber:Muted,Normal,Right);
        c.line(x,458,x+500,458,Frame);
        vector<const AppMem*> rows;
        for(auto& entry:d.apps)rows.push_back(&entry);
        if(v.byCommit)std::stable_sort(rows.begin(),rows.end(),[](auto a,auto b){return a->commit>b->commit;});
        for(int i=0;i<Rows&&offset+i<n;i++) {
            auto& p=*rows[offset+i];float y=461.f+i*26;
            if(Rect{x,y,500,26}.has(v.mx,v.my)){c.box({x-4,y,506,26},Hover,4);tip(p.name+L"    "+to_wstring(p.count)+L" 个进程");}
            txt(x,y,178,26,p.name,14,Plain,Normal,Left,11);
            txt(x+182,y,46,26,to_wstring(p.count),13,Muted,Number,Right);
            txt(x+232,y,135,26,integer(p.ram)+L" MB",14,v.byCommit?Plain:Ink,Number,Right);
            txt(x+368,y,130,26,integer(p.commit)+L" MB",14,v.byCommit?Ink:Plain,Number,Right);
        }
        if(n>Rows) {
            float h=max(12.f,130.f*Rows/n);
            c.box({x+509,461,4,130},Frame,2);
            c.box({x+509,461+(130-h)*offset/(n-Rows),4,h},Quiet,2);
        }
    }
    void net() {
        title(L"网络",hw.nic,hw.nicAlias+L"   /   "+unit(hw.nicSpeed/1e9,L" Gbps",1),Blue);
        for(int i=0;i<2;i++) {
            float y=57+283.f*i,x=X+20;
            group({X,y,W,259});
            Color tint=i?Rose:Blue;
            auto label=i?L"上传":L"下载";
            Fn fn=i?Fn([](auto& a){return a.up;}):Fn([](auto& a){return a.down;});
            double peakV=peak(fn),top=ceiling(max(1024.,peakV)/1024)*1024;
            legend(x,y,170,i?L"发送  /  上传":L"接收  /  下载",16,tint,Strong);
            txt(x,y+19,110,25,L"当前速率",14,Muted);
            txt(x,y+46,235,52,rate(fn(s)),34,Ink,Number,Left,27);
            txt(x,y+113,89,25,L"区间峰值",13,Muted);
            txt(x+88,y+111,138,29,rate(peakV),17,Plain,Number,Right);
            txt(x,y+148,89,25,L"区间平均",13,Muted);
            txt(x+88,y+146,138,29,rate(avg(fn)),17,Plain,Number,Right);
            txt(x,y+183,89,25,L"网卡累计",13,Muted);
            txt(x+88,y+181,138,29,volume(i?s.txTotal:s.rxTotal),17,Plain,Number,Right);
            c.line(x+250,y+21,x+250,y+233,Frame);
            float gx=x+275;
            txt(gx,y+12,250,25,L"实时速率",13,Muted);
            txt(gx+272,y+12,258,25,rate(top),13,tint,Number,Right);
            plot({gx,y+45,530,165},fn,label,tint,i?NetFill:MemFill,top,16,10,-1,false,L"/s");
            txt(gx,y+216,140,24,fmt(L"%d 秒前",v.span),12,Muted);
            txt(gx+420,y+216,110,24,L"现在",12,Muted,Normal,Right);
        }
    }
    void disks() {
        title(L"磁盘",fmt(L"%zu 块物理磁盘",hw.disk.size()),L"读取    /    写入",Green);
        if(hw.disk.empty()){txt(X,220,W,60,L"未检测到物理磁盘",20,Muted,Normal,Center);return;}
        int first=std::clamp(v.scroll,0,max(0,int(hw.disk.size())-3));
        for(int i=0;i<3&&first+i<int(hw.disk.size());i++) {
            int k=first+i;
            auto& disk=hw.disk[k];auto& a=s.disk[k];float x=X+17,y=59+i*188.f;
            group({X,y,W,166},v.focusDisk==k?0x79A6C9:0xCCD4DD);
            legend(x,y,500,disk.model,17,Plain,Number);
            txt(x,y+22,260,31,fmt(L"磁盘 %u   ·   %s",disk.index,disk.drive.c_str()),18,Ink,Strong);
            txt(x+263,y+20,75,32,temp(a.temp),21,thermal(a.temp,Green,63),Number,Right);
            const auto cap=disk.bytes>=1e12?unit(disk.bytes/1e12,L" TB",2):unit(disk.bytes/1e9,L" GB",1);
            txt(x,y+67,336,27,disk.kind+L"  /  "+disk.bus+L"  ·  "+cap,15,Plain,Strong);
            txt(x,y+109,336,25,integer(disk.bytes/MiB)+L" MB      活动时间  "+percentText(a.active,true),13,Muted,Number);
            c.line(x+350,y+18,x+350,y+145,Frame);
            for(int j=0;j<2;j++) {
                float a=x+368+j*226;
                auto f=[=](const Sample& t){return j?t.disk[k].write:t.disk[k].read;};
                Color color=j?Amber:Green;
                auto title=j?L"写入":L"读取";
                txt(a,y+12,68,30,title,14,color,Strong);
                txt(a+64,y+10,144,33,rate(f(s)),19,Ink,Number,Right,15);
                auto peakV=peak(f);
                double high=ceiling(max(1024.,peakV)/1024)*1024;
                plot({a,y+48,208,74},f,disk.drive+L" "+title,color,j?0xFFEDCF:DriveFill,high,10,7,-1,false,L"/s");
                txt(a,y+127,209,24,L"峰值  "+rate(peakV),12,Muted);
            }
        }
    }
};
}
int View::hit(float x,float y)const {
    if(attribution&&CreditBounds.has(x,y))return ProjectLinkBounds.has(x,y)?ProjectLink:CreditBody;
    if(overviewLink().has(x,y))return FirstPage;
    for(int i=0;i<7;i++)if(sideRect(i).has(x,y))return SideLinks[i];
    for(int i=0;i<2;i++)if(controlRect(i).has(x,y))return controls[i];
    if(page==Page::Home||page==Page::Cpu){
        for(int i=0;i<32;i++)if(threadRect(i,page==Page::Cpu,32).has(x,y))return FocusThread+i;
    }
    if(page==Page::Home||(page==Page::Gpu&&gpuGrid)){
        for(int i=0;i<CountGrid;i++)if(homeGpuRect(i,page==Page::Gpu).has(x,y))return FocusModule+i;
    }
    if(page==Page::Gpu) {
        if(!gpuGrid)for(int i=0;i<4;i++) {
            auto a=detailGpuRect(i);a.h=23;
            if(a.has(x,y))return PickSlot+i;
        }
    }
    if(page==Page::Ram) {
        if(Rect{806,428,144,32}.has(x,y))return SortRam;
        if(Rect{950,428,145,32}.has(x,y))return SortCommit;
        if(Rect{1079,461,20,130}.has(x,y))return y<526?ScrollUp:ScrollDown;
    }
    return None;
}
int View::scrollLimit(const Display& d) const {
    if(page==Page::Ram)return max(0,int(d.apps.size())-Rows);
    if(page==Page::Disk)return max(0,int(d.hw.disk.size())-3);
    return 0;
}
void render(Canvas& c,const Display& d,const View& v) {
    auto credit=[&](){
        c.flushText();
        if(v.blendingCredit)c.startPatch(CreditBounds);
        c.box(CreditBounds,0x102940,10);
        if(!c.authorAvatar(378,552,70))c.icon(0,367,541,0x80E4F1);
        const float x=ProjectLinkBounds.x;
        c.text(L"盗版の雪風酱（Yukikaze20170315）",{x,511,780-x,29},19,0xFFFFFF,Strong,Left,15);
        c.text(L"项目维护者 / CornerScope project maintainer",{x,541,780-x,22},13,0xDBEAF4,Normal,Left,11);
        const bool hot=ProjectLinkBounds.has(v.mx,v.my);
        const Color link=hot?0xFFFFFF:0x80E4F1;
        c.text(ProjectUrl,{x,564,ProjectLinkBounds.w,25},14,link,Number,Left,11);
        c.line(x,587,x+min(ProjectLinkBounds.w,c.textWidth(ProjectUrl,14,Number)),587,link,1,hot?1.f:.65f);
        if(v.blendingCredit)c.finishPatch();
    };
    if(d.series.empty()) {
        c.text(L"正在读取本机传感器…",{0,0,1120,620},17,Plain,Normal,Center);
        if(v.attribution)credit();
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
    }
    paint.windowControls();
    if(v.attribution)credit();
    else if(!paint.hint.empty()||!v.banner.empty()){c.flushText();paint.overlay();}
}
