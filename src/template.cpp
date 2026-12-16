#include "ui.h"
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using std::string;
using std::to_string;
using Path=std::filesystem::path;
constexpr int width=1328,height=735;
constexpr int plate=0x151D28;
string tag(const string& key,const string& val) {
    return "<"+key+">"+val+"</"+key+">";
}
string tag(const string& key,int val) {return tag(key,to_string(val));}
int bgr(Color c) {return ((c&255)<<16)|(c&0xff00)|((c>>16)&255);}
string xy(int x,int y) {
    if(x<0||y<0||x>=width||y>=height)throw std::runtime_error("item outside panel");
    return tag("ITMX",x)+tag("ITMY",y);
}
struct Layout {
    Canvas c;
    string text;
    int graphs=0,values=0;
    bool plus;
    std::set<string> ids;
    string background;
    explicit Layout(bool enhanced):plus(enhanced){
        background=plus?"CornerScope_Plus_1328.png":"CornerScope_Core_1328.png";
        c.begin(width,height,true);
        line(tag("SPVER",200)+tag("SWVER","8.20.8100"));
        line(tag("SPWIDTH",width)+tag("SPHEIGHT",height)+tag("SPBGCOLOR",bgr(Bg)));
        line(tag("ID","IMG")+tag("BGIMG",1)+xy(0,0)+tag("IMGFIL",background));
    }
    void line(const string& row) {text+=row+"\r\n";}
    void label(int x,int y,int w,int h,const wstring& str,int size=14,Color color=Muted,Face face=Normal) {
        c.text(str,{float(x),float(y),float(w),float(h)},size,color,face,Left,max(11,size-2));
    }
    void section(float x,float y,float w,float h) {
        c.box({x,y,w,h},Panel,12);c.border({x+.5f,y+.5f,w-1,h-1},Frame,12);
    }
    // 布局文件仅存储传感器绑定，型号与中文标题由同一套 DirectWrite 字体绘入背景。
    void value(const string& id,int x,int y,int size,Color color,const string& unit="",bool bold=true) {
        ids.insert(id);values++;
        line(tag("ID","[SIMPLE]"+id)+tag("TXTSIZ",size)+tag("FNTNAM","Segoe UI")+
             tag("TXTCOL",bgr(color))+tag("TXTBIR",bold?"100":"000")+
             tag("SHWLBL",0)+tag("LBL",id)+tag("SHWUNT",int(!unit.empty()))+tag("UNT",unit)+xy(x,y));
    }
    void graph(const string& id,int x,int y,int w,int h,Color color,int maximum=100,bool autoScale=false,int step=0) {
        if(x+w>width||y+h>height||w<10||h<8)throw std::runtime_error("invalid chart bounds");
        graphs++;ids.insert(id);
        if(step==0)step=std::clamp(int(lround(w/60.)),1,10);
        line(tag("ID","[GRAPH]"+id)+tag("LBL",id)+tag("TYP","LG")+tag("WID",w)+tag("HEI",h)+
             tag("GPHSTP",step)+tag("GPHTCK",h<40?1:2)+tag("GRDDNS",h<40?16:32)+
             tag("MINVAL",0)+tag("MAXVAL",maximum)+tag("AUTSCL",int(autoScale))+
             tag("GRDCOL",bgr(Grid))+tag("GPHCOL",bgr(color))+tag("BGCOL",bgr(plate))+
             tag("FRMCOL",bgr(Frame))+tag("GPHBFG","000")+tag("SHWSCL",0)+tag("TXTSIZ",8)+
             tag("FNTNAM","Segoe UI")+tag("SCLCOL",bgr(Muted))+tag("SCLBI","000")+xy(x,y));
    }
    void header() {
        c.icon(6,18,12,Cyan);
        label(54,4,150,39,L"CornerScope",22,Ink,Number);
        c.line(215,13,215,35,Frame);
        label(238,5,285,38,plus?L"AIDA64  /  硬件增强":L"AIDA64  /  性能总览",16,Plain,Strong);
        if(plus) {
            label(598,7,111,35,L"增强数据时间",13,Cyan);
            value("SREGVALS10",696,13,12,Cyan);
        }
        label(832,7,94,35,L"运行时间",14,Muted);
        value("SUPTIME",913,12,13,Plain);
        c.line(1144,13,1144,35,Frame);
        label(1166,7,46,35,L"时间",14,Muted);
        value("STIME",1213,12,13,Ink);
    }
    void cpu() {
        section(16,56,646,400);c.icon(1,35,76,Cyan);
        label(66,65,58,39,L"CPU",23,Cyan,Number);
        label(137,66,498,38,L"AMD Ryzen 9 9950X3D 16-Core Processor",19,Ink,Number);
        label(35,109,57,28,L"总负载");value("SCPUUTI",93,111,14,Cyan,"%");
        label(181,109,46,28,L"频率");value("SCPUCLK",228,111,13,Ink," MHz");
        label(362,109,48,28,L"温度");value("TCPU",410,111,13,Ink," °C");
        label(509,109,46,28,L"功耗");value("PCPUPKG",552,111,13,Ink," W");
        graph("SCPUUTI",35,148,607,58,Cyan);
        for(int i=0;i<32;i++) {
            int x=35+(i%8)*77,y=216+(i/8)*57;
            string id="SCPU"+to_string(i+1)+"UTI";
            label(x,y,23,22,fmt(L"%02d",i),12,Quiet,Mono);
            value(id,x+27,y+1,10,Plain,"%",false);
            graph(id,x,y+23,68,28,Cyan,100,false,1);
        }
    }
    void gpu() {
        section(676,56,636,400);c.icon(2,695,76,Purple);
        label(726,65,62,39,L"GPU",23,Purple,Number);
        label(802,66,331,38,L"NVIDIA GeForce RTX 5090",19,Ink,Number);
        label(1148,66,151,38,L"上限 PCIe 5.0 ×16",15,Plain,Strong);
        label(696,109,66,28,L"核心温度");value("TGPU1",770,111,13,Purple," °C");
        label(846,109,67,28,L"显存温度");value("TGPU1MEM",919,111,13,Ink," °C");
        label(991,109,44,28,L"频率");value("SGPU1CLK",1033,111,13,Ink," MHz");
        label(1163,109,43,28,L"功耗");value("PGPU1",1206,111,13,Ink," W");
        struct Binding {const wchar_t* label;string id,unit;Color color;int max;bool scale;int extra;};
        vector<Binding> cells={
            {L"GPU 负载","SGPU1UTI","%",Purple,100,false,0},
            {L"专用显存","SGPU1USEDDEMEM"," MB",Purple,32768,false,0},
            {L"显存控制器","SGPU1MCUTI","%",Purple,100,false,0}
        };
        if(plus) {
            const int order[]={6,7,8,1,2,3,4,5,9};
            const wchar_t* names[]={L"NVENC 1",L"NVENC 2",L"NVENC 3",L"NVDEC 1",L"NVDEC 2",L"SM 活跃",L"FMA 管线",L"Tensor Core",L"RT Core"};
            for(int i:order)cells.push_back({names[i-1],"SREGVALD"+to_string(i),"",i<=3?Purple:i<=5?Blue:Cyan,10000,true,i});
        } else {
            cells.push_back({L"视频引擎","SGPU1VEUTI","%",Blue,100,true,0});
            cells.push_back({L"总线负载","SGPU1BIUTI","%",Blue,100,true,0});
            cells.push_back({L"显存频率","SGPU1MEMCLK"," MHz",Purple,20000,true,0});
        }
        int step=plus?74:148;
        for(size_t j=0;j<cells.size();j++) {
            int x=696+int(j%3)*202,y=146+int(j/3)*step;auto& b=cells[j];
            label(x,y,100,23,b.label,14,Plain,Strong);
            value(b.extra?"SREGVALS"+to_string(b.extra):b.id,x+103,y+1,10,b.color,b.unit);
            graph(b.id,x,y+26,190,step-36,b.color,b.max,b.scale);
        }
    }
    void ram() {
        section(16,470,337,249);c.icon(3,35,491,Amber);
        label(67,480,124,40,L"内存  96 GB",18,Ink,Strong);
        value("SMEMSPEED",203,491,12,Amber," MT/s");
        label(35,516,303,25,L"G.SKILL  F5-6000J2836F48G",16,Plain,Number);
        label(35,550,62,25,L"使用率");value("SMEMUTI",96,550,13,Amber,"%");
        value("SUSEDMEM",192,550,13,Cyan," MB");
        graph("SMEMUTI",35,584,140,70,Amber);
        graph("SUSEDMEM",192,584,140,70,Cyan,98304,true);
        label(35,670,68,31,L"DIMM 2");value("TDIMMTS2",103,673,12,Plain," °C");
        label(192,670,68,31,L"DIMM 4");value("TDIMMTS4",260,673,12,Plain," °C");
    }
    void network() {
        section(367,470,270,249);c.icon(4,386,491,Blue);
        label(418,480,74,40,L"网络",18,Ink,Strong);
        label(514,483,106,35,L"NIC 1  /  LAN",14,Muted,Number);
        for(int i=0;i<2;i++) {
            int y=521+i*94;
            string id=i?"SNIC1ULRATE":"SNIC1DLRATE";Color col=i?Rose:Blue;
            label(386,y,65,26,i?L"上传":L"下载",14,col,Strong);
            value(id,462,y+1,11,Ink," KB/s");
            graph(id,386,y+31,231,52,col,125000,true);
        }
    }
    void disks() {
        section(651,470,661,249);c.icon(5,670,491,Green);
        label(703,480,173,40,L"物理磁盘",18,Ink,Strong);
        label(1004,482,131,35,L"读取  MB/s",14,Green,Strong);
        label(1157,482,131,35,L"写入  MB/s",14,Amber,Strong);
        // Windows 的 0、1、2 号盘依次对应 D、C、F。AIDA 温度源按型号在本机单独核对。
        const wchar_t* model[]={L"Samsung SSD 860 EVO 500GB",L"Samsung SSD 9100 PRO 4TB",L"WDC PC SN520 SDAPNUW-256G-1002"};
        const wchar_t* spec[]={L"D:    SSD  /  SATA    500 GB",L"C:    SSD  /  NVMe    4 TB",L"F:    SSD  /  NVMe    256 GB"};
        const int thermal[]={3,1,2};
        for(int i=0;i<3;i++) {
            int y=521+i*63;
            if(i)c.line(670,float(y-5),1292,float(y-5),Frame);
            label(670,y,318,24,model[i],15,Plain,Number);
            label(670,y+24,218,22,spec[i],13,Muted,Strong);
            value("THDD"+to_string(thermal[i]),914,y+24,11,Green," °C");
            for(int j=0;j<2;j++) {
                int x=1004+j*153;
                string id="SDSK"+to_string(i+1)+(j?"WRITESPD":"READSPD");
                value(id,x,y,10,Plain);
                graph(id,x,y+21,133,27,j?Amber:Green,16000,true);
            }
        }
    }
    void build(const Path& dir) {
        header();cpu();gpu();ram();network();disks();
        if(!c.end()||!c.save((dir/background).wstring()))throw std::runtime_error("PNG failed");
        if(!c.clipped.empty()) {for(auto& s:c.clipped)printf("clipped: %s\n",utf8(s).c_str());throw std::runtime_error("label clipped");}
        Path sp=dir/"2026-12-16.sp2";
        std::ofstream out(sp,std::ios::binary);
        if(!out)throw std::runtime_error("sp2 open");
        // SPVER 200 在本机 AIDA64 8.x 使用带字节序标记的 UTF-16LE。
        auto payload=L"\ufeff"+wide(text);
        out.write(reinterpret_cast<const char*>(payload.data()),std::streamsize(payload.size()*2));out.close();
        if(!out)throw std::runtime_error("sp2 write");
        printf("%s: %d graphs, %d values, %zu ids\n",background.c_str(),graphs,values,ids.size());
    }
};
void makeIcon(const Path& root) {
    Canvas c;c.begin(64,64,true);
    c.box({0,0,64,64},Cyan,13);
    c.line(10,41,24,24,Bg,6);c.line(22,24,36,40,Bg,6);c.line(33,40,54,15,Bg,6);
    if(!c.end()||!c.save((root/L"logo.png").wstring()))throw std::runtime_error("icon");
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 1;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try {
        Path root(argv[1]);
        if(!std::filesystem::create_directories(root))return 2;
        for(bool plus:{false,true}) {
            Path dest=root/(plus?L"plus":L"core");
            std::filesystem::create_directory(dest);
            Layout layout(plus);
            layout.build(dest);
        }
        makeIcon(root);
    } catch(std::exception& e){printf("error: %s\n",e.what());return 3;}
    CoUninitialize();return 0;
}
