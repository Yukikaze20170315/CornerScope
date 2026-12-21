#pragma once
#include "model.h"
#ifndef SCOPE_BUILDER
#include "procmgr.h"
#include "startupmgr.h"
#endif
#include <functional>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
using Color=unsigned;
#ifdef SCOPE_BUILDER
constexpr Color Bg=0x0D121A, Panel=0x151D28, Frame=0x24303E, Hover=0x1A2532, Ink=0xF0F5FD, Plain=0xBBCCDF,
                Muted=0x94A7BD, Quiet=0x788CA5, Grid=0x263241, Cyan=0x48DCC7, Purple=0xB79AFC,
                Amber=0xFFBC70, Blue=0x6AB6FF, Green=0x94D88B, Rose=0xF78DAF, Red=0xFF817F;
#else
constexpr Color Bg=0xFFFFFF,Panel=0xFFFFFF,Frame=0xDFE4E9,Hover=0xEDF3FA,Ink=0x111A26,Plain=0x203449,
                Muted=0x405A70,Quiet=0x506B81,Grid=0xEAEDEF,Cyan=0x007BAA,Purple=0x7B21E3,
                Amber=0xAD5C00,Blue=0x226ADC,Green=0x547C14,Rose=0xC7245C,Red=0xB92323;
#endif
constexpr Color IgpuColor=0x5B5CE6, IgpuFill=0xDDE0FF, NpuColor=0x0E7C7B, NpuFill=0xCBEFED;

enum class ThemeMode { Auto=0, Light=1, Dark=2 };

struct ThemePalette {
    Color bg,panel,frame,hover,ink,plain,muted,quiet,grid;
    Color cyan,purple,amber,blue,green,rose,red;
    Color igpuColor,igpuFill,npuColor,npuFill;
    Color cpuFill,gpuFill,memFill,driveFill,writeFill,netFill;
    Color cpuTitle,gpuTitle,igpuTitle,npuTitle,gpuVal,cpuThreadTxt;
    Color netUpTxt,netDnTxt;
    Color groupEdge,groupShine,chartBg,chartEdge,chartGrid;
    Color winMinHover,winCloseHover,winCloseIconHot;
    Color ovActiveBg,ovHoverBg,ovActiveInk;
    Color sideSelBg,sideHotBg,sideInOvBg;
    Color sideSelEdge,sideHotEdge,sideInOvEdge,sideEdge;
    Color sideSelTitle,sideTitle;
    Color scrollTrack,scrollThumb,sideFootBg,sideFootBd,sideFootInk;
    Color switchBg,switchHotBg,switchBd,switchHotInk;
    Color modHeadHot,diskFocusEdge,badgeAstralBg,badgeAstralInk;
    Color memStandby,memFree;
    Color gripIdle,tipBg,tipBd,tipInk;
    Color pinSafeBg,pinSafeBd,pinSafeBadgeBg,pinSafeBadgeInk,pinSafeStatusInk;
    Color pinSafeCellBg,pinSafeCellBd,pinSafePinInk,pinSafeValInk,pinSafeTrack,pinSafeFill;
    Color pinWarmBg,pinWarmBd,pinWarmBadgeBg,pinWarmBadgeInk,pinWarmStatusInk;
    Color pinWarmCellBg,pinWarmCellBd,pinWarmPinInk,pinWarmValInk,pinWarmFill;
    Color pinRiskBg,pinRiskBd,pinRiskBadgeBg,pinRiskBadgeInk,pinRiskStatusInk;
    Color pinRiskCellBg,pinRiskCellBd,pinRiskPinInk,pinRiskValInk,pinRiskFill;
    Color tblHeadBg,tblCatBg,tblCatInk,tblStripe,tblSelBg,tblSelBd,tblHotBg;
    Color tblMarqueeFill,tblMarqueeBd;
    Color heatLow,heatMid,heatHigh;
    Color statusOnBg,statusOnInk,statusOffBg,statusOffInk;
    unsigned chartShadeAlpha;
};

