#pragma once
#include "model.h"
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
    PickDisk=50,PickSlot=60,FocusModule=500,FocusThread=600,ProfileBase=700,ChooseModule=800
};
enum Module { ThreeD,CopyBusy,Dedicated,Shared,Bandwidth,Sm,Occupancy,Tensor,Ray,Dram,
    Float32,Float16,Float64,IntMath,Fma,Compute,Pixel,Vertex,Flow,Jpg,
    Enc1,Enc2,Enc3,Dec1,Dec2,CountGrid,MaxEncode=CountGrid,MaxDecode,ModuleCount };
inline constexpr const wchar_t* ModuleNames[]={
    L"3D",L"Copy",L"专用显存",L"共享显存",L"显存带宽",
    L"SM 活跃",L"SM 占用",L"Tensor Core",L"RT Core",L"DRAM 活跃",
    L"FP32",L"FP16",L"FP64",L"整数运算",L"FMA 管线",
    L"计算着色 CS",L"像素着色 PS",L"顶点着色 VS",L"光流 OFA",L"JPEG 解码",
    L"NVENC 1",L"NVENC 2",L"NVENC 3",L"NVDEC 1",L"NVDEC 2",L"视频编码（最高）",L"视频解码（最高）"};
static_assert(_countof(ModuleNames)==ModuleCount);
inline constexpr const wchar_t* ProfileLabels[]={L"系统监控",L"轻量常开",L"全项常开",L"全项分时"};
inline constexpr wchar_t ProjectUrl[]=L"https://github.com/Yukikaze20170315/CornerScope";
inline constexpr Rect CreditBounds{324,504,472,96};
inline constexpr Rect ProjectLinkBounds{433,562,347,29};
inline constexpr int SideLinks[]={FirstPage+1,FirstPage+3,PickDisk,PickDisk+1,PickDisk+2,FirstPage+4,FirstPage+2};
Rect overviewLink();
Rect sideRect(int i);
Rect controlRect(int i);
Rect homeGpuRect(int index,bool large=false);
Rect detailGpuRect(int index);
double moduleValue(const GpuData& data,int id);
struct View {
    Page page=Page::Home;
    bool top=false,bridge=false,byCommit=false,pmAllowed=false,attribution=false;
    bool blendingCredit=false;
    ULONGLONG pmUntil=0;
    SensorMode profile=SensorMode::Full;
    bool keepCovered=true,background=false,cpuLabels=true,gpuGrid=false;
    int focusDisk=-1,focusThread=-1;
    array<int,4> slots{ThreeD,CopyBusy,MaxEncode,MaxDecode};
    SensorMode activeMode() const {return pmAllowed?SensorMode::Burst:profile;}
    static constexpr int DefaultSpan=30,DefaultIntervalMs=500;
    int span=DefaultSpan,intervalMs=DefaultIntervalMs,scroll=0;
    int activeIntervalMs() const {return pmAllowed?min(1000,intervalMs):intervalMs;}
    float mx=-1,my=-1;
    wstring banner;
    int hit(float x,float y)const;
    int scrollLimit(const Display& d) const;
};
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
    struct Label {wstring text;Rect rect;int size;Color color;Face face;Align align;int shrink;};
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
    vector<Color> underlay,overlay;
    void copyPatch(vector<Color>& target);
    size_t labelOffset=0;
    float sx=1,sy=1;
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
    void box(Rect r,Color c,float radius=0,float a=1.f);
    void border(Rect r,Color c,float radius=0,float thick=1);
    void dot(float x,float y,float radius,Color c,float alpha=1.f);
#ifndef SCOPE_BUILDER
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
    void text(const wstring& s,Rect r,int size,Color c=Ink,Face f=Normal,Align align=Left,int smallest=0);
    float textWidth(const wstring& text,int size,Face face);
    void curve(const vector<D2D1_POINT_2F>& pts,Rect r,Color c,float width,bool shade);
    void area(Rect r,const vector<D2D1_POINT_2F>& points,Color stroke,Color fill,int cols,int rows,bool hot=false);
    void icon(int id,float x,float y,Color c);
};
void render(Canvas& c,const Display& d,const View& v);
