// 只编入验证程序。使用独立的隐藏窗口、临时注册表键和新建的输出目录。
int verify(App& app,const wstring& dir,int seconds,SensorMode profile) {
    if(!std::filesystem::create_directories(dir))return 10;
    FILE* report=nullptr;
    if(_wfopen_s(&report,(dir+L"\\check.txt").c_str(),L"wb")||!report)return 11;
    int failed=0;
    auto test=[&](bool ok,const char* key) {
        fprintf(report,"%s %s\n",ok?"OK":"FAIL",key);fflush(report);if(!ok)failed++;
    };
    auto pump=[]() {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&m);DispatchMessageW(&m);
        }
    };
    auto click=[&](float x,float y) {
        RECT r{};GetClientRect(app.hwnd,&r);
        auto pt=MAKELPARAM(int(x*r.right/1120.f),int(y*r.bottom/620.f));
        SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,pt);
        SendMessageW(app.hwnd,WM_LBUTTONUP,0,pt);
        app.v.mx=app.v.my=-1;
    };
    auto draw=[&](int width,const wchar_t* name) {
        auto& c=app.surface;
        int h=int(lround(width*620./1120.));
        c.begin(width,h);
        render(c,app.data,app.v);
        if(!c.end())test(false,"DIB draw");
        if(name) {
            auto dest=dir+L"\\"+name+L".png";
            test(c.save(dest),utf8(name).c_str());
            for(auto& label:c.clipped)fprintf(report,"ellipsis %s\n",utf8(label).c_str());
            test(c.clipped.empty(),"labels fit");
        }
    };
    // 同一消息被系统菜单或窗口拖动延迟时，保留窗口长度内的全部数据且只发一次通知。
    {
        Feed f;f.window=app.hwnd;Display batch;
        for(unsigned i=1;i<=390;i++){
            Sample s;s.ms=500*i;
            auto p=std::make_unique<Feed::Packet>();p->processes=i;
            f.publish(std::move(p),std::move(s));
        }
        MSG msg{};int messages=0;
        while(PeekMessageW(&msg,app.hwnd,NewSample,NewSample,PM_REMOVE))++messages;
        test(messages==1&&f.pull(batch)&&batch.processes==390,"single notification for a backlog");
        test(batch.series.size()==Feed::HistoryLimit&&batch.series.back().ms==195000&&
             batch.series.front().ms==500*(391-Feed::HistoryLimit),"bounded history");
        bool ordered=true;
        for(size_t i=1;i<batch.series.size();++i)ordered&=batch.series[i].ms==batch.series[i-1].ms+500;
        test(ordered&&batch.series.back().ms-batch.series.front().ms>120000,"complete two-minute history");
        test(!f.pull(batch),"empty notifications do not duplicate a sample");
    }
    {
        auto dest=dir+L"\\settings.ini";
        Options opts(false);opts.file=dest;opts.save=true;View v;
        WritePrivateProfileStringW(L"Display",L"Interval",L"2",dest.c_str());
        WritePrivateProfileStringW(L"Display",L"Seconds",L"60",dest.c_str());
        WritePrivateProfileStringW(L"Display",L"X",L"2450",dest.c_str());
        opts.load(v);
        test(v.intervalMs==500&&v.span==30&&opts.x==2450,"migrate legacy defaults");
        WritePrivateProfileStringW(L"Display",L"Interval",L"5",dest.c_str());
        WritePrivateProfileStringW(L"Display",L"Seconds",L"120",dest.c_str());
        opts.load(v);
        test(v.intervalMs==5000&&v.span==120,"preserve customized interval");
        v.intervalMs=2000;v.span=60;v.profile=SensorMode::Paced;v.keepCovered=false;v.background=true;
        opts.dirty=true;opts.write(v);
        View saved;opts.load(saved);
        test(saved.intervalMs==2000&&saved.span==60&&saved.profile==v.profile&&!saved.keepCovered&&saved.background,
             "current settings round trip");
    }
    // 直接检查 Windows 位图的填充列。模拟非整秒的计数器时间戳和 4 秒分时读数。
    {
        Display grid;View v;v.cpuLabels=false;
        grid.hw.threads=32;grid.hw.disk.resize(3);grid.hw.vramTotal=grid.hw.sharedLimit=100;
        auto add=[&](int i){
            Sample t;t.ms=1000000ull+500*i+(i%3)*7;t.intervalMs=500;t.cpu=37;t.ghz=4.5;
            t.thread.fill(37);t.ram.total=100;t.ram.used=t.ram.pct=44;
            t.up=t.down=30;t.aida=true;
            for(auto& disk:t.disk)disk.active=42;
            auto& g=t.gpu;
            g.load=g.graphics=g.copy=g.shared=g.memory=41;
            g.enc.fill(41);g.dec.fill(41);g.unit.fill(41);g.gpm.fill(41);
            g.hasGpm=g.collecting=true;g.gpmAt=t.ms-175;
            g.detailMs=4000;g.detailAt=1000000ull+500*(i/8*8)-183;
            grid.series.emplace_back(std::move(t));
            if(grid.series.size()>Feed::HistoryLimit)grid.series.pop_front();
        };
        for(int i=0;i<260;i++)add(i);
        auto& c=app.surface;
        auto raster=[&](int width){
            c.begin(width,int(lround(width*620./1120.)));render(c,grid,v);c.end();
        };
        auto holes=[&](Rect r){
            int left=int(lroundf(r.x*c.width/1120.f))+1;
            int right=int(lroundf(r.right()*c.width/1120.f))-2;
            int y=int(lroundf(r.bottom()*c.height/620.f))-3;
            int missing=0;
            for(int x=left;x<=right;x++){
                Color color=c.pixels()[size_t(y)*c.width+x]&0xffffff;
                if(color==0xffffff||color==0xe8ebee)++missing;
            }
            return missing;
        };
        auto area=[](Rect cell,float h=18){cell.y+=h;cell.h-=h;return cell;};
        auto threadArea=[](int k){return Rect{263.f+(k%8)*105.5f,39.f+(k/8)*61.5f,102.5f,58.5f};};
        unsigned n=260;
        for(int span:Spans)for(int w:Widths){
            v.span=span;v.page=Page::Home;int missing=0;
            for(int f=0;f<9;f++){
                add(n++);raster(w);
                for(int k=0;k<7;k++)missing+=holes({17.f,66.f+k*82,58,44});
                for(int k=0;k<32;k++)missing+=holes(threadArea(k));
                for(int k=0;k<CountGrid;k++)missing+=holes(area(homeGpuRect(k)));
            }
            if(missing)fprintf(report,"unfilled width=%d span=%d count=%d\n",w,span,missing);
            test(missing==0,"no blank columns while scrolling all overview graphs");
        }
        v.span=30;v.page=Page::Gpu;v.slots={Dram,Ray,Fma,Compute};raster(1328);
        for(int i=0;i<4;i++)test(holes(area(detailGpuRect(i),23))==0,"slow detail right and left edges");
        v.gpuGrid=true;raster(1328);
        for(int i=0;i<CountGrid;i++)test(holes(area(homeGpuRect(i,true)))==0,"GPU grid remains complete");
        v.page=Page::Home;
        grid.series[grid.series.size()-14].gap=true;raster(1328);
        test(holes(threadArea(0))>0&&holes(area(homeGpuRect(ThreeD)))>0,"never span a real pause");
        grid.series[grid.series.size()-14].gap=false;
        for(size_t i=grid.series.size()-8;i<grid.series.size();i++)grid.series[i].gpu.unit[1]=NA;
        raster(1328);
        test(holes(area(homeGpuRect(Fma)))>5&&holes(area(homeGpuRect(ThreeD)))==0,
             "an unavailable counter does not create a shared gap or a stale tail");
        grid.series.back().gpu.gpmAt=grid.series.back().ms+1;raster(1328);
        test(holes(area(homeGpuRect(Bandwidth)))==0,"counter publication during a system refresh");
    }
    app.action(About);
    test(app.v.attribution,"visible attribution at launch and on demand");
    {
        Fade f;f.start(0,255,200,1000);
        f.advance(1100);test(f.active()&&f.alpha>=127&&f.alpha<=128,"smooth fade midpoint");
        f.advance(1380);test(!f.active()&&f.alpha==255,"late ticks skip to fade endpoint");
        f.start(255,0,180,2000);f.advance(2180);
        test(!f.active()&&!f.alpha,"fade to transparent");
        test(app.v.hit(434,564)==ProjectLink&&app.v.hit(779,589)==ProjectLink,"link covers displayed URL");
        test(app.v.hit(378,552)==CreditBody&&app.v.hit(700,543)==CreditBody,"credit blocks underlying graphs");
        app.v.blendingCredit=true;
        draw(1328,nullptr);
        auto& c=app.surface;
        auto pos=size_t(615)*1328+475;
        auto fg=c.pixels()[pos]&0xffffff;
        c.blendPatch(0);auto bg=c.pixels()[pos]&0xffffff;
        c.blendPatch(128);auto mid=c.pixels()[pos]&0xffffff;
        c.blendPatch(255);
        test(fg!=bg&&mid!=fg&&mid!=bg&&(c.pixels()[pos]&0xffffff)==fg,
             "credit fades from its real background without accumulation");
        c.releasePatch();app.v.blendingCredit=false;
        test(!c.hasPatch(),"no animation buffers retained");
    }
    for(int w:Widths){
        app.action(ScaleBase+int(std::find(std::begin(Widths),std::end(Widths),w)-std::begin(Widths)));
        int opens=app.testOpens;
        auto oldPage=app.v.page;
        click(542,575);
        test(app.testOpens==opens+1&&app.testTarget==ProjectUrl&&app.v.page==oldPage,"URL opens once at each UI scale");
        click(378,552);
        test(app.testOpens==opens+1&&app.v.page==oldPage,"avatar does not click through");
        draw(w,nullptr);
        test(app.surface.clipped.empty(),"attribution fits window");
        const auto& c=app.surface;
        auto color=[&](int x,int y){
            return c.pixels()[size_t(lround(y*c.height/620.))*w+int(lround(x*w/1120.))]&0xffffff;
        };
        const Color bg=0x102940;
        test(color(378,552)!=bg&&color(378,535)!=color(378,569)&&
             color(346,520)==bg&&color(410,584)==bg,"round embedded portrait with intact corners");
        vector<Color> first(c.pixels(),c.pixels()+size_t(w)*c.height);
        draw(w,nullptr);
        test(std::equal(first.begin(),first.end(),c.pixels(),[](Color a,Color b){
            return ((a^b)&0xffffff)==0;
        }),"cached portrait and credit text are pixel stable");
    }
    app.action(ScaleBase+3);
    auto pt=[](int x,int y){return MAKELPARAM(int(lround(x*1328./1120)),int(lround(y*735./620)));};
    const int countBefore=app.testOpens;
    SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,pt(542,575));
    SendMessageW(app.hwnd,WM_TIMER,4,0);
    test(app.v.attribution&&app.holdCredit,"held link does not disappear at timeout");
    SendMessageW(app.hwnd,WM_LBUTTONUP,0,pt(850,560));
    test(app.testOpens==countBefore&&!app.holdCredit,"drag off cancels open and releases hold");
    app.action(About);
    SendMessageW(app.hwnd,WM_MOUSEMOVE,0,pt(545,578));
    SendMessageW(app.hwnd,WM_TIMER,4,0);
    test(app.v.attribution&&app.holdCredit,"hover keeps link available after five seconds");
    SendMessageW(app.hwnd,WM_MOUSELEAVE,0,0);
    test(!app.v.attribution&&!app.holdCredit,"leave allows the delayed dismissal");
    app.action(About);SendMessageW(app.hwnd,WM_TIMER,4,0);
    test(!app.v.attribution,"attribution timeout");
    test(app.v.hit(542,575)!=ProjectLink&&app.v.hit(378,552)!=CreditBody,"no invisible hit targets");
    draw(1120,nullptr);
    test((app.surface.pixels()[552*1120+378]&0xffffff)==Bg,"attribution leaves no residual image");
    test(app.v.hit(450,17)==None,"no upper toolbar");
    test(app.v.hit(1055,17)==Minimize&&app.v.hit(1094,17)==Close,"two caption buttons");
    for(int i=0;i<7;i++){
        auto a=sideRect(i);click(a.x+40,a.y+20);
        Page target[]={Page::Cpu,Page::Ram,Page::Disk,Page::Disk,Page::Disk,Page::Net,Page::Gpu};
        test(app.v.page==target[i]&&(i<2||i>4||app.v.focusDisk==i-2),"seven sidebar links");
        click(45,20);test(app.v.page==Page::Home,"return by sidebar overview");
    }
    for(int i=0;i<CountGrid;i++){
        app.select(Page::Home);Rect a=homeGpuRect(i);
        click(a.x+15,a.y+25);
        test(app.v.page==Page::Gpu&&!app.v.gpuGrid&&app.v.slots[0]==i,"overview opens correct GPU graph");
        test(app.v.hit(270,53)==PickSlot,"select GPU graph dropdown");
    }
    app.v.slots={ThreeD,CopyBusy,MaxEncode,MaxDecode};
    app.action(ChooseModule+ModuleCount+Tensor);test(app.v.slots[1]==Tensor,"switch single GPU graph");
    app.action(ChooseModule+ModuleCount+CopyBusy);
    app.action(ToggleGpuGrid);test(app.v.gpuGrid,"open all GPU graphs");
    app.action(ToggleGpuGrid);test(!app.v.gpuGrid,"back to four GPU graphs");
    app.select(Page::Home);click(1086,270);test(app.v.focusThread==31&&app.v.page==Page::Cpu,"last thread");
    app.action(ToggleCpuLabels);test(!app.v.cpuLabels,"plain processor graphs");app.action(ToggleCpuLabels);
    for(int i=0;i<6;i++) {
        SendMessageW(app.hwnd,WM_KEYDOWN,'1'+i,0);
        test(app.v.page==Page(i),"keyboard navigation");
    }
    auto wBefore=app.surface.width;
    SendMessageW(app.hwnd,WM_KEYDOWN,VK_SPACE,0);
    test(app.surface.width==wBefore&&app.v.page==Page::Disk,"space leaves view unchanged");
    app.action(Pin);test(app.v.top,"pin");app.action(Pin);test(!app.v.top,"unpin");
    for(int i=0;i<6;i++){app.action(ScaleBase+i);test(app.opt.scale==i,"scale");}
    app.action(ScaleBase+3);
    for(int i=0;i<3;i++){app.action(TimeBase+i);test(app.v.span==Spans[i],"time range");}
    app.action(TimeBase);
    app.action(CornerBase+1);
    RECT wr=workArea(MonitorFromWindow(app.hwnd,MONITOR_DEFAULTTOPRIMARY)),pos{};GetWindowRect(app.hwnd,&pos);
    fprintf(report,"work area %ld,%ld to %ld,%ld, panel %ld,%ld to %ld,%ld\n",wr.left,wr.top,wr.right,wr.bottom,pos.left,pos.top,pos.right,pos.bottom);
    test(pos.right==wr.right&&pos.top==wr.top,"top-right placement");
    test(View{}.span==30&&app.v.intervalMs==500&&app.v.keepCovered,"500 ms and 30 s continuous defaults");
    for(int i=0;i<int(std::size(IntervalsMs));i++){
        app.action(RateBase+i);
        test(app.v.intervalMs==IntervalsMs[i]&&app.feed.intervalMs==IntervalsMs[i],"refresh interval");
        test(detailPeriodMs(SensorMode::Full,app.v.intervalMs)==IntervalsMs[i],"synchronous graphics metrics");
        test(detailPeriodMs(SensorMode::Paced,app.v.intervalMs)==max(4000,IntervalsMs[i]),"optional sparse graphics metrics");
    }
    app.action(RateBase);
    app.select(Page::Gpu);
    test(!app.v.pmAllowed&&app.feed.profile==SensorMode::Full,"persistent full mode by default");
    app.action(PM);test(app.v.pmAllowed&&app.feed.counters&&app.v.pmUntil,"manual high rate sampling");
    app.v.pmUntil=GetTickCount64()-1;app.mode();test(!app.v.pmAllowed&&!app.feed.counters,"auto stop at timeout");
    test(app.feed.profile==SensorMode::Full,"persistent mode after timed sample");
    test(app.v.hit(666,15)==None&&app.v.hit(785,16)==None,"header draggable");
    for(int i=0;i<int(std::size(ProfileLabels));i++){app.action(ProfileBase+i);test(app.feed.profile.load()==SensorMode(i),"select profile");}
    app.action(ProfileBase+int(profile));
    app.select(Page::Ram);
    const bool deep=profile>=SensorMode::Full;
    app.v.banner.clear();
    test(app.feed.profile.load()==profile,"retain profile across pages");
    app.feed.start(app.hwnd);
    auto start=GetTickCount64();ULONGLONG last=0;
    size_t count=0,validPM=0,validFast=0,uniqueSlow=0;ULONGLONG lastSlow=0;
    size_t wanted=1+(seconds*1000+app.v.intervalMs-1)/app.v.intervalMs;
    double maxEngine[5]{},peakPm[PmCount]{};
    while(GetTickCount64()-start<ULONGLONG(seconds+8)*1000) {
        MsgWaitForMultipleObjects(0,nullptr,FALSE,200,QS_ALLINPUT);pump();
        if(app.data.series.empty()||app.data.series.back().ms==last)continue;
        auto& t=app.data.series.back();last=t.ms;
        auto& g=t.gpu;auto& m=t.ram;
        fprintf(report,"%02zu  AIDA=%d CPU=%.2f GHz=%.3f T=%.0f RAM=%.0f/%.0f MB GPU=%.2f VRAM=%.1f MB W=%.1f ENC=%.3f/%.3f/%.3f DEC=%.3f/%.3f PM=%.4f/%.4f/%.4f/%.4f %s\n",
             count,t.aida,t.cpu,t.ghz,t.cpuT,m.used,m.total,g.load,g.memory,g.watts,g.enc[0],g.enc[1],g.enc[2],
             g.dec[0],g.dec[1],g.unit[0],g.unit[1],g.unit[2],g.unit[3],utf8(g.status).c_str());
        fflush(report);
        for(int j=0;j<5;j++)maxEngine[j]=max(maxEngine[j],j<3?g.enc[j]:g.dec[j-3]);
        for(size_t j=0;j<PmCount;j++)peakPm[j]=max(peakPm[j],g.unit[j]);
        if(g.collecting)validPM++;
        if(g.hasGpm)validFast++;
        if(g.detailAt&&g.detailAt!=lastSlow){lastSlow=g.detailAt;uniqueSlow++;}
        fprintf(report,"GPU %llu %llu %llu active %.2f %.2f %.2f shared %.2f fast",
            t.ms,g.gpmAt,g.detailAt,t.disk[0].active,t.disk[1].active,t.disk[2].active,g.shared);
        for(auto z:g.gpm)fprintf(report," %.3f",z);
        fprintf(report," deep");for(auto z:g.unit)fprintf(report," %.3f",z);
        fprintf(report,"\n");
        draw(1328,nullptr);
        if(++count>=wanted)break;
    }
    const auto& h=app.data.hw;
    test(count>=wanted,"sample cadence");
    if(app.data.series.empty()){fclose(report);return 12;}
    const auto& t=app.data.series.back();const auto& g=t.gpu;
    fprintf(report,"hardware %s | %s | %s\n",utf8(h.cpu).c_str(),utf8(h.gpu).c_str(),utf8(h.nic).c_str());
    test(t.aida&&good(t.cpuT)&&good(t.gpu.temp)&&good(t.ram.temp[0])&&good(t.ram.temp[1]),"AIDA64 temperatures");
    test(h.threads==32&&good(t.cpu)&&good(t.ghz)&&std::all_of(t.thread.begin(),t.thread.begin()+32,good),"32 logical CPU samples");
    test(h.ram.size()==2&&h.ram[0].mt==6000&&h.ram[1].mt==6000,"2x DDR5-6000");
    auto& m=t.ram;
    test(good(m.pct)&&good(m.active)&&good(m.modified)&&good(m.standby)&&good(m.free)&&
         fabs(m.active+m.modified+m.standby+m.free-m.total)<256,"memory composition");
    test(app.data.apps.size()>5&&app.data.apps.front().ram>0&&app.data.apps.front().commit>0,"per-image memory");
    test(good(t.up)&&good(t.down)&&!h.nic.empty(),"physical NIC");
    test(h.disk.size()==3,"three physical disks");
    for(size_t i=0;i<h.disk.size();i++) {
        auto& io=t.disk[i];auto& disk=h.disk[i];
        fprintf(report,"disk %u %s %s %s %.0f bytes %.0f C R=%.0f W=%.0f\n",disk.index,utf8(disk.model).c_str(),
            utf8(disk.drive).c_str(),utf8(disk.kind).c_str(),disk.bytes,io.temp,io.read,io.write);
        test(good(io.read)&&good(io.write)&&good(io.active)&&io.active<=100&&good(io.temp)&&disk.bytes&&disk.drive.find(L":")!=wstring::npos,"disk model/temperature/busy/IO");
    }
    test(good(g.graphics)&&good(g.copy)&&good(g.memory)&&g.gen>0&&g.width>0,"3D/copy/VRAM/PCIe");
    test(h.enc[0]>=0&&h.enc[0]<h.enc[1]&&h.enc[1]<h.enc[2]&&h.dec[0]>=0&&h.dec[0]<h.dec[1]&&
         std::all_of(g.enc.begin(),g.enc.end(),good)&&std::all_of(g.dec.begin(),g.dec.end(),good),"5 independent engine counters");
    fprintf(report,"peaks enc %.3f %.3f %.3f dec %.3f %.3f SM %.3f FMA %.3f Tensor %.3f RT %.3f, pmSamples=%zu\n",
            maxEngine[0],maxEngine[1],maxEngine[2],maxEngine[3],maxEngine[4],peakPm[0],peakPm[1],peakPm[2],peakPm[3],validPM);
    fprintf(report,"peaks CS %.3f PS %.3f VS %.3f DRAM %.3f\n",peakPm[4],peakPm[5],peakPm[6],peakPm[7]);
    test(g.shared>=0&&g.shared<h.sharedLimit,"shared GPU memory");
    fprintf(report,"valid GPM=%zu valid PM=%zu distinct PM=%zu samples=%zu\n",validFast,validPM,uniqueSlow,count);
    if(deep) {
        test(validPM+2>=count&&g.collecting&&std::all_of(g.unit.begin(),g.unit.end(),good),"CUPTI device counters");
        const size_t expected=(count-1)*app.v.intervalMs/detailPeriodMs(profile,app.v.intervalMs);
        test(uniqueSlow+2>=expected&&uniqueSlow<=expected+1,"distinct hardware samples at requested cadence");
        for(int i=0;i<CountGrid;i++)test(good(moduleValue(g,i)),"valid GPU module");
    } else test(validPM==0&&!g.collecting,"no CUPTI samples");
    if(profile!=SensorMode::Windows)test(validFast+2>=count&&g.hasGpm,"NVML GPM coverage");
    else test(!validFast,"no GPM in Windows mode");
    test(!app.v.bridge,"registry output off by default");
    {
        auto key=fmt(L"Software\\CornerScope.Verify.%lu.%llu",GetCurrentProcessId(),GetTickCount64());
        HKEY root=nullptr;DWORD disp=0;
        bool fresh=RegCreateKeyExW(HKEY_CURRENT_USER,key.c_str(),0,nullptr,REG_OPTION_VOLATILE,
                                    KEY_ALL_ACCESS,nullptr,&root,&disp)==ERROR_SUCCESS&&disp==REG_CREATED_NEW_KEY;
        test(fresh,"isolated test key");
        if(fresh) {
            NativeOutput b;
            test(b.start(root,L"")&&b.send(t),"publish 9 graph values");
            DWORD n=4,u=0;
            test(RegGetValueW(root,nullptr,L"DW1",RRF_RT_REG_DWORD,nullptr,&u,&n)==ERROR_SUCCESS&&
                 u==DWORD(lround(g.enc[0]*100)),"hundredths of percent");
            NativeOutput blocked;
            test(!blocked.start(root,L""),"refuse occupied slots");
            DWORD marker=900001;
            RegSetValueExW(root,L"DW4",0,REG_DWORD,(BYTE*)&marker,4);
            test(!b.send(t),"stop if another writer takes a slot");
            n=4;
            test(RegGetValueW(root,nullptr,L"DW4",RRF_RT_REG_DWORD,nullptr,&u,&n)==ERROR_SUCCESS&&u==marker,"preserve changed slot");
            test(RegQueryValueExW(root,L"DW1",nullptr,nullptr,nullptr,nullptr)==ERROR_FILE_NOT_FOUND,"own values released");
            RegDeleteValueW(root,L"DW4");RegCloseKey(root);
            RegDeleteKeyW(HKEY_CURRENT_USER,key.c_str());
        } else if(root)RegCloseKey(root);
    }
    app.v.page=Page::Ram;
    click(1020,443);test(app.v.byCommit,"sort by commit");click(870,443);test(!app.v.byCommit,"sort by private working set");
    SendMessageW(app.hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,-120),0);test(app.v.scroll>0,"scroll process list");
    SendMessageW(app.hwnd,WM_KEYDOWN,VK_END,0);test(app.v.scroll==int(app.data.apps.size())-5,"last page reachable");
    app.v.scroll=0;
    app.select(Page::Home);
    SendMessageW(app.hwnd,ShowAttribution,0,0);
    draw(1328,L"attribution");
    SendMessageW(app.hwnd,WM_TIMER,4,0);
    for(int i=0;i<6;i++) {
        app.v.page=Page(i);
        for(int w:Widths) {
            draw(w,w==1328?PageKeys[i]:nullptr);
            if(!app.surface.clipped.empty())for(auto& z:app.surface.clipped)fprintf(report,"CLIP page=%d w=%d %s\n",i,w,utf8(z).c_str());
            test(app.surface.clipped.empty(),"fit at each offered size");
            auto& s=app.surface;
            vector<Color> ref(s.pixels(),s.pixels()+s.width*s.height);
            draw(w,nullptr);
            size_t changed=0;
            for(size_t k=0;k<ref.size();k++)if(((ref[k]^s.pixels()[k])&0xffffff)!=0)changed++;
            if(changed)fprintf(report,"pixel diff page=%d width=%d count=%zu\n",i,w,changed);
            test(changed==0,"cached text equality");
        }
    }
    app.v.page=Page::Gpu;app.v.mx=731;app.v.my=390;draw(1120,nullptr);
    app.v.mx=app.v.my=-1;
    app.v.gpuGrid=true;draw(1328,L"gpu-grid");app.v.gpuGrid=false;
    app.v.page=Page::Home;app.v.cpuLabels=false;draw(1328,L"unlabelled");app.v.cpuLabels=true;
    app.v.page=Page::Gpu;app.v.mx=275;app.v.my=104;draw(1120,nullptr);app.v.mx=app.v.my=-1;
    auto pass=[&](){for(int i=0;i<6;i++){app.v.page=Page(i);draw(1120,nullptr);}};
    auto cold=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    pass();
    auto gdi=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int i=0;i<20;i++)pass();
    auto after=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    fprintf(report,"GDI initial=%lu warm=%lu after120=%lu\n",cold,gdi,after);
    test(after==gdi&&after<80,"GDI resource stability");
    for(int i=0;i<5;i++){draw(1328,nullptr);draw(896,nullptr);pass();}
    test(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)==gdi,"resize font cache release");
    app.select(Page::Home);
    test(app.feed.profile==profile,"background profile survives navigation");
    app.action(ProfileBase);
    auto end=GetTickCount64()+4800;
    while(GetTickCount64()<end){
        MsgWaitForMultipleObjects(0,nullptr,FALSE,120,QS_ALLINPUT);pump();
        if(app.data.series.back().gpu.status==L"Windows")break;
    }
    test(!app.data.series.back().gpu.collecting&&!app.data.series.back().gpu.hasGpm,"release worker on Windows mode");
    app.covered=true;app.mode();
    test(!app.feed.pause.load()&&!app.feed.minimal.load()&&!app.coverWatch,"record while covered");
    auto beforeStall=app.data.series.back().ms;
    Sleep(1690);pump();
    test(std::count_if(app.data.series.begin(),app.data.series.end(),[&](const Sample& z){return z.ms>beforeStall;})>=3
        &&!app.data.series.back().gap,"uninterrupted history after blocked UI");
    app.action(KeepCovered);test(app.feed.pause.load()&&app.coverWatch,"optional pause for full occlusion");
    app.action(KeepCovered);test(!app.feed.pause.load(),"resume coverage recording");
    app.covered=false;app.hidden=true;app.mode();
    test(app.feed.pause.load(),"minimize stops sampling by default");
    app.action(KeepSampling);test(!app.feed.pause.load(),"optional minimized updates");
    app.action(KeepSampling);
    app.hidden=false;app.screenOff=true;app.mode();
    test(app.feed.pause.load(),"pause for display off");
    app.screenOff=false;app.locked=true;app.mode();
    test(app.feed.pause.load(),"pause on lock");
    Sleep(170);pump();auto prior=app.data.series.back().ms;
    Sleep(1300);pump();test(app.data.series.back().ms==prior,"paused worker produced no samples");
    app.locked=false;app.mode();Sleep(230);pump();
    test(!app.feed.pause.load()&&app.data.series.back().ms>prior&&app.data.series.back().gap,"resume leaves history gap");
    DestroyWindow(app.hwnd);
    fprintf(report,"failures=%d\n",failed);fclose(report);return failed?13:0;
}