inline const ThemePalette& paletteFor(bool dark) {
    static constexpr ThemePalette LightPal{
        0xFFFFFF,0xFFFFFF,0xDFE4E9,0xEDF3FA,0x111A26,0x203449,0x405A70,0x506B81,0xEAEDEF,
        0x007BAA,0x7B21E3,0xAD5C00,0x226ADC,0x547C14,0xC7245C,0xB92323,
        0x5B5CE6,0xDDE0FF,0x0E7C7B,0xCBEFED,
        0xC1ECFA,0xE5D0FF,0xC8DFFF,0xE3F1CD,0xFFEDCF,0xFDDBE6,
        0x006F99,0x6925B8,0x4647B8,0x0A5F5E,0x462A71,0x084F73,
        0xA12251,0x175989,
        0xCCD4DD,0xDDE3EA,0xFFFFFF,0x868D93,0xE8EBEE,
        0xE4EAF2,0xC42B1C,0xFFFFFF,
        0xE7F2FC,0xF1F4F8,0x005D90,
        0xEEF6FF,0xF4F8FC,0xFCFAFF,
        0x4093CC,0x8EADC1,0xB79CEB,0xC7D1DA,
        0x075D9C,0x314E65,
        0xEDF1F5,0x97AABB,0xF2F6FA,0xCFDCE8,0x35516B,
        0xF4F7FA,0xE7F1FC,0xC5D0DC,0x005D90,
        0xF1ECFC,0x79A6C9,0xEFE5FF,0x6925B8,
        0x4DA1BD,0xA8B9CA,
        0xC2CEDB,0x28384A,0x425971,0xFFFFFF,
        0xF4FAF6,0xCDE3D3,0xE2F2E7,0x1B6B33,0x1E7438,
        0xFFFFFF,0xD3DFD6,0x5A7184,0x1C3629,0xE6ECE8,0x2B9348,
        0xFFF9EE,0xE6CCA0,0xF7E4BE,0x9A5000,0x9A5000,
        0xFFF3DC,0xD68A1C,0x9E5200,0x9E5200,0xD68A1C,
        0xFFF3F3,0xE39B9B,0xB92323,0xFFFFFF,0xB92323,
        0xFDE4E4,0xD94444,0xB92323,0xB92323,0xD93025,
        0xF6F8FB,0xEDF3F9,0x0A5888,0xFAFCFE,0xD7EBFF,0x4A9CE2,0xEEF5FC,
        0x3B9AE8,0x0078D4,
        0xFFF9E6,0xFFEAB3,0xFFD382,
        0xE2F5E9,0x1B6E36,0xEEF1F5,0x637384,
        32u
    };
    static constexpr ThemePalette DarkPal{
        0x11161E,0x161D27,0x263140,0x1D2838,0xEFF4FA,0xC4D2E1,0x8FA3BA,0x6E8299,0x232D3B,
        0x38BDF8,0xB07CFF,0xFBBF24,0x60A5FA,0x7AD957,0xF472B6,0xF87171,
        0x818CF8,0x20254B,0x2DD4BF,0x133636,
        0x133346,0x2B1F44,0x172D4A,0x1C341D,0x3A2C13,0x3B1D30,
        0x4CC9F8,0xC49BFF,0xA5B4FC,0x5EEAD4,0xD5BAFF,0x8ED8F8,
        0xF791C5,0x6EC1FA,
        0x2B3748,0x3A4B60,0x151C26,0x3E4E63,0x232E3D,
        0x243040,0xC42B1C,0xFFFFFF,
        0x182B40,0x1B2431,0x6CCBFF,
        0x17283D,0x192330,0x1D1A2E,
        0x3895D3,0x4E6882,0x7A5BBF,0x2B3748,
        0x6CCBFF,0x9EB3C8,
        0x1B2330,0x4B5F77,0x17202C,0x2D3C4E,0x9CB3CC,
        0x1B2432,0x1B314A,0x37485E,0x7DD3FC,
        0x27203B,0x4A88B8,0x2E1F47,0xD2B4FF,
        0x4DA1BD,0x4B5E73,
        0x475A70,0x1F2B3B,0x3E526A,0xF5F8FC,
        0x12241B,0x26543A,0x1A3D29,0x6EE7A0,0x6EE7A0,
        0x162C20,0x2C5C41,0x8FA99B,0xE6F7EC,0x223E2F,0x34C759,
        0x292011,0x73521D,0x4A3410,0xFCD34D,0xFBBF24,
        0x3B2B11,0xC88A1E,0xFDE68A,0xFEF3C7,0xF59E0B,
        0x2E1418,0x993338,0xC82829,0xFFFFFF,0xFF8A8A,
        0x45171C,0xE04848,0xFECACA,0xFFFFFF,0xEF4444,
        0x19222E,0x1A283A,0x6CCBFF,0x141B24,0x1D3958,0x4AA8F0,0x1B2736,
        0x3895E8,0x60B8FF,
        0x292313,0x3E2F11,0x573812,
        0x153424,0x6EE7A0,0x222C3A,0x90A3B8,
        64u
    };
    return dark?DarkPal:LightPal;
}

