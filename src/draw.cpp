#include "ui.h"
#include <stdexcept>

#ifdef SCOPE_BUILDER
namespace {
void require(HRESULT hr) { if(FAILED(hr))throw std::runtime_error("Direct2D initialization failed"); }
auto rect(Rect r) {return D2D1::RectF(r.x,r.y,r.right(),r.bottom());}
}
Canvas::Canvas(){
    require(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()));
    require(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                                reinterpret_cast<IUnknown**>(fonts.GetAddressOf())));
    dc=CreateCompatibleDC(nullptr);
}
#endif
void Canvas::freeBitmap(){
    if(original)SelectObject(dc,original);
    if(bitmap)DeleteObject(bitmap);
    original=nullptr;bitmap=nullptr;bits=nullptr;
}
#ifdef SCOPE_BUILDER
Canvas::~Canvas(){ink.Reset();target.Reset();freeBitmap();if(dc)DeleteDC(dc);}
void Canvas::begin(int w,int h,bool nativeSize){
    clipped.clear();
    if(!target) {
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
        require(factory->CreateDCRenderTarget(&props,target.GetAddressOf()));
        require(target->CreateSolidColorBrush(D2D1::ColorF(0u),ink.GetAddressOf()));
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    }
    if(!bitmap||w!=width||h!=height) {
        freeBitmap();width=w;height=h;
        BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=w;bi.bmiHeader.biHeight=-h;bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
        if(!bitmap)throw std::runtime_error("Insufficient memory");
        original=SelectObject(dc,bitmap);
    }
    RECT r{0,0,w,h};require(target->BindDC(dc,&r));
    target->BeginDraw();
    if(nativeSize)target->SetTransform(D2D1::Matrix3x2F::Identity());
    else target->SetTransform(D2D1::Matrix3x2F::Scale(w/1120.f,h/620.f));
    target->Clear(D2D1::ColorF(Bg));
}
bool Canvas::end() {
    if(FAILED(target->EndDraw())){ink.Reset();target.Reset();return false;}
    return true;
}
#endif
void Canvas::blit(HDC dst){BitBlt(dst,0,0,width,height,dc,0,0,SRCCOPY);}
bool Canvas::save(const wstring& path) {
    ComPtr<IWICImagingFactory> wic; ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc; ComPtr<IWICBitmapFrameEncode> frame;
    if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
       FAILED(wic->CreateStream(&stream))||FAILED(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE))||
       FAILED(wic->CreateEncoder(GUID_ContainerFormatPng,nullptr,&enc))||
       FAILED(enc->Initialize(stream.Get(),WICBitmapEncoderNoCache))||FAILED(enc->CreateNewFrame(&frame,nullptr))||
       FAILED(frame->Initialize(nullptr))||FAILED(frame->SetSize(width,height)))return false;
    WICPixelFormatGUID format=GUID_WICPixelFormat24bppBGR;
    if(FAILED(frame->SetPixelFormat(&format))||format!=GUID_WICPixelFormat24bppBGR)return false;
    vector<BYTE> row(width*3);GdiFlush();
    for(int y=0;y<height;y++) {
        auto src=(const BYTE*)bits+y*width*4;
        for(int x=0;x<width;x++)memcpy(row.data()+3*x,src+4*x,3);
        if(FAILED(frame->WritePixels(1,UINT(row.size()),UINT(row.size()),row.data())))return false;
    }
    return SUCCEEDED(frame->Commit())&&SUCCEEDED(enc->Commit());
}
#ifdef SCOPE_BUILDER
ID2D1SolidColorBrush* Canvas::brush(Color c,float alpha){
    ink->SetColor(D2D1::ColorF(c,alpha));return ink.Get();
}
void Canvas::box(Rect r,Color c,float radius,float alpha){
    if(r.w<=0||r.h<=0)return;
    if(radius>0)target->FillRoundedRectangle(D2D1::RoundedRect(rect(r),radius,radius),brush(c,alpha));
    else target->FillRectangle(rect(r),brush(c,alpha));
}
void Canvas::setClip(Rect){}
void Canvas::clearClip(){}
void Canvas::border(Rect r,Color c,float radius,float thick) {
    target->DrawRoundedRectangle(D2D1::RoundedRect(rect(r),radius,radius),brush(c),thick);
}
void Canvas::dot(float x,float y,float radius,Color c,float alpha){
    target->FillEllipse(D2D1::Ellipse({x,y},radius,radius),brush(c,alpha));
}
void Canvas::ring(float x,float y,float radius,Color c,float thick){
    target->DrawEllipse(D2D1::Ellipse({x,y},radius,radius),brush(c),thick);
}
void Canvas::line(float x,float y,float tx,float ty,Color c,float width,float alpha){
    target->DrawLine({x,y},{tx,ty},brush(c,alpha),width);
}
IDWriteTextFormat* Canvas::font(int size,Face f) {
    int id=size*8+f;
    auto& style=styles[id];
    if(!style) {
        auto face=f==Mono?L"Cascadia Mono":f==Symbol?L"Segoe Fluent Icons":f==Number?L"Segoe UI":L"Microsoft YaHei UI";
        auto weight=f==Strong||f==Number?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL;
        require(fonts->CreateTextFormat(face,nullptr,weight,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,
                                        float(size),L"zh-CN",&style));
        style->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        style->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return style.Get();
}
void Canvas::text(const wstring& s,Rect r,int size,Color c,Face f,Align align,int smallest,bool allowEllipsis) {
    if(!s.empty()&&r.w>=2&&r.h>=2) {
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS m{};
        do {
            layout.Reset();
            if(FAILED(fonts->CreateTextLayout(s.data(),UINT32(s.size()),font(size,f),r.w,r.h,&layout)))return;
            layout->GetMetrics(&m);
            if(m.width<r.w+0.5f||size<=smallest||!smallest)break;
            --size;
        } while(true);
        if(m.width>r.w+.8f&&!allowEllipsis) {
            clipped.push_back(s);
        DWRITE_TRIMMING opt{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        ComPtr<IDWriteInlineObject> ellipsis;fonts->CreateEllipsisTrimmingSign(font(size,f),&ellipsis);
        layout->SetTrimming(&opt,ellipsis.Get());
    }
    layout->SetTextAlignment(align==Right?DWRITE_TEXT_ALIGNMENT_TRAILING:
                             align==Center?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_LEADING);
    target->DrawTextLayout({r.x,r.y},layout.Get(),brush(c),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}
void Canvas::drawRgba16(float,float,const uint32_t*,float){}
void Canvas::curve(const vector<D2D1_POINT_2F>& pts,Rect r,Color c,float width,bool shade) {
    if(pts.empty())return;
    if(pts.size()==1){dot(pts.front().x,pts.front().y,1.8f,c);return;}
    ComPtr<ID2D1PathGeometry> path;ComPtr<ID2D1GeometrySink> sink;
    if(FAILED(factory->CreatePathGeometry(&path))||FAILED(path->Open(&sink)))return;
    sink->BeginFigure(pts[0],D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(pts.data()+1,UINT(pts.size()-1));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if(FAILED(sink->Close()))return;
    if(shade) {
        ComPtr<ID2D1PathGeometry> fill;ComPtr<ID2D1GeometrySink> poly;
        if(SUCCEEDED(factory->CreatePathGeometry(&fill))&&SUCCEEDED(fill->Open(&poly))) {
            poly->BeginFigure({pts[0].x,r.bottom()},D2D1_FIGURE_BEGIN_FILLED);
            poly->AddLines(pts.data(),UINT(pts.size()));poly->AddLine({pts.back().x,r.bottom()});
            poly->EndFigure(D2D1_FIGURE_END_CLOSED);
            if(SUCCEEDED(poly->Close())) {
                const D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(c,.34f)},{1,D2D1::ColorF(c,.035f)}};
                ComPtr<ID2D1GradientStopCollection> colors;
                ComPtr<ID2D1LinearGradientBrush> gradient;
                if(SUCCEEDED(target->CreateGradientStopCollection(stops,2,&colors))&&
                   SUCCEEDED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                       {r.x,r.y},{r.x,r.bottom()}),colors.Get(),&gradient)))target->FillGeometry(fill.Get(),gradient.Get());
            }
        }
    }
    target->DrawGeometry(path.Get(),brush(c),width);
}
#endif
void Canvas::icon(int id,float x,float y,Color c) {
    auto ln=[&](float a,float b,float d,float e){line(x+a,y+b,x+d,y+e,c,1.55f);};
    auto outline=[&](float a,float b,float w,float h,float rad){border({x+a,y+b,w,h},c,rad,1.45f);};
    switch(id) {
        case 0:
            for(int i=0;i<4;i++)outline(1.5f+(i%2)*10,1.5f+(i/2)*10,7,7,1.7f);
            break;
        case 1:
            outline(3,3,14,14,2.5f);outline(7,7,6,6,1);
            for(float k:{6.f,10.f,14.f}){ln(k,0,k,3);ln(k,17,k,20);ln(0,k,3,k);ln(17,k,20,k);}
            break;
        case 2:
            outline(0,4,20,12,2);ring(x+6,y+10,3,c,1.4f);ring(x+14,y+10,3,c,1.4f);ln(4,18,13,18);break;
        case 3:
            outline(0,4,20,11,1.5f);
            for(float k:{3.f,7.f,11.f,15.f}){box({x+k,y+7,2,5},c,.5f);ln(k+1,16,k+1,18);}
            break;
        case 4:
            ln(5,2,5,18);ln(1,6,5,2);ln(5,2,9,6);
            ln(15,2,15,18);ln(11,14,15,18);ln(15,18,19,14);break;
        case 5: outline(0,4,20,12,2);ln(1,10,19,10);dot(x+15,y+13,1.1f,c);break;
        case 6:
            box({x,y,24,24},Cyan,6);
            line(x+4,y+15,x+9,y+9,Bg,2.3f);line(x+8.3f,y+9,x+13.6f,y+15,Bg,2.3f);
            line(x+12.5f,y+15,x+20,y+6,Bg,2.3f);break;
        case Pin:ln(6,3,16,3);ln(8,3,7,9);ln(14,3,15,9);ln(7,9,4,12);ln(15,9,18,12);ln(4,12,18,12);ln(11,12,11,19);break;
        case Menu:for(float a:{4.f,10.f,16.f})dot(x+a,y+10,1.6f,c);break;
        case Minimize:ln(4,10,16,10);break;
        case Close:ln(4,4,16,16);ln(16,4,4,16);break;
    }
}
