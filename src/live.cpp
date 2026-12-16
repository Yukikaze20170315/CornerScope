#include "ui.h"
#include <stdexcept>

// 每次可见刷新绘制一张 DIB。像素和文字在同一线程串行完成，不创建 GPU 设备或并行栅格化线程。
namespace {
inline int iround(float f){return int(f+.5f);}
inline unsigned mix(Color dest,Color src,unsigned a) {
    unsigned b=256-a;
    return ((((dest&0xff00ff)*b+(src&0xff00ff)*a)>>8)&0xff00ff)|
           ((((dest&0x00ff00)*b+(src&0x00ff00)*a)>>8)&0x00ff00);
}
// Read the author image from this executable only. WIC and the JPEG decoder
// are released as soon as the display-size pixels have been cached.
bool loadPortrait(vector<Color>& pixels,UINT size){
    const auto module=GetModuleHandleW(nullptr);
    const auto res=FindResourceW(module,MAKEINTRESOURCEW(102),RT_RCDATA);
    if(!res)return false;
    const auto data=LoadResource(module,res);
    auto bytes=data?static_cast<BYTE*>(LockResource(data)):nullptr;
    const auto length=SizeofResource(module,res);
    if(!bytes||!length)return false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
       FAILED(factory->CreateStream(&stream))||FAILED(stream->InitializeFromMemory(bytes,length))||
       FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))||
       FAILED(decoder->GetFrame(0,&frame))||FAILED(factory->CreateBitmapScaler(&scaler))||
       FAILED(scaler->Initialize(frame.Get(),size,size,WICBitmapInterpolationModeFant))||
       FAILED(factory->CreateFormatConverter(&converter))||
       FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppBGR,WICBitmapDitherTypeNone,
                                    nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    vector<Color> decoded(size_t(size)*size);
    if(FAILED(converter->CopyPixels(nullptr,size*4,UINT(decoded.size()*4),reinterpret_cast<BYTE*>(decoded.data()))))
        return false;
    pixels.swap(decoded);
    return true;
}
}
Canvas::Canvas() {
    dc=CreateCompatibleDC(nullptr);
    if(!dc)throw std::runtime_error("CreateCompatibleDC");
    SetBkMode(dc,TRANSPARENT);labels.reserve(140);
}
Canvas::~Canvas(){
    freeBitmap();
    if(dc)DeleteDC(dc);
    for(auto f:styles)DeleteObject(f.second);
}
void Canvas::begin(int w,int h,bool nativeSize) {
    labels.clear();clipped.clear();labelOffset=0;
    if(!bitmap||width!=w||height!=h) {
        freeBitmap();
        for(auto f:styles)DeleteObject(f.second);
        styles.clear();cache.clear();width=w;height=h;
        BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=w;bi.bmiHeader.biHeight=-h;bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if(!bitmap)throw std::runtime_error("CreateDIBSection");
        original=SelectObject(dc,bitmap);
    }
    sx=nativeSize?1:w/1120.f;
    sy=nativeSize?1:h/620.f;
    std::fill_n((Color*)bits,size_t(w)*h,Bg);
}
bool Canvas::end(){flushText();return true;}
// Store only the credit region while it is moving. Each animation frame
// starts from the same two snapshots, so blending never accumulates errors.
void Canvas::copyPatch(vector<Color>& target){
    const int w=patch.right-patch.left,h=patch.bottom-patch.top;
    target.resize(size_t(w)*h);
    for(int y=0;y<h;y++){
        const Color* src=static_cast<Color*>(bits)+(patch.top+y)*width+patch.left;
        std::copy_n(src,w,target.data()+size_t(y)*w);
    }
}
void Canvas::startPatch(Rect bounds){
    flushText();
    patch={max(0,iround(bounds.x*sx)-1),max(0,iround(bounds.y*sy)-1),
           min(width,iround(bounds.right()*sx)+1),min(height,iround(bounds.bottom()*sy)+1)};
    copyPatch(underlay);
}
void Canvas::finishPatch(){
    flushText();copyPatch(overlay);
}
void Canvas::blendPatch(BYTE alpha){
    if(overlay.empty())return;
    const int w=patch.right-patch.left,h=patch.bottom-patch.top;
    const unsigned a=(unsigned(alpha)*256+127)/255;
    const Color* bottom=underlay.data();
    const Color* top=overlay.data();
    for(int y=0;y<h;y++){
        Color* dst=static_cast<Color*>(bits)+(patch.top+y)*width+patch.left;
        for(int x=0;x<w;x++)dst[x]=mix(bottom[x],top[x],a);
        bottom+=w;top+=w;
    }
}
void Canvas::releasePatch(){
    vector<Color>().swap(underlay);
    vector<Color>().swap(overlay);
    patch={};
}
inline void Canvas::pixel(int x,int y,Color c,float alpha){
    if(unsigned(x)>=unsigned(width)||unsigned(y)>=unsigned(height)||alpha<=0)return;
    Color& dst=((Color*)bits)[size_t(y)*width+x];
    if(alpha>=1)dst=c;else dst=mix(dst,c,iround(256.f*alpha));
}
inline void Canvas::stripe(int x0,int x1,int y,Color c,float alpha) {
    x0=max(x0,0);x1=min(x1,width);
    if(x1<=x0||unsigned(y)>=unsigned(height))return;
    Color* p=(Color*)bits+size_t(y)*width;
    if(alpha>=.9999f)std::fill(p+x0,p+x1,c);
    else {auto a=unsigned(iround(256.f*alpha));for(int i=x0;i<x1;i++)p[i]=mix(p[i],c,a);}
}
void Canvas::box(Rect r,Color c,float radius,float alpha) {
    if(r.w<=0||r.h<=0)return;
    int l=iround(r.x*sx),t=iround(r.y*sy),b=iround(r.bottom()*sy),rr=iround(r.right()*sx);
    float rad=min(radius*sx,.5f*min(b-t,rr-l));
    for(int y=t;y<b;y++) {
        float dy=rad-.5f-min(y-t,b-1-y);
        if(dy<=0){stripe(l,rr,y,c,alpha);continue;}
        float cut=rad-sqrtf(max(0.f,rad*rad-dy*dy));
        int d=int(cut);
        stripe(l+d+1,rr-d-1,y,c,alpha);
        float a=alpha*(1-(cut-d));
        pixel(l+d,y,c,a);if(rr-d-1!=l+d)pixel(rr-d-1,y,c,a);
    }
}
void Canvas::border(Rect r,Color c,float radius,float thick){
    if(r.w<=0||r.h<=0)return;
    float l=r.x*sx,t=r.y*sy,rr=r.right()*sx,b=r.bottom()*sy;
    float rad=min(radius*sx,.5f*min(rr-l,b-t)),w=thick*sx;
    int top=int(t-w),end=int(b+w)+1;
    for(int y=top;y<end;y++){
        float z=y+.5f;
        float dy=max(t+rad-z,z-b+rad);
        if(dy<=0) {
            for(int d=0;d<int(w+2);d++) {
                int x=int(l-w*.5f)+d;
                pixel(x,y,c,.5f*w+.5f-fabsf(x+.5f-l));
                x=int(rr-w*.5f)+d;
                pixel(x,y,c,.5f*w+.5f-fabsf(x+.5f-rr));
            }
            continue;
        }
        int a=iround(l+rad),e=iround(rr-rad);
        stripe(a,e,y,c,max(0.f,.5f*w+.5f-fabsf(dy-rad)));
        auto corner=[&](int x,float middle){
            float dx=x+.5f-middle;
            pixel(x,y,c,.5f*w+.5f-fabsf(sqrtf(dx*dx+dy*dy)-rad));
        };
        for(int x=int(l-w);x<a;x++)corner(x,l+rad);
        for(int x=e;x<=int(rr+w);x++)corner(x,rr-rad);
    }
}
void Canvas::dot(float x,float y,float radius,Color c,float alpha) {
    x*=sx;y*=sy;radius*=sx;
    for(int j=int(y-radius-1);j<=y+radius+1;j++)for(int i=int(x-radius-1);i<=x+radius+1;i++) {
        auto dx=i+.5f-x,dy=j+.5f-y;
        pixel(i,j,c,alpha*min(1.f,radius+.5f-sqrtf(dx*dx+dy*dy)));
    }
}
bool Canvas::authorAvatar(float cx,float cy,float diameter){
    const int n=iround(diameter*min(sx,sy));
    if(n<2||n>512)return false;
    if(n!=portraitSize){
        portraitSize=n;portrait.clear();
        if(!loadPortrait(portrait,UINT(n)))return false;
    }
    if(portrait.empty())return false;
    const float radius=n*.5f;
    const int x=iround(cx*sx-radius),y=iround(cy*sy-radius);
    dot((x+radius)/sx,(y+radius)/sy,(radius+1.4f)/sx,0x92D9E8);
    for(int j=0;j<n;j++)for(int i=0;i<n;i++){
        const float dx=i+.5f-radius,dy=j+.5f-radius;
        pixel(x+i,y+j,portrait[size_t(j)*n+i]&0xffffff,radius+.5f-sqrtf(dx*dx+dy*dy));
    }
    return true;
}
void Canvas::ring(float x,float y,float radius,Color c,float thick) {
    x*=sx;y*=sy;radius*=sx;thick*=sx;
    int size=iround(radius+thick+1);
    for(int j=int(y)-size;j<=int(y)+size;j++)for(int i=int(x)-size;i<=int(x)+size;i++) {
        auto dx=i+.5f-x,dy=j+.5f-y;
        pixel(i,j,c,.5f*thick+.5f-fabsf(sqrtf(dx*dx+dy*dy)-radius));
    }
}
void Canvas::line(float x,float y,float tx,float ty,Color c,float weight,float alpha) {
    x=x*sx-.5f;y=y*sy-.5f;tx=tx*sx-.5f;ty=ty*sy-.5f;
    auto steep=fabsf(ty-y)>fabsf(tx-x);
    if(steep){std::swap(x,y);std::swap(tx,ty);}
    if(x>tx){std::swap(x,tx);std::swap(y,ty);}
    float dx=tx-x,dy=ty-y;
    float slope=dx>.0001f?dy/dx:0;
    float radius=max(.5f,weight*sx*.5f)*sqrtf(1+slope*slope);
    int start=iround(x),end=iround(tx);
    if(!steep&&fabsf(dy)<.01f) {
        for(int b=int(y-radius);b<=y+radius+.5f;b++){
            float f=radius+.5f-fabsf(b-y);
            if(f>0)stripe(start,end+1,b,c,alpha*min(1.f,f));
        }
        return;
    }
    for(int a=start;a<=end;a++) {
        float middle=y+(a-x)*slope;
        for(int b=int(middle-radius);b<=middle+radius+.5f;b++){
            float f=alpha*min(1.f,radius+.5f-fabsf(b-middle));
            if(steep)pixel(b,a,c,f);else pixel(a,b,c,f);
        }
    }
}
void Canvas::curve(const vector<D2D1_POINT_2F>& pts,Rect r,Color c,float thick,bool shade) {
    if(pts.empty())return;
    if(pts.size()==1){dot(pts[0].x,pts[0].y,1.7f,c);return;}
    if(shade&&r.h>0) {
        int base=min(height,iround(r.bottom()*sy));
        float decay=.30f/(r.h*sy);
        for(size_t i=1;i<pts.size();i++) {
            auto& a=pts[i-1];auto& b=pts[i];
            if(b.x<=a.x)continue;
            float slope=(b.y-a.y)*sy/((b.x-a.x)*sx);
            for(int x=max(0,iround(a.x*sx));x<min(width,iround(b.x*sx));x++) {
                int y=max(0,iround(a.y*sy+(x+.5f-a.x*sx)*slope));
                float alpha=.035f+(base-y)*decay;
                while(y<base){pixel(x,y,c,alpha);alpha-=decay;y++;}
            }
        }
    }
    for(size_t i=1;i<pts.size();i++)line(pts[i-1].x,pts[i-1].y,pts[i].x,pts[i].y,c,thick);
}
// 实线下方使用纯色，网格从填充中透出。像素坐标固定到设备像素，缩放时仍保留单像素边框。
// 负纵坐标为断点（无数据、休眠或设备重连）。不能把缺样补成空闲。
void Canvas::area(Rect r,const vector<D2D1_POINT_2F>& pts,Color stroke,Color fill,int cols,int rows,bool hot){
    const int l=std::clamp(iround(r.x*sx),0,width-1),t=std::clamp(iround(r.y*sy),0,height-1);
    const int a=std::clamp(iround(r.right()*sx)-1,l,width-1),b=std::clamp(iround(r.bottom()*sy)-1,t,height-1);
    int w=a-l-1,h=b-t-1;
    if(w<2||h<2)return;
    auto edge=hot?stroke:0x868D93u;
    stripe(l,a+1,t,edge,1);stripe(l,a+1,b,edge,1);
    Color* surface=(Color*)bits;
    Color grid=0xE8EBEEu,shade=mix(fill,stroke,32);
    cols=std::clamp(cols,1,max(1,w/6));rows=std::clamp(rows,1,max(1,h/3));
    for(int j=t+1;j<b;j++){
        Color* row=surface+j*width+l;
        row[0]=row[w+1]=edge;
        std::fill_n(row+1,w,0xFFFFFFu);
    }
    for(int j=1;j<rows;j++)stripe(l+1,a,t+1+iround(float(h-1)*j/rows),grid,1);
    for(int i=1;i<cols;i++){
        int x=l+1+iround(float(w-1)*i/cols);
        for(int y=t+1;y<b;y++)surface[y*width+x]=grid;
    }
    // 将图内坐标映射到边框内的闭区间。0 和 100 都能看见，边框不会被曲线盖掉。
    auto mapx=[&](float x){return l+1+iround((w-1)*std::clamp((x-r.x)/r.w,0.f,1.f));};
    auto mapy=[&](float y){return t+1+(h-1)*std::clamp((y-r.y)/r.h,0.f,1.f);};
    int prevX=-1;float prevY=0;
    for(auto p:pts) {
        if(p.y<0){prevX=-1;continue;}
        int x=mapx(p.x);float y=mapy(p.y);
        if(prevX>=0&&x>=prevX) {
            const int dx=x-prevX;
            const float dy=y-prevY, slope=dx?dy/dx:0;
            for(int k=0;k<=dx;k++){
                int xx=prevX+k;float yy=prevY+slope*k;
                const int begin=iround(yy);
                for(int q=begin+1;q<b;q++){
                    auto& dst=surface[q*width+xx];
                    dst=(dst==grid||dst==shade)?shade:fill;
                }
            }
            float weight=std::clamp(1.13f/sx,.68f,1.4f);
            line((prevX+.5f)/sx,(prevY+.5f)/sy,(x+.5f)/sx,(y+.5f)/sy,stroke,weight);
        } else {
            // 首个有效读数也绘制一列，之后的区间共用同一端点。
            const int yy=iround(y);
            for(int q=yy+1;q<b;q++){
                auto& dst=surface[q*width+x];dst=dst==grid?shade:fill;
            }
            pixel(x,yy,stroke,1.f);
        }
        prevX=x;prevY=y;
    }
}
HFONT Canvas::font(int size,Face kind) {
    int key=size*8+kind;
    auto& font=styles[key];
    if(!font) {
        auto name=kind==Mono?L"Cascadia Mono":kind==Number?L"Segoe UI Semibold":L"Microsoft YaHei UI";
        int weight=kind==Strong?FW_BOLD:kind==Number?FW_SEMIBOLD:FW_NORMAL;
        font=CreateFontW(-max(7,iround(size*sy)),0,0,0,weight,0,0,0,DEFAULT_CHARSET,
                   OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,name);
    }
    return font;
}
float Canvas::textWidth(const wstring& s,int size,Face face) {
    SIZE extent{};
    auto old=SelectObject(dc,font(size,face));
    GetTextExtentPoint32W(dc,s.c_str(),int(s.size()),&extent);
    SelectObject(dc,old);
    return extent.cx/sx;
}
void Canvas::text(const wstring& s,Rect r,int size,Color c,Face f,Align align,int smallest) {
    if(!s.empty()&&r.w>=2&&r.h>=2)labels.push_back({s,r,size,c,f,align,smallest});
}
void Canvas::flushText() {
    if(labels.empty())return;
    // 每个位置只缓存上次绘制的字形。只有文字、字号、色彩、位置和底色均相同时才复用。
    // 第一遍只拷贝缓存，第二遍才调用 GDI，避免访问 DIB 与未完成的 GDI 批处理交错。
    if(cache.size()<labelOffset+labels.size())cache.resize(labelOffset+labels.size());
    auto solid=[&](const Glyphs& e) {
        if(e.x<0||e.y<0||e.x+e.w>width||e.y+e.h>height||!e.w||!e.h)return false;
        for(int j=0;j<e.h;j++) {
            auto row=(Color*)bits+(e.y+j)*width+e.x;
            for(int k=0;k<e.w;k++)if(row[k]!=e.background)return false;
        }
        return true;
    };
    for(size_t i=0;i<labels.size();i++) {
        auto& q=labels[i];auto& e=cache[labelOffset+i];auto& a=q.rect;
        int id=q.size*10000+q.shrink*100+10*q.face+q.align;
        e.capture=false;
        if(e.style==id&&e.label==q.text&&e.color==q.color&&e.area.x==a.x&&e.area.y==a.y&&
           e.area.w==a.w&&e.area.h==a.h&&!e.pixels.empty()&&solid(e)) {
            for(int j=0;j<e.h;j++)memcpy((Color*)bits+(e.y+j)*width+e.x,e.pixels.data()+j*e.w,e.w*sizeof(Color));
            q.size=0;
        } else {
            e.style=id;e.label=q.text;e.color=q.color;e.area=a;e.pixels.clear();
        }
    }
    HGDIOBJ prior=GetCurrentObject(dc,OBJ_FONT);
    for(size_t i=0;i<labels.size();i++){
        auto& q=labels[i];
        if(!q.size)continue;
        auto& s=q.text;auto& r=q.rect;
        RECT rc{iround(r.x*sx),iround(r.y*sy),iround(r.right()*sx),iround(r.bottom()*sy)};
        int w=int(rc.right-rc.left),h=int(rc.bottom-rc.top),size=q.size;
        SIZE bounds{};
        while(true) {
            SelectObject(dc,font(size,q.face));
            GetTextExtentPoint32W(dc,s.c_str(),int(s.size()),&bounds);
            if(bounds.cx<=w||size<=q.shrink||!q.shrink)break;
            --size;
        }
        auto& e=cache[labelOffset+i];
        e.originX=rc.left+(q.align==Right?w-bounds.cx:q.align==Center?(w-bounds.cx)/2:0);
        e.originY=rc.top+(h-bounds.cy)/2;
        e.extent=bounds.cx;
        // ClearType 字形边缘可超出逻辑字宽，缓存包含裁剪框内的抗锯齿像素。
        e.x=max(int(rc.left),e.originX-3);e.y=max(int(rc.top),e.originY-2);
        e.w=min(int(rc.right),int(e.originX+bounds.cx)+3)-e.x;
        e.h=min(int(rc.bottom),int(e.originY+bounds.cy)+2)-e.y;
        if(e.extent<=w&&e.w>0&&e.h>0&&e.x>=0&&e.y>=0&&e.x<width&&e.y<height&&e.w*e.h<48000) {
            e.background=((Color*)bits)[e.y*width+e.x];
            e.capture=solid(e);
        }
        q.size=size;
    }
    for(size_t i=0;i<labels.size();i++){
        const auto& q=labels[i];if(!q.size)continue;
        auto& e=cache[labelOffset+i];auto& r=q.rect;auto& s=q.text;
        RECT rc{iround(r.x*sx),iround(r.y*sy),iround(r.right()*sx),iround(r.bottom()*sy)};
        int w=int(rc.right-rc.left);
        SelectObject(dc,font(q.size,q.face));
        SetTextColor(dc,RGB(q.color>>16,(q.color>>8)&255,q.color&255));
        if(e.extent>w+1) {
            clipped.push_back(s);
            DrawTextW(dc,s.c_str(),int(s.size()),&rc,DT_SINGLELINE|DT_NOPREFIX|DT_VCENTER|DT_END_ELLIPSIS|
                      (q.align==Center?DT_CENTER:q.align==Right?DT_RIGHT:DT_LEFT));
        } else {
            ExtTextOutW(dc,e.originX,e.originY,ETO_CLIPPED,&rc,s.c_str(),UINT(s.size()),nullptr);
        }
    }
    SelectObject(dc,prior);GdiFlush();
    for(size_t i=0;i<labels.size();i++) {
        auto& e=cache[labelOffset+i];
        if(!e.capture)continue;
        e.pixels.resize(size_t(e.w)*e.h);
        for(int j=0;j<e.h;j++)memcpy(e.pixels.data()+j*e.w,(Color*)bits+(e.y+j)*width+e.x,e.w*sizeof(Color));
    }
    labelOffset+=labels.size();labels.clear();
}