inline bool systemUsesDarkTheme() {
    HKEY key=nullptr;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     0,KEY_QUERY_VALUE,&key)!=ERROR_SUCCESS)return false;
    DWORD val=1,type=0,cb=sizeof(val);
    bool dark=(RegQueryValueExW(key,L"AppsUseLightTheme",nullptr,&type,reinterpret_cast<LPBYTE>(&val),&cb)==ERROR_SUCCESS
               &&type==REG_DWORD&&val==0);
    RegCloseKey(key);
    return dark;
}

struct Rect {
    float x,y,w,h;
    float right()const{return x+w;}
    float bottom()const{return y+h;}
    bool has(float a,float b)const{return a>=x&&b>=y&&a<x+w&&b<y+h;}
};
enum Align {Left,Right,Center};
enum Face {Normal,Strong,Number,Mono,Symbol};
enum Action {
    None=0,FirstPage=10,Period=20,Pin,Menu,Minimize,Close,Bridge,PM,SortRam,SortCommit,ScrollUp,ScrollDown,Sensor,
    ChooseProfile,ChooseRate,ToggleGpuGrid,ToggleCpuLabels,KeepSampling,KeepCovered,ProjectLink,CreditBody,
    Toggle16Pin,TogglePinShutdown,ResetHeight,AbortPinShutdown,PinSettingsInfo,
    PinDrillWarm,PinDrillRisk,PinDrillCrit,PinDrillStop,
    PickDisk=50,        // 50 .. 61 (MaxDisks=12)
    PickSlot=70,        // 70 .. 73
    PickGpu=80,         // 80 .. 87 (MaxGpus=8)
    PickNic=420,        // 420 .. 425 (MaxNics=6; 避开 main.cpp ScaleBase=100..105)
    PickOverviewGpu=440,// 440 .. 447 (切换总览各 GPU 槽位)
    ThemeAuto=460,ThemeLight,ThemeDark,
    ToggleAutoStart,ToggleElevatedLaunch,SyncManagedCopy,RestartElevated,StartupHelp,
    ProcColSortBase=470,    // 470 .. 477 (ProcColCount=8)
    StartupColSortBase=480, // 480 .. 484 (StartupColCount=5)
    StartupRefreshBtn=490,
    RetrySampling=491,
    ProcCtxToggleExpand=500,ProcCtxEndTask,ProcCtxOpenLocation,ProcCtxRecoverShell,
    StartupCtxEnable=510,StartupCtxDisable,StartupCtxOpenLocation,StartupCtxRefresh,
    ProcTableArea=520,StartupTableArea,
    FocusThread=600,    // 600 .. 663
    ProfileBase=700,
    ChooseModule=800,   // 800 .. 800+4*ModuleCount-1
    AssignOverviewGpu=1200, // 1200 + slot*MaxGpus + gpuIdx
    FocusModule=2000    // 2000 + gpuIdx*ModuleCount + modId
};
static_assert(int(PinDrillStop)<int(PickDisk));
static_assert(int(PickDisk)+int(MaxDisks)<=int(PickSlot));
static_assert(int(PickSlot)+4<=int(PickGpu));
static_assert(int(PickGpu)+int(MaxGpus)<100);
static_assert(int(PickNic)+int(MaxNics)<=int(PickOverviewGpu));
static_assert(int(PickOverviewGpu)+int(MaxGpus)<=int(ThemeAuto));
static_assert(int(StartupHelp)<int(ProcColSortBase));
static_assert(int(ProcColSortBase)+8<=int(StartupColSortBase));
static_assert(int(StartupColSortBase)+5<int(StartupRefreshBtn));
static_assert(int(StartupTableArea)<int(FocusThread));
enum Module { ThreeD,CopyBusy,Dedicated,Shared,Bandwidth,Sm,Occupancy,Tensor,Ray,Dram,
    Float32,Float16,Float64,IntMath,Fma,Compute,Pixel,Vertex,Flow,Jpg,
    Enc1,Enc2,Enc3,Dec1,Dec2,CountGrid,MaxEncode=CountGrid,MaxDecode,WddmCompute,GpuTotalLoad,ModuleCount };
