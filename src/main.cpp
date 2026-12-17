#include "ui.h"
#include "bridge.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <filesystem>
#include <stdexcept>

namespace {
constexpr wchar_t ClassName[]=L"CornerScope.Desktop.Public";
constexpr UINT NewSample=WM_APP+1, SamplingFailed=WM_APP+2, ShowAttribution=WM_APP+3;
constexpr int ScaleBase=100,CornerBase=200,TimeBase=300,Help=400,NextScreen=401;
constexpr int Widths[]={896,1008,1120,1328,1456,1680};
constexpr int Spans[]={30,60,120};
constexpr int IntervalsMs[]={500,1000,2000,5000};
constexpr int RateBase=320,About=402;
constexpr const wchar_t* Sizes[]={L"896 × 496",L"1008 × 558",L"1120 × 620",L"1328 × 735",L"1456 × 806",L"1680 × 930"};
constexpr const wchar_t* Corners[]={L"左上角",L"右上角",L"左下角",L"右下角"};
struct Options {
    wstring file;
    bool dirty=false,save=false;
    int x=0,y=0,scale=3;
    bool hasPosition=false;
    Options(bool allowWrite):save(allowWrite) {
        PWSTR p=nullptr;
        if(allowWrite && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&p))) {
            file=wstring(p)+L"\\CornerScope\\view.ini";CoTaskMemFree(p);
        }
    }
    void load(View& v) {
        if(file.empty()||GetFileAttributesW(file.c_str())==INVALID_FILE_ATTRIBUTES)return;
        auto get=[&](const wchar_t* key,int def){return int(GetPrivateProfileIntW(L"Display",key,def,file.c_str()));};
        x=get(L"X",0);y=get(L"Y",0);hasPosition=get(L"Placed",0)!=0;
        scale=std::clamp(get(L"Scale",3),0,5);
        // 2.0 使用整秒的 Interval。升级时只迁移旧的出厂组合，保留自选节奏和窗口位置。
        const int old=get(L"Interval",0);
        v.intervalMs=get(L"IntervalMs",0);
        v.span=get(L"Seconds",View::DefaultSpan);
        if(!v.intervalMs&&old==2&&v.span==60)v.span=View::DefaultSpan;
        else if(!v.intervalMs&&(old==1||old==2||old==5))v.intervalMs=old*1000;
        if(v.span!=30&&v.span!=60&&v.span!=120)v.span=View::DefaultSpan;
        if(std::find(std::begin(IntervalsMs),std::end(IntervalsMs),v.intervalMs)==std::end(IntervalsMs))
            v.intervalMs=View::DefaultIntervalMs;
        v.keepCovered=get(L"KeepCovered",1)!=0;
        v.top=get(L"Top",0)!=0;
        v.profile=SensorMode(std::clamp(get(L"Profile",2),0,int(SensorMode::Paced)));
        v.cpuLabels=get(L"ThreadValues",1)!=0;v.background=get(L"Background",0)!=0;
        v.gpuGrid=get(L"GpuGrid",0)!=0;
        for(int i=0;i<4;i++) {
            int mod=get(fmt(L"Graph%d",i).c_str(),v.slots[i]);
            if(mod>=0&&mod<ModuleCount)v.slots[i]=mod;
        }
    }
    void write(const View& v) {
        if(!save||!dirty||file.empty())return;
        CreateDirectoryW(std::filesystem::path(file).parent_path().c_str(),nullptr);
        auto put=[&](const wchar_t* k,int n){WritePrivateProfileStringW(L"Display",k,to_wstring(n).c_str(),file.c_str());};
        put(L"X",x);put(L"Y",y);put(L"Placed",hasPosition);put(L"Scale",scale);
        put(L"Seconds",v.span);put(L"IntervalMs",v.intervalMs);put(L"Top",v.top);
        put(L"Profile",int(v.profile));put(L"ThreadValues",v.cpuLabels);
        put(L"GpuGrid",v.gpuGrid);put(L"Background",v.background);put(L"KeepCovered",v.keepCovered);
        for(int i=0;i<4;i++)put(fmt(L"Graph%d",i).c_str(),v.slots[i]);
        dirty=false;
    }
};
RECT workArea(HMONITOR monitor) {
    MONITORINFO m{sizeof(m)};
    if(GetMonitorInfoW(monitor,&m))return m.rcWork;
    RECT r{};SystemParametersInfoW(SPI_GETWORKAREA,0,&r,0);return r;
}
struct Feed {
    // 最长历史 120 秒，额外保留左边界外的邻点。进程列表和设备信息始终只保留最新版。
    static constexpr size_t HistoryLimit=256;
    struct Packet {
        Hardware hardware;
        std::deque<Sample> samples;
        vector<AppMem> apps;
        int processes=0;
    };
    HWND window=nullptr;
    HANDLE quit=CreateEventW(nullptr,TRUE,FALSE,nullptr),changed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::atomic<bool> apps{false},counters{false},pause{false},minimal{false};
    std::atomic<SensorMode> profile{SensorMode::Full};
    std::atomic<ULONGLONG> deadline{0};
    std::atomic<int> intervalMs{View::DefaultIntervalMs};
    std::atomic<Packet*> latest{nullptr};
    std::atomic<bool> notified{false};
    std::thread thread;
    // 单生产者和单消费者通过 exchange 交接独占所有权。UI 忙时合并通知，保留每次真实采样。
    // 先取回尚未消费的一批再发布，不等待绘图，也不在两条线程之间共享可变容器。
    void publish(std::unique_ptr<Packet> frame,Sample&& sample) {
        std::unique_ptr<Packet> pending(latest.exchange(nullptr));
        if(pending)frame->samples.swap(pending->samples);
        if(frame->samples.size()>=HistoryLimit)frame->samples.pop_front();
        frame->samples.emplace_back(std::move(sample));
        latest.store(frame.release());
        if(!notified.exchange(true)&&!PostMessageW(window,NewSample,0,0))notified=false;
    }
    void start(HWND hwnd) {
        window=hwnd;
        thread=std::thread([this](){
            try {
                SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                Reader reader;
                HANDLE events[]={quit,changed};
                ULONGLONG next=GetTickCount64();
                int previousStep=intervalMs.load();
                bool gap=true;
                SensorMode lastMode=SensorMode::Windows;
                while(WaitForSingleObject(quit,0)!=WAIT_OBJECT_0) {
                    if(pause.load()){
                        reader.rest();
                        if(WaitForMultipleObjects(2,events,FALSE,INFINITE)!=WAIT_OBJECT_0+1)break;
                        next=GetTickCount64();gap=true;continue;
                    }
                    auto tick=GetTickCount64();
                    if(tick<next){
                        auto cause=WaitForMultipleObjects(2,events,FALSE,DWORD(next-tick));
                        if(cause==WAIT_OBJECT_0)break;
                        if(cause==WAIT_OBJECT_0+1){
                            bool high=counters.load()&&GetTickCount64()<deadline.load();
                            auto requested=high?SensorMode::Burst:profile.load();
                            if(requested!=lastMode)reader.endDeep();
                            auto cadence=intervalMs.load();
                            if(high)cadence=min(1000,cadence);
                            next=min(next,GetTickCount64()+ULONGLONG(cadence));
                            continue;
                        }
                    }
                    if(pause.load())continue;
                    bool list=apps.load();
                    bool pm=counters.load()&&GetTickCount64()<deadline.load();
                    auto requested=pm?SensorMode::Burst:profile.load();
                    int cadence=intervalMs.load();
                    if(pm)cadence=min(1000,cadence);
                    auto frame=std::make_unique<Packet>();
                    auto sample=reader.sample(list,requested,cadence,minimal.load());
                    if(sample.gpu.workerStarted)PostMessageW(window,ShowAttribution,0,0);
                    lastMode=requested;
                    sample.intervalMs=gap?cadence:previousStep;
                    sample.gap=gap;gap=false;
                    frame->hardware=reader.hardware();
                    frame->processes=reader.processes();
                    if(list)frame->apps=reader.applications();
                    publish(std::move(frame),std::move(sample));
                    previousStep=cadence;
                    next+=previousStep;
                    auto now=GetTickCount64();
                    // 延迟时直接安排下次更新，实际间隔由绘图端判断。只有采集确实暂停才标记硬断点。
                    if(next<=now||next-now>7000)next=now+previousStep;
                }
            } catch(...) {PostMessageW(window,SamplingFailed,0,0);}
        });
    }
    bool pull(Display& dst) {
        // 先允许下一次通知。若生产者恰好取走旧批次，重新发布后一定会再次通知。
        notified=false;
        std::unique_ptr<Packet> frame(latest.exchange(nullptr));
        if(!frame)return false;
        dst.hw=std::move(frame->hardware);
        dst.apps=std::move(frame->apps);
        dst.processes=frame->processes;
        for(auto& sample:frame->samples)dst.series.emplace_back(std::move(sample));
        while(dst.series.size()>HistoryLimit)dst.series.pop_front();
        return true;
    }
    ~Feed(){
        if(quit)SetEvent(quit);
        if(thread.joinable())thread.join();
        delete latest.exchange(nullptr);
        if(quit)CloseHandle(quit);
        if(changed)CloseHandle(changed);
    }
};
// Elapsed-time interpolation skips missed frames rather than queuing work.
struct Fade {
    ULONGLONG began=0;
    UINT duration=0;
    BYTE from=255,to=255,alpha=255;
    bool active() const {return duration!=0;}
    void start(BYTE a,BYTE b,UINT ms,ULONGLONG now){
        began=now;from=a;to=b;alpha=a;duration=ms;
    }
    void finish(){duration=0;alpha=to;}
    void advance(ULONGLONG now){
        if(!active()||now-began>=duration){finish();return;}
        float t=float(now-began)/duration;
        alpha=BYTE(lround(from+(to-from)*t*t*(3-2*t)));
    }
};
enum class WindowTarget { Visible, Minimized, Closed };
class App {
public:
    HWND hwnd=nullptr;
    View v;
    Display data;
    Canvas surface;
    Options opt;
    NativeOutput output;
    Feed feed;
    bool testing=false,tracking=false,redraw=true,mouseTimer=false,creditTimer=false;
    Fade windowFade,creditFade;
    WindowTarget target=WindowTarget::Visible;
    bool frameTimer=false,temporaryLayer=false,wasMinimized=false;
    bool pendingCredit=false,holdCredit=false;
#ifdef SCOPE_VERIFY
    int testOpens=0;
    wstring testTarget;
#endif
    int down=None,wheel=0;
    UINT64 bannerUntil=0;
    explicit App(bool test=false):opt(!test),testing(test){opt.load(v);}
    bool covered=false,screenOff=false,locked=false,live=false;
    HPOWERNOTIFY powerWatch=nullptr;
    bool hidden=false,coverWatch=false;
    // 先检查面板内的点。只要有一个点能直接命中面板，就不遍历其他窗口。
    // 否则只按 Z 序处理前方可见且不透明的窗口，使用实际边框和区域去掉已覆盖部分。
    bool obscured() const {
        // A layered window at alpha zero cannot win WindowFromPoint during startup.
        if(testing||!live||windowFade.active()||!IsWindowVisible(hwnd)||IsIconic(hwnd)||GetForegroundWindow()==hwnd)return false;
        DWORD cloak=0;
        if(SUCCEEDED(DwmGetWindowAttribute(hwnd,DWMWA_CLOAKED,&cloak,sizeof(cloak)))&&cloak)return true;
        RECT me{};if(!GetWindowRect(hwnd,&me))return false;
        const POINT points[]={{(me.left+me.right)/2,(me.top+me.bottom)/2},
            {me.left+16,me.top+16},{me.right-16,me.top+16},
            {me.left+16,me.bottom-16},{me.right-16,me.bottom-16}};
        array<HWND,5> windows{};size_t count=0;
        for(auto p:points){
            HWND hit=WindowFromPoint(p);
            if(hit==hwnd)return false;
            if(!hit)continue;
            HWND root=GetAncestor(hit,GA_ROOT);
            if(root==hwnd)return false;
            if(root&&std::find(windows.begin(),windows.begin()+count,root)==windows.begin()+count)
                windows[count++]=root;
        }
        struct State {HWND panel;RECT bounds;HRGN left;bool covered;};
        State state{hwnd,me,CreateRectRgnIndirect(&me),false};
        if(!state.left)return false;
        auto subtract=[](HWND w,LPARAM arg)->BOOL {
            auto& st=*reinterpret_cast<State*>(arg);
            if(w==st.panel)return FALSE;
            if(!IsWindowVisible(w)||IsIconic(w))return TRUE;
            RECT frame{},actual{},overlap{};
            if(!GetWindowRect(w,&frame)||!IntersectRect(&overlap,&st.bounds,&frame))return TRUE;
            if(GetWindowLongPtrW(w,GWL_EXSTYLE)&(WS_EX_TRANSPARENT|WS_EX_LAYERED))return TRUE;
            DWORD hidden=0;
            if(FAILED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&hidden,sizeof(hidden)))||hidden)return TRUE;
            if(FAILED(DwmGetWindowAttribute(w,DWMWA_EXTENDED_FRAME_BOUNDS,&actual,sizeof(actual)))||
               !IntersectRect(&overlap,&st.bounds,&actual))return TRUE;
            auto shape=CreateRectRgn(0,0,0,0);
            if(!shape)return TRUE;
            int type=GetWindowRgn(w,shape);
            if(type==ERROR)SetRectRgn(shape,overlap.left,overlap.top,overlap.right,overlap.bottom);
            else {
                OffsetRgn(shape,frame.left,frame.top);
                auto clip=CreateRectRgnIndirect(&overlap);
                if(!clip){DeleteObject(shape);return TRUE;}
                CombineRgn(shape,shape,clip,RGN_AND);DeleteObject(clip);
            }
            int remaining=CombineRgn(st.left,st.left,shape,RGN_DIFF);
            DeleteObject(shape);
            if(remaining==NULLREGION){st.covered=true;return FALSE;}
            return remaining==ERROR?FALSE:TRUE;
        };
        // 全屏窗口、平铺窗口通常在这几次命中中即可验证，避免空闲时扫描全部后台句柄。
        for(size_t i=0;i<count&&!state.covered;i++)subtract(windows[i],LPARAM(&state));
        if(!state.covered)EnumWindows(subtract,LPARAM(&state));
        DeleteObject(state.left);
        return state.covered;
    }
    void visibility() {
        bool hide=!hidden&&!locked&&!screenOff&&!IsIconic(hwnd)&&obscured();
        if(covered==hide)return;
        covered=hide;
        mode();if(!hide)refresh();
    }
    void mode() {
        const bool minimized=hidden||IsIconic(hwnd);
        bool idle=minimized||covered||screenOff||locked;
        bool full=!idle;
        // 被其他窗口挡住时只存历史，不重绘。主动最小化、锁屏和关屏分别处理。
        bool history=minimized?v.background:v.keepCovered;
        bool halt=locked||screenOff||(idle&&!v.bridge&&!history);
        if(v.pmAllowed&&(GetTickCount64()>=v.pmUntil||locked||screenOff||
                          (idle&&!v.bridge&&!history))) {
            v.pmAllowed=false;v.pmUntil=0;
        }
        // 正常采样会检查可见性，只有停止或低频刷新时才需要额外的唤醒定时器。
        bool watch=covered&&!minimized&&!locked&&!screenOff&&(halt||v.activeIntervalMs()>1600);
        if(watch!=coverWatch){
            if(watch)SetCoalescableTimer(hwnd,3,1600,nullptr,250);
            else KillTimer(hwnd,3);
            coverWatch=watch;
        }
        feed.apps=full&&v.page==Page::Ram;
        feed.deadline=v.pmUntil;
        feed.minimal=idle&&v.bridge&&!history;
        bool changedPm=feed.counters.exchange(v.pmAllowed)!=v.pmAllowed;
        bool changedProfile=feed.profile.exchange(v.profile)!=v.profile;
        bool changedSleep=feed.pause.exchange(halt)!=halt;
        bool newRate=feed.intervalMs.exchange(v.intervalMs)!=v.intervalMs;
        if(changedSleep||changedPm||newRate||changedProfile)SetEvent(feed.changed);
    }
    void refresh() {
        redraw=true;
        if(!hidden&&!IsIconic(hwnd)&&!covered&&!screenOff&&!locked)InvalidateRect(hwnd,nullptr,FALSE);
    }
    void notify(const wstring& msg) {
        v.banner=msg;bannerUntil=GetTickCount64()+3300;refresh();
    }
    // The animation clock exists only during a transition. Sampling is
    // independent of it and uses the normal interval throughout.
    bool requestFrames(){
        if(!frameTimer)frameTimer=SetTimer(hwnd,5,15,nullptr)!=0;
        return frameTimer;
    }
    void retireFrames(){
        if(frameTimer&&!windowFade.active()&&!creditFade.active()){
            KillTimer(hwnd,5);frameTimer=false;
        }
    }
    void stopCreditTimer(){
        if(creditTimer)KillTimer(hwnd,4);
        creditTimer=false;
    }
    bool pointingAtLink() const {
        return v.attribution&&ProjectLinkBounds.has(v.mx,v.my);
    }
    void finishCredit(bool visible){
        creditFade.finish();v.blendingCredit=false;
        surface.releasePatch();
        v.attribution=visible;pendingCredit=false;holdCredit=false;
        if(!visible)stopCreditTimer();
        retireFrames();refresh();
    }
    void fadeCredit(bool visible){
        if(!visible){stopCreditTimer();holdCredit=false;}
        if(!live||!IsWindowVisible(hwnd)||IsIconic(hwnd)||covered||hidden||locked||screenOff||!requestFrames()){
            finishCredit(visible);return;
        }
        const BYTE start=creditFade.active()?creditFade.alpha:(visible?0:255);
        creditFade.start(start,visible?255:0,visible?200:180,GetTickCount64());
        v.blendingCredit=true;
        refresh();
    }
    // Never expire a link between button-down and button-up. Holding it
    // uses mouse notifications, not a polling timer.
    void resumeExpiry(){
        if(holdCredit&&!pointingAtLink()&&down!=ProjectLink)fadeCredit(false);
    }
    void credit(){
        stopCreditTimer();holdCredit=false;
        if(!v.attribution)pendingCredit=true;
        v.attribution=true;
        if(creditFade.active()&&!creditFade.to)fadeCredit(true);
        refresh();
    }
    void clearWindowLayer(){
        if(!temporaryLayer)return;
        temporaryLayer=false;
        const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style&~LONG_PTR(WS_EX_LAYERED));
    }
    void finishWindow(){
        windowFade.finish();
        if(target==WindowTarget::Closed){DestroyWindow(hwnd);return;}
        if(target==WindowTarget::Minimized){
            target=WindowTarget::Visible;
            ShowWindow(hwnd,SW_MINIMIZE);
        }
        clearWindowLayer();retireFrames();refresh();
    }
    void transition(WindowTarget next){
        if(target==WindowTarget::Closed||(!live&&next==WindowTarget::Visible))return;
        if(windowFade.active()&&target==next)return;
        target=next;
        const bool entering=next==WindowTarget::Visible;
        if(!live||locked||screenOff||IsIconic(hwnd)||(!entering&&(!IsWindowVisible(hwnd)||covered))){
            finishWindow();return;
        }
        const BYTE start=windowFade.active()?windowFade.alpha:(entering?0:255);
        if(!temporaryLayer){
            const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
            if(style&WS_EX_LAYERED){finishWindow();return;}
            SetLastError(ERROR_SUCCESS);
            if(!SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style|WS_EX_LAYERED)&&GetLastError()!=ERROR_SUCCESS){
                finishWindow();return;
            }
            temporaryLayer=true;
        }
        if(!SetLayeredWindowAttributes(hwnd,0,start,LWA_ALPHA)||!requestFrames()){
            finishWindow();return;
        }
        windowFade.start(start,entering?255:0,entering?220:170,GetTickCount64());
    }
    void animationFrame(ULONGLONG now){
        if(windowFade.active()){
            windowFade.advance(now);
            if(!SetLayeredWindowAttributes(hwnd,0,windowFade.alpha,LWA_ALPHA)||!windowFade.active()){
                bool closing=target==WindowTarget::Closed;
                finishWindow();
                if(closing)return;
            }
        }
        if(creditFade.active()){
            creditFade.advance(now);
            if(!creditFade.active()||hidden||IsIconic(hwnd)||covered||screenOff||locked){
                finishCredit(creditFade.to!=0);
            }else if(surface.hasPatch()){
                InvalidateRect(hwnd,&surface.patchBounds(),FALSE);
            }
        }
        retireFrames();
    }
    void openProject(){
#ifdef SCOPE_VERIFY
        if(testing){++testOpens;testTarget=ProjectUrl;return;}
#endif
        if((INT_PTR)ShellExecuteW(hwnd,L"open",ProjectUrl,nullptr,nullptr,SW_SHOWNORMAL)<=32){
            finishCredit(false);
            notify(L"未能打开项目网址，请检查 Windows 默认浏览器设置");
        }
    }
    void select(Page page) {
        v.focusDisk=v.focusThread=-1;
        v.page=page;v.scroll=0;wheel=0;
        mode();refresh();
    }
    void scroll(int count) {
        v.scroll=std::clamp(v.scroll+count,0,v.scrollLimit(data));refresh();
    }
    void recordPosition() {
        if(IsIconic(hwnd))return;
        RECT r{};GetWindowRect(hwnd,&r);
        opt.x=r.left;opt.y=r.top;
        opt.hasPosition=true;opt.dirty=true;
    }
    void position(int corner=-1,HMONITOR monitor=nullptr,bool initial=false) {
        RECT r{};GetWindowRect(hwnd,&r);
        if(!monitor) {
            if(initial) {
                POINT pt{opt.x+Widths[opt.scale]/2,opt.y+int(Widths[opt.scale]*.28)};
                monitor=opt.hasPosition?MonitorFromPoint(pt,MONITOR_DEFAULTTOPRIMARY):
                                        MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
            }
            else monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        }
        auto wr=workArea(monitor);
        const int aw=wr.right-wr.left,ah=wr.bottom-wr.top;
        double k=Widths[opt.scale]/1120.;
        double baseW=1120.,baseH=620.;
        k=min(k,min(aw/baseW,ah/baseH));
        int w=int(lround(k*baseW)),h=int(lround(k*baseH));
        int left=initial?opt.x:r.right-w,top=initial?opt.y:r.top;
        if(initial&&!opt.hasPosition)corner=1;
        if(corner>=0){left=(corner&1)?wr.right-w:wr.left;top=(corner&2)?wr.bottom-h:wr.top;}
        left=std::clamp(left,int(wr.left),int(wr.right)-w);
        top=std::clamp(top,int(wr.top),int(wr.bottom)-h);
        SetWindowPos(hwnd,v.top?HWND_TOPMOST:HWND_NOTOPMOST,left,top,w,h,SWP_NOACTIVATE);
        if(!initial)recordPosition();
        refresh();
    }
    void shiftScreen(){
        vector<HMONITOR> screens;
        EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR h,HDC,LPRECT,LPARAM p)->BOOL{
            reinterpret_cast<vector<HMONITOR>*>(p)->push_back(h);return TRUE;
        },LPARAM(&screens));
        auto current=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        if(screens.size()<2){notify(L"当前只有一个可用屏幕");return;}
        auto it=std::find(screens.begin(),screens.end(),current);
        auto next=it==screens.end()||++it==screens.end()?screens.front():*it;
        position(1,next);
    }
    void toggleBridge(){
        if(output.active()) {output.stop();v.bridge=false;notify(L"已停止向 AIDA64 增强模板输出");}
        else if(!testing) {
            const wchar_t* info=L"只看当前监控窗口，请选“否”。这不影响图表、刷新速度或显卡采样。\n\n"
                                 L"只有在 AIDA64 中导入了 CornerScope-Plus.spzip，才需要把显卡数据传给该模板。"
                                 L"启用后会更新 AIDA64 的 DW1–DW9、Str1–Str10 导入值，最小化后也会继续采集。\n\n"
                                 L"已占用的导入项不会被覆盖。正常退出时回收本次写入的值。是否启用输出？";
            if(MessageBoxW(hwnd,info,L"向 AIDA64 增强模板输出显卡数据",MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION)!=IDYES)return;
            if(output.start()){v.bridge=true;notify(L"已向 AIDA64 增强模板输出，可最小化本窗口");}
            else notify(L"无法使用导入槽。请检查 AIDA64 的自定义值是否已被占用。");
        }
        mode();
    }
    void action(int id) {
        if(id>=PickDisk&&id<PickDisk+3){
            select(Page::Disk);v.focusDisk=id-PickDisk;return;
        }
        if(id>=FocusThread&&id<FocusThread+64){
            select(Page::Cpu);v.focusThread=id-FocusThread;return;
        }
        if(id>=FocusModule&&id<FocusModule+CountGrid){
            int module=id-FocusModule;
            select(Page::Gpu);v.gpuGrid=false;
            auto it=std::find(v.slots.begin(),v.slots.end(),module);
            if(it!=v.slots.end())std::iter_swap(it,v.slots.begin());
            else v.slots[0]=module;
            return;
        }
        if(id>=PickSlot&&id<PickSlot+4){chooseGpu(id-PickSlot);return;}
        if(id>=ChooseModule&&id<ChooseModule+4*ModuleCount) {
            int slot=(id-ChooseModule)/ModuleCount,metric=(id-ChooseModule)%ModuleCount;
            auto it=std::find(v.slots.begin(),v.slots.end(),metric);
            if(it!=v.slots.end())std::iter_swap(it,v.slots.begin()+slot);
            else v.slots[slot]=metric;
            opt.dirty=true;refresh();return;
        }
        if(id>=ProfileBase&&id<ProfileBase+int(std::size(ProfileLabels))){
            v.profile=SensorMode(id-ProfileBase);v.pmAllowed=false;v.pmUntil=0;
            opt.dirty=true;mode();refresh();return;
        }
        if(id>=FirstPage&&id<FirstPage+Pages){select(Page(id-FirstPage));return;}
        if(id>=ScaleBase&&id<ScaleBase+6){opt.scale=id-ScaleBase;opt.dirty=true;position();return;}
        if(id>=CornerBase&&id<CornerBase+4){position(id-CornerBase);return;}
        if(id>=TimeBase&&id<TimeBase+3){v.span=Spans[id-TimeBase];opt.dirty=true;refresh();return;}
        if(id>=RateBase&&id<RateBase+int(std::size(IntervalsMs))){v.intervalMs=IntervalsMs[id-RateBase];opt.dirty=true;mode();refresh();return;}
        switch(id) {
        case Period:case Menu:case ChooseRate:case ChooseProfile:menu(id);return;
        case ToggleGpuGrid:v.gpuGrid=!v.gpuGrid;opt.dirty=true;break;
        case ToggleCpuLabels:v.cpuLabels=!v.cpuLabels;opt.dirty=true;break;
        case KeepSampling:
            v.background=!v.background;opt.dirty=true;mode();
            notify(v.background?L"最小化后继续记录，锁屏或关屏仍暂停":L"最小化后暂停常规采集");return;
        case KeepCovered:
            v.keepCovered=!v.keepCovered;opt.dirty=true;mode();
            notify(v.keepCovered?L"被遮挡时保留历史，停止绘图":L"完全遮挡后暂停常规采集");return;
        case Pin:
            v.top=!v.top;opt.dirty=true;
            SetWindowPos(hwnd,v.top?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);break;
        case Minimize:transition(WindowTarget::Minimized);return;
        case ProjectLink:openProject();return;
        case CreditBody:return;
        case Close:PostMessageW(hwnd,WM_CLOSE,0,0);return;
        case NextScreen:shiftScreen();break;
        case PM:
            v.pmAllowed=!v.pmAllowed;
            v.pmUntil=v.pmAllowed?GetTickCount64()+ULONGLONG(v.span)*1000:0;
            mode();
            notify(v.pmAllowed?fmt(L"加长采样 %d 秒，结束后恢复%s",v.span,ProfileLabels[int(v.profile)]):
                    wstring(L"已恢复")+ProfileLabels[int(v.profile)]);break;
        case Bridge:toggleBridge();break;
        case SortCommit:case SortRam:v.byCommit=id==SortCommit;v.scroll=0;break;
        case ScrollDown:scroll(5);break;
        case ScrollUp:scroll(-5);break;
        case Sensor:
            MessageBoxW(hwnd,L"面板只读 AIDA64_SensorValues。若温度为横线，请在 AIDA64 的“文件 → 设置 → 硬件监视 → 外部程序”中"
                         L"启用共享内存，勾选 CPU、DIMM2、DIMM4、显卡与各硬盘温度。\n\n"
                         L"轻量常开用 NVML GPM 补充 SM、Tensor、FP32 等 19 项，零额外硬件采样功耗。"
                         L"全项常开另建持久 CUPTI 会话，仅启停读取而不反复重配硬件，以补全 FMA、RT、着色器和 DRAM 6 项；"
                         L"开启期间驱动会关闭部分显卡时钟门控并增加板卡功耗，最小化、切轻量或退出即释放。"
                         L"若驱动限制访问，可退出后右击程序以管理员身份运行。",L"数据来源",MB_OK|MB_ICONINFORMATION);break;
        case About:credit();return;
        case Help: {
            auto path=std::filesystem::path(exePath()).parent_path()/L"使用说明.md";
            if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES) {
                if((INT_PTR)ShellExecuteW(hwnd,L"open",L"notepad.exe",(L"\""+path.wstring()+L"\"").c_str(),nullptr,SW_SHOWNORMAL)>32)return;
            }
            MessageBoxW(hwnd,L"点击左栏或按 1–6 切换页面。拖动空白处移动，右键打开菜单。"
                         L"内存页可滚动浏览各应用，点击表头切换排序。",L"CornerScope",MB_OK);break;
        }
        }
        refresh();
    }
    void popup(HMENU root){
        POINT p{};GetCursorPos(&p);
        UINT cmd=TrackPopupMenuEx(root,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_RIGHTALIGN,p.x,p.y,hwnd,nullptr);
        DestroyMenu(root);if(cmd)action(int(cmd));
    }
    void chooseGpu(int slot) {
        HMENU root=CreatePopupMenu();
        for(int i=0;i<ModuleCount;i++){
            if(i&&i%5==0)AppendMenuW(root,MF_SEPARATOR,0,nullptr);
            AppendMenuW(root,MF_STRING|(v.slots[slot]==i?MF_CHECKED:0),
                        ChooseModule+slot*ModuleCount+i,ModuleNames[i]);
        }
        popup(root);
    }
    void menu(int which) {
        auto root=CreatePopupMenu();
        auto item=[](HMENU m,int id,const wstring& name,bool check=false) {
            AppendMenuW(m,MF_STRING|(check?MF_CHECKED:0),id,name.c_str());
        };
        auto sub=[](HMENU parent,HMENU child,const wchar_t* label){AppendMenuW(parent,MF_POPUP,UINT_PTR(child),label);};
        auto fill=[&](HMENU dest,int section){
            if(section==Period){
                for(int i=0;i<3;i++)item(dest,TimeBase+i,fmt(L"%d 秒",Spans[i]),v.span==Spans[i]);
            } else if(section==ChooseRate){
                for(int i=0;i<int(std::size(IntervalsMs));i++)
                    item(dest,RateBase+i,L"每 "+intervalText(IntervalsMs[i]),v.intervalMs==IntervalsMs[i]);
            } else {
                item(dest,ProfileBase+2,L"全项常开    25 项随刷新更新（持续启用 CUPTI，额外功耗较高）",!v.pmAllowed&&v.profile==SensorMode::Full);
                item(dest,ProfileBase+3,L"全项分时    6 项每 "+intervalText(detailPeriodMs(SensorMode::Paced,v.intervalMs))+L"读取",!v.pmAllowed&&v.profile==SensorMode::Paced);
                item(dest,ProfileBase+1,L"轻量常开    19 项 GPM 与系统指标（低功耗无卡顿）",!v.pmAllowed&&v.profile==SensorMode::Gpm);
                item(dest,ProfileBase,L"系统监控    不加载 NVIDIA 采集库",!v.pmAllowed&&v.profile==SensorMode::Windows);
                AppendMenuW(dest,MF_SEPARATOR,0,nullptr);
                item(dest,PM,v.pmAllowed?L"结束加长采样":fmt(L"加长采样 %d 秒    52 ms 采样窗",v.span),v.pmAllowed);
            }
        };
        if(which!=Menu){fill(root,which);popup(root);return;}
        auto scale=CreatePopupMenu(),corners=CreatePopupMenu();
        for(int i=0;i<6;i++)item(scale,ScaleBase+i,Sizes[i],opt.scale==i);
        for(int i=0;i<4;i++)item(corners,CornerBase+i,Corners[i]);
        item(corners,NextScreen,L"移到下一块屏幕");
        item(root,Pin,L"保持置顶\tP",v.top);
        item(root,ToggleGpuGrid,L"显卡页显示全部 25 项",v.gpuGrid);
        item(root,ToggleCpuLabels,L"显示各逻辑处理器的百分比",v.cpuLabels);
        sub(root,scale,L"面板尺寸");sub(root,corners,L"贴靠桌角");
        auto duration=CreatePopupMenu(),rate=CreatePopupMenu(),profile=CreatePopupMenu();
        fill(duration,Period);fill(rate,ChooseRate);fill(profile,ChooseProfile);
        sub(root,duration,fmt(L"历史时长    %d 秒",v.span).c_str());
        sub(root,rate,(L"刷新间隔    "+intervalText(v.intervalMs)).c_str());
        auto current=wstring(L"显卡采样    ")+(v.pmAllowed?L"加长采样":ProfileLabels[int(v.profile)]);
        sub(root,profile,current.c_str());
        item(root,KeepCovered,L"被遮挡时继续记录",v.keepCovered);
        item(root,KeepSampling,L"最小化后继续记录",v.background);
        AppendMenuW(root,MF_SEPARATOR,0,nullptr);
        item(root,Bridge,v.bridge?L"停止向 AIDA64 增强模板输出":L"向 AIDA64 增强模板输出…",v.bridge);
        item(root,Sensor,L"数据来源");item(root,Help,L"使用说明\tF1");
        item(root,About,L"作者署名    AAL");
        AppendMenuW(root,MF_SEPARATOR,0,nullptr);item(root,Close,L"退出\tAlt + F4");
        popup(root);
    }
    void point(LPARAM l) {
        RECT r{};GetClientRect(hwnd,&r);
        v.mx=GET_X_LPARAM(l)*1120.f/max(1L,r.right);
        v.my=GET_Y_LPARAM(l)*620.f/max(1L,r.bottom);
    }
    void paint() {
        PAINTSTRUCT ps{};auto dc=BeginPaint(hwnd,&ps);RECT r{};GetClientRect(hwnd,&r);
        if(r.right>0&&r.bottom>0&&!IsIconic(hwnd)&&!covered&&!hidden&&!locked&&!screenOff) {
            if(pendingCredit){
                pendingCredit=false;
                // On launch the window's opacity already fades the credit.
                if(!windowFade.active())fadeCredit(true);
            }
            if(redraw||r.right!=surface.width||r.bottom!=surface.height) {
                surface.begin(r.right,r.bottom);
                render(surface,data,v);redraw=!surface.end();
            }
            if(v.blendingCredit)surface.blendPatch(creditFade.alpha);
            surface.blit(dc);
            if(v.attribution&&!creditTimer&&!holdCredit&&(!creditFade.active()||creditFade.to))
                creditTimer=SetTimer(hwnd,4,5000,nullptr)!=0;
        }
        EndPaint(hwnd,&ps);
    }
    LRESULT proc(UINT msg,WPARAM w,LPARAM l) {
        switch(msg) {
            case WM_ERASEBKGND:return 1;
            case ShowAttribution:credit();return 0;
            case WM_PAINT:paint();return 0;
            case WM_SHOWWINDOW:
                if(live){hidden=w==FALSE;visibility();mode();refresh();}
                break;
            case WM_SYSCOMMAND:
                if((w&0xfff0)==SC_MINIMIZE&&!IsIconic(hwnd)&&live){
                    transition(WindowTarget::Minimized);return 0;
                }
                break;
            case WM_SIZE:
                if(live){
                    const bool restored=wasMinimized&&w!=SIZE_MINIMIZED;
                    wasMinimized=w==SIZE_MINIMIZED;
                    if(restored)transition(WindowTarget::Visible);
                    visibility();
                }
                mode();refresh();return 0;
            case WM_ACTIVATE:if(LOWORD(w)!=WA_INACTIVE&&live){visibility();mode();refresh();}break;
            case WM_WTSSESSION_CHANGE:
                if(w==WTS_SESSION_LOCK||w==WTS_SESSION_UNLOCK){locked=w==WTS_SESSION_LOCK;visibility();mode();refresh();}
                return 0;
            case WM_POWERBROADCAST:
                if(w==PBT_POWERSETTINGCHANGE&&l) {
                    auto p=(const POWERBROADCAST_SETTING*)l;
                    if(IsEqualGUID(p->PowerSetting,GUID_CONSOLE_DISPLAY_STATE)&&p->DataLength>=4){
                        screenOff=p->Data[0]==0;visibility();mode();refresh();
                    }
                } else if(w==PBT_APMSUSPEND||w==PBT_APMRESUMEAUTOMATIC){
                    screenOff=w==PBT_APMSUSPEND;visibility();mode();refresh();
                }
                return TRUE;
            case WM_DISPLAYCHANGE:if(!IsIconic(hwnd))position();return 0;
            case WM_DPICHANGED:if(!IsIconic(hwnd))position();return 0;
            case WM_SETTINGCHANGE:if(w==SPI_SETWORKAREA&&!IsIconic(hwnd))position();return 0;
            case WM_EXITSIZEMOVE:recordPosition();return 0;
            case WM_MOVING: {
                auto r=(RECT*)l;auto wr=workArea(MonitorFromRect(r,MONITOR_DEFAULTTONEAREST));
                int dx=abs(r->left-wr.left)<=12?wr.left-r->left:abs(r->right-wr.right)<=12?wr.right-r->right:0;
                int dy=abs(r->top-wr.top)<=12?wr.top-r->top:abs(r->bottom-wr.bottom)<=12?wr.bottom-r->bottom:0;
                OffsetRect(r,dx,dy);return TRUE;
            }
            case WM_KEYDOWN:
                if(w>='1'&&w<='6')select(Page(w-'1'));
                else if(w==VK_LEFT||w==VK_RIGHT||w==VK_TAB) {
                    int change=w==VK_LEFT||(w==VK_TAB&&GetKeyState(VK_SHIFT)<0)?-1:1;
                    select(Page((int(v.page)+change+Pages)%Pages));
                } else if(w=='P')action(Pin);
                else if(w==VK_F1)action(Help);
                else if(w==VK_ESCAPE)select(Page::Home);
                else if(w==VK_DOWN||w==VK_UP)scroll(w==VK_DOWN?1:-1);
                else if(w==VK_NEXT||w==VK_PRIOR)scroll(w==VK_NEXT?5:-5);
                else if(w==VK_HOME||w==VK_END)scroll(w==VK_HOME?-100000:100000);
                return 0;
            case WM_MOUSEWHEEL: {
                if(v.attribution&&CreditBounds.has(v.mx,v.my))return 0;
                wheel+=GET_WHEEL_DELTA_WPARAM(w);
                int units=wheel/WHEEL_DELTA;wheel%=WHEEL_DELTA;
                if(!units)return 0;
                if(GET_KEYSTATE_WPARAM(w)&MK_CONTROL)action(ScaleBase+std::clamp(opt.scale+units,0,5));
                else if(v.scrollLimit(data)>0)scroll(-units*(v.page==Page::Ram?3:1));
                else select(Page((int(v.page)-units%Pages+Pages)%Pages));
                return 0;
            }
            case WM_MOUSEMOVE: {
                point(l);
                if(!tracking){TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,hwnd,0};TrackMouseEvent(&t);tracking=true;}
                const int hit=v.hit(v.mx,v.my);
                SetCursor(LoadCursorW(nullptr,hit!=None&&hit!=CreditBody?IDC_HAND:IDC_ARROW));
                if(hit==ProjectLink&&creditFade.active()&&!creditFade.to)credit();
                resumeExpiry();
                if(!mouseTimer){SetTimer(hwnd,2,65,nullptr);mouseTimer=true;}
                return 0;
            }
            case WM_TIMER:
                if(w==2){KillTimer(hwnd,2);mouseTimer=false;refresh();}
                if(w==3)visibility();
                if(w==4&&v.attribution){
                    stopCreditTimer();
                    if(pointingAtLink()||down==ProjectLink)holdCredit=true;
                    else fadeCredit(false);
                }
                if(w==5&&frameTimer)animationFrame(GetTickCount64());
                return 0;
            case WM_MOUSELEAVE:tracking=false;v.mx=v.my=-1;resumeExpiry();refresh();return 0;
            case WM_LBUTTONDOWN: {
                point(l);down=v.hit(v.mx,v.my);
                if(down==CreditBody){down=None;return 0;}
                if(down==ProjectLink&&creditFade.active()&&!creditFade.to)credit();
                if(down==None){
                    POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(hwnd,&point);
                    ReleaseCapture();SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));return 0;
                }
                if(down)SetCapture(hwnd);
                return 0;
            }
            case WM_CAPTURECHANGED:down=None;resumeExpiry();return 0;
            case WM_LBUTTONUP: {
                point(l);int which=down;down=None;
                if(GetCapture()==hwnd)ReleaseCapture();
                if(which&&which==v.hit(v.mx,v.my))action(which);
                resumeExpiry();
                return 0;
            }
            case WM_NCLBUTTONDBLCLK:if(w==HTCAPTION)return 0;break;
            case WM_CONTEXTMENU:menu(Menu);return 0;
            case NewSample:
                if(!feed.pull(data))return 0;
                if(live){visibility();mode();}
                if(v.bridge&&!data.series.empty()&&!output.send(data.series.back())){
                    v.bridge=false;mode();notify(L"导入值变化或已被占用，已停止输出");
                }
                if(GetTickCount64()>bannerUntil)v.banner.clear();
                v.scroll=std::clamp(v.scroll,0,v.scrollLimit(data));
                refresh();return 0;
            case SamplingFailed:
                if(!testing)MessageBoxW(hwnd,L"未能继续采集硬件数据。请关闭并重新启动。",L"CornerScope",MB_OK|MB_ICONWARNING);
                PostMessageW(hwnd,WM_CLOSE,0,0);return 0;
            case WM_CLOSE:transition(WindowTarget::Closed);return 0;
            case WM_ENDSESSION:if(w){output.stop();opt.write(v);}return 0;
            case WM_DESTROY:
                stopCreditTimer();
                if(frameTimer){KillTimer(hwnd,5);frameTimer=false;}
                if(powerWatch)UnregisterPowerSettingNotification(powerWatch);
                if(live)WTSUnRegisterSessionNotification(hwnd);
                SetEvent(feed.quit);output.stop();opt.write(v);PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(hwnd,msg,w,l);
    }
    static LRESULT CALLBACK handler(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto app=(App*)GetWindowLongPtrW(w,GWLP_USERDATA);
        if(msg==WM_NCCREATE){
            app=(App*)((CREATESTRUCTW*)lp)->lpCreateParams;app->hwnd=w;
            SetWindowLongPtrW(w,GWLP_USERDATA,(LONG_PTR)app);
        }
        if(!app)return DefWindowProcW(w,msg,wp,lp);
        try {return app->proc(msg,wp,lp);}
        catch(...){PostMessageW(w,WM_CLOSE,0,0);return 0;}
    }
    bool create(HINSTANCE instance) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc=handler;wc.hInstance=instance;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));wc.hIconSm=wc.hIcon;
        wc.lpszClassName=ClassName;wc.style=CS_DBLCLKS;
        if(!RegisterClassExW(&wc))return false;
        if(!CreateWindowExW(WS_EX_APPWINDOW,ClassName,L"CornerScope · 桌面性能监控",
             WS_POPUP|WS_MINIMIZEBOX|WS_SYSMENU,0,0,1120,620,nullptr,nullptr,instance,this))return false;
        const DWORD corner=2;DwmSetWindowAttribute(hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
        BOOL dark=FALSE;DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        position(-1,nullptr,true);return true;
    }
    int launch() {
        MSG m{};
        live=true;
        powerWatch=RegisterPowerSettingNotification(hwnd,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
        WTSRegisterSessionNotification(hwnd,NOTIFY_FOR_THIS_SESSION);
        credit();transition(WindowTarget::Visible);ShowWindow(hwnd,SW_SHOWNOACTIVATE);UpdateWindow(hwnd);
        visibility();mode();feed.start(hwnd);
        while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}
        return int(m.wParam);
    }
};
#ifdef SCOPE_VERIFY
#include "verify.inl"
#endif
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE power{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION};
    SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&power,sizeof(power));
    int argc=0;LPWSTR* args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(args&&argc==3&&!wcscmp(args[1],L"--pm")) {
        auto h=(HANDLE)_wcstoui64(args[2],nullptr,10);
        LocalFree(args);return PmWorker::run(h);
    }
    int result=1;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try {
#ifdef SCOPE_VERIFY
        if(argc>=3) {
            App app(true);
            auto level=argc>=4?SensorMode(std::clamp(_wtoi(args[3]),0,int(SensorMode::Paced))):SensorMode::Full;
            if(app.create(instance))result=verify(app,args[1],std::clamp(_wtoi(args[2]),3,900),level);
        }
#else
        HANDLE marker=CreateMutexW(nullptr,FALSE,L"Local\\CornerScope.Desktop.Public");
        if(marker&&GetLastError()==ERROR_ALREADY_EXISTS) {
            HWND previous=FindWindowW(ClassName,nullptr);
            if(previous){PostMessageW(previous,ShowAttribution,0,0);ShowWindow(previous,SW_RESTORE);SetForegroundWindow(previous);}
            result=0;
        } else {
            App app;
            if(app.create(instance))result=app.launch();
            else MessageBoxW(nullptr,L"未能创建桌角窗口。",L"CornerScope",MB_OK|MB_ICONERROR);
        }
        if(marker)CloseHandle(marker);
#endif
    } catch(...) {
#ifndef SCOPE_VERIFY
        MessageBoxW(nullptr,L"初始化失败。请检查 Windows 的图形和字体组件。",L"CornerScope",MB_OK|MB_ICONERROR);
#endif
        result=2;
    }
    if(args)LocalFree(args);CoUninitialize();return result;
}
