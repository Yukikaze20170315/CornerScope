#include "ui.h"
#include <stdexcept>

// 每次可见刷新绘制一张 DIB。横向按 1120 宽度等比缩放，纵向使用相同缩放因子 k，
// 从而在向下拉伸窗口时字体、圆角与左侧卡片尺寸绝不变形，仅扩展逻辑画布高度 logH。
namespace {
inline int iround(float f){return int(f+.5f);}
inline unsigned mix(Color dest,Color src,unsigned a) {
    unsigned b=256-a;
    return ((((dest&0xff00ff)*b+(src&0xff00ff)*a)>>8)&0xff00ff)|
           ((((dest&0x00ff00)*b+(src&0x00ff00)*a)>>8)&0x00ff00);
}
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
    SetBkMode(dc,TRANSPARENT);labels.reserve(220);
}
Canvas::~Canvas(){
    freeBitmap();
    if(dc)DeleteDC(dc);
    for(auto f:styles)DeleteObject(f.second);
}
void Canvas::setDark(bool dark) {
    if(darkMode!=dark) {
        darkMode=dark;
        cache.clear();
    }
}
void Canvas::begin(int w,int h,bool nativeSize) {
    labels.clear();clipped.clear();labelOffset=0;
    const float newScale=nativeSize?1.f:w/1120.f;
    const bool scaleChanged=fabsf(newScale-sx)>1e-4f;
    if(!bitmap||width!=w||height!=h) {
        freeBitmap();
        if(scaleChanged||!bitmap) {
            for(auto f:styles)DeleteObject(f.second);
            styles.clear();
        }
        cache.clear();width=w;height=h;
        BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=w;bi.bmiHeader.biHeight=-h;bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if(!bitmap)throw std::runtime_error("CreateDIBSection");
        original=SelectObject(dc,bitmap);
    }
    // 统一等比缩放因子：保证纵向拉伸时字号、圆角、卡片比例恒定不变！
    sx=newScale;
    sy=newScale;
    logH=nativeSize?float(h):max(620.f,h/max(0.01f,newScale));
    clipPx={0,0,w,h};
    clippedActive=false;
    std::fill_n((Color*)bits,size_t(w)*h,paletteFor(darkMode).bg);
}
void Canvas::setClip(Rect r) {
    flushText();
    clipPx={max(0,iround(r.x*sx)),max(0,iround(r.y*sy)),
            min(width,iround(r.right()*sx)),min(height,iround(r.bottom()*sy))};
    clippedActive=true;
}
void Canvas::clearClip() {
    flushText();
    clipPx={0,0,width,height};
    clippedActive=false;
}
bool Canvas::end(){clearClip();flushText();return true;}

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
    if(x<clipPx.left||x>=clipPx.right||y<clipPx.top||y>=clipPx.bottom||alpha<=0)return;
    Color& dst=((Color*)bits)[size_t(y)*width+x];
    if(alpha>=1)dst=c;else dst=mix(dst,c,iround(256.f*alpha));
}
inline void Canvas::stripe(int x0,int x1,int y,Color c,float alpha) {
    if(y<clipPx.top||y>=clipPx.bottom)return;
    x0=max(x0,int(clipPx.left));x1=min(x1,int(clipPx.right));
    if(x1<=x0)return;
    Color* p=(Color*)bits+size_t(y)*width;
    if(alpha>=.9999f)std::fill(p+x0,p+x1,c);
    else {auto a=unsigned(iround(256.f*alpha));for(int i=x0;i<x1;i++)p[i]=mix(p[i],c,a);}
}
void Canvas::box(Rect r,Color c,float radius,float alpha) {
    if(r.w<=0||r.h<=0)return;
    int l=iround(r.x*sx),t=iround(r.y*sy),b=iround(r.bottom()*sy),rr=iround(r.right()*sx);
    if(rr<=clipPx.left||l>=clipPx.right||b<=clipPx.top||t>=clipPx.bottom)return;
    float rad=min(radius*sx,.5f*min(b-t,rr-l));
    int y0=max(t,int(clipPx.top)),y1=min(b,int(clipPx.bottom));
    for(int y=y0;y<y1;y++) {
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
    int top=max(int(t-w),int(clipPx.top)),end=min(int(b+w)+1,int(clipPx.bottom));
    if(end<=top)return;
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
        int base=min(int(clipPx.bottom),iround(r.bottom()*sy));
        float decay=.30f/(r.h*sy);
        for(size_t i=1;i<pts.size();i++) {
            auto& a=pts[i-1];auto& b=pts[i];
            if(b.x<=a.x)continue;
            float slope=(b.y-a.y)*sy/((b.x-a.x)*sx);
            for(int x=max(int(clipPx.left),iround(a.x*sx));x<min(int(clipPx.right),iround(b.x*sx));x++) {
                int y=max(int(clipPx.top),iround(a.y*sy+(x+.5f-a.x*sx)*slope));
                float alpha=.035f+(base-y)*decay;
                while(y<base){pixel(x,y,c,alpha);alpha-=decay;y++;}
            }
        }
    }
    for(size_t i=1;i<pts.size();i++)line(pts[i-1].x,pts[i-1].y,pts[i].x,pts[i].y,c,thick);
}
void Canvas::area(Rect r,const vector<D2D1_POINT_2F>& pts,Color stroke,Color fill,int cols,int rows,bool hot){
    const int l=iround(r.x*sx),t=iround(r.y*sy);
    const int a=iround(r.right()*sx)-1,b=iround(r.bottom()*sy)-1;
    if(a<clipPx.left||l>=clipPx.right||b<clipPx.top||t>=clipPx.bottom)return;
    const int cl=std::clamp(l,0,width-1),ct=std::clamp(t,0,height-1);
    const int ca=std::clamp(a,cl,width-1),cb=std::clamp(b,ct,height-1);
    int w=ca-cl-1,h=cb-ct-1;
    if(w<2||h<2)return;
    const auto& pal=paletteFor(darkMode);
    auto edge=hot?stroke:pal.chartEdge;
    stripe(cl,ca+1,ct,edge,1);stripe(cl,ca+1,cb,edge,1);
    Color* surface=(Color*)bits;
    Color grid=pal.chartGrid,shade=mix(fill,stroke,pal.chartShadeAlpha);
    cols=std::clamp(cols,1,max(1,w/6));rows=std::clamp(rows,1,max(1,h/3));
    const int yStart=max(ct+1,int(clipPx.top)), yEnd=min(cb,int(clipPx.bottom));
    for(int j=yStart;j<yEnd;j++){
        Color* row=surface+j*width;
        if(cl>=clipPx.left&&cl<clipPx.right)row[cl]=edge;
        if(ca>=clipPx.left&&ca<clipPx.right)row[ca]=edge;
        int fx0=max(cl+1,int(clipPx.left)), fx1=min(ca,int(clipPx.right));
        if(fx1>fx0)std::fill(row+fx0,row+fx1,pal.chartBg);
    }
    for(int j=1;j<rows;j++)stripe(cl+1,ca,ct+1+iround(float(h-1)*j/rows),grid,1);
    for(int i=1;i<cols;i++){
        int x=cl+1+iround(float(w-1)*i/cols);
        if(x<clipPx.left||x>=clipPx.right)continue;
        for(int y=yStart;y<yEnd;y++)surface[y*width+x]=grid;
    }
    auto mapx=[&](float x){return cl+1+iround((w-1)*std::clamp((x-r.x)/r.w,0.f,1.f));};
    auto mapy=[&](float y){return ct+1+(h-1)*std::clamp((y-r.y)/r.h,0.f,1.f);};
    int prevX=-1;float prevY=0;
    for(auto p:pts) {
        if(p.y<0){prevX=-1;continue;}
        int x=mapx(p.x);float y=mapy(p.y);
        if(prevX>=0&&x>=prevX) {
            const int dx=x-prevX;
            const float dy=y-prevY, slope=dx?dy/dx:0;
            for(int k=0;k<=dx;k++){
                int xx=prevX+k;
                if(xx<clipPx.left||xx>=clipPx.right)continue;
                float yy=prevY+slope*k;
                const int begin=max(iround(yy)+1,int(clipPx.top));
                const int endY=min(cb,int(clipPx.bottom));
                for(int q=begin;q<endY;q++){
                    auto& dst=surface[q*width+xx];
                    dst=(dst==grid||dst==shade)?shade:fill;
                }
            }
            float weight=std::clamp(1.13f/sx,.68f,1.4f);
            line((prevX+.5f)/sx,(prevY+.5f)/sy,(x+.5f)/sx,(y+.5f)/sy,stroke,weight);
        } else {
            if(x>=clipPx.left&&x<clipPx.right) {
                const int yy=iround(y);
                const int begin=max(yy+1,int(clipPx.top));
                const int endY=min(cb,int(clipPx.bottom));
                for(int q=begin;q<endY;q++){
                    auto& dst=surface[q*width+x];dst=dst==grid?shade:fill;
                }
                pixel(x,yy,stroke,1.f);
            }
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
void Canvas::text(const wstring& s,Rect r,int size,Color c,Face f,Align align,int smallest,bool allowEllipsis) {
    if(!s.empty()&&r.w>=2&&r.h>=2)labels.push_back({s,r,size,c,f,align,smallest,clipPx,allowEllipsis});
}
void Canvas::flushText() {
    if(labels.empty())return;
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
        const bool isSubClip=(q.clip.left>0||q.clip.top>0||q.clip.right<width||q.clip.bottom<height);
        if(!isSubClip&&e.style==id&&e.label==q.text&&e.color==q.color&&e.area.x==a.x&&e.area.y==a.y&&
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
        const bool isSubClip=(q.clip.left>0||q.clip.top>0||q.clip.right<width||q.clip.bottom<height);
        e.x=max(int(rc.left),e.originX-3);e.y=max(int(rc.top),e.originY-2);
        e.w=min(int(rc.right),int(e.originX+bounds.cx)+3)-e.x;
        e.h=min(int(rc.bottom),int(e.originY+bounds.cy)+2)-e.y;
        if(!isSubClip&&e.extent<=w&&e.w>0&&e.h>0&&e.x>=0&&e.y>=0&&e.x<width&&e.y<height&&e.w*e.h<48000) {
            e.background=((Color*)bits)[e.y*width+e.x];
            e.capture=solid(e);
        }
        q.size=size;
    }
    for(size_t i=0;i<labels.size();i++){
        const auto& q=labels[i];if(!q.size)continue;
        auto& e=cache[labelOffset+i];auto& r=q.rect;auto& s=q.text;
        RECT rc{iround(r.x*sx),iround(r.y*sy),iround(r.right()*sx),iround(r.bottom()*sy)};
        RECT eff{};
        if(!IntersectRect(&eff,&rc,&q.clip))continue;
        int w=int(rc.right-rc.left);
        SelectObject(dc,font(q.size,q.face));
        SetTextColor(dc,RGB(q.color>>16,(q.color>>8)&255,q.color&255));
        if(e.extent>w+1) {
            if(!q.allowEllipsis)clipped.push_back(s);
            int saved=SaveDC(dc);
            IntersectClipRect(dc,eff.left,eff.top,eff.right,eff.bottom);
            DrawTextW(dc,s.c_str(),int(s.size()),&rc,DT_SINGLELINE|DT_NOPREFIX|DT_VCENTER|DT_END_ELLIPSIS|
                      (q.align==Center?DT_CENTER:q.align==Right?DT_RIGHT:DT_LEFT));
            RestoreDC(dc,saved);
        } else {
            ExtTextOutW(dc,e.originX,e.originY,ETO_CLIPPED,&eff,s.c_str(),UINT(s.size()),nullptr);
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

void Canvas::drawRgba16(float x,float y,const uint32_t* bgra16,float size) {
    if(!bgra16||!bits)return;
    int px=iround(x*sx), py=iround(y*sy);
    int dstSz=max(8,iround(size*min(sx,sy)));
    int x0=max(px,int(clipPx.left)), x1=min(px+dstSz,int(clipPx.right));
    int y0=max(py,int(clipPx.top)),  y1=min(py+dstSz,int(clipPx.bottom));
    if(x1<=x0||y1<=y0)return;
    Color* dstBase=static_cast<Color*>(bits);
    const float inv=16.f/float(dstSz);
    for(int dy=y0;dy<y1;dy++) {
        float syf=(dy-py+0.5f)*inv-0.5f;
        int iy0=std::clamp(int(floorf(syf)),0,15);
        int iy1=min(15,iy0+1);
        float fy=std::clamp(syf-iy0,0.f,1.f);
        Color* row=dstBase+size_t(dy)*width;
        for(int dx=x0;dx<x1;dx++) {
            float sxf=(dx-px+0.5f)*inv-0.5f;
            int ix0=std::clamp(int(floorf(sxf)),0,15);
            int ix1=min(15,ix0+1);
            float fx=std::clamp(sxf-ix0,0.f,1.f);
            auto sample=[&](int sxp,int syp,float w,float& ar,float& ag,float& ab,float& aa){
                uint32_t c=bgra16[syp*16+sxp];
                float a=((c>>24)&255)/255.f;
                float wa=w*a;
                aa+=wa;
                ar+=wa*((c>>16)&255);
                ag+=wa*((c>>8)&255);
                ab+=wa*(c&255);
            };
            float ar=0,ag=0,ab=0,aa=0;
            sample(ix0,iy0,(1-fx)*(1-fy),ar,ag,ab,aa);
            sample(ix1,iy0,fx*(1-fy),ar,ag,ab,aa);
            sample(ix0,iy1,(1-fx)*fy,ar,ag,ab,aa);
            sample(ix1,iy1,fx*fy,ar,ag,ab,aa);
            if(aa<=0.004f)continue;
            unsigned a256=min(256u,unsigned(iround(aa*256.f)));
            Color src=(unsigned(std::clamp(iround(ar/aa),0,255))<<16)|
                      (unsigned(std::clamp(iround(ag/aa),0,255))<<8)|
                      unsigned(std::clamp(iround(ab/aa),0,255));
            row[dx]=a256>=256u?src:mix(row[dx],src,a256);
        }
    }
}