inline constexpr const wchar_t* ModuleNames[]={
    L"3D",L"Copy",L"专用显存",L"共享显存",L"显存带宽",
    L"SM 活跃",L"SM 占用",L"Tensor Core",L"RT Core",L"DRAM 活跃",
    L"FP32",L"FP16",L"FP64",L"整数运算",L"FMA 管线",
    L"计算着色 CS",L"像素着色 PS",L"顶点着色 VS",L"光流 OFA",L"JPEG 解码",
    L"NVENC 1",L"NVENC 2",L"NVENC 3",L"NVDEC 1",L"NVDEC 2",
    L"视频编码（最高）",L"视频解码（最高）",L"计算 / AI 引擎",L"总负载"};
static_assert(_countof(ModuleNames)==ModuleCount);
inline constexpr const wchar_t* ProfileLabels[]={L"系统监控",L"轻量常开",L"全项常开",L"全项分时"};
inline constexpr wchar_t ProjectUrl[]=L"https://github.com/Yukikaze20170315/CornerScope";
inline constexpr Rect CreditBounds{324,504,472,96};
inline constexpr Rect ProjectLinkBounds{433,562,347,29};

inline Rect creditBoundsFor(float lh){return {324,max(504.f,lh-116.f),472,96};}
inline Rect projectLinkBoundsFor(float lh){return {433,max(562.f,lh-58.f),347,29};}

Rect overviewLink();
Rect navTabRect(int idx); // 0=总览, 1=进程, 2=启动
Rect procTableRect(float lh);
Rect procHeaderRect();
Rect startupTableRect(float lh);
Rect startupHeaderRect();
Rect startupRefreshRect();
Rect procRecoverShellRect(float lh);
Rect sideRect(int i);
Rect controlRect(int i);
inline Rect shutdownOverlayRect(float lh){return {268.f,lh-56.f,652.f,42.f};}
inline Rect samplingFailedOverlayRect(float lh){return {268.f,lh-56.f,652.f,42.f};}
inline Rect samplingRetryRect(float lh){return {806.f,lh-49.f,104.f,28.f};}
inline int uiRoundPx(float v){return int(lroundf(v));}
struct PxRect {
    int l=0, t=0, r=0, b=0;
    bool has(int x,int y)const{return x>=l&&x<r&&y>=t&&y<b;}
};
inline PxRect toPxRect(const Rect& rc,float scale){
    return {uiRoundPx(rc.x*scale),uiRoundPx(rc.y*scale),uiRoundPx(rc.right()*scale),uiRoundPx(rc.bottom()*scale)};
}
inline int tableVisibleRowCount(float tblH,float rowH){return max(1,int(floorf(tblH/rowH)));}
// H07：绘制与命中 100% 共用像素行边界（与 live.cpp Canvas::box / setClip 完全一致，左闭右开）
inline int tableRowAtClientY(int clientY,const Rect& tbl,float rowH,float scale,int scrollOff,int totalRows){
    if(totalRows<=0||scale<=0.f)return -1;
    const int clipTop=uiRoundPx(tbl.y*scale);
    const int clipBot=uiRoundPx(tbl.bottom()*scale);
    if(clientY<clipTop||clientY>=clipBot)return -1;
    const int maxVis=tableVisibleRowCount(tbl.h,rowH)+1;
    for(int i=0;i<maxVis&&scrollOff+i<totalRows;i++){
        int rTop=uiRoundPx((tbl.y+float(i)*rowH)*scale);
        int rBot=min(clipBot,uiRoundPx((tbl.y+float(i+1)*rowH)*scale));
        if(rTop>=clipBot)break;
        if(clientY>=rTop&&clientY<rBot)return scrollOff+i;
    }
    return -1;
}
inline int tableClampedRowAtClientY(int clientY,const Rect& tbl,float rowH,float scale,int scrollOff,int totalRows){
    if(totalRows<=0||scale<=0.f)return -1;
    const int clipTop=uiRoundPx(tbl.y*scale);
    const int clipBot=uiRoundPx(tbl.bottom()*scale);
    if(clipBot<=clipTop)return -1;
    int cy=std::clamp(clientY,clipTop,clipBot-1);
    int hit=tableRowAtClientY(cy,tbl,rowH,scale,scrollOff,totalRows);
    if(hit>=0)return hit;
    return min(totalRows-1,scrollOff+max(0,tableVisibleRowCount(tbl.h,rowH)-1));
}
Rect homeGpuRect(int index,bool large=false);
Rect detailGpuRect(int index,float lh=620.f);
double moduleValue(const GpuData& data,int id);
vector<int> modulesForGpu(const GpuInfo& info);

struct SideEntry {
    Page page=Page::Home;
    int subIndex=0;   // 磁盘 / 网卡 / GPU 的索引
    int actionId=None;
};
struct HomeGpuBox {
    int gpuIndex=0;
    int slotIndex=0;
    float y=0, h=0;
    bool hasPinBar=false;
    Rect switcherRect{};
    vector<int> modules;
    int cols=5;
};
struct HomeLayout {
    float cpuY=19.f, cpuH=273.f;
    vector<HomeGpuBox> gpus;
    uint32_t visibleMask() const {
        uint32_t m=0;
        for(const auto& b:gpus)if(b.gpuIndex>=0&&b.gpuIndex<int(MaxGpus))m|=(1u<<b.gpuIndex);
        return m;
    }
};
struct SideLayout {
    vector<SideEntry> entries;
    float viewTop=41.f, clipH=579.f, totalH=0.f;
    bool scrollable=false;
    int hiddenBelow=0, hiddenAbove=0;
};

struct GpuRequests {
    uint32_t counters=1u;
    uint32_t vram=0;
};
struct View {
    Page page=Page::Home;
    bool top=false,bridge=false,byCommit=false,pmAllowed=false,attribution=false;
    bool blendingCredit=false;
    ULONGLONG pmUntil=0;
    SensorMode profile=SensorMode::Full;
    bool keepCovered=true,background=false,cpuLabels=true,gpuGrid=false;
    bool show16Pin=true;
    ThemeMode themeMode=ThemeMode::Light;
    bool darkTheme=false;
    bool elevated=false;
    int focusDisk=-1,focusThread=-1,activeGpu=0,activeNic=0;
    vector<int> overviewGpus;
    PinConfig pinCfg;
    ULONGLONG shutdownDeadline=0;
    int shutdownGpu=-1, shutdownPin=-1;
    double shutdownAmps=0;
    bool pinDrillActive=false;
    bool samplingFailed=false;
    int drillGpu=-1;
    PinPower drillPins{};
    mutable array<Rect,MaxGpus> switcherRects{};
    array<int,4> slots{ThreeD,CopyBusy,MaxEncode,MaxDecode};
    SensorMode activeMode() const {return pmAllowed?SensorMode::Burst:profile;}
    static constexpr int DefaultSpan=30,DefaultIntervalMs=500;
    int span=DefaultSpan,intervalMs=DefaultIntervalMs,scroll=0;
    float sideScroll=0.f;
    float logicalH=620.f;
    int activeIntervalMs() const {return pmAllowed?min(1000,intervalMs):intervalMs;}
    float mx=-1,my=-1;
    int mxPx=-1,myPx=-1;
    float viewScale=1.f;
    wstring banner;
#ifndef SCOPE_BUILDER
    // 「进程」页状态
    ProcSortCol procSortCol=ProcSortCol::Name;
    bool procSortAsc=true;
    int procScroll=0;
    bool procFrozen=false;
    bool procSelectionWasBatch=false;  // H04：独立保存批量选择意图，失效行清理绝不将其降级为单选重启
    bool explorerNeedsRecovery=false;  // H04：桌面恢复失败时展示持续可见且不依赖旧行的恢复入口
    std::unordered_set<wstring> procExpanded;
    std::unordered_set<wstring> procSelected;
    std::unordered_map<wstring,vector<ProcTarget>> procFrozenTargets; // 选择时的进程成员，独立于冻结排序的生命周期。
    wstring procAnchorKey;
    bool procMarquee=false;
    float marqueeX0=0,marqueeY0=0,marqueeX1=0,marqueeY1=0;
    ProcSnapshot procSnap;
    vector<ProcFlatRow> procRows;

    // 「启动应用」页状态
    StartupSortCol startupSortCol=StartupSortCol::Name;
    bool startupSortAsc=true;
    int startupScroll=0;
    std::unordered_set<wstring> startupSelected;
    wstring startupAnchorKey;
    bool startupMarquee=false;
    StartupSnapshot startupSnap;
    vector<int> startupOrder;
#endif
    bool overlayAt(int px,int py,float scale,bool hasSamples)const;
    bool fixedGpuSlot(const Hardware& hw,int slot)const;
    int hitClient(int px,int py,float scale,const Display& d)const;
    int hit(float x,float y,const Display& d)const;
    int hit(float x,float y)const;
    int scrollLimit(const Display& d) const;
    int procScrollLimit() const;
    int startupScrollLimit() const;
    int clampedProcScroll() const;
    int clampedStartupScroll() const;
    float sideScrollLimit(const Display& d) const;
    GpuRequests gpuRequests(const Display& d,bool visible=true) const;
    int resolvedGpu(const Hardware& hw,int slot) const;
};

SideLayout computeSideLayout(const Hardware& hw,float lh,float sideScroll);
HomeLayout computeHomeLayout(const Hardware& hw,const View& v,const Sample* latest,float lh);
Rect homeGpuModuleRect(const HomeGpuBox& box,int idx);
Rect shutdownCancelRect(float lh);

class Canvas {
    HDC dc=nullptr;
    HBITMAP bitmap=nullptr;
    HGDIOBJ original=nullptr;
    void* bits=nullptr;
#ifdef SCOPE_BUILDER
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> fonts;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> ink;
    std::map<int,ComPtr<IDWriteTextFormat>> styles;
    ID2D1SolidColorBrush* brush(Color c,float a=1.f);
    IDWriteTextFormat* font(int size,Face kind);
#else
    struct Label {wstring text;Rect rect;int size;Color color;Face face;Align align;int shrink;RECT clip;bool allowEllipsis;};
    struct Glyphs {
        wstring label;
        Rect area{};
        Color color=0,background=0;
        int style=0,x=0,y=0,w=0,h=0,originX=0,originY=0,extent=0;
        vector<Color> pixels;
        bool capture=false;
    };
    vector<Label> labels;
    vector<Glyphs> cache;
    vector<Color> portrait;
    int portraitSize=0;
    RECT patch{};
    RECT clipPx{};
    bool clippedActive=false;
    bool darkMode=false;
    vector<Color> underlay,overlay;
    void copyPatch(vector<Color>& target);
    size_t labelOffset=0;
    float sx=1,sy=1,logH=620.f;
    std::map<int,HFONT> styles;
    HFONT font(int size,Face kind);
    void pixel(int x,int y,Color color,float alpha);
    void stripe(int x0,int x1,int y,Color color,float alpha);
#endif
    void freeBitmap();
public:
    int width=0,height=0;
    vector<wstring> clipped;
    Canvas();
    ~Canvas();
    void begin(int w,int h,bool nativeSize=false);
    bool end();
    void flushText();
    void blit(HDC dst);
    bool save(const wstring& path);
    const Color* pixels() const { return static_cast<const Color*>(bits); }
    float logicalHeight() const {
#ifdef SCOPE_BUILDER
        return 620.f;
#else
        return logH;
#endif
    }
    void setClip(Rect r);
    void clearClip();
    void box(Rect r,Color c,float radius=0,float a=1.f);
    void border(Rect r,Color c,float radius=0,float thick=1);
    void dot(float x,float y,float radius,Color c,float alpha=1.f);
#ifndef SCOPE_BUILDER
    void setDark(bool dark);
    bool isDark() const {return darkMode;}
    bool authorAvatar(float cx,float cy,float diameter);
    void startPatch(Rect bounds);
    void finishPatch();
    void blendPatch(BYTE alpha);
    void releasePatch();
    const RECT& patchBounds() const {return patch;}
    bool hasPatch() const {return !overlay.empty();}
#endif
    void ring(float x,float y,float radius,Color c,float width=1.5f);
    void line(float x,float y,float tx,float ty,Color c,float width=1,float alpha=1);
    void text(const wstring& s,Rect r,int size,Color c=Ink,Face f=Normal,Align align=Left,int smallest=0,bool allowEllipsis=false);
    float textWidth(const wstring& text,int size,Face face);
    void curve(const vector<D2D1_POINT_2F>& pts,Rect r,Color c,float width,bool shade);
    void area(Rect r,const vector<D2D1_POINT_2F>& points,Color stroke,Color fill,int cols,int rows,bool hot=false);
    void drawRgba16(float x,float y,const uint32_t* bgra16,float size=15.f);
    void icon(int id,float x,float y,Color c);
};
struct ReadoutTip {
    wstring title, reason, source, action;
    Rect bounds{};
    explicit operator bool() const {return !title.empty();}
};
void render(Canvas& c,const Display& d,const View& v,ReadoutTip* shown=nullptr);
