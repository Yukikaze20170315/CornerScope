// 只编入验证程序。测试卡具备完整的总线、芯片和 UUID 证据，缺失字段由反例单独置空。
static GpuInfo verifyCard(unsigned id) {
    GpuInfo g{};
    g.luid.LowPart=id;g.pciKnown=true;g.pciBus=id;g.pciDev=0;
    g.deviceId=0x2b85;g.vendorId=0x10de;g.subsysId=0x1043;
    g.hasAstral16Pin=true;g.nvmlVerified=true;g.isNvidia=true;
    sprintf_s(g.nvmlUuid.data(),g.nvmlUuid.size(),"TEST-GPU-%u",id);
    return g;
}
// Test the shipping device discovery and sampling path without opening a
// window, starting CUPTI or taking ownership of an ETW session.
static int verifyVram(const wstring& dir) {
    if(!std::filesystem::create_directories(dir))return 10;
    std::ofstream out(std::filesystem::path(dir)/L"vram.txt",std::ios::binary);
    if(!out)return 11;
    Reader reader;
    const auto& hw=reader.hardware();
    int tested=0,failures=0;
    auto native=[](VramSource source){
        return source==VramSource::Nvapi||source==VramSource::Blackwell;
    };
    Display d;d.hw=hw;
    View view;view.logicalH=1120.f;
    auto idle=reader.sample(false,SensorMode::Windows,500,false,0,view.gpuRequests(d,false).vram);
    for(const auto& g:idle.gpus)if(native(g.memSource))++failures;
    auto visible=view.gpuRequests(d);
    auto overview=reader.sample(false,SensorMode::Windows,500,false,visible.counters,visible.vram);
    for(size_t i=0;i<hw.gpus.size();i++) {
        if(!hw.gpus[i].isNvidia||hw.gpus[i].kind==GpuKind::Npu||!(visible.vram&(1u<<i)))continue;
        const auto& gpu=overview.gpus.at(i);
        out<<"overview "<<utf8(hw.gpus[i].shortLabel)<<" core="<<gpu.temp<<" memory="<<gpu.memTemp<<"\n";
        if(!native(gpu.memSource)||!vram::plausible(gpu.memTemp))++failures;
        ++tested;
    }
    for(size_t i=0;i<hw.gpus.size();++i){
        const auto& info=hw.gpus[i];
        if(!info.isNvidia||info.kind==GpuKind::Npu)continue;
        view.page=Page::Gpu;view.activeGpu=int(i);
        out<<utf8(info.shortLabel)<<" "<<utf8(info.name)<<" bus="<<info.pciBus<<" slot="<<info.pciDev<<"\n";
        for(int j=0;j<4;++j){
            Sleep(500);
            auto s=reader.sample(false,SensorMode::Windows,500,false,1u<<i,view.gpuRequests(d).vram);
            if(s.gpus.size()!=hw.gpus.size()){++failures;break;}
            const auto& g=s.gpus[i];
            out<<"core="<<g.temp<<" memory="<<g.memTemp<<" provider="
               <<(g.memSource==VramSource::Blackwell?"NVAPI-GB20x":
                  g.memSource==VramSource::Nvapi?"NVAPI-standard":
                  g.memSource==VramSource::Aida64?"AIDA64":"unavailable")<<"\n";
            if(!native(g.memSource)||!vram::plausible(g.memTemp))++failures;
            for(size_t other=0;other<s.gpus.size();++other)
                if(other!=i&&native(s.gpus[other].memSource))++failures;
            ++tested;
        }
    }
    if(!tested||verifyPowerCalls().calls)++failures;
    out<<"readings="<<tested<<" failures="<<failures<<"\n";
    return failures?1:0;
}

int verify(App& app,const wstring& dir,int seconds,SensorMode profile) {
    struct SyncEvents {
        HANDLE entered=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        HANDLE resume=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        HANDLE done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        HANDLE clean=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        ~SyncEvents(){
            for(HANDLE h:{entered,resume,done,clean})if(h)CloseHandle(h);
        }
        SyncEvents()=default;
        SyncEvents(const SyncEvents&)=delete;
    };
    if(!std::filesystem::create_directories(dir))return 10;
    FILE* report=nullptr;
    if(_wfopen_s(&report,(dir+L"\\check.txt").c_str(),L"wb")||!report)return 11;
    int failed=0;
    auto test=[&](bool ok,const char* key) {
        fprintf(report,"%s %s\n",ok?"OK":"FAIL",key);fflush(report);if(!ok)failed++;
    };
    {
        const wstring message=L"时间：2026-12-22\nGPU 0 · Pin 3 实测电流：13.20 A（高危阈值 12.5 A）\n";
        const auto path=dir+L"\\diagnostic-中文.txt";
        test(pin_log::append(path,message)&&pin_log::read(path)==message,
             "overcurrent diagnostic round trips UTF-8 Chinese and symbols byte-for-byte");
        test(!pin_log::acknowledge(path,message,IDCANCEL)&&!pin_log::acknowledge(path,L"different",IDOK)&&
             pin_log::read(path)==message,"unconfirmed or changed diagnostic remains unread and intact");
        test(pin_log::acknowledge(path,message,IDOK)&&GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES,
             "confirmed diagnostic moves out of the unread location");
        bool archived=false;
        for(const auto& f:std::filesystem::directory_iterator(dir))
            if(f.path().filename().wstring().rfind(L"diagnostic-中文-",0)==0&&pin_log::read(f.path().wstring())==message)
                archived=true;
        test(archived,"archived UTF-8 event retains the original message");
        const auto broken=dir+L"\\malformed-utf8.txt";
        {std::ofstream out(std::filesystem::path(broken),std::ios::binary);out.write("\xFF\xC0\x81",3);}
        test(pin_log::read(broken).empty()&&!pin_log::acknowledge(broken,L"",IDOK)&&
             GetFileAttributesW(broken.c_str())!=INVALID_FILE_ATTRIBUTES,"malformed diagnostic rejected without file loss");
    }
    {
        auto a=verifyCard(1),b=verifyCard(3);
        a.name=L"NVIDIA GeForce RTX 5090";b.name=L"NVIDIA GeForce RTX 5060 Ti";
        b.deviceId=0x2D04;b.subsysId=0x205F1771;
        vector<vram::Pci> adapters={vram::windowsAddress(a),vram::windowsAddress(b)};
        int rawA=56*256,rawB=36*256;
        vector<vram::Physical> reverse={{adapters[1],&rawB},{adapters[0],&rawA}};
        test(vram::resolve(adapters,0,reverse)==&rawA&&vram::resolve(adapters,1,reverse)==&rawB,
             "VRAM binds by PCI with reversed enumeration and a non-ASUS secondary card");
        auto twice=reverse;twice.push_back(reverse[1]);
        auto duplicate=adapters;duplicate.push_back(adapters[1]);
        test(!vram::resolve(adapters,0,twice)&&!vram::resolve(duplicate,1,reverse),
             "VRAM rejects duplicate addresses on either side");
        auto same=adapters;same[1]=same[0];same[1].slot=2;
        auto sameBus=reverse;sameBus[0].pci=same[1];
        test(vram::resolve(same,1,sameBus)==&rawB&&vram::resolve(same,0,sameBus)==&rawA,
             "identical models sharing a bus still require the correct slot");
        auto different=adapters;different[1].subsystem^=0x10000;
        test(!vram::resolve(different,1,reverse),"VRAM refuses a different board subsystem");
        different[1]=adapters[1];different[1].device++;
        test(!vram::resolve(different,1,reverse),"VRAM refuses device ID mismatch");
        a.pciKnown=false;b.kind=GpuKind::Npu;
        test(!vram::windowsAddress(a).valid&&!vram::windowsAddress(b).valid,"missing PCI or NPU cannot take a physical GPU handle");
        vram::Api api;
        api.standard=[](void*,uint32_t,vram::Standard* t){
            t->count=1;t->sensors[0].target=1;t->sensors[0].current=49;return 0;
        };
        api.architecture=[](void*,vram::Architecture* t){t->family=0x1b0;return 0;};
        api.channels=[](void* h,vram::Channels* t){
            if(t->mask!=4||t->version!=0x200a8)return -1;
            t->temperatures[0]=0xff00;t->temperatures[1]=49*256;
            t->temperatures[2]=*static_cast<int*>(h);return 0;
        };
        vram::Reader x,y;
        x.bind(api,vram::resolve(adapters,0,reverse),a.name);
        y.bind(api,vram::resolve(adapters,1,reverse),b.name);
        Sample pair;pair.gpus.resize(2);
        x.sample(api,pair.gpus[0]);y.sample(api,pair.gpus[1]);
        test(pair.gpus[0].memTemp==56&&pair.gpus[1].memTemp==36&&
             pair.gpus[1].memSource==VramSource::Blackwell,"VRAM uses only the GB20x memory channel, not core or hotspot");
        Hardware hw;a.pciKnown=true;b.kind=GpuKind::Discrete;hw.gpus={a,b};
        verifyParseAidaXml(pair,hw,"<id>TGPU1MEM</id><label>NVIDIA GeForce RTX 5090</label><value>99</value>"
                              "<id>TGPU2MEM</id><label>GPU2 Memory</label><value>88</value>");
        test(pair.gpus[0].memTemp==56&&pair.gpus[1].memTemp==36,"AIDA64 cannot override native VRAM values");
        bool reject=true;
        for(int invalid:{0,-256,0xff00,INT32_MAX,150*256}){
            rawB=invalid;GpuData g;y.sample(api,g);reject&=!good(g.memTemp)&&g.memSource==VramSource::Failed;
        }
        test(reject,"invalid or sentinel VRAM readings do not become temperatures");
        rawB=37*256+128;GpuData restored;y.sample(api,restored);
        test(restored.memTemp==37.5,"transient VRAM failures recover on the next valid Q8.8 result");
        api.channels=[](void*,vram::Channels* t){t->temperatures[2]=40*256;return -1;};
        Sample fallback;fallback.gpus.resize(2);y.sample(api,fallback.gpus[1]);
        verifyParseAidaXml(fallback,hw,"<id>TGPU1MEM</id><label>NVIDIA GeForce RTX 5060 Ti</label><value>42</value>");
        test(fallback.gpus[1].memTemp==42&&fallback.gpus[1].memSource==VramSource::Aida64&&
            !good(fallback.gpus[0].memTemp),"failed driver read permits only the correctly identified AIDA64 fallback");
        api.architecture=[](void*,vram::Architecture* t){t->family=0x190;return 0;};
        x.bind(api,&rawA,a.name);GpuData other;x.sample(api,other);
        test(!good(other.memTemp)&&other.memSource==VramSource::Unsupported,"unknown channel layout never borrows GB20x channel 2");
        api.standard=[](void*,uint32_t,vram::Standard* t){
            t->count=2;t->sensors[0].target=1;t->sensors[0].current=45;
            t->sensors[1].target=2;t->sensors[1].current=63;return 0;
        };
        x.bind(api,&rawA,a.name);x.sample(api,other);
        test(other.memTemp==63&&other.memSource==VramSource::Nvapi,"standard thermal query requires an explicit memory target");
        Display frame;frame.hw=hw;View view;
        test(view.gpuRequests(frame).vram==1,"compact overview queries only the visible GPU");
        view.logicalH=1120;
        test(view.gpuRequests(frame).vram==3,"expanded overview queries both visible GPUs");
        view.logicalH=620;view.overviewGpus={1,0};view.bridge=true;
        auto masks=view.gpuRequests(frame);
        test(masks.vram==2&&masks.counters==3,"bridge does not cause hidden VRAM queries when GPUs are reordered");
        view.page=Page::Gpu;view.activeGpu=1;
        test(view.gpuRequests(frame).vram==2&&!view.gpuRequests(frame,false).vram,
             "GPU detail selects one board, covered or minimized view suspends VRAM queries");
        view.gpuGrid=true;bool off=!view.gpuRequests(frame).vram;
        for(auto p:{Page::Cpu,Page::Ram,Page::Disk,Page::Net,Page::Processes,Page::Startup}){
            view.page=p;off&=!view.gpuRequests(frame).vram;
        }
        test(off,"VRAM queries stop when no temperature label is visible");
    }
    {
        Hardware hw;
        auto a=verifyCard(11),b=verifyCard(22);
        a.name=L"NVIDIA GeForce RTX 5090";b.name=L"NVIDIA GeForce RTX 5060 Ti";
        hw.gpus={a,b};
        Sample s;s.gpus.resize(2);
        s.gpus[0].temp=47;s.gpus[0].clock=1500;s.gpus[0].watts=140;
        s.gpus[1].temp=29;s.gpus[1].clock=500;
        const std::string reversed="<id>TGPU1</id><value>29</value><id>SGPU1CLK</id><value>500</value>"
            "<id>TGPU2</id><value>47</value><id>SGPU2CLK</id><value>1500</value>"
            "<id>TGPU1MEM</id><value>87</value><id>PGPU2</id><value>140</value>";
        verifyParseAidaXml(s,hw,reversed);
        test(s.gpus[0].temp==47&&s.gpus[1].temp==29&&s.gpus[0].clock==1500&&s.gpus[1].clock==500&&
             !good(s.gpus[0].memTemp)&&!good(s.gpus[1].watts),
             "reversed AIDA64 ordinals never overwrite native clocks, temperatures or fill an ambiguous card");
        test(s.unassignedVramT&&s.unassignedGpuT&&s.unassignedGpuW,
             "unassigned GPU telemetry is distinct from an absent shared-memory provider");
        const std::string named="<id>TGPU1MEM</id><label>NVIDIA GeForce RTX 5060 Ti</label><value>61</value>"
            "<id>TGPU1</id><label>NVIDIA GeForce RTX 5060 Ti</label><value>89</value>";
        verifyParseAidaXml(s,hw,named);
        test(s.gpus[1].memTemp==61&&!good(s.gpus[0].memTemp)&&s.gpus[1].temp==29,
             "unique full model label may supply missing data for a different ordinal without overriding NVML");
        hw.gpus={b,b};s.gpus[1].memTemp=NA;
        verifyParseAidaXml(s,hw,named);
        test(!good(s.gpus[0].memTemp)&&!good(s.gpus[1].memTemp),"identical board models cannot claim an ambiguous label");
        hw.gpus={a};s.gpus.resize(1);
        verifyParseAidaXml(s,hw,reversed);
        test(s.gpus[0].temp==47&&s.gpus[0].clock==1500&&s.gpus[0].memTemp==87,
             "single-card AIDA64 remains a fallback for missing sensors");
        s.gpus[0]=GpuData{};
        verifyParseAidaXml(s,hw,"<id>TGPU1</id><value>43</value><id>SGPU1CLK</id><value>500</value>"
            "<id>TCPU</id><value>54</value>");
        test(s.gpus[0].temp==43&&s.gpus[0].clock==500&&s.cpuT==54,
             "single-card AIDA64 CPU and GPU fallback still supplies readings");
        GpuInfo npu{};npu.kind=GpuKind::Npu;npu.name=L"Neural processor";
        for(int gi:{0,1}) {
            hw.gpus=gi?vector<GpuInfo>{npu,a}:vector<GpuInfo>{a,npu};
            Sample combo;combo.gpus.resize(2);
            verifyParseAidaXml(combo,hw,"<id>TGPU1MEM</id><value>58</value><id>SGPU1CLK</id><value>1275</value>");
            test(combo.gpus[gi].memTemp==58&&combo.gpus[gi].clock==1275&&
                 !good(combo.gpus[1-gi].memTemp)&&!good(combo.gpus[1-gi].clock),
                 "single GPU beside NPU retains AIDA64 fallback in either order");
        }
    }
    {
        Display empty;empty.hw.threads=32;
        View blank;
        bool inert=true,controlsVisible=true,overlayConsistent=true;
        for(int w:Widths)for(bool failure:{false,true}) {
            const float sc=w/1120.f;
            blank.samplingFailed=failure;blank.viewScale=sc;
            auto at=[&](Rect r){return blank.hitClient(uiRoundPx((r.x+5)*sc),uiRoundPx((r.y+5)*sc),sc,empty);};
            for(auto page:{Page::Home,Page::Processes,Page::Startup}) {
                blank.page=page;
                inert&=at(navTabRect(0))==None&&at(navTabRect(1))==None&&at(navTabRect(2))==None&&
                       blank.hit(88,80,empty)==None&&blank.hit(370,57,empty)==None&&
                       blank.hit(610,230,empty)==None;
            }
            controlsVisible&=at(controlRect(0))==Minimize&&at(controlRect(1))==Close;
            if(failure) {
                auto r=samplingRetryRect(blank.logicalH);
                controlsVisible&=at(r)==RetrySampling;
                overlayConsistent&=blank.overlayAt(uiRoundPx((r.x+5)*sc),uiRoundPx((r.y+5)*sc),sc,true)&&
                                   !blank.overlayAt(0,0,sc,true);
            }
        }
        test(inert,"blank views cannot hit hidden tabs, hardware, rows or column headers at all six scales");
        test(controlsVisible&&overlayConsistent,"blank window controls and retry button stay live, with table hover obscured");
        blank.samplingFailed=false;blank.shutdownDeadline=1;
        auto r=shutdownOverlayRect(blank.logicalH);
        test(!blank.overlayAt(int(r.x+5),int(r.y+5),1,false),"non-drawn shutdown banner cannot capture empty-view input");
    }
    auto pump=[]() {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&m);DispatchMessageW(&m);
        }
    };
    auto click=[&](float x,float y) {
        RECT r{};GetClientRect(app.hwnd,&r);
        float k=max(1L,r.right)/1120.f;
        auto pt=MAKELPARAM(int(x*k),int(y*k));
        SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,pt);
        SendMessageW(app.hwnd,WM_LBUTTONUP,0,pt);
        app.v.mx=app.v.my=-1;
    };
    auto drawAt=[&](int width,int extraLogH,const wchar_t* name) {
        auto& c=app.surface;
        double k=width/1120.;
        int h=int(lround(k*(620.+extraLogH)));
        c.begin(width,h);
        app.v.logicalH=c.logicalHeight();
        render(c,app.data,app.v);
        if(!c.end())test(false,"DIB draw");
        if(name) {
            auto dest=dir+L"\\"+name+L".png";
            test(c.save(dest),utf8(name).c_str());
            for(auto& label:c.clipped)fprintf(report,"ellipsis %s\n",utf8(label).c_str());
            test(c.clipped.empty(),"labels fit");
        }
    };
    auto draw=[&](int width,const wchar_t* name){drawAt(width,0,name);};

    {
        Hardware hw;hw.disk.push_back({L"Samsung SSD 9100 PRO 4TB",L"C:",L"NVMe",L"SSD",0,4e12});
        auto parse=[&](const std::string& xml) {
            Sample sample;verifyParseAidaXml(sample,hw,xml);return sample;
        };
        using Source=Sample::CpuThermometer;
        const std::string cpu="<id>TCPU</id><value>67</value>",diode="<id>TCPUDIO</id><value>56.5</value>";
        auto both=parse(cpu+diode),reversed=parse(diode+cpu),second=parse(diode);
        test(both.cpuT==67&&reversed.cpuT==67&&both.cpuThermometer==Source::Cpu&&
             reversed.cpuThermometer==Source::Cpu,"CPU takes precedence over diode in either XML order");
        test(second.cpuT==56.5&&second.cpuThermometer==Source::Diode,"AIDA64 diode fallback");
        bool invalid=true;
        for(const char* raw:{"","NaN","0","151","12.7 C","45 C","1e309"," "}) {
            auto result=parse("<id>TCPU</id><value>"+std::string(raw)+"</value>");
            invalid&=!good(result.cpuT)&&result.aidaCpuInvalid&&result.cpuThermometer==Source::None;
        }
        test(invalid,"invalid AIDA64 CPU does not become a numeric reading");
        auto empty=parse(""),unreadable=parse("<no-values/>");
        test(empty.aidaState==AidaState::Empty&&unreadable.aidaState==AidaState::NoValues&&!good(empty.cpuT),
             "closed, empty and unparseable AIDA64 snapshots are distinguishable");
        auto partial=parse("<id>TDIMMTS2</id><value>42</value><id>TDIMMTS4</id><value>46</value>"
                           "<id>THDD1</id><label>Samsung SSD 9100 PRO 4TB</label><value>43</value>");
        test(partial.aidaState==AidaState::Ready&&partial.ram.temp[0]==42&&partial.ram.temp[1]==46&&
             !good(partial.cpuT)&&partial.disk[0].temp==43,"DIMM and disk do not imply a CPU reading");
        auto mismatch=parse("<id>THDD1</id><label>Samsung SSD 980</label><value>38</value>");
        test(mismatch.aidaDiskTemps&&!good(mismatch.disk[0].temp),"unmatched drive temperature is identified");
        auto extra=parse("<id>THDD1TS1</id><label>Samsung SSD 9100 PRO 4TB</label><value>48</value>");
        test(!extra.aidaDiskTemps&&!good(extra.disk[0].temp),"secondary SSD sensors excluded");
        hw.disk.push_back(hw.disk.front());
        auto twins=parse("<id>THDD1</id><label>Samsung SSD 9100 PRO 4TB</label><value>49</value>");
        test(twins.disk[0].ambiguousTemp&&twins.disk[1].ambiguousTemp&&
             !good(twins.disk[0].temp)&&!good(twins.disk[1].temp),"identical drives do not share a guessed temperature");
        auto cpuOnly=parse(cpu);
        test(cpuOnly.aida&&!good(cpuOnly.ram.temp[0])&&!good(cpuOnly.disk[0].temp)&&
             !good(Sample{}.cpuT),"missing inputs do not carry over or use a second application");
    }
    // Render the same hover targets as the live window without starting another
    // telemetry session or sending input to the desktop.
    {
        Canvas c;
        Display d;View v;
        auto& hw=d.hw;
        hw.cpu=L"AMD Ryzen 9 9950X3D 16-Core Processor"; hw.threads=32;hw.cores=16;hw.baseMHz=4300;hw.isAmdCpu=true;
        hw.installed=49152;hw.ram={{L"DDR5-6000",L"DIMMA2",6000,24},{L"DDR5-6000",L"DIMMB2",6000,24}};
        hw.disk={{L"Samsung SSD 9100 PRO 4TB",L"C:",L"NVMe",L"SSD",0,4e12}};
        hw.nics={{L"Ethernet Controller",L"LAN",1,false,2.5e9}};
        auto a=verifyCard(2),b=verifyCard(3);
        a.name=L"NVIDIA GeForce RTX 5090";a.shortLabel=L"GPU 0";a.nvmlIndex=0;
        a.vramTotal=32768;a.sharedLimit=24576;
        b.name=L"NVIDIA GeForce RTX 5060 Ti";b.shortLabel=L"GPU 1";b.nvmlIndex=1;
        b.hasAstral16Pin=false;b.vramTotal=16384;b.sharedLimit=24576;
        hw.gpus={a,b};hw.syncLegacyPrimary();
        for(int i=0;i<=60;i++){
            Sample t;t.ms=1000000ull+500*i;t.cpu=18;t.ghz=5.2;t.pkgW=79;
            for(int j=0;j<32;j++)t.thread[j]=4+((i*(j+5)+7*j)%19)+(j<8?26:0);
            t.ram.total=48600;t.ram.used=18600;t.ram.pct=38;
            t.disk[0]={10240,0,NA,double(i%10==1?13:1)};t.nics[0]={1,51000,6500,100000,20000};
            t.gpus.resize(2);
            for(auto& g:t.gpus){
                g.load=g.graphics=9+i%5;g.copy=0;g.shared=510;g.memory=10354;
                g.enc.fill(0);g.dec.fill(0);g.temp=51;g.watts=158;
                g.gpm.fill(0);g.gpm[DramBandwidth]=7+i%5;g.unit.fill(0);g.unit[0]=2+i%6;
                g.gpmAt=g.detailAt=t.ms;g.hasGpm=g.collecting=true;
                g.pins.available=g.pins.trustedNative=true;g.pins.totalAmps=12;g.pins.amps.fill(2);
                g.pins.volts.fill(12.1);g.pins.totalWatts=145.2;
            }
            t.gpus[1].pins={};t.gpu=t.gpus.front();d.series.push_back(std::move(t));
        }
        auto& last=d.series.back();auto& g=last.gpus[0];
        int width=1120,height=620;
        auto hover=[&](Page page,float x,float y,const wchar_t* expected,const wchar_t* save=nullptr){
            v.page=page;v.viewScale=width/1120.f;
            v.mxPx=uiRoundPx(x*v.viewScale);v.myPx=uiRoundPx(y*v.viewScale);
            v.mx=v.mxPx/v.viewScale;v.my=v.myPx/v.viewScale;
            c.setDark(v.darkTheme);c.begin(width,int(lround(v.viewScale*height)));
            v.logicalH=c.logicalHeight();
            ReadoutTip tip;render(c,d,v,&tip);
            bool ok=c.end();
            if(save)ok&=c.save(dir+L"\\"+save+L".png");
            const auto& r=tip.bounds;
            const wstring detail=tip.title+L" "+tip.reason+L" "+tip.source+L" "+tip.action;
            if(expected)ok&=bool(tip)&&!tip.reason.empty()&&!tip.source.empty()&&!tip.action.empty()&&
                r.x>=0&&r.y>=0&&r.right()<=1120&&r.bottom()<=v.logicalH&&!r.has(v.mx,v.my)&&
                detail.find(expected)!=wstring::npos;
            else ok&=!tip;
            for(const auto& line:c.clipped)if(detail.find(line)!=wstring::npos)ok=false;
            if(!ok)fprintf(report,"hover page=%d x=%.1f y=%.1f expected=%s got=%s\n",int(page),x,y,
                expected?utf8(expected).c_str():"no diagnostic",utf8(detail).c_str());
            test(ok,("hover "+utf8(PageKeys[int(page)])+" "+(expected?utf8(expected):"healthy or covered")).c_str());
            return tip;
        };
        for(int scale:Widths) {
            width=scale;
            for(bool dark:{false,true}){
                v.darkTheme=dark;
                hover(Page::Home,1012,19,L"允许共享内存",scale==896&&!dark?L"tip-cpu-small":nullptr);
                hover(Page::Home,222,155,L"TDIMMTS",scale==1328&&dark?L"tip-ram-dark":nullptr);
                hover(Page::Home,222,237,L"THDD");
            }
        }
        width=1120;v.darkTheme=false;
        hover(Page::Home,222,73,L"TCPU");
        last.aidaState=AidaState::Denied;hover(Page::Cpu,553,524,L"拒绝");
        last.aidaState=AidaState::Empty;hover(Page::Home,1010,20,L"仍为空");
        last.aidaState=AidaState::Unreadable;hover(Page::Home,1010,20,L"完整");
        last.aidaState=AidaState::Ready;last.aidaDiskTemps=true;
        hover(Page::Disk,597,94,L"型号",L"tip-drive");
        hover(Page::Ram,511,445,L"DIMM");
        hover(Page::Cpu,734,592,L"CCD");
        last.pkgW=NA;hover(Page::Cpu,563,579,L"EMI");hover(Page::Home,210,20,L"仅统计");
        last.pkgW=79;last.disk[0].read=NA;
        hover(Page::Disk,741,147,L"磁盘性能统计");
        last.nics[0].down=NA;hover(Page::Net,403,136,L"IP Helper");
        last.ghz=NA;hover(Page::Home,963,19,L"频率");last.ghz=5.2;
        last.cpuT=61;hover(Page::Home,1012,19,nullptr);
        hover(Page::Home,222,73,nullptr);
        last.cpuT=NA;
        const auto layout=computeHomeLayout(hw,v,&last,620);
        auto module=[&](int id){return homeGpuModuleRect(layout.gpus.front(),id);};
        auto rt=module(Ray),sm=module(Sm),tensor=module(Tensor),fp=module(Float32);
        hover(Page::Home,tensor.x+12,tensor.y+7,nullptr);
        hover(Page::Home,tensor.x+40,tensor.y+31,nullptr);
        hover(Page::Gpu,1002,552,L"TGPU");
        last.unassignedVramT=true;
        auto unmatched=hover(Page::Gpu,1002,552,L"不能唯一",L"tip-unassigned");
        test(unmatched.action.find(L"允许共享内存")==wstring::npos,"unassigned multi-GPU sensor does not ask to enable sharing");
        last.unassignedVramT=false;
        g.watts=NA;
        hover(Page::Home,1094-c.textWidth(L"　核心 51°C　显存 —",17,Number),layout.gpus[0].y,L"板卡功耗");
        g.watts=158;g.temp=NA;
        hover(Page::Home,1094-c.textWidth(L"　显存 —",17,Number),layout.gpus[0].y,L"核心温度");g.temp=51;
        hover(Page::Home,1094,layout.gpus[0].y,L"显存温度");
        g.memTemp=56;g.memSource=VramSource::Blackwell;
        auto& secondGpu=last.gpus[1];
        secondGpu.temp=26;secondGpu.memTemp=36;secondGpu.memSource=VramSource::Blackwell;
        for(int scale:Widths) {
            width=scale;height=1120;
            for(bool dark:{false,true}){
                v.darkTheme=dark;
                hover(Page::Home,-1,-1,nullptr,scale==896&&dark?L"vram-small":nullptr);
                test(c.clipped.empty(),"both GPU temperature headers fit at this width and theme");
            }
        }
        width=1120;height=620;v.darkTheme=false;
        hover(Page::Home,1094,layout.gpus[0].y,nullptr,L"vram-source");
        g.memTemp=NA;g.memSource=VramSource::None;
        g.pins={};hover(Page::Home,585,layout.gpus[0].y+24,L"NVAPI");
        g.pins=last.gpu.pins;g.pins.trustedNative=false;g.pins.volts.fill(NA);
        hover(Page::Home,585,layout.gpus[0].y+24,L"电压");
        g.pins=last.gpu.pins;
        for(auto& t:d.series){
            auto& gpu=t.gpus[0];gpu.unit[3]=NA;gpu.unit[2]=NA;gpu.gpm[TensorPipe]=NA;gpu.gpm[Fp32]=NA;
        }
        g.pmIssue=CounterIssue::Permission;g.status=L"硬件计数器需管理员权限";g.collecting=false;
        g.gpmIssues[TensorPipe]=CounterIssue::Unsupported;g.gpmIssues[Fp32]=CounterIssue::Unsupported;
        v.elevated=false;
        hover(Page::Home,rt.x+20,rt.y+7,L"管理员身份重启");
        hover(Page::Home,rt.x+50,rt.y+30,L"启动与权限",L"tip-permission");
        hover(Page::Home,tensor.x+20,tensor.y+10,L"管理员");
        auto gpm=hover(Page::Home,fp.x+30,fp.y+29,L"GPM");
        test(gpm.reason.find(L"权限")==wstring::npos,"per-metric GPM failure is independent of a CUPTI permission failure");
        hover(Page::Home,sm.x+40,sm.y+22,nullptr);
        v.elevated=true;
        hover(Page::Home,rt.x+20,rt.y+27,L"已是管理员");
        v.profile=SensorMode::Windows;hover(Page::Home,rt.x+20,rt.y+28,L"显卡采样");
        v.profile=SensorMode::Gpm;hover(Page::Home,rt.x+20,rt.y+28,L"轻量常开");
        v.profile=SensorMode::Full;g.pmIssue=CounterIssue::Busy;
        hover(Page::Home,rt.x+23,rt.y+29,L"其他采集");
        v.slots[0]=Ray;g.pmIssue=CounterIssue::Runtime;g.status=L"无法加载 CUPTI";
        hover(Page::Gpu,389,113,L"Setup-NVIDIA.cmd",L"tip-runtime");
        v.gpuGrid=true;hover(Page::Gpu,808,187,L"CUPTI");v.gpuGrid=false;
        v.darkTheme=true;height=1120;
        auto dual=computeHomeLayout(hw,v,&last,1120);
        if(dual.gpus.size()>=2){
            auto rect=homeGpuModuleRect(dual.gpus[1],Ray);
            auto& secondary=last.gpus[1];secondary.unit[3]=NA;secondary.pmIssue=CounterIssue::Busy;
            hover(Page::Home,rect.x+34,rect.y+24,L"其他采集",L"tip-secondary");
        }else test(false,"two devices in extended view");
        v.darkTheme=false;height=620;
        v.elevated=false;v.procSnap.atMs=1;v.procRows.emplace_back();v.procRows[0].name=L"Test";
        hover(Page::Processes,779,82,L"管理员",L"tip-network");
        hover(Page::Processes,699,82,L"I/O 合计");
        hover(Page::Processes,936,82,L"专用显存");
        hover(Page::Processes,859,82,L"GPU 引擎");
        v.elevated=true;hover(Page::Processes,775,52,L"内核事件");
        v.procSnap.etwActive=true;v.procRows[0].netBps=0;hover(Page::Processes,775,83,nullptr);
        v.startupSnap.items.emplace_back();v.startupSnap.items[0].name=L"Example";v.startupOrder={0};
        hover(Page::Startup,554,83,L"发布者");hover(Page::Startup,956,83,L"目标");
        v.samplingFailed=true;hover(Page::Home,1012,19,nullptr);
        v.samplingFailed=false;v.shutdownDeadline=GetTickCount64()+30000;v.pinDrillActive=true;
        hover(Page::Home,1012,19,nullptr);
        v.shutdownDeadline=0;v.pinDrillActive=false;v.attribution=true;
        hover(Page::Home,1012,19,L"CPU 温度");
        v.attribution=false;hover(Page::Home,-1,-1,nullptr);
    }
    {
        const auto checks=verifyProcMetaCache(dir);
        test(checks.loaded&&checks.replaced,"metadata: real replacement at same path invalidates local and shared entries");
        test(checks.missing&&checks.recovered,"metadata: missing file evicts old name and icon, retry recovers in same session");
        test(checks.stopped,"metadata: worker stopped between extraction and shared commit cannot write late result");
        test(checks.resources,"metadata: transient resource failure with unchanged stamp retries without caching a placeholder");
    }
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

    // 2. 配置持久化测试（含纵向拉伸 ExtraH 与 16Pin 默认关机关闭）
    {
        auto dest=dir+L"\\settings.ini";
        Options opts(false);opts.file=dest;opts.save=true;View v;
        WritePrivateProfileStringW(L"Display",L"Interval",L"2",dest.c_str());
        WritePrivateProfileStringW(L"Display",L"Seconds",L"60",dest.c_str());
        WritePrivateProfileStringW(L"Display",L"X",L"2450",dest.c_str());
        opts.load(v);
        test(v.intervalMs==500&&v.span==30&&opts.x==2450&&!v.pinCfg.autoShutdown,"migrate legacy defaults & safe shutdown off");
        v.intervalMs=2000;v.span=60;v.profile=SensorMode::Paced;v.keepCovered=false;v.background=true;
        opts.extraH=360;v.pinCfg.autoShutdown=true;v.overviewGpus={1,0};v.themeMode=ThemeMode::Dark;
        opts.dirty=true;opts.write(v);
        Options opts2(false);opts2.file=dest;View saved;opts2.load(saved);
        test(saved.intervalMs==2000&&saved.span==60&&saved.profile==v.profile&&!saved.keepCovered&&saved.background&&
             opts2.extraH==360&&saved.pinCfg.autoShutdown&&saved.overviewGpus.size()==2&&saved.overviewGpus[0]==1&&
             saved.themeMode==ThemeMode::Dark,
             "v3.1 settings round trip including theme");
        // startup.h 纯逻辑与安全校验单元测试
        test(startup::isValidSidString(L"S-1-5-21-3335351623-3952041140-4091994161-1001")&&
             !startup::isValidSidString(L"S-1-5;calc.exe")&&!startup::isValidSidString(L""),
             "startup SID validation rejects malformed input");
        test(startup::sidShortHash(L"S-1-5-21-1-2-3-1001").size()==16&&
             startup::sidShortHash(L"S-1-5-21-1-2-3-1001")==startup::sidShortHash(L"S-1-5-21-1-2-3-1001")&&
             startup::sidShortHash(L"S-1-5-21-1-2-3-1001")!=startup::sidShortHash(L"S-1-5-21-1-2-3-1002"),
             "startup SID hash deterministic and distinct");
        test(startup::stripRunAsAdminFlag(L"~ RUNASADMIN").empty()&&
             startup::stripRunAsAdminFlag(L"RUNASADMIN").empty()&&
             startup::stripRunAsAdminFlag(L"~ HIGHDPIAWARE RUNASADMIN")==L"~ HIGHDPIAWARE"&&
             startup::stripRunAsAdminFlag(L"~ runasadmin WIN8RTM")==L"~ WIN8RTM"&&
             startup::stripRunAsAdminFlag(L"~ HIGHDPIAWARE")==L"~ HIGHDPIAWARE",
             "startup stripRunAsAdminFlag preserves unrelated compat flags");
        // 不同路径的相同与不同文件内容 SHA-256 校验（真正覆盖哈希逻辑）
        {
            auto fA=dir+L"\\sha_a.bin", fB=dir+L"\\sha_b.bin", fC=dir+L"\\sha_c.bin";
            {std::ofstream o(fA,std::ios::binary);o<<"CornerScope-SHA256-Test-Payload-01";}
            {std::ofstream o(fB,std::ios::binary);o<<"CornerScope-SHA256-Test-Payload-01";}
            {std::ofstream o(fC,std::ios::binary);o<<"CornerScope-SHA256-Test-Payload-02";}
            test(startup::sameFileContent(fA,fB)&&!startup::sameFileContent(fA,fC),
                 "startup SHA-256 distinguishes identical vs differing distinct files");
        }
        // 白名单托管目录清理测试：只删已知清单文件，绝不误删用户未知文件，非空目录保留
        {
            auto cleanDir=dir+L"\\clean_test";
            auto rtDir=cleanDir+L"\\runtime";
            std::filesystem::create_directories(rtDir);
            {std::ofstream o(cleanDir+L"\\CornerScope.exe");o<<"exe";}
            {std::ofstream o(rtDir+L"\\cupti64_13.dll");o<<"dll";}
            {std::ofstream o(cleanDir+L"\\user_notes.txt");o<<"keep_me";}
            startup::cleanupKnownManagedFiles(cleanDir);
            test(GetFileAttributesW((cleanDir+L"\\CornerScope.exe").c_str())==INVALID_FILE_ATTRIBUTES&&
                 GetFileAttributesW(rtDir.c_str())==INVALID_FILE_ATTRIBUTES&&
                 GetFileAttributesW((cleanDir+L"\\user_notes.txt").c_str())!=INVALID_FILE_ATTRIBUTES,
                 "startup whitelist cleanup removes managed files while preserving unknown files");
        }
        // totalPower 汇总、核显/NPU 防重算与数字电源语义单元测试
        {
            Hardware hw;
            GpuInfo d0{},d1{},ig{},np{};
            d0.kind=GpuKind::Discrete;d1.kind=GpuKind::Discrete;
            ig.kind=GpuKind::Integrated;np.kind=GpuKind::Npu;
            hw.gpus={d0,d1,ig,np};
            Sample sp;
            test(!good(sp.totalPower(&hw).watts),"totalPower NA when no sensors");
            sp.pkgW=105.0;sp.gpus.resize(4);
            sp.gpus[0].watts=555.0;sp.gpus[1].watts=22.0;sp.gpus[2].watts=18.0;sp.gpus[3].watts=9.0;
            auto ps=sp.totalPower(&hw);
            test(good(ps.watts)&&fabs(ps.watts-682.0)<0.01&&ps.source==PowerSource::CoreSum&&ps.hasCpu&&ps.gpuCount==2,
                 "totalPower sums CPU + discrete GPUs only without double-counting iGPU/NPU");
            sp.psuW=760.0;sp.psuSource=PowerSource::PsuOutput;
            auto pp=sp.totalPower(&hw);
            test(good(pp.watts)&&fabs(pp.watts-760.0)<0.01&&pp.fromPsu()&&pp.source==PowerSource::PsuOutput,
                 "totalPower prefers explicit digital PSU output reading");
        }
        // 跨进程原子交接闸门（HandoffGate）强线性化测试：先提交后裁决必接管；先超时放弃后晚到消息必拒绝不退出
        {
            test(SendMessageW(app.hwnd,CloseForHandoff,0,0)==0,"CloseForHandoff rejects invalid zero PID");
            test(SendMessageW(app.hwnd,CloseForHandoff,WPARAM(GetCurrentProcessId()),0)==0,"CloseForHandoff rejects self PID");
            app.shutdownInFlight.store(true);
            test(SendMessageW(app.hwnd,CloseForHandoff,WPARAM(4),0)==0,"CloseForHandoff rejects during active shutdown protection");
            app.shutdownInFlight.store(false);
            app.maint->inUac.store(true);
            test(SendMessageW(app.hwnd,CloseForHandoff,WPARAM(4),0)==0,"CloseForHandoff rejects during in-flight UAC maintenance");
            app.maint->inUac.store(false);
            test(IsWindow(app.hwnd)!=FALSE,"window stays alive after rejected handoffs");
            // 场景 A：旧实例先原子提交（即使之后写磁盘慢于 3 秒超时），新实例 finalizeNewDecision 必然返回 true 强制等待接管
            {
                startup::HandoffGate g1;
                const DWORD syntheticId=0x7FFF0001u;
                test(g1.create(syntheticId),"HandoffGate create A");
                test(startup::HandoffGate::tryOldCommit(syntheticId,true),"HandoffGate old commits atomically");
                test(g1.finalizeNewDecision(),"HandoffGate new sees commit and commits to wait (no double exit)");
            }
            // 场景 B：新实例先超时裁决放弃（置 Abort），旧实例晚到消息 tryOldCommit 必然返回 false 不销毁窗口
            {
                startup::HandoffGate g2;
                const DWORD syntheticId=0x7FFF0002u;
                test(g2.create(syntheticId),"HandoffGate create B");
                test(!g2.finalizeNewDecision(),"HandoffGate new aborts when uncommitted");
                test(!startup::HandoffGate::tryOldCommit(syntheticId,true),"HandoffGate late old commit blocked after abort (no double exit)");
            }
        }
    }

    // 3. 四档 16Pin 针脚电流安全状态机确定性单元测试（含 H01-H04/H06/H07/M11/L04 全面安全回归）
    {
        PinGuard guard;
        PinConfig cfg; // 8.0 / 9.2 / 12.5, hold 15s / cooldown 900s / crit hold 10s / repeat 10s / shutdown 30s
        auto mk=[](double a0,double a1,double a2,double a3,double a4,double a5,bool native=true){
            PinPower p{};p.available=true;p.trustedNative=native;p.amps={a0,a1,a2,a3,a4,a5};p.volts={12.1,12.1,12.1,12.1,12.1,12.1};
            p.totalAmps=a0+a1+a2+a3+a4+a5;p.totalWatts=p.totalAmps*12.1;return p;
        };
        // 绿色 & 黄色（仅变色不报警）
        auto pGreen=mk(4.0,4.1,4.0,4.2,4.1,4.0);
        auto pWarm=mk(8.5,8.6,8.4,8.7,8.5,8.6);
        test(pGreen.classify(cfg)==PinLevel::Safe&&pWarm.classify(cfg)==PinLevel::Warm,"pin green/warm classification");
        for(ULONGLONG t=1000;t<=60000;t+=1000) {
            auto ev=guard.evaluate(0,pWarm,cfg,t);
            test(!ev.riskNotify&&!ev.critNotify&&!ev.executeShutdown,"warm level never notifies");
        }
        // 第三档红线边界 9.1 <-> 9.3 快速抖动防骚扰
        auto pRisk=mk(8.2,8.1,9.35,8.0,8.1,8.2);
        auto pBorder=mk(8.2,8.1,9.10,8.0,8.1,8.2); // 仍在 8.8~9.2 迟滞带内
        test(pRisk.classify(cfg)==PinLevel::Risk,"pin risk classification");
        int riskHits=0;
        for(ULONGLONG t=61000;t<=81000;t+=1000) {
            auto ev=guard.evaluate(0,(t/1000)%2==0?pRisk:pBorder,cfg,t);
            if(ev.riskNotify)riskHits++;
        }
        test(riskHits==1,"risk notifies once after 15s hold despite border jitter");
        // 15 分钟冷却期内继续超线绝不重复打扰
        int coolHits=0;
        for(ULONGLONG t=82000;t<=960000;t+=2000) {
            auto ev=guard.evaluate(0,pRisk,cfg,t);
            if(ev.riskNotify)coolHits++;
        }
        test(coolHits==0,"risk respects 15-minute anti-spam cooldown");
        // 15 分钟后再报一次
        bool repeatHit=false;
        for(ULONGLONG t=962000;t<=1010000;t+=2000) {
            if(guard.evaluate(0,pRisk,cfg,t).riskNotify)repeatHit=true;
        }
        test(repeatHit,"risk repeats after 15-minute cooldown");
        // M11：虚接断针精准置位 openCircuit=true
        for(ULONGLONG t=1011000;t<=1021000;t+=1000)guard.evaluate(0,pGreen,cfg,t);
        auto pOpen=mk(4.2,4.1,0.05,4.3,4.2,4.1);
        auto peOpen=pOpen.evaluate(cfg);
        test(peOpen.level==PinLevel::Risk&&peOpen.openCircuit&&peOpen.worstPin==2,"M11 open-circuit pin detected with openCircuit flag");
        // 第四档深红黑 (>= 12.5A)：10s 触发，无冷却每 10s 急鸣，勾选开关后 30s 触发关机且 H07 仅提交一次不重复！
        cfg.autoShutdown=true;
        auto pCrit=mk(8.0,8.0,12.85,8.0,8.0,8.0,true);
        test(pCrit.classify(cfg)==PinLevel::Critical,"critical classification");
        int critHits=0, execHits=0;bool sawStart=false;
        for(ULONGLONG t=2000000;t<=2060000;t+=1000) {
            auto ev=guard.evaluate(0,pCrit,cfg,t);
            if(ev.critNotify)critHits++;
            if(ev.startShutdown)sawStart=true;
            if(ev.executeShutdown)execHits++;
        }
        test(critHits>=4&&sawStart&&execHits==1,"H07 critical repeats without cooldown and executes shutdown exactly once");

        // H06：AIDA64 非原生回退读数 (trustedNative=false) 可提醒，但绝不启动/执行自动关机！
        {
            PinGuard gAida;
            auto pAidaCrit=mk(8.0,8.0,13.50,8.0,8.0,8.0,false);
            int aidaCrit=0, aidaStart=0, aidaExec=0;
            for(ULONGLONG t=1000;t<=60000;t+=1000) {
                auto ev=gAida.evaluate(0,pAidaCrit,cfg,t);
                if(ev.critNotify)aidaCrit++;
                if(ev.startShutdown)aidaStart++;
                if(ev.executeShutdown)aidaExec++;
            }
            test(aidaCrit>=4&&aidaStart==0&&aidaExec==0,"H06 AIDA64 fallback never arms or executes auto-shutdown");
        }
        // H01：双卡同时进入高危倒计时，取消全部后两张卡均绝不执行关机！
        {
            PinGuard gDual;
            for(ULONGLONG t=1000;t<=25000;t+=1000) {
                gDual.evaluate(0,pCrit,cfg,t);
                if(t>=10000)gDual.evaluate(1,pCrit,cfg,t);
            }
            test(gDual.st[0].shutdownDeadline>0&&gDual.st[1].shutdownDeadline>0&&
                 gDual.st[0].shutdownDeadline<gDual.st[1].shutdownDeadline,"H01 dual-GPU both armed with GPU 0 earliest");
            gDual.cancelAllShutdowns(26000);
            int execAfterCancel=0;
            for(ULONGLONG t=27000;t<=80000;t+=1000) {
                if(gDual.evaluate(0,pCrit,cfg,t).executeShutdown)execAfterCancel++;
                if(gDual.evaluate(1,pCrit,cfg,t).executeShutdown)execAfterCancel++;
            }
            test(execAfterCancel==0&&!gDual.hasActiveShutdown(),"H01 cancelAllShutdowns disarms both GPUs cleanly");
        }
        // H02：锁屏/休眠断采 60 秒后恢复首帧仍高危，过期倒计时已被重置绝不立刻关机！
        {
            PinGuard gGap;
            for(ULONGLONG t=1000;t<=20000;t+=1000)gGap.evaluate(0,pCrit,cfg,t);
            test(gGap.st[0].shutdownDeadline>0,"H02 armed before sleep gap");
            auto evAfterGap=gGap.evaluate(0,pCrit,cfg,90000,true,500);
            test(!evAfterGap.executeShutdown&&gGap.st[0].shutdownDeadline==0,"H02 gap clears stale deadline on wake");
        }
        // H03：关闭自动关机开关立刻解除已有倒计时，越过原截止时间再重开绝不立刻关机！
        {
            PinGuard gOff;
            for(ULONGLONG t=1000;t<=20000;t+=1000)gOff.evaluate(0,pCrit,cfg,t);
            test(gOff.st[0].shutdownDeadline>0,"H03 armed before toggling off");
            PinConfig cfgOff=cfg;cfgOff.autoShutdown=false;
            gOff.clearAllShutdowns();
            for(ULONGLONG t=21000;t<=60000;t+=1000)gOff.evaluate(0,pCrit,cfgOff,t);
            auto evReopen=gOff.evaluate(0,pCrit,cfg,61000);
            test(!evReopen.executeShutdown&&gOff.st[0].shutdownDeadline==61000+ULONGLONG(cfg.shutdownDelaySec)*1000ull,
                 "H03 re-enabling auto-shutdown starts fresh full countdown");
        }
        // H06 + H02：原生高危倒计时启动后切到同样高危的 AIDA64 回退读数必须立刻解除旧倒计时，恢复原生后重新连续确认！
        {
            PinGuard gMix;
            auto pAidaCrit=mk(8.0,8.0,13.50,8.0,8.0,8.0,false);
            for(ULONGLONG t=1000;t<=20000;t+=1000)gMix.evaluate(0,pCrit,cfg,t);
            test(gMix.st[0].shutdownDeadline>0,"H06 native armed before fallback switch");
            gMix.evaluate(0,pAidaCrit,cfg,21000);
            test(gMix.st[0].shutdownDeadline==0&&gMix.st[0].nativeCritStartMs==0,"H06 switching to fallback clears native deadline immediately");
            auto evBack=gMix.evaluate(0,pCrit,cfg,55000);
            test(!evBack.executeShutdown&&gMix.st[0].shutdownDeadline==0,"H06 returning to native must re-confirm hold instead of instant shutdown");
        }
        // H07：关机提交失败后调用 onShutdownFailed 允许在 15 秒受控冷却后重新提交，期间不刷屏
        {
            PinGuard gRetry;
            for(ULONGLONG t=1000;t<=45000;t+=1000)gRetry.evaluate(0,pCrit,cfg,t);
            test(gRetry.st[0].shutdownSubmitted,"H07 initial shutdown submitted");
            gRetry.onShutdownFailed(46000);
            test(!gRetry.st[0].shutdownSubmitted&&!gRetry.evaluate(0,pCrit,cfg,50000).startShutdown,"H07 retry respects 15s cooldown after failure");
            bool reArmed=false;
            for(ULONGLONG t=51000;t<=70000;t+=1000)if(gRetry.evaluate(0,pCrit,cfg,t).startShutdown)reArmed=true;
            test(reArmed,"H07 controlled retry re-arms after 15s cooldown");
        }
        // H04：autoShutdown=false 时真实高危告警（含批次中途出现又恢复）也必须立即中止演习并禁止启动演习
        {
            const uint64_t testReader=41;
            const auto oldReader=app.feed.activeReader.exchange(testReader);
            auto bindFake=[&](Sample& frame,int count,bool reverse=false) {
                frame.readerGeneration=testReader;
                frame.gpus.resize(count);
                for(int i=0;i<count;i++)frame.gpus[i].identity=verifyCard((reverse?count-1-i:i)+101).identity();
            };
            app.data.series.clear();
            app.v.pinCfg.autoShutdown=false;
            app.pinGuard=PinGuard{};
            app.startPinDrill(2);
            test(app.drillMode==2&&app.v.pinDrillActive,"H04 drill active before real critical");
            Sample s1;s1.ms=100000;s1.intervalMs=500;s1.epoch=app.feed.epoch.load();bindFake(s1,1);s1.gpus[0].pins=pCrit;
            Sample s2;s2.ms=100500;s2.intervalMs=500;s2.epoch=app.feed.epoch.load();bindFake(s2,1);s2.gpus[0].pins=pGreen;
            app.data.series.push_back(s1);app.data.series.push_back(s2);
            app.evaluatePinsBatch(2,100600);
            test(app.drillMode==0&&!app.v.pinDrillActive,"H04 mid-batch real critical aborts drill even after recovering");
            app.data.series.push_back(s1);
            app.evaluatePinsBatch(1,100200);
            app.startPinDrill(1);
            test(app.drillMode==0,"H04 refuses starting drill while real critical active");
            // H02/H06 批处理撤销：前帧到期但后帧恢复安全，直接断言最终执行掩码 == 0（旧版会返回 1u）
            app.pinGuard=PinGuard{};app.data.series.clear();app.v.pinCfg.autoShutdown=true;
            uint64_t ep=app.feed.epoch.load();
            for(ULONGLONG t=1000;t<=40000;t+=1000){Sample st;st.ms=t;st.intervalMs=1000;st.epoch=ep;bindFake(st,1);st.gpus[0].pins=pCrit;app.data.series.push_back(st);}
            uint32_t mArm=app.evaluatePinsBatch(app.data.series.size(),40100);
            test(mArm==0u&&app.v.shutdownDeadline>0,"H02/H06 armed before batch expire+recover");
            Sample sExp;sExp.ms=41500;sExp.intervalMs=1000;sExp.epoch=ep;bindFake(sExp,1);sExp.gpus[0].pins=pCrit;
            Sample sSafe;sSafe.ms=42000;sSafe.intervalMs=1000;sSafe.epoch=ep;bindFake(sSafe,1);sSafe.gpus[0].pins=pGreen;
            app.data.series.push_back(sExp);app.data.series.push_back(sSafe);
            uint32_t mCancel=app.evaluatePinsBatch(2,42100);
            test(mCancel==0u&&!app.pinGuard.st[0].shutdownSubmitted&&app.v.shutdownDeadline==0,"H02/H06 batch returns zero exec mask when latest sample recovers");
            // 暂停/锁屏旧代次样本或过期样本直接返回 0 执行掩码，绝不触发过期关机
            app.pinGuard=PinGuard{};app.data.series.clear();
            for(ULONGLONG t=1000;t<=40000;t+=1000){Sample st;st.ms=t;st.intervalMs=1000;st.epoch=ep;bindFake(st,1);st.gpus[0].pins=pCrit;app.data.series.push_back(st);}
            app.evaluatePinsBatch(app.data.series.size(),40100);
            Sample sLate;sLate.ms=41500;sLate.intervalMs=1000;sLate.epoch=ep;bindFake(sLate,1);sLate.gpus[0].pins=pCrit;
            app.data.series.push_back(sLate);
            uint32_t mStale=app.evaluatePinsBatch(1,90000); // 迟到近 50 秒
            test(mStale==0u&&!app.pinGuard.hasActiveShutdown(),"H02 stale sample relative to wall clock rejected with zero exec mask");
            // 系统取消关机（WM_ENDSESSION FALSE）解除 shutdownInFlight 永久锁死并清空未落盘日志
            app.shutdownInFlight.store(true);app.shutdownSubmittedAtMs=50000;app.pendingShutdownLog=L"pending";
            app.pinGuard.st[0].shutdownSubmitted=true;
            uint64_t tokBefore=app.shutdownToken.load();
            SendMessageW(app.hwnd,WM_ENDSESSION,FALSE,0);
            test(!app.shutdownInFlight.load()&&app.pendingShutdownLog.empty()&&!app.pinGuard.st[0].shutdownSubmitted&&
                 app.shutdownToken.load()>tokBefore,"H07 WM_ENDSESSION(FALSE) cancels token, lock and fake log");
            // ExecutePowerOff 过期壁钟(>3s)必须放弃且清空草稿日志
            app.shutdownInFlight.store(true);
            uint64_t tokNow=app.shutdownToken.fetch_add(1ull)+1ull;
            app.shutdownArmedEpoch=app.feed.epoch.load();
            app.shutdownArmedAtMs=GetTickCount64()>5000ull?GetTickCount64()-5000ull:0ull;
            app.shutdownArmedMask=1u;
            app.shutdownDraftLog=L"draft_should_discard";
            app.pendingShutdownLog.clear();
            app.v.pinCfg.autoShutdown=true;
            app.pinGuard.st[0].critStartMs=1000;app.pinGuard.st[0].nativeCritStartMs=1000;app.pinGuard.st[0].shutdownSubmitted=true;
            SendMessageW(app.hwnd,ExecutePowerOff,WPARAM(tokNow),0);
            test(!app.shutdownInFlight.load()&&!app.powerOffRequested&&app.pendingShutdownLog.empty()&&app.shutdownDraftLog.empty(),
                 "ExecutePowerOff discards stale wake and clears draft log without poweroff");
            // ExecutePowerOff 严格核对原触发掩码：GPU 0 已恢复安全，即使 GPU 1 刚进高危（未到期）也绝不误触发关机！
            app.pinGuard=PinGuard{};
            app.shutdownInFlight.store(true);
            tokNow=app.shutdownToken.fetch_add(1ull)+1ull;
            app.shutdownArmedEpoch=app.feed.epoch.load();
            app.shutdownArmedAtMs=GetTickCount64();
            app.shutdownArmedSampleMs=app.shutdownArmedAtMs;app.shutdownReader=testReader;
            app.pinGuard.identities[0]=app.shutdownTargets[0]=verifyCard(101).identity();
            app.pinGuard.identities[1]=verifyCard(102).identity();
            app.shutdownArmedMask=1u; // 原触发卡为 GPU 0
            app.shutdownDraftLog=L"draft_gpu0";
            app.pendingShutdownLog.clear();
            app.pinGuard.st[0].shutdownSubmitted=false; // GPU 0 已恢复或切换至回退
            app.pinGuard.st[1].critStartMs=GetTickCount64(); // GPU 1 刚进高危未到期
            SendMessageW(app.hwnd,ExecutePowerOff,WPARAM(tokNow),0);
            test(app.lastDecision==App::ShutdownDecision::LostTarget&&!app.shutdownInFlight.load()&&!app.powerOffRequested&&app.pendingShutdownLog.empty()&&app.shutdownDraftLog.empty(),
                 "ExecutePowerOff rejects when armed GPU recovered even if another GPU just entered critical");
            // 60 秒超时放弃在途关机时必须同步清空 pendingShutdownLog（防后续独立关机误记）
            app.pinGuard=PinGuard{};app.data.series.clear();
            app.shutdownInFlight.store(true);app.shutdownSubmittedAtMs=10000;app.pendingShutdownLog=L"stale_pending_log";
            Sample sNorm;sNorm.ms=75000;sNorm.intervalMs=500;sNorm.epoch=app.feed.epoch.load();bindFake(sNorm,1);sNorm.gpus[0].pins=pGreen;
            app.data.series.push_back(sNorm);
            app.evaluatePinsBatch(1,75100);
            test(!app.shutdownInFlight.load()&&app.pendingShutdownLog.empty(),"60s timeout abandonment clears pendingShutdownLog completely");

            // P0-1A：分离实测帧间隔与保护计划周期，3500/4000/4001ms 帧延迟绝不放宽 500ms 计划周期的 5000ms 安全过期上限！
            {
                bool allDelayedStaleRej=true;
                bool freshControlAccepted=false;
                const int testMeasured[3]={3500,4000,4001};
                for(int mi=0;mi<3;mi++) {
                    app.pinGuard=PinGuard{};app.data.series.clear();app.v.pinCfg.autoShutdown=true;
                    for(ULONGLONG t=1000;t<=40000;t+=500) {
                        Sample st;st.ms=t;st.intervalMs=500;st.actualElapsedMs=500;st.epoch=ep;
                        bindFake(st,1);st.gpus[0].pins=pCrit;app.data.series.push_back(st);
                    }
                    app.evaluatePinsBatch(app.data.series.size(),40100);
                    Sample sDue;sDue.ms=40000+ULONGLONG(testMeasured[mi]);
                    Feed::stampCadence(sDue,40000,500,500,false);
                    test(sDue.intervalMs==500&&sDue.actualElapsedMs==testMeasured[mi]&&sDue.gap==(mi==2),
                         "Feed cadence separates planned interval, elapsed time and true gaps");
                    sDue.epoch=ep;bindFake(sDue,1);sDue.gpus[0].pins=pCrit;
                    app.data.series.push_back(sDue);
                    // 批末读数年龄 7000ms > 5000ms 上限：旧 RC9 在 3500/4000ms 会放宽到 10.5s/12s 误接受！
                    uint32_t mRej=app.evaluatePinsBatch(1,sDue.ms+7000ull);
                    if(mRej!=0u||app.pinGuard.st[0].shutdownSubmitted||app.v.shutdownDeadline!=0)allDelayedStaleRej=false;
                }
                // 对照：同一 3500ms 实测延迟但在 4500ms 鲜活窗口内（<= 5000ms）正常通过并触发
                {
                    app.pinGuard=PinGuard{};app.data.series.clear();app.v.pinCfg.autoShutdown=true;
                    for(ULONGLONG t=1000;t<=40000;t+=500) {
                        Sample st;st.ms=t;st.intervalMs=500;st.actualElapsedMs=500;st.epoch=ep;
                        bindFake(st,1);st.gpus[0].pins=pCrit;app.data.series.push_back(st);
                    }
                    app.evaluatePinsBatch(app.data.series.size(),40100);
                    Sample sDue;sDue.ms=43500;Feed::stampCadence(sDue,40000,500,500,false);sDue.epoch=ep;
                    bindFake(sDue,1);sDue.gpus[0].pins=pCrit;
                    app.data.series.push_back(sDue);
                    uint32_t mOk=app.evaluatePinsBatch(1,43500+4500ull);
                    freshControlAccepted=(mOk==1u&&app.pinGuard.st[0].shutdownSubmitted);
                }
                test(allDelayedStaleRej&&freshControlAccepted,
                     "P0-1A measured frame delay (3500/4000/4001ms) never relaxes 500ms plan stale limit (5000ms) while fresh reading still triggers");

                // 通过真实消息分派检查执行前的判定结果，不用“日志已清空”代替授权是否通过。
                using D=App::ShutdownDecision;
                auto arm=[&](ULONGLONG age,ULONGLONG delay) {
                    app.pinGuard=PinGuard{};app.v.pinCfg.autoShutdown=true;
                    app.shutdownInFlight.store(true);
                    const auto token=++app.shutdownToken;
                    app.shutdownArmedEpoch=ep;app.shutdownReader=testReader;
                    app.shutdownArmedAtMs=90000-delay;app.shutdownArmedSampleMs=90000-age;
                    app.shutdownArmedPlanIntervalMs=500;app.shutdownArmedMask=1u;
                    app.shutdownSubmittedAtMs=90000-delay;
                    app.pinGuard.identities[0]=app.shutdownTargets[0]=verifyCard(101).identity();
                    app.shutdownDraftLog=L"test";app.pendingShutdownLog.clear();
                    auto& st=app.pinGuard.st[0];
                    st.critStartMs=st.nativeCritStartMs=1000;st.shutdownSubmitted=true;
                    st.lastSampleMs=app.shutdownArmedSampleMs;
                    app.lastDecision=D::Ignored;app.verifyDecisionTime=90000;
                    return token;
                };
                auto execute=[&](uint64_t token,D expected) {
                    SendMessageW(app.hwnd,ExecutePowerOff,WPARAM(token),0);
                    return app.lastDecision==expected&&!app.shutdownInFlight.load()&&!app.powerOffRequested&&
                           app.shutdownDraftLog.empty()&&app.pendingShutdownLog.empty();
                };
                test(execute(arm(5000,400),D::Allowed)&&execute(arm(5001,400),D::ExpiredSample),
                     "ExecutePowerOff accepts exact 5000ms and rejects 5001ms via distinct final decisions");
                test(execute(arm(4500,3000),D::Allowed)&&execute(arm(4500,3001),D::TimedOut),
                     "ExecutePowerOff independently enforces the exact 3000ms in-flight window");
                auto tok=arm(5100,2100);
                Sample fresh;bindFake(fresh,1);fresh.ms=88500;fresh.epoch=ep;fresh.gpus[0].pins=pCrit;
                Feed::stampCadence(fresh,app.pinGuard.st[0].lastSampleMs,500,500,false);
                app.data.series={fresh};app.evaluatePinsBatch(1,90000);
                test(!fresh.gap&&fresh.actualElapsedMs==3600&&app.shutdownArmedSampleMs==88500&&execute(tok,D::Allowed),
                     "continuous native critical sample of the original device refreshes final age with real cadence");
                tok=arm(6000,500);fresh.ms=89900;
                Feed::stampCadence(fresh,app.pinGuard.st[0].lastSampleMs,500,500,false);
                app.data.series={fresh};app.evaluatePinsBatch(1,90000);
                test(fresh.gap&&!app.shutdownInFlight.load()&&app.shutdownDecision(tok,90000)==D::Ignored,
                     "new critical reading after a genuine interruption cannot refresh an old authorization");
                tok=arm(200,100);app.pinGuard.identities[0].luid=202;
                test(execute(tok,D::LostTarget),"changed GPU identity cannot satisfy the original shutdown request");
                tok=arm(200,100);app.shutdownReader=testReader-1;
                test(execute(tok,D::LostTarget),"old Reader cannot complete shutdown after replacement");
                tok=arm(200,100);
                SendMessageW(app.hwnd,ExecutePowerOff,WPARAM(tok-1),0);
                test(app.lastDecision==D::Ignored&&app.shutdownInFlight.load()&&execute(tok,D::Allowed),
                     "delayed stale token cannot cancel a later valid decision");
                for(int kind=0;kind<4;kind++) {
                    tok=arm(1200,900);
                    Sample prior;bindFake(prior,1);prior.ms=89350;prior.epoch=ep;
                    prior.gpus[0].pins=(kind==1?pGreen:pCrit);
                    if(kind==2)prior.gpus[0].pins.trustedNative=false;
                    prior.gap=kind==3;
                    Sample next=prior;next.ms=89880;next.gap=false;next.gpus[0].pins=pCrit;
                    auto gate=std::make_shared<SyncEvents>();
                    app.feed.notified=true;
                    app.feed.publish(std::make_unique<Feed::Packet>(),std::move(prior));
                    std::atomic<bool> released{false};
                    app.feed.onMerging=[gate,&released] {
                        SetEvent(gate->entered);
                        released=WaitForSingleObject(gate->resume,2000)==WAIT_OBJECT_0;
                    };
                    std::thread producer([&]{app.feed.publish(std::make_unique<Feed::Packet>(),std::move(next));});
                    const bool hit=WaitForSingleObject(gate->entered,1500)==WAIT_OBJECT_0;
                    if(hit)SendMessageW(app.hwnd,ExecutePowerOff,WPARAM(tok),0);
                    const bool deferred=app.lastDecision==D::PendingSample&&app.deferredShutdownToken==tok;
                    SetEvent(gate->resume);producer.join();
                    app.feed.onMerging=nullptr;
                    SendMessageW(app.hwnd,NewSample,0,0);
                    const bool allowed=app.lastDecision==D::Allowed;
                    test(hit&&deferred&&released.load()&&allowed==(kind==0)&&
                         !app.shutdownInFlight.load()&&!app.deferredShutdownToken&&!app.feed.hasUnconsumedSamples(),
                         "interleaved publish defers shutdown; only uninterrupted native critical history keeps authorization");
                }
                for(auto pair:{std::pair<int,int>{5000,500},{2000,500},{500,5000},{5000,1000}}) {
                    Sample changed;changed.ms=90600;
                    Feed::stampCadence(changed,90000,pair.first,pair.second,false);
                    const int plan=min(pair.first,pair.second);
                    tok=arm(5001,300);app.shutdownArmedPlanIntervalMs=changed.intervalMs;
                    test(changed.intervalMs==plan&&changed.actualElapsedMs==600&&execute(tok,D::ExpiredSample),
                         "changed sampling rate and burst never extend the 5000ms validity of a transition frame");
                }
                tok=arm(5001,300);app.shutdownArmedPlanIntervalMs=5000;
                test(execute(tok,D::ExpiredSample),"fast live setting also constrains an already armed slow sample");
                app.verifyDecisionTime=0;
            }

            // P0-1B：GPU 拓扑变更（双卡变单卡、单卡变空、换序）立即失效消失槽位旧保护状态；双空集合不设 gap 断线！
            {
                Feed::GpuIdStamp gA{{101,0},true}, gB{{202,0},true};
                bool emptyEq=Feed::sameGpuStamps({},{});
                bool drop2to1=!Feed::sameGpuStamps({gA,gB},{gA});
                bool drop1to0=!Feed::sameGpuStamps({gA},{});
                bool swapOrder=!Feed::sameGpuStamps({gA,gB},{gB,gA});
                test(emptyEq&&drop2to1&&drop1to0&&swapOrder,
                     "P0-1B sameGpuStamps keeps continuous empty GPU sets intact while flagging 2->1, 1->0, and reordered GPUs");

                // 双卡变单卡：GPU 1 建起倒计时后消失（即使 gap=false），槽位 1 保护计时与倒计时必须立刻清零！
                app.pinGuard=PinGuard{};app.data.series.clear();app.v.pinCfg.autoShutdown=true;
                for(ULONGLONG t=1000;t<=15000;t+=1000) {
                    Sample st;st.ms=t;st.intervalMs=1000;st.epoch=ep;
                    bindFake(st,2);st.gpus[0].pins=pGreen;st.gpus[1].pins=pCrit;
                    app.data.series.push_back(st);
                }
                app.evaluatePinsBatch(app.data.series.size(),15100);
                bool gpu1Armed=(app.pinGuard.st[1].shutdownDeadline!=0&&app.v.shutdownDeadline!=0&&app.v.shutdownGpu==1);
                Sample sDrop1;sDrop1.ms=16000;sDrop1.intervalMs=1000;sDrop1.gap=false;sDrop1.epoch=ep;
                bindFake(sDrop1,1);sDrop1.gpus[0].pins=pGreen;
                app.data.series.push_back(sDrop1);
                app.evaluatePinsBatch(1,16100);
                bool gpu1Cleared=(app.pinGuard.st[1].critStartMs==0&&app.pinGuard.st[1].nativeCritStartMs==0&&
                                  app.pinGuard.st[1].shutdownDeadline==0&&app.v.shutdownDeadline==0);

                // 单卡变空集合：GPU 0 建起倒计时后下一帧无任何 GPU，槽位 0 保护状态立刻清空！
                app.pinGuard=PinGuard{};app.data.series.clear();
                for(ULONGLONG t=1000;t<=15000;t+=1000) {
                    Sample st;st.ms=t;st.intervalMs=1000;st.epoch=ep;
                    bindFake(st,1);st.gpus[0].pins=pCrit;
                    app.data.series.push_back(st);
                }
                app.evaluatePinsBatch(app.data.series.size(),15100);
                bool gpu0Armed=(app.pinGuard.st[0].shutdownDeadline!=0&&app.v.shutdownDeadline!=0);
                Sample sEmpty;sEmpty.ms=16000;sEmpty.intervalMs=1000;sEmpty.gap=true;sEmpty.epoch=ep;
                app.data.series.push_back(sEmpty);
                app.evaluatePinsBatch(1,16100);
                bool gpu0Cleared=(app.pinGuard.st[0].critStartMs==0&&app.pinGuard.st[0].shutdownDeadline==0&&app.v.shutdownDeadline==0);

                // 双卡换序（触发 gap=true）：原有 GPU 0/1 全部槽位清空并从新序重新计时
                app.pinGuard=PinGuard{};app.data.series.clear();
                for(ULONGLONG t=1000;t<=15000;t+=1000) {
                    Sample st;st.ms=t;st.intervalMs=1000;st.epoch=ep;
                    bindFake(st,2);st.gpus[0].pins=pGreen;st.gpus[1].pins=pCrit;
                    app.data.series.push_back(st);
                }
                app.evaluatePinsBatch(app.data.series.size(),15100);
                Sample sSwap;sSwap.ms=16000;sSwap.intervalMs=1000;sSwap.gap=true;sSwap.epoch=ep;
                bindFake(sSwap,2,true);sSwap.gpus[0].pins=pCrit;sSwap.gpus[1].pins=pGreen;
                app.data.series.push_back(sSwap);
                app.evaluatePinsBatch(1,16100);
                bool swapReset=(app.pinGuard.st[1].critStartMs==0&&app.pinGuard.st[1].shutdownDeadline==0&&
                                app.pinGuard.st[0].shutdownDeadline==0&&app.v.shutdownDeadline==0);

                test(gpu1Armed&&gpu1Cleared&&gpu0Armed&&gpu0Cleared&&swapReset,
                     "P0-1B GPU disappearance (2->1, 1->0) and reorder immediately invalidate stale protection slots");
            {
                PinGuard guard;
                Sample pair;bindFake(pair,2);
                guard.bindDevices(pair);
                auto& original=guard.st[0];
                original.critStartMs=95000;original.lastRiskNotifyMs=92000;
                original.lastCritNotifyMs=99000;original.retryShutdownAfterMs=115000;
                guard.cancelAllShutdowns(100000);
                guard.resetAllTimings();
                guard.bindDevices(pair);
                test(guard.st[0].cancelUntilMs==400000&&guard.st[0].lastRiskNotifyMs==92000,
                     "same GPU retains cancellation and notification cooldown across a brief sampling gap");
                std::swap(pair.gpus[0],pair.gpus[1]);
                guard.bindDevices(pair);
                const auto& moved=guard.st[1];
                const auto& fresh=guard.st[0];
                test(moved.cancelUntilMs==400000&&moved.lastRiskNotifyMs==92000&&moved.lastCritNotifyMs==99000&&
                     moved.retryShutdownAfterMs==115000&&!fresh.cancelUntilMs&&!fresh.retryShutdownAfterMs&&
                     !fresh.lastRiskNotifyMs&&!fresh.lastCritNotifyMs,
                     "reorder moves all cooldowns with the original GPU, even for identical models");
                for(ULONGLONG now=102000;now<=112000;now+=1000) {
                    guard.evaluate(0,pCrit,app.v.pinCfg,now);guard.evaluate(1,pCrit,app.v.pinCfg,now);
                }
                test(guard.st[0].shutdownDeadline==142000&&!guard.st[1].shutdownDeadline,
                     "replacement GPU starts its own ten-second hold and does not inherit a 288-second delay");
                pair.gpus.resize(1);guard.bindDevices(pair);
                pair.gpus.resize(2);pair.gpus[1].identity.luid=303;guard.bindDevices(pair);
                test(!guard.st[1].cancelUntilMs&&!guard.st[1].lastRiskNotifyMs&&!guard.st[1].retryShutdownAfterMs,
                     "disappearing GPU cannot leave notification, cancellation or retry cooldowns in its slot");
                guard.st[1].cancelUntilMs=500000;pair.gpus[1].identity={};guard.bindDevices(pair);
                bool missing=!guard.st[1].cancelUntilMs&&!guard.identities[1].valid();
                pair.gpus[1].identity=pair.gpus[0].identity;guard.bindDevices(pair);
                test(missing&&!guard.identities[0].valid()&&!guard.identities[1].valid(),
                     "missing and duplicate GPU identities clear protection state");
            }
            {
                PinGuard guard;
                Sample one;bindFake(one,1);guard.bindDevices(one);
                guard.st[0].critStartMs=99000;guard.cancelAllShutdowns(100000);
                const auto key=one.gpus[0].identity;
                for(int i=0;i<3;i++) {
                    auto& id=one.gpus[0].identity;
                    if(i==0)id.uuid={};
                    if(i==1)id.astral=false;
                    if(i==2)id.pciKnown=false;
                    guard.bindDevices(one);
                    const bool suspended=!guard.identities[0].controlReady();
                    id=key;guard.bindDevices(one);
                    test(suspended&&guard.st[0].cancelUntilMs==400000,
                         "transient UUID, pin probe or PCI loss keeps the same card cancellation without authorizing writes");
                }
                one.gpus[0].identity.uuid={};guard.bindDevices(one);
                one.gpus[0].identity=key;one.gpus[0].identity.uuid[0]='X';guard.bindDevices(one);
                test(!guard.st[0].cancelUntilMs,"a conflicting UUID after missing evidence cannot inherit old cooldowns");
            }
            {
                struct PowerSpy {
                    Hardware hw;
                    vector<VerifyPowerCall> calls;
                    const Hardware& hardware()const{return hw;}
                    std::function<void()> query;
                    bool throttleGpuPower(int i,const GpuIdentity& id,uint64_t gen,const std::function<bool()>& authorized){
                        if(query)query();
                        if(!authorized())return false;
                        calls.push_back({calls.size()+1,gen,i,id});return true;
                    }
                } spy;
                spy.hw.gpus={verifyCard(101),verifyCard(102)};
                Feed& f=app.feed;
                app.pinGuard={};app.data.series.clear();
                for(ULONGLONG now=1000;now<=42000;now+=1000){
                    Sample s;bindFake(s,2);s.ms=now;s.epoch=ep;
                    s.gpus[0].pins=pCrit;s.gpus[1].pins=pGreen;app.data.series.push_back(s);
                }
                f.handoffPark.store(true);f.retireReader();
                auto pending=app.evaluatePinsBatch(app.data.series.size(),42100);
                bool parked=!pending&&app.pinGuard.hasActiveShutdown()&&!app.shutdownInFlight.load()&&
                            !f.requestThrottleMask(1,app.data.series.back(),app.v.pinCfg)&&!f.throttleMask.load();
                f.cancelHandoffHold();
                f.activeReader.store(testReader+1);
                std::swap(spy.hw.gpus[0],spy.hw.gpus[1]);
                Sample resume;bindFake(resume,2,true);resume.ms=43000;resume.epoch=ep;
                resume.readerGeneration=testReader+1;resume.gpus[0].pins=pCrit;resume.gpus[1].pins=pGreen;
                app.data.series.push_back(resume);
                const auto resumed=app.evaluatePinsBatch(1,43100);
                f.runPendingThrottle(spy,testReader+1);
                test(parked&&!resumed&&!app.pinGuard.hasActiveShutdown()&&spy.calls.empty()&&verifyPowerCalls().calls==0,
                     "parked backlog crosses the real shutdown deadline; reordered replacement never consumes old power requests");
                Sample request=resume;request.ms=GetTickCount64();
                f.rememberPins(request);
                bool queued=f.requestThrottleMask(1,request,app.v.pinCfg);
                f.activeReader.store(testReader+2);
                f.runPendingThrottle(spy,testReader+2);
                request.readerGeneration=testReader+2;
                f.rememberPins(request);
                queued=queued&&f.requestThrottleMask(1,request,app.v.pinCfg);
                std::swap(spy.hw.gpus[0],spy.hw.gpus[1]);
                f.runPendingThrottle(spy,testReader+2);
                test(queued&&spy.calls.empty()&&!f.throttleOkMask.load()&&verifyPowerCalls().calls==0,
                     "queued power control rejects stale Reader and wrong device before the hardware boundary");
                std::swap(spy.hw.gpus[0],spy.hw.gpus[1]);
                queued=f.requestThrottleMask(1,request,app.v.pinCfg);
                Sample cool=request;cool.ms++;cool.gpus[0].pins=pGreen;
                f.rememberPins(cool);
                f.runPendingThrottle(spy,testReader+2);
                test(queued&&spy.calls.empty()&&!f.throttleOkMask.load()&&verifyPowerCalls().calls==0,
                     "a newer safe producer sample blocks power control before UI consumes it");
                request.ms=GetTickCount64()-300;f.rememberPins(request);
                cool.ms=request.ms+100;f.rememberPins(cool);
                auto again=request;again.ms+=200;f.rememberPins(again);
                queued=f.requestThrottleMask(1,request,app.v.pinCfg);
                f.runPendingThrottle(spy,testReader+2);
                test(queued&&spy.calls.empty(),"an intervening safe sample revokes power even after a subsequent critical sample");
                request.ms=GetTickCount64();f.rememberPins(request);
                int queryChecks=0;
                for(int fault=0;fault<3;fault++) {
                    spy.query=[&]{++queryChecks;
                        if(fault==0)f.clearPendingThrottle();
                        if(fault==1)f.pause.store(true);
                        if(fault==2)f.retireReader();
                    };
                    queued=f.requestThrottleMask(1,request,app.v.pinCfg);
                    f.runPendingThrottle(spy,testReader+2);
                    test(queued&&spy.calls.empty()&&queryChecks==fault+1,
                         "cancellation, suspension or Reader retirement during driver lookup stops the simulated write");
                    f.pause=false;f.activeReader=testReader+2;
                }
                spy.query=nullptr;
                request.ms=GetTickCount64();f.rememberPins(request);
                queued=f.requestThrottleMask(1,request,app.v.pinCfg);
                f.runPendingThrottle(spy,testReader+2);
                test(queued&&spy.calls.size()==1&&spy.calls[0].target==request.gpus[0].identity&&
                     spy.calls[0].generation==testReader+2&&spy.calls[0].gpuIndex==0&&f.throttleOkMask.load()==1&&
                     verifyPowerCalls().calls==0,"positive control records matching generation, slot and GPU in an isolated spy");
                f.clearPendingThrottle();
                f.activeReader.store(oldReader);
            }
            }
            app.opt.shutdownLog.clear();app.pendingShutdownLog.clear();app.shutdownSubmittedAtMs=0;
            app.v.pinCfg.autoShutdown=false;app.pinGuard=PinGuard{};app.data.series.clear();
        }
        // M11：虚接与过流组合故障同时置位 openCircuit 与 overCurrent
        {
            PinGuard gCombo;
            auto pCombo=mk(10.5,8.0,0.05,8.0,8.0,8.0,true);
            PinGuard::Event comboEv{};
            for(ULONGLONG t=1000;t<=20000;t+=1000) {
                auto e=gCombo.evaluate(0,pCombo,cfg,t);
                if(e.riskNotify)comboEv=e;
            }
            test(comboEv.riskNotify&&comboEv.openCircuit&&comboEv.overCurrent,"M11 combined open-circuit and over-current both flagged");
            const auto pair=pCombo.evaluate(cfg);
            test(pair.maxPin==0&&pair.minPin==2&&pair.worstPin==0&&pair.openCircuit&&
                 pair.maxAmps==10.5&&pair.minAmps==0.05,
                 "pin alert keeps the overcurrent pin P1 distinct from the low-current pin P3");
        }
        // L04：柔和警报 WAV 能量非静音检查（后半段有效振幅远高于静音阈值）
        {
            auto wav=buildAlertWav(false);
            const int16_t* pcm=reinterpret_cast<const int16_t*>(wav.data()+44);
            size_t n=(wav.size()-44)/2;
            double sumSq=0;
            for(size_t i=n/4;i<n*3/4;i++)sumSq+=double(pcm[i])*double(pcm[i]);
            double rms=sqrt(sumSq/double(n/2));
            test(rms>1200.0,"L04 soft alert WAV has audible sustained amplitude");
        }
    }

    // 4. 多卡 + 核显 + NPU 纵向拉伸与自动展开布局单元测试（覆盖全部 5 张示意图构型！）
    {
        Display multi; View mv; mv.cpuLabels=false;
        multi.hw.cpu=L"AMD Ryzen 9 9950X3D 16-Core Processor";
        multi.hw.cores=16;multi.hw.threads=32;multi.hw.isAmdCpu=true;
        multi.hw.installed=98304;
        multi.hw.ram={{L"G.SKILL DDR5",L"DIMM2",6000,48},{L"G.SKILL DDR5",L"DIMM4",6000,48}};
        for(unsigned i=0;i<4;i++)multi.hw.disk.push_back({fmt(L"NVMe SSD %u",i),fmt(L"%c:",L'C'+i),L"NVMe",L"SSD",i,2e12});
        multi.hw.nics={{L"Realtek 2.5GbE",L"LAN",1,false,2.5e9},{L"Intel Wi-Fi 7",L"Wi-Fi",2,true,2.4e9}};
        GpuInfo g0{};g0.name=L"ASUS ROG Astral RTX 5090";g0.shortLabel=L"GPU 0";g0.isNvidia=true;g0.hasAstral16Pin=true;g0.vramTotal=32768;g0.sharedLimit=49152;g0.encCount=3;g0.decCount=2;
        GpuInfo g1{};g1.name=L"NVIDIA GeForce RTX 5060 Ti";g1.shortLabel=L"GPU 1";g1.isNvidia=true;g1.hasAstral16Pin=false;g1.vramTotal=8192;g1.sharedLimit=49152;g1.encCount=1;g1.decCount=1;
        GpuInfo g2{};g2.name=L"AMD Radeon(TM) Graphics";g2.shortLabel=L"GPU 2";g2.kind=GpuKind::Integrated;g2.isNvidia=false;g2.vramTotal=512;g2.sharedLimit=49152;
        GpuInfo g3{};g3.name=L"Intel AI Boost NPU";g3.shortLabel=L"NPU 0";g3.kind=GpuKind::Npu;g3.isNvidia=false;g3.sharedLimit=49152;
        multi.hw.gpus={g0,g1,g2,g3};multi.hw.syncLegacyPrimary();
        for(int i=0;i<40;i++) {
            Sample t;t.ms=1000000ull+500*i;t.intervalMs=500;t.cpu=32;t.ghz=5.2;t.cpuT=68;t.aida=true;
            t.thread.fill(32);t.ram.total=98304;t.ram.used=39000;t.ram.pct=40;
            for(int d=0;d<4;d++)t.disk[d]={1e7,5e6,42,10};
            for(int n=0;n<2;n++)t.nics[n]={uint64_t(n+1),5e6,1e6,1e9,5e8};
            t.gpus.resize(4);
            for(int k=0;k<4;k++) {
                auto& gd=t.gpus[k];gd.load=20+k*10;gd.graphics=gd.load;gd.copy=2;gd.compute=15;
                gd.memory=k==0?8192:k==1?2048:k==2?256:NA;
                gd.shared=k==3?128:512;
                gd.temp=50+k*2;gd.watts=k==0?520:k==1?75:15;gd.enc={30,30,30};gd.dec={5,5};
                gd.unit.fill(25);gd.gpm.fill(25);gd.hasGpm=gd.collecting=true;gd.gpmAt=gd.detailAt=t.ms;
                if(k==0){gd.pins.available=true;gd.pins.amps={7.8,7.9,7.8,8.0,7.9,7.8};gd.pins.volts={12.1,12.1,12.1,12.1,12.1,12.1};gd.pins.totalAmps=47.2;gd.pins.totalWatts=571;}
            }
            t.gpu=t.gpus[0];
            multi.series.push_back(std::move(t));
        }
        // 双卡构型（AE 机：5090 + 5060Ti）：+200px 拉高图表保持 1 GPU，+500px 缩回图表并展开第 2 张 GPU
        {
            Hardware hw2=multi.hw;hw2.gpus={g0,g1};hw2.syncLegacyPrimary();
            auto h2Min=computeHomeLayout(hw2,mv,&multi.series.back(),620.f);
            auto h2_200=computeHomeLayout(hw2,mv,&multi.series.back(),820.f);
            auto h2_500=computeHomeLayout(hw2,mv,&multi.series.back(),1120.f);
            test(h2Min.gpus.size()==1&&h2Min.gpus[0].hasPinBar,"dual-GPU min shows 1 GPU with Astral 16Pin bar");
            test(h2_200.gpus.size()==1&&h2_200.gpus[0].h>h2Min.gpus[0].h+90.f,"dual-GPU +200px stretches charts while keeping 1 GPU");
            test(h2_500.gpus.size()==2&&h2_500.gpus[0].h<h2_200.gpus[0].h&&!h2_500.gpus[1].hasPinBar,"dual-GPU +500px shrinks chart back and expands 2nd GPU");
        }
        // 4 单元构型（2独显 + 1核显 + 1NPU）：最小尺寸 1 GPU + 滚动左栏；+380px 展开 2 GPU；+500px 空间足够顺延展开核显；+1000px 展开全部 4 单元且左栏无滚动
        auto slMin=computeSideLayout(multi.hw,620.f,0.f);
        auto hlMin=computeHomeLayout(multi.hw,mv,&multi.series.back(),620.f);
        test(slMin.scrollable&&slMin.hiddenBelow>0,"sidebar scrolls when devices exceed min height");
        test(hlMin.gpus.size()==1&&hlMin.gpus[0].hasPinBar,"min height shows 1 GPU with Astral 16Pin bar");
        auto hl200=computeHomeLayout(multi.hw,mv,&multi.series.back(),820.f);
        test(hl200.gpus.size()==1&&hl200.cpuH>hlMin.cpuH+70.f&&hl200.gpus[0].h>hlMin.gpus[0].h+90.f,"+200px stretches charts while keeping 1 GPU");
        auto hl380=computeHomeLayout(multi.hw,mv,&multi.series.back(),1000.f);
        test(hl380.gpus.size()==2&&hl380.gpus[0].h<hl200.gpus[0].h&&!hl380.gpus[1].hasPinBar,"+380px shrinks chart back and expands 2nd GPU");
        auto hl500=computeHomeLayout(multi.hw,mv,&multi.series.back(),1120.f);
        test(hl500.gpus.size()==3&&hl500.gpus[0].h<hl200.gpus[0].h,"+500px auto-expands compact iGPU when space fits");
        auto sl1000=computeSideLayout(multi.hw,1620.f,0.f);
        auto hl1000=computeHomeLayout(multi.hw,mv,&multi.series.back(),1620.f);
        test(!sl1000.scrollable&&hl1000.gpus.size()==4,"+1000px shows all 12 sidebar items and expands all 4 GPUs/iGPU/NPU");
        // 真实离屏光栅化验证 4 种拉伸高度 0 文字截断 + L01 切换 GPU 按钮绘制与命中精确一致
        auto& c=app.surface;
        for(int extra:{0,200,500,1000}) {
            if(extra==200) {
                auto& pins=multi.series.back().gpus[0].pins;
                pins.amps={10.50,8.0,0.05,8.0,8.0,8.0};pins.totalAmps=42.55;
            }
            c.begin(1120,620+extra);
            mv.logicalH=c.logicalHeight();
            render(c,multi,mv);c.end();
            test(c.clipped.empty(),extra==0?"multi-device min fits":extra==200?"multi-device +200 fits":extra==500?"multi-device +500 fits":"multi-device +1000 fits");
            if(extra==0) {
                Rect sw=mv.switcherRects[0];
                test(sw.w>50&&mv.hit(sw.x+sw.w*0.5f,sw.y+sw.h*0.5f,multi)==PickOverviewGpu&&
                     mv.hit(sw.x-25.f,sw.y+sw.h*0.5f,multi)!=PickOverviewGpu,"L01 GPU switcher hit matches exact rendered rect");
            }
            if(extra==200) {
                test(c.save(dir+L"\\combined-pin.png"),"combined alarm renders both labelled pins");
                multi.series.back().gpus[0].pins=multi.series.back().gpu.pins;
            }
            if(extra==500)c.save(dir+L"\\verify-multi-500.png");
            if(extra==1000)c.save(dir+L"\\verify-multi-1000.png");
        }
        // M04：切到 NPU/核显详情页时，activeGpuMask 仅含该非 N 卡，不含 N 卡位
        mv.page=Page::Gpu;mv.activeGpu=3;mv.bridge=false;
        test(mv.gpuRequests(multi).counters==(1u<<3),"M04 non-NVIDIA GPU detail page produces zero NVIDIA bits");
        mv.gpuGrid=false;
        auto first=detailGpuRect(0,mv.logicalH),second=detailGpuRect(1,mv.logicalH);
        test(mv.fixedGpuSlot(multi.hw,0)&&mv.hit(first.x+8,first.y+6,multi)==None&&
             mv.hit(second.x+8,second.y+6,multi)==PickSlot+1,
             "NPU fixed first chart has no picker, adjacent chart remains selectable");
        mv.activeGpu=0;
        test(!mv.fixedGpuSlot(multi.hw,0)&&mv.hit(first.x+8,first.y+6,multi)==PickSlot,
             "normal GPU retains its first module picker");
        // L03：点击第 4 块盘自动滚动进入视口
        app.data=multi;app.v.logicalH=620.f;
        app.action(PickDisk+3);
        test(app.v.page==Page::Disk&&app.v.focusDisk==3&&app.v.scroll>=1,"L03 clicking 4th disk scrolls it into view");
        app.data=Display{};app.v.page=Page::Home;app.v.scroll=0;
    }

    // 5. 原有滚动曲线无空列 + 署名渐显 + 交互点击测试（单卡兼容回归）
    {
        Display grid;View v;v.cpuLabels=false;v.show16Pin=false;
        grid.hw.threads=32;grid.hw.disk.resize(3);grid.hw.nics.resize(1);
        GpuInfo g0{};g0.name=L"GPU 0";g0.shortLabel=L"GPU 0";g0.isNvidia=true;g0.vramTotal=g0.sharedLimit=100;g0.encCount=3;g0.decCount=2;
        grid.hw.gpus={g0};grid.hw.syncLegacyPrimary();
        auto add=[&](int i){
            Sample t;t.ms=1000000ull+500*i+(i%3)*7;t.intervalMs=500;t.cpu=37;t.ghz=4.5;
            t.thread.fill(37);t.ram.total=100;t.ram.used=t.ram.pct=44;
            t.up=t.down=30;t.nics[0]={1ull,30,30,100,100};t.aida=true;
            for(auto& disk:t.disk)disk.active=42;
            GpuData g;g.load=g.graphics=g.copy=g.shared=g.memory=41;
            g.enc.fill(41);g.dec.fill(41);g.unit.fill(41);g.gpm.fill(41);
            g.hasGpm=g.collecting=true;g.gpmAt=t.ms-175;
            g.detailMs=4000;g.detailAt=1000000ull+500*(i/8*8)-183;
            t.gpu=g;t.gpus={g};
            grid.series.emplace_back(std::move(t));
            if(grid.series.size()>Feed::HistoryLimit)grid.series.pop_front();
        };
        for(int i=0;i<260;i++)add(i);
        auto& c=app.surface;
        auto raster=[&](int width){
            c.begin(width,int(lround(width*620./1120.)));v.logicalH=c.logicalHeight();render(c,grid,v);c.end();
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
        auto area=[](Rect cell,float h=17){cell.y+=h;cell.h-=h;return cell;};
        auto threadArea=[](int k){return Rect{263.f+(k%8)*105.5f,39.f+(k/8)*61.5f,102.5f,58.5f};};
        unsigned n=260;
        auto hl=computeHomeLayout(grid.hw,v,&grid.series.back(),620.f);
        for(int span:Spans)for(int w:Widths){
            v.span=span;v.page=Page::Home;int missing=0;
            for(int f=0;f<5;f++){
                add(n++);raster(w);
                for(int k=0;k<7;k++)missing+=holes({17.f,66.f+k*82,58,44});
                for(int k=0;k<32;k++)missing+=holes(threadArea(k));
                for(int k=0;k<int(hl.gpus[0].modules.size());k++)missing+=holes(area(homeGpuModuleRect(hl.gpus[0],k)));
            }
            if(missing)fprintf(report,"unfilled width=%d span=%d count=%d\n",w,span,missing);
            test(missing==0,"no blank columns while scrolling all overview graphs");
        }
        v.span=30;v.page=Page::Gpu;v.slots={Dram,Ray,Fma,Compute};raster(1328);
        for(int i=0;i<4;i++)test(holes(area(detailGpuRect(i),23))==0,"slow detail right and left edges");
    }

    // 6. 署名渐入渐出与链接点击核验
    app.action(About);
    test(app.v.attribution,"visible attribution at launch and on demand");
    {
        Fade f;f.start(0,255,200,1000);
        f.advance(1100);test(f.active()&&f.alpha>=127&&f.alpha<=128,"smooth fade midpoint");
        f.advance(1380);test(!f.active()&&f.alpha==255,"late ticks skip to fade endpoint");
        test(app.v.hit(434,564)==ProjectLink&&app.v.hit(779,589)==ProjectLink,"link covers displayed URL");
        test(app.v.hit(378,552)==CreditBody&&app.v.hit(700,543)==CreditBody,"credit blocks underlying graphs");
    }
    for(int w:Widths){
        app.action(ScaleBase+int(std::find(std::begin(Widths),std::end(Widths),w)-std::begin(Widths)));
        int opens=app.testOpens;
        auto oldPage=app.v.page;
        click(542,575);
        test(app.testOpens==opens+1&&app.testTarget==ProjectUrl&&app.v.page==oldPage,"URL opens once at each UI scale");
        draw(w,nullptr);
        test(app.surface.clipped.empty(),"attribution fits window");
    }
    app.action(ScaleBase+3);
    app.action(About);SendMessageW(app.hwnd,WM_TIMER,4,0);
    test(!app.v.attribution,"attribution timeout");

    // 6.5 面板尺寸切换不与网卡 ID 碰撞 + 底边 10px 抓手拖拽 + 演习模式安全校验
    {
        app.v.page=Page::Home;
        app.action(ScaleBase+0);
        RECT rs0{};GetWindowRect(app.hwnd,&rs0);
        test(app.v.page==Page::Home&&app.opt.scale==0&&(rs0.right-rs0.left)==Widths[0],"scale menu switches width without hijacking to Net page");
        app.action(ScaleBase+3);
        RECT rs3{};GetWindowRect(app.hwnd,&rs3);
        test(app.v.page==Page::Home&&app.opt.scale==3&&(rs3.right-rs3.left)==Widths[3],"scale menu switches back to 1328");
        RECT rc{};GetClientRect(app.hwnd,&rc);
        test(app.inBottomGrip(rc.bottom-4)&&!app.inBottomGrip(rc.bottom-30),"bottom grip hit zone");
        auto gripPt=MAKELPARAM(rc.right/2,rc.bottom-4);
        SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,gripPt);
        test(app.resizingBottom,"bottom drag starts on WS_POPUP without WS_THICKFRAME");
        SetWindowPos(app.hwnd,nullptr,0,0,rc.right,rc.bottom+180,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        SendMessageW(app.hwnd,WM_LBUTTONUP,0,gripPt);
        test(!app.resizingBottom&&app.opt.extraH>120,"bottom drag commits persisted ExtraH");
        RECT rc2{};GetClientRect(app.hwnd,&rc2);
        SendMessageW(app.hwnd,WM_LBUTTONDBLCLK,0,MAKELPARAM(rc2.right/2,rc2.bottom-3));
        test(app.opt.extraH==0,"double-click bottom grip resets height");
        app.startPinDrill(3);
        test(app.drillMode==3&&app.v.pinDrillActive&&app.v.shutdownDeadline>0,"critical drill arms safe countdown");
        app.action(AbortPinShutdown);
        test(app.drillMode==0&&!app.v.pinDrillActive&&app.v.shutdownDeadline==0,"abort button cancels drill cleanly");
    }

    // 7. 真机实采回归验证（包含夜神 16Pin 原生 I2C 读取与全项 CUPTI/GPM 验证）
    app.action(ProfileBase+int(profile));
    app.select(Page::Ram);
    const bool deep=profile>=SensorMode::Full;
    app.v.banner.clear();
    app.feed.start(app.hwnd);
    auto start=GetTickCount64();ULONGLONG last=0;
    size_t count=0,validPM=0,validFast=0,uniqueSlow=0,validPins=0,validNativePins=0,validFallbackPins=0;ULONGLONG lastSlow=0;
    size_t wanted=1+(seconds*1000+app.v.intervalMs-1)/app.v.intervalMs;
    while(GetTickCount64()-start<ULONGLONG(seconds+8)*1000) {
        MsgWaitForMultipleObjects(0,nullptr,FALSE,200,QS_ALLINPUT);pump();
        if(app.data.series.empty()||app.data.series.back().ms==last)continue;
        auto& t=app.data.series.back();last=t.ms;
        auto& g=t.gpu;auto& m=t.ram;
        fprintf(report,"%02zu  AIDA=%d GPUs=%zu CPU=%.2f GHz=%.3f T=%.0f RAM=%.0f/%.0f MB GPU0=%.2f VRAM=%.1f W=%.1f PINS=%d(native=%d,%.2fA) %s\n",
             count,t.aida,t.gpus.size(),t.cpu,t.ghz,t.cpuT,m.used,m.total,g.load,g.memory,g.watts,
             g.pins.available?1:0,g.pins.trustedNative?1:0,good(g.pins.totalAmps)?g.pins.totalAmps:0.,utf8(g.status).c_str());
        fflush(report);
        if(g.collecting)validPM++;
        if(g.hasGpm)validFast++;
        if(g.pins.available) {
            validPins++;
            if(g.pins.trustedNative)validNativePins++;
            else validFallbackPins++;
        }
        if(g.detailAt&&g.detailAt!=lastSlow){lastSlow=g.detailAt;uniqueSlow++;}
        draw(1328,nullptr);
        if(++count>=wanted)break;
    }
    const auto h=app.data.hw;
    test(count>=wanted,"sample cadence");
    if(app.data.series.empty()){fclose(report);return 12;}
    // 后面的异常恢复用例会清空并重新填充历史，固定本次测量的快照。
    const auto t=app.data.series.back();const auto& g=t.gpu;
    fprintf(report,"hardware %s | GPUs=%zu | Disks=%zu | NICs=%zu | Astral16Pin=%d\n",
            utf8(h.cpu).c_str(),h.gpus.size(),h.disk.size(),h.nics.size(),
            (!h.gpus.empty()&&h.gpus[0].hasAstral16Pin)?1:0);
    test(!h.gpus.empty()&&t.gpus.size()==h.gpus.size(),"multi-GPU hardware and sample sync");
    test(good(t.cpu)&&good(t.ghz),"CPU samples");
    test(good(g.graphics)&&good(g.copy)&&good(g.memory)&&good(g.temp)&&good(g.watts),"GPU engines/VRAM/NVML temp & power");
    if(!h.gpus.empty()&&h.gpus[0].hasAstral16Pin) {
        fprintf(report,"16Pin live: nativeFrames=%zu fallbackFrames=%zu totalFrames=%zu P1=%.2f P2=%.2f P3=%.2f P4=%.2f P5=%.2f P6=%.2f Total=%.2fA\n",
                validNativePins,validFallbackPins,count,
                g.pins.amps[0],g.pins.amps[1],g.pins.amps[2],g.pins.amps[3],g.pins.amps[4],g.pins.amps[5],g.pins.totalAmps);
        test(validPins==count&&validNativePins==count&&validFallbackPins==0&&g.pins.available&&g.pins.trustedNative&&good(g.pins.totalAmps)&&g.pins.totalAmps>0.5,
             "ROG Astral native I2C 16-pin current telemetry strictly 100% trustedNative with zero fallback");
    }
    if(deep) {
        test(validPM+2>=count&&g.collecting&&std::all_of(g.unit.begin(),g.unit.end(),good),"CUPTI device counters");
    }
    if(profile!=SensorMode::Windows)test(validFast+2>=count&&g.hasGpm,"NVML GPM coverage");

    auto gdiCount=[&](){
        SetLastError(ERROR_SUCCESS);
        auto n=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        if(!n) {
            fprintf(report,"GDI count unavailable, error=%lu\n",GetLastError());
            test(false,"GDI query must have a nonzero count for a GUI process");
        }
        return n;
    };
    // 7.5 进程管理与启动应用管理全量 P0/P1 强化回归测试（完整闭环 R01-R03 / H01-H08 / M01-M12 / L01-L05）
    {
        app.finishCredit(false); // 关闭第 7 节 CUPTI worker 启动触发的作者署名浮层，避免遮挡后续表格交互测试坐标
        // A. 纯逻辑分类、三大类分组、展开折叠、M12 严格弱序反例
        test(classifyProcess(L"chrome.exe",L"c:\\program files\\chrome.exe",L"c:\\windows\\",true,false,false)==ProcCategory::App,
             "v4 classifyProcess visible app");
        test(classifyProcess(L"explorer.exe",L"c:\\windows\\explorer.exe",L"c:\\windows\\",false,false,false)==ProcCategory::Windows&&
             classifyProcess(L"explorer.exe",L"c:\\windows\\explorer.exe",L"c:\\windows\\",false,false,true)==ProcCategory::App,
             "v4 classifyProcess explorer switches App vs Windows by open folder");
        test(classifyProcess(L"svchost.exe",L"c:\\windows\\system32\\svchost.exe",L"c:\\windows\\",false,false,false)==ProcCategory::Windows&&
             classifyProcess(L"agent.exe",L"d:\\tools\\agent.exe",L"c:\\windows\\",false,false,false)==ProcCategory::Background,
             "v4 classifyProcess Windows vs Background");

        DWORD mySess=0;ProcessIdToSessionId(GetCurrentProcessId(),&mySess);
        ProcSnapshot mock{};mock.atMs=1000;mock.totalProcesses=6;mock.etwActive=true;mock.vramSupported=true;
        ProcGroup gApp{};gApp.key=L"s1:path:chrome";gApp.name=L"Google Chrome";gApp.exePath=L"C:\\chrome.exe";gApp.sessionId=mySess;
        gApp.category=ProcCategory::App;gApp.cpuPct=12.0;gApp.memMB=800.0;gApp.vramMB=420.0;gApp.gpuPct=8.0;gApp.gpuEngine=L"GPU 0 - 3D";
        ProcItem c1{};c1.pid=1001;c1.createTime=50001;c1.sessionId=mySess;c1.imageLower=L"chrome.exe";c1.displayName=L"Google Chrome";c1.exePath=gApp.exePath;c1.cpuPct=7.0;c1.memMB=500.0;c1.vramMB=300.0;
        ProcItem c2{};c2.pid=1002;c2.createTime=50002;c2.sessionId=mySess;c2.imageLower=L"chrome.exe";c2.displayName=L"Google Chrome";c2.exePath=gApp.exePath;c2.cpuPct=5.0;c2.memMB=300.0;c2.vramMB=120.0;
        gApp.children={c1,c2};
        ProcGroup gBg{};gBg.key=L"s1:path:bg";gBg.name=L"MyWorker";gBg.exePath=L"D:\\bg.exe";gBg.sessionId=mySess;gBg.category=ProcCategory::Background;gBg.cpuPct=3.0;gBg.memMB=120.0;gBg.vramMB=0.0;
        ProcItem cb{};cb.pid=2001;cb.createTime=60001;cb.sessionId=mySess;cb.imageLower=L"bg.exe";cb.displayName=L"MyWorker";cb.exePath=gBg.exePath;gBg.children={cb};
        ProcGroup gExp{};gExp.key=L"s1:path:explorer";gExp.name=L"Windows 资源管理器";gExp.exePath=L"C:\\Windows\\explorer.exe";gExp.sessionId=mySess;
        gExp.category=ProcCategory::Windows;gExp.isExplorer=true;gExp.isShellExplorer=true;gExp.vramMB=52.0;
        ProcItem ce0{};ce0.pid=3000;ce0.createTime=70000;ce0.sessionId=mySess;ce0.imageLower=L"explorer.exe";ce0.displayName=gExp.name;ce0.exePath=gExp.exePath;ce0.isExplorer=true;ce0.isShellExplorer=false;
        ProcItem ce1{};ce1.pid=3001;ce1.createTime=70001;ce1.sessionId=mySess;ce1.imageLower=L"explorer.exe";ce1.displayName=gExp.name;ce1.exePath=gExp.exePath;ce1.isExplorer=true;ce1.isShellExplorer=true;
        gExp.children={ce0,ce1};
        ProcGroup gSys{};gSys.key=L"s0:kern:system";gSys.name=L"System";gSys.sessionId=0;gSys.category=ProcCategory::Windows;gSys.isProtected=true;gSys.vramMB=0.0;
        ProcItem cs{};cs.pid=4;cs.createTime=1;cs.sessionId=0;cs.imageLower=L"system";cs.displayName=L"System";cs.isProtected=true;gSys.children={cs};
        mock.groups={gSys,gBg,gApp,gExp};

        std::unordered_set<wstring> expSet;
        auto rowsName=buildProcDisplayRows(mock,ProcSortCol::Name,true,expSet);
        test(rowsName.size()==7&&rowsName[0].kind==ProcFlatRow::Kind::Header&&rowsName[0].category==ProcCategory::App&&
             rowsName[2].kind==ProcFlatRow::Kind::Header&&rowsName[2].category==ProcCategory::Background&&
             rowsName[4].kind==ProcFlatRow::Kind::Header&&rowsName[4].category==ProcCategory::Windows,
             "v4 Name sort partitions strictly into App / Background / Windows");
        expSet.insert(gApp.key);
        auto rowsExp=buildProcDisplayRows(mock,ProcSortCol::Name,true,expSet);
        test(rowsExp.size()==9&&rowsExp[2].kind==ProcFlatRow::Kind::Child&&rowsExp[3].kind==ProcFlatRow::Kind::Child,
             "v4 expanding multi-child group inserts sorted children");
        auto rowsVram=buildProcDisplayRows(mock,ProcSortCol::GpuVram,false,{});
        test(rowsVram.size()==4&&rowsVram[0].groupKey==gApp.key&&rowsVram[1].groupKey==gExp.key,
             "v4 GpuVram sort ranks globally descending without category headers");

        // P0 · H01：冻结期间不仅原地刷新不扩杀，且按住 Ctrl 展开其他组/排序重建后仍严格与原锁定目标求交集，原成员全退自动撤销选中！
        {
            ProcSnapshot snapT0{};snapT0.atMs=100;snapT0.vramSupported=true;
            ProcGroup gA=gApp;gA.key=L"s1:A";gA.name=L"Alpha";gA.children={c1,c2};
            ProcGroup gB=gBg; gB.key=L"s1:B";gB.name=L"Bravo";gB.children={cb};
            ProcGroup gC=gBg; gC.key=L"s1:C";gC.name=L"Charlie";ProcItem cc=cb;cc.pid=9009;cc.createTime=90009;gC.children={cc};
            snapT0.groups={gA,gB,gC};

            app.v.page=Page::Processes;
            app.v.procSnap=snapT0;app.v.procSortCol=ProcSortCol::Cpu;app.v.procSortAsc=false;
            app.v.procExpanded.clear();app.v.procSelected={L"G:s1:B"};
            app.setProcFrozen(false);app.rebuildProcRows();
            app.setProcFrozen(true); // 锁定组 B 此时仅有 cb(2001)

            // 新快照：A 退出前保留两子进程用于测试展开、B 新增子进程 cbNew(pid=2999)、C 排前
            ProcSnapshot snapT1{};snapT1.atMs=200;snapT1.vramSupported=true;
            ProcItem cbNew=cb;cbNew.pid=2999;cbNew.createTime=69999;
            ProcGroup gB2=gB;gB2.children={cb,cbNew};
            snapT1.groups={gA,gB2,gC};
            app.v.procSnap=snapT1;
            app.updateFrozenProcMetrics();
            // 模拟冻结期间按住 Ctrl 展开组 A 并切换排序触发 rebuildProcRows()！
            app.v.procExpanded.insert(L"s1:A");
            app.v.procSortCol=ProcSortCol::Name;app.v.procSortAsc=true;
            app.rebuildProcRows();
            auto ctxB=evaluateProcContext(app.v.procRows,app.v.procSelected);
            test(ctxB.canEndTask&&ctxB.targets.size()==1&&ctxB.targets[0].pid==2001&&ctxB.targets[0].createTime==60001,
                 "P0 H01 frozen rebuild after expand/resort still intersects original locked targets without adding newly spawned pid 2999");

            // 模拟原成员 2001 退出、组 B 只剩新进程 2999 -> 自动标记 stale 并从 procSelected 撤销！
            ProcSnapshot snapT2=snapT1;
            snapT2.groups[1].children={cbNew};
            app.v.procSnap=snapT2;
            app.rebuildProcRows();
            test(app.v.procSelected.empty(),"P0 H01/L03 when all original locked members exit during freeze, selection is revoked");
            app.setProcFrozen(false);app.v.procExpanded.clear();app.v.procSelected.clear();
        }
        {
            app.v.procExpanded.clear();
            app.v.procSortCol=ProcSortCol::Name;app.v.procSnap.groups={gBg};
            app.v.procSelected.clear();app.rebuildProcRows();
            app.v.procSelected={L"G:"+gBg.key};
            app.setProcFrozen(true);app.setProcFrozen(false);
            auto extra=cb;extra.pid=2999;extra.createTime=69999;
            app.v.procSnap.groups[0].children={cb,extra};app.rebuildProcRows();
            auto partial=evaluateProcContext(app.v.procRows,app.v.procSelected);
            test(partial.targets.size()==1&&partial.targets[0].pid==cb.pid,
                 "released selection excludes newcomers in the same group");
            app.v.procSnap.groups[0].children={extra};app.rebuildProcRows();
            auto replaced=evaluateProcContext(app.v.procRows,app.v.procSelected);
            test(app.v.procSelected.empty()&&!replaced.canEndTask&&replaced.targets.empty(),
                 "same-path process replacement after key release clears old targets before Delete or menu actions");
            int idx=app.findProcRowByKey(L"G:"+gBg.key);
            test(idx>=0&&!app.v.procRows[idx].stale&&app.v.procRows[idx].targets.size()==1&&
                 app.v.procRows[idx].targets[0].pid==extra.pid,
                 "same-path replacement is immediately visible and selectable without another refresh");
            app.v.procSelected={L"G:"+gBg.key};app.setProcFrozen(true);
            auto fresh=evaluateProcContext(app.v.procRows,app.v.procSelected);
            test(fresh.targets.size()==1&&fresh.targets[0].pid==extra.pid,"reselection captures the current group");
            app.v.procSelected.clear();app.setProcFrozen(false);
        }
        {
            const auto prevPage=app.v.page;
            const auto prevSort=app.v.procSortCol;
            const bool prevAsc=app.v.procSortAsc;
            const auto prevStart=app.v.startupSnap;
            const auto prevStartSelected=app.v.startupSelected;
            app.v.page=Page::Processes;app.v.procSortCol=ProcSortCol::Cpu;
            app.v.procSortAsc=false;app.v.procSelected.clear();app.v.procExpanded.clear();
            app.v.procSnap.groups={gApp,gBg};app.v.procScroll=0;
            app.rebuildProcRows();
            Rect table=procTableRect(app.v.logicalH);
            const int x=int(table.x+90),y=int(table.y+10);
            const bool held=app.beginTablePress(x,y,1);
            app.v.procSnap.groups[1].cpuPct=99;
            if(app.shouldFreezeProc())app.updateFrozenProcMetrics();else app.rebuildProcRows();
            test(held&&app.sameTablePress(x,y,1)&&app.v.procRows.front().groupKey==gApp.key&&
                 !app.sameTablePress(x,y+26,1),"right-button hold freezes CPU sort and rejects release on another row");
            app.v.procSnap.groups={gBg};app.updateFrozenProcMetrics();
            test(!app.sameTablePress(x,y,1),"right-button release rejects an exited target");
            app.cancelTablePress();
            app.v.procSelected.clear();app.setProcFrozen(false);
            app.v.procSnap.groups={gBg};app.rebuildProcRows();
            RECT client{};GetClientRect(app.hwnd,&client);
            const float scale=max(1L,client.right)/1120.f;
            const auto lp=MAKELPARAM(uiRoundPx(x*scale),uiRoundPx(y*scale));
            auto pick=[&] {
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,lp);
                SendMessageW(app.hwnd,WM_LBUTTONUP,0,lp);
            };
            pick();
            auto joined=cb;joined.pid=2999;joined.createTime=69999;
            app.v.procSnap.groups[0].children.push_back(joined);
            app.rebuildProcRows();
            auto passive=evaluateProcContext(app.v.procRows,app.v.procSelected);
            pick();
            auto deliberate=evaluateProcContext(app.v.procRows,app.v.procSelected);
            test(passive.targets.size()==1&&deliberate.targets.size()==2&&
                 deliberate.targets[1].pid==joined.pid,"explicit click refreshes group members while passive updates keep original targets");
            app.v.procSelected.clear();app.setProcFrozen(false);
            app.v.page=Page::Startup;app.v.startupSelected.clear();app.v.startupScroll=0;
            StartupItem alpha{},bravo{};
            alpha.id=L"a";alpha.entryName=alpha.name=L"Alpha";alpha.command=L"alpha.exe";
            bravo.id=L"b";bravo.entryName=bravo.name=L"Bravo";bravo.command=L"bravo.exe";
            app.v.startupSnap.items={alpha};app.rebuildStartupOrder();
            table=startupTableRect(app.v.logicalH);
            const int sx=int(table.x+80),sy=int(table.y+10);
            bool picked=app.beginTablePress(sx,sy,1)&&app.sameTablePress(sx,sy,1);
            app.v.startupSnap.items[0].command=L"different.exe";
            test(picked&&!app.sameTablePress(sx,sy,1),"right-button hold rejects a changed startup command");
            app.v.startupSnap.items={bravo};app.rebuildStartupOrder();
            test(!app.sameTablePress(sx,sy,1),"right-button hold never changes to a different startup entry");
            app.cancelTablePress();
            app.v.startupSnap=prevStart;app.v.startupSelected=prevStartSelected;app.rebuildStartupOrder();
            app.v.page=prevPage;app.v.procSortCol=prevSort;app.v.procSortAsc=prevAsc;
            app.v.procSnap=mock;app.rebuildProcRows();
        }

        // P0 · H02 / H03：真实外部非自身只读进程 + 真实自身短命无害子进程验证 verifyProcessIdentity 全 6 道关卡，外加 PPL 严格语义测试
        {
            // 1. 拿当前真实桌面 explorer.exe 仅作只读 PROCESS_QUERY_LIMITED_INFORMATION 核验（绝不申请 TERMINATE，绝不结束！）
            HWND shellW=GetShellWindow();
            DWORD shellPid=0;
            if(shellW)GetWindowThreadProcessId(shellW,&shellPid);
            if(shellPid&&shellPid!=GetCurrentProcessId()) {
                HANDLE hRo=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,shellPid);
                if(hRo) {
                    FILETIME ftC{},ftE{},ftK{},ftU{};
                    bool gotFt=GetProcessTimes(hRo,&ftC,&ftE,&ftK,&ftU)!=FALSE;
                    uint64_t realCt=(uint64_t(ftC.dwHighDateTime)<<32)|ftC.dwLowDateTime;
                    ProcTarget tReal{shellPid,realCt,mySess,L"explorer.exe",true,true,false,false,false};
                    ProcTarget tBadCt{shellPid,realCt+12345ull,mySess,L"explorer.exe",true,true,false,false,false};
                    ProcTarget tBadSess{shellPid,realCt,mySess+1,L"explorer.exe",true,true,false,false,false};
                    ProcTarget tBadImg{shellPid,realCt,mySess,L"other.exe",false,false,false,false,false};
                    test(gotFt&&verifyProcessIdentity(hRo,tReal,mySess),
                         "P0 H02 real non-self external process passes full verifyProcessIdentity with matching createTime/session/image/non-PPL");
                    test(!verifyProcessIdentity(hRo,tBadCt,mySess)&&
                         !verifyProcessIdentity(hRo,tBadSess,mySess)&&
                         !verifyProcessIdentity(hRo,tBadImg,mySess),
                         "P0 H02 real external process rejects wrong createTime, wrong sessionId, and wrong imageName");
                    CloseHandle(hRo);
                }
            }

            // 2. 启动一个短暂无害的自身子进程（ping -n 3 127.0.0.1），实测 verifyProcessIdentity 拦截自身子孙树，同时兼做真实 HandoffGate 活 PID 测试！
            wchar_t sysDir[MAX_PATH]{};
            UINT sn=GetSystemDirectoryW(sysDir,MAX_PATH);
            wstring pingExe=(sn?wstring(sysDir,sn):wstring(L"C:\\Windows\\System32"))+L"\\ping.exe";
            wstring cmdLine=L"\""+pingExe+L"\" -n 25 127.0.0.1";
            STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
            bool spawned=CreateProcessW(pingExe.c_str(),cmdLine.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)!=FALSE;
            if(spawned) {
                FILETIME cft{},eft{},kft{},uft{};
                GetProcessTimes(pi.hProcess,&cft,&eft,&kft,&uft);
                uint64_t childCt=(uint64_t(cft.dwHighDateTime)<<32)|cft.dwLowDateTime;
                ProcTarget tChild{pi.dwProcessId,childCt,mySess,L"ping.exe",false,false,false,false,false};
                test(!verifyProcessIdentity(pi.hProcess,tChild,mySess),
                     "P0 H03 verifyProcessIdentity blocks live descendant child process of CornerScope");

                // H04/R02：用真实活子进程 PID 建立真实可提交的 HandoffGate，双向证明拦截有效且撤掉阻挡后可真实提交！
                {
                    startup::HandoffGate gate;
                    bool gateReady=gate.create(pi.dwProcessId);
                    app.procAct->explorerRestarting.store(true);
                    LRESULT blockedByRestart=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    app.procAct->explorerRestarting.store(false);
                    bool committedAfterBlock=gateReady?gate.finalizeNewDecision():false;
                    test(gateReady&&blockedByRestart==0&&!committedAfterBlock,
                         "P0 H04 real HandoffGate rejects handoff while explorerRestarting is active");
                }
                // P0-04：待恢复桌面上下文（gShellRecovery.active）期间发起真实交接必须被拒绝且上下文保留不丢失！
                {
                    startup::HandoffGate gateRec;
                    bool gr=gateRec.create(pi.dwProcessId);
                    ProcessManager::setPendingShellRecoveryForTest(true);
                    LRESULT blockedByPendingRec=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    bool stillPending=ProcessManager::hasPendingShellRecovery();
                    ProcessManager::setPendingShellRecoveryForTest(false);
                    bool committedRec=gr?gateRec.finalizeNewDecision():false;
                    test(gr&&blockedByPendingRec==0&&!committedRec&&stillPending,
                         "P0 H04-B real CloseForHandoff rejects handoff and preserves pending desktop recovery context");
                }
                // P0-02：ETW 未确认彻底清空时即使 WorkerState==Stopped 也必须拒绝交接！
                {
                    startup::HandoffGate gateEtw;
                    bool ge=gateEtw.create(pi.dwProcessId);
                    ProcMgrTestHooks hk{};hk.injectEtwNotClean=true;
                    app.procMgr.setTestHooksForVerify(hk);
                    LRESULT blockedByEtw=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    app.procMgr.setTestHooksForVerify(ProcMgrTestHooks{});
                    bool committedEtw=ge?gateEtw.finalizeNewDecision():false;
                    test(ge&&blockedByEtw==0&&!committedEtw,
                         "P0 H08/M02 CloseForHandoff rejects handoff when ETW is not fully clean even in Stopped state");
                }
                // P0-02/P0-H/P1-B.1：使用线程安全 Feed::TestHook + doneEv 分别验证采样阶段阻塞与 Reader 关闭阶段阻塞有界拒交接，且拒交接后恢复产出新帧！
                {
                    auto runFeedHangCase=[&](bool blockOnClose)->bool {
                        auto hk=std::make_shared<Feed::TestHook>(blockOnClose);
                        app.feed.setTestHook(hk);
                        bool enteredHang=false;
                        if(!blockOnClose) {
                            SetEvent(app.feed.changed);
                            enteredHang=(WaitForSingleObject(hk->enteredEv,3000)==WAIT_OBJECT_0);
                        }
                        startup::HandoffGate gateFeed;
                        bool gf=gateFeed.create(pi.dwProcessId);
                        ULONGLONG ht0=GetTickCount64();
                        LRESULT blockedByFeed=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                        ULONGLONG hdt=GetTickCount64()-ht0;
                        if(blockOnClose)enteredHang=(WaitForSingleObject(hk->enteredEv,100)==WAIT_OBJECT_0);
                        app.feed.setTestHook(nullptr);
                        SetEvent(hk->releaseEv);
                        bool exitedHook=(WaitForSingleObject(hk->doneEv,3000)==WAIT_OBJECT_0);
                        bool committedFeed=gf?gateFeed.finalizeNewDecision():false;
                        // 验证拒交接后 Feed 自动解泊并恢复产出至少 1 个新硬件帧！
                        uint64_t pubBefore=app.feed.publishedCount.load();
                        SetEvent(app.feed.changed);
                        ULONGLONG rw0=GetTickCount64();
                        while(GetTickCount64()-rw0<3000&&app.feed.publishedCount.load()<=pubBefore) {
                            MsgWaitForMultipleObjects(0,nullptr,FALSE,60,QS_ALLINPUT);pump();
                        }
                        bool resumedFrames=(app.feed.publishedCount.load()>pubBefore);
                        return enteredHang&&gf&&blockedByFeed==0&&!committedFeed&&hdt>=350&&hdt<2000&&
                               exitedHook&&resumedFrames&&IsWindow(app.hwnd);
                    };
                    test(runFeedHangCase(false),
                         "P0 H08/P1-B1 thread-safe Feed hook: Reader::sample hang rejects handoff, waits doneEv, and resumes hardware frames");
                    test(runFeedHangCase(true),
                         "P0 H08/P0-H thread-safe Feed hook: Reader close/teardown hang rejects handoff before commit and resumes hardware frames");
                }
                // P0-H 重入：独立 Feed 提交交接后连续收到二次 prepareForHandoff / cancelHandoffHold 绝不解泊、绝不重建 Reader；
                // 且 App 级持久化 handoffCommitted=true 时连续 CloseForHandoff 立即返回 0 不触碰 Feed！
                {
                    Feed fRe;
                    fRe.intervalMs.store(300);
                    fRe.start(app.hwnd);
                    ULONGLONG t0=GetTickCount64();
                    while(GetTickCount64()-t0<2500&&fRe.publishedCount.load()==0)Sleep(30);
                    bool parked1=fRe.prepareForHandoff(1500);
                    fRe.commitHandoffStop();
                    ULONGLONG tw=GetTickCount64();
                    while(GetTickCount64()-tw<1500&&!fRe.threadExited.load())Sleep(20);
                    uint64_t rCntAfterCommit=fRe.readerCreateCount.load();
                    fRe.cancelHandoffHold();
                    bool secondPrepareRej=!fRe.prepareForHandoff(300);
                    fRe.cancelHandoffHold();
                    Sleep(80);
                    bool noRebuild=(fRe.readerCreateCount.load()==rCntAfterCommit&&fRe.threadExited.load());
                    // App 级连续交接请求保护
                    app.handoffCommitted=true;
                    uint64_t appReadersBefore=app.feed.readerCreateCount.load();
                    LRESULT rDup1=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    LRESULT rDup2=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    app.handoffCommitted=false;
                    test(parked1&&secondPrepareRej&&noRebuild&&rDup1==0&&rDup2==0&&
                         app.feed.readerCreateCount.load()==appReadersBefore,
                         "P0-H committed handoff blocks re-entrant CloseForHandoff/cancelHandoffHold and never rebuilds Reader");
                }
                // P0-B：真实进程页采样阻塞触发 CloseForHandoff 超时失败 -> 不手动调 cancelHandoffHold()，验证自动解冻、重启新一代采样并收到归属新 sessionGen 的进程帧！
                {
                    const Page oldPage=app.v.page;
                    const bool oldLive=app.live, oldTesting=app.testing;
                    const bool oldHidden=app.hidden, oldCovered=app.covered, oldScreenOff=app.screenOff, oldLocked=app.locked;
                    app.v.page=Page::Processes;
                    app.live=true;app.hidden=app.covered=app.screenOff=app.locked=false;
                    app.v.procSnap=ProcSnapshot{};
                    app.procMgr.setHardware(h.gpus,t.ram.total);
                    auto pbEvents=std::make_shared<SyncEvents>();
                    HANDLE pbSig=pbEvents->entered;
                    HANDLE pbRel=pbEvents->resume;
                    HANDLE pbDone=pbEvents->done;
                    ProcMgrTestHooks pbhk{};
                    pbhk.lifetime=pbEvents;
                    pbhk.onSampleBlockSignal=pbSig;
                    pbhk.onSampleBlockWait=pbRel;
                    pbhk.onWaitDoneSignal=pbDone;
                    app.procMgr.setTestHooksForVerify(pbhk);
                    app.testing=false;
                    app.mode(); // 走真实生产 mode() 路径激活进程采集！
                    bool hitBlock=(WaitForSingleObject(pbSig,2500)==WAIT_OBJECT_0);
                    uint64_t startsBefore=app.procMgr.workerStartCount();
                    uint64_t genBefore=app.v.procSnap.sessionGen;
                    ULONGLONG atBefore=app.v.procSnap.atMs;
                    startup::HandoffGate gateProcFail;
                    bool gpf=gateProcFail.create(pi.dwProcessId);
                    LRESULT rejProc=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    bool commProc=gpf?gateProcFail.finalizeNewDecision():false;
                    // 严禁手动调用 cancelHandoffHold() 或 setActive(true)！仅解除阻塞，验证 CloseForHandoff RAII 回滚 + mode() 自动重启新一代并产出新 sessionGen 帧！
                    app.procMgr.setTestHooksForVerify(ProcMgrTestHooks{});
                    SetEvent(pbRel);
                    bool pbExited=(WaitForSingleObject(pbDone,3000)==WAIT_OBJECT_0);
                    ULONGLONG rw=GetTickCount64();
                    while(GetTickCount64()-rw<4500&&
                          (app.procMgr.workerStartCount()<=startsBefore||app.v.procSnap.atMs<=atBefore||
                           app.v.procSnap.sessionGen<=genBefore||app.v.procSnap.sessionGen<startsBefore+1)) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,60,QS_ALLINPUT);pump();
                    }
                    bool autoRecovered=(app.procMgr.workerStartCount()>startsBefore&&
                                        app.v.procSnap.atMs>atBefore&&
                                        app.v.procSnap.sessionGen>genBefore&&
                                        app.v.procSnap.sessionGen>=startsBefore+1);
                    app.testing=oldTesting;
                    app.live=oldLive;app.hidden=oldHidden;app.covered=oldCovered;app.screenOff=oldScreenOff;app.locked=oldLocked;
                    app.v.page=oldPage;
                    app.procMgr.stopAndWaitBounded(1500);

                    test(hitBlock&&pbExited&&gpf&&rejProc==0&&!commProc&&autoRecovered,
                         "P0-B failed CloseForHandoff auto-rolls back procMgr handoffHold and produces frame strictly from new sessionGen");
                }
                // P0-G：16Pin 保护交接连续性全链路验证：
                // ① 9.5s 持续高危确认中即拒交接；
                // ② 在途采样遇到 handoffPark 绝不丢弃并随 feed.pull 触发真实倒计时拒接；
                // ③ 拒接后取消停泊消费真实恢复首帧及后续持续高危帧，原截止时间 origDeadline 严格不变（不被重置/延后），而切到非原生回退后立刻清零！
                {
                    const bool oldAuto=app.v.pinCfg.autoShutdown;
                    const auto oldSeries=app.data.series;
                    const int oldInt=app.feed.intervalMs.exchange(400);
                    SetEvent(app.feed.changed);
                    app.v.pinCfg.autoShutdown=true;
                    app.pinGuard=PinGuard{};
                    app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;

                    GpuData gsCrit{};gsCrit.identity=verifyCard(301).identity();gsCrit.pins.available=true;gsCrit.pins.trustedNative=true;
                    gsCrit.pins.volts={12.0,12.0,12.0,12.0,12.0,12.0};
                    gsCrit.pins.amps={13.4,8.0,8.0,8.0,8.0,8.0};
                    gsCrit.pins.totalAmps=53.4;gsCrit.pins.totalWatts=640.8;

                    // 场景 1：已连续高危 9.5 秒（hasActiveCritical==true，尚未建倒计时）-> 必须直接拒绝交接！
                    const ULONGLONG now1=GetTickCount64();
                    const ULONGLONG t0_1=now1>9500ull?(now1-9500ull):1000ull;
                    for(int step=0;step<20;step++) {
                        Sample tk{};tk.ms=t0_1+ULONGLONG(step)*500ull;tk.intervalMs=500;
                        tk.epoch=app.feed.epoch.load();tk.gpus={gsCrit};
                        app.data.series.push_back(tk);
                    }
                    app.evaluatePinsBatch(20,t0_1+9500ull);
                    bool inCritNotShut=app.pinGuard.hasActiveCritical()&&!app.pinGuard.hasActiveShutdown();
                    startup::HandoffGate gateG1;
                    bool g1Ok=gateG1.create(pi.dwProcessId);
                    LRESULT g1Res=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    bool g1Comm=g1Ok?gateG1.finalizeNewDecision():false;
                    bool g1Kept=app.pinGuard.hasActiveCritical()&&IsWindow(app.hwnd);
                    test(inCritNotShut&&g1Ok&&g1Res==0&&!g1Comm&&g1Kept,
                         "P0-G stage 1: CloseForHandoff rejects handoff during 9.5s active 16Pin critical confirmation");

                    // 场景 2+3（P0-1C & P1-3 去假阳性 + 共享所有权 + 确定性停泊同步 + 逐帧验恢复首帧）：
                    // 1) 预置批次跨度严格为 holdSec-1 秒（9s < 10s，单靠预置绝不能建倒计时！电流 13.40 A）；
                    // 2) 唯一在途帧用 shared_ptr 共享状态写入独特电流 13.77 A，在确定性观测到 handoffPark==true 后放行；
                    // 3) 断言 origDeadline!=0 且 shutdownAmps==13.77（铁证唯一在途帧跨过阈值！）；
                    // 4) 逐帧遍历恢复后新增样本，严格验证恢复第 1 帧 !gap && intervalMs==400 且全程 origDeadline 未变；
                    // 5) 切非原生回退后仍立刻清零，并等待 postDoneEv 确保所有后处理回调彻底退出！
                    uint64_t basePub=app.feed.publishedCount.load();
                    SetEvent(app.feed.changed);
                    ULONGLONG bw=GetTickCount64();
                    while(GetTickCount64()-bw<2500&&app.feed.publishedCount.load()<=basePub) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_ALLINPUT);pump();
                    }
                    app.pinGuard=PinGuard{};app.data.series=oldSeries;
                    app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;app.v.shutdownAmps=0;
                    auto forceNativeCrit=std::make_shared<std::atomic<bool>>(true);
                    auto inFlightUniqueTagged=std::make_shared<std::atomic<bool>>(false);
                    auto inFlightMsOut=std::make_shared<std::atomic<ULONGLONG>>(0);
                    auto makeCritMutator=[forceNativeCrit,inFlightUniqueTagged,inFlightMsOut](bool isFirstInFlight) {
                        return [forceNativeCrit,inFlightUniqueTagged,inFlightMsOut,isFirstInFlight](Sample& smp) {
                            smp.gpus.resize(1);smp.gpus[0].identity=verifyCard(301).identity();
                            const bool tagUnique=isFirstInFlight&&!inFlightUniqueTagged->exchange(true);
                            const double pin0Amps=tagUnique?13.77:13.40;
                            if(tagUnique)inFlightMsOut->store(smp.ms);
                            smp.gpus[0].pins.available=true;
                            smp.gpus[0].pins.trustedNative=forceNativeCrit->load();
                            smp.gpus[0].pins.volts={12.0,12.0,12.0,12.0,12.0,12.0};
                            smp.gpus[0].pins.amps={pin0Amps,8.0,8.0,8.0,8.0,8.0};
                            smp.gpus[0].pins.totalAmps=pin0Amps+40.0;
                            smp.gpus[0].pins.totalWatts=(pin0Amps+40.0)*12.0;
                        };
                    };
                    auto inFlightHk=std::make_shared<Feed::TestHook>(false,false);
                    inFlightHk->postSampleMutator=makeCritMutator(true);
                    app.feed.setTestHook(inFlightHk);
                    SetEvent(app.feed.changed);
                    bool inFlightPinned=(WaitForSingleObject(inFlightHk->enteredEv,2500)==WAIT_OBJECT_0);
                    // 预置恰好 holdSec 帧（s = 0 .. holdSec-1，总跨度 holdSec-1 = 9 秒 < 10 秒阈值！绝不能单靠预置建倒计时！）
                    auto latePkt=std::make_unique<Feed::Packet>();
                    latePkt->hardware=app.data.hw;
                    const int holdSec=max(2,app.v.pinCfg.criticalHoldSec);
                    const ULONGLONG now2=GetTickCount64();
                    const ULONGLONG t0_2=now2>ULONGLONG(holdSec)*1000ull?(now2-ULONGLONG(holdSec)*1000ull):1000ull;
                    ULONGLONG preLastMs=t0_2;
                    for(int s=0;s<holdSec;s++) {
                        Sample tk{};tk.ms=t0_2+ULONGLONG(s)*1000ull;tk.intervalMs=1000;
                        tk.epoch=app.feed.epoch.load();tk.gpus={gsCrit};
                        preLastMs=tk.ms;
                        latePkt->samples.push_back(std::move(tk));
                    }
                    if(!inFlightPinned) {
                        app.feed.setTestHook(nullptr);
                        SetEvent(inFlightHk->releaseEv);
                        test(false,"cannot inject a backlog without a pinned producer");
                    } else {
                    delete app.feed.latest.exchange(latePkt.release());
                    bool clearBeforeG2=!app.pinGuard.hasActiveCritical()&&!app.pinGuard.hasActiveShutdown();
                    // 确定性等待 CloseForHandoff 真正置位 handoffPark==true（零 Sleep 盲猜！）后再切换持续钩子并放行唯一在途帧！
                    auto contHk=std::make_shared<Feed::TestHook>(false,false);
                    contHk->postSampleMutator=makeCritMutator(false);
                    SetEvent(contHk->releaseEv);
                    std::atomic<bool> observedParkBeforeRelease{false};
                    std::thread relInFlight([&app,inFlightHk,contHk,&observedParkBeforeRelease]() {
                        const ULONGLONG wt0=GetTickCount64();
                        while(GetTickCount64()-wt0<2000&&!app.feed.handoffPark.load())SwitchToThread();
                        observedParkBeforeRelease.store(app.feed.handoffPark.load());
                        app.feed.setTestHook(contHk);
                        SetEvent(inFlightHk->releaseEv);
                    });
                    startup::HandoffGate gateG2;
                    bool g2Ok=gateG2.create(pi.dwProcessId);
                    LRESULT g2Res=SendMessageW(app.hwnd,CloseForHandoff,WPARAM(pi.dwProcessId),0);
                    relInFlight.join();
                    bool inFlightDone=(WaitForSingleObject(inFlightHk->doneEv,2500)==WAIT_OBJECT_0);
                    bool inFlightPostDone=(WaitForSingleObject(inFlightHk->postDoneEv,2500)==WAIT_OBJECT_0);
                    bool g2Comm=g2Ok?gateG2.finalizeNewDecision():false;
                    const ULONGLONG origDeadline=app.v.shutdownDeadline;
                    const bool uniqueInFlightCrossed=(inFlightUniqueTagged->load()&&
                                                      inFlightMsOut->load()>=preLastMs&&
                                                      fabs(app.v.shutdownAmps-13.77)<0.01);
                    bool g2Armed=(origDeadline!=0&&!app.v.pinDrillActive&&app.pinGuard.hasActiveShutdown()&&
                                  uniqueInFlightCrossed&&IsWindow(app.hwnd));

                    // 关键验证（P0-G）：逐帧扫描取消停泊后的全部新增样本，严格核验恢复真正第 1 帧 !gap && intervalMs==400！
                    uint64_t pubAfterRej=app.feed.publishedCount.load();
                    size_t scanIdx=app.data.series.size();
                    bool firstRecGapFalse=false;
                    bool firstRecPlanOk=false;
                    bool deadlinePreserved=true;
                    int recoveredFrames=0;
                    ULONGLONG recT0=GetTickCount64();
                    while(GetTickCount64()-recT0<3500&&recoveredFrames<2) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_ALLINPUT);pump();
                        if(app.feed.publishedCount.load()>pubAfterRej&&app.data.series.size()>scanIdx) {
                            for(;scanIdx<app.data.series.size();++scanIdx) {
                                const auto& recS=app.data.series[scanIdx];
                                if(recoveredFrames==0) {
                                    firstRecGapFalse=!recS.gap;
                                    firstRecPlanOk=(recS.intervalMs==400);
                                }
                                ++recoveredFrames;
                            }
                            if(app.v.shutdownDeadline!=origDeadline)deadlinePreserved=false;
                        }
                    }
                    // 对照验证：若切到非原生回退读数，仍必须立刻清除有效倒计时！
                    forceNativeCrit->store(false);
                    uint64_t pubBeforeFb=app.feed.publishedCount.load();
                    ULONGLONG fbT0=GetTickCount64();
                    while(GetTickCount64()-fbT0<2500&&app.v.shutdownDeadline!=0) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_ALLINPUT);pump();
                        if(app.feed.publishedCount.load()>pubBeforeFb+2)break;
                    }
                    bool fallbackCleared=(app.v.shutdownDeadline==0&&!app.pinGuard.hasActiveShutdown());
                    const auto clearedRevision=app.feed.setTestHook(nullptr);
                    const uint64_t pubCleanup=app.feed.publishedCount.load();
                    SetEvent(app.feed.changed);
                    ULONGLONG cwEnd=GetTickCount64();
                    while(GetTickCount64()-cwEnd<2200&&app.feed.publishedWithoutHook.load()!=clearedRevision) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,40,QS_ALLINPUT);pump();
                    }
                    const bool cleanFrame=app.feed.publishedWithoutHook.load()==clearedRevision&&
                                          app.feed.publishedCount.load()>pubCleanup;
                    const bool allDone=WaitForSingleObject(contHk->postDoneEv,1500)==WAIT_OBJECT_0&&
                                       contHk->started.load()>0&&contHk->started.load()==contHk->completed.load();
                    test(allDone&&cleanFrame,"Feed cleanup: all continuous callbacks completed and an unhooked frame was published");
                    test(inFlightPinned&&observedParkBeforeRelease.load()&&inFlightDone&&inFlightPostDone&&
                         clearBeforeG2&&g2Ok&&g2Res==0&&!g2Comm&&g2Armed&&
                         recoveredFrames>=2&&firstRecGapFalse&&firstRecPlanOk&&deadlinePreserved&&fallbackCleared,
                         "P0-G stage 2+3: unique in-flight sample (13.77A) crosses threshold under deterministic park, exact first recovery frame keeps plan interval & origDeadline, fallback clears");

                    }
                    app.feed.intervalMs.store(oldInt);
                    SetEvent(app.feed.changed);
                    app.pinGuard=PinGuard{};app.data.series=oldSeries;
                    app.v.pinCfg.autoShutdown=oldAuto;
                    app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                    app.v.banner.clear();
                }
                {
                    startup::HandoffGate gate2;
                    bool gate2Ready=gate2.create(pi.dwProcessId);
                    bool allowCommits=gate2Ready&&startup::HandoffGate::tryOldCommit(pi.dwProcessId,true);
                    bool newSawCommit=gate2Ready&&gate2.finalizeNewDecision();
                    test(gate2Ready&&allowCommits&&newSawCommit,
                         "P0 H04 real HandoffGate control check confirms same gate commits when unprotected");
                }

                TerminateProcess(pi.hProcess,0);
                WaitForSingleObject(pi.hProcess,2000);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            } else {
                test(false,"P0 H03 spawn benign ping helper for live descendant and HandoffGate verification");
            }

            // 3. H03 保护级别语义：查询失败与非 PROTECTION_LEVEL_NONE（含 0xFFFFFFFF）一律拒放
            bool ppl=false;
            test(!evaluateProtectionLevelResult(false,PROTECTION_LEVEL_NONE,ppl)&&ppl,
                 "P0 H03 GetProcessInformation failure treated as protected");
            test(evaluateProtectionLevelResult(true,0xFFFFFFFFu,ppl)&&ppl,
                 "P0 H03 PROTECTION_LEVEL_SAME (0xFFFFFFFF) treated as protected");
            test(evaluateProtectionLevelResult(true,PROTECTION_LEVEL_NONE,ppl)&&!ppl,
                 "P0 H03 only explicit PROTECTION_LEVEL_NONE is unprotected");
        }

        // P0 · H04 / H05：经完整 UI purgeStaleProcSelection 链路验证批量意图不丢失 + 独立恢复按钮 + 故障注入重启状态机全路径！
        {
            auto ctxExp=evaluateProcContext(rowsName,{L"G:s1:path:explorer"},false);
            test(ctxExp.isRestartExplorer&&ctxExp.canEndTask&&ctxExp.shellTarget.pid==3001&&ctxExp.canOpenLocation,
                 "P0 H04 single explorer picks exact GetShellWindow PID 3001 for Restart");

            // H04-A 完整真实 UI 清理链路测试：批量选 Chrome + Explorer -> Chrome 退出 -> 走真实 updateFrozenProcMetrics + purgeStaleProcSelection -> procSelected 缩成 1 项但仍绝不转成单独重启！
            app.v.page=Page::Processes;
            app.v.procSnap=mock;app.v.procSortCol=ProcSortCol::Name;app.v.procSortAsc=true;
            app.v.procExpanded.clear();app.setProcFrozen(false);app.rebuildProcRows();
            app.v.procSelected={L"G:s1:path:chrome",L"G:s1:path:explorer"};
            app.syncProcBatchIntent();
            app.setProcFrozen(true);
            ProcSnapshot snapNoChrome=mock;
            snapNoChrome.groups.erase(
                std::remove_if(snapNoChrome.groups.begin(),snapNoChrome.groups.end(),
                               [](const ProcGroup& x){return x.key==L"s1:path:chrome";}),
                snapNoChrome.groups.end());
            app.v.procSnap=snapNoChrome;
            app.updateFrozenProcMetrics(); // 内部执行 refreshFrozenProcRows + purgeStaleProcSelection！
            auto ctxAfterRealPurge=evaluateProcContext(app.v.procRows,app.v.procSelected,app.v.procSelectionWasBatch);
            test(app.v.procSelected.size()==1&&app.v.procSelectionWasBatch&&
                 !ctxAfterRealPurge.isRestartExplorer&&ctxAfterRealPurge.skippedShellInBatch&&
                 ctxAfterRealPurge.targets.size()==1&&ctxAfterRealPurge.targets[0].pid==3000,
                 "P0 H04 real UI purgeStaleProcSelection retains batch intent and never morphs remaining Shell into single Restart");
            app.setProcFrozen(false);app.v.procSelected.clear();app.syncProcBatchIntent();

            // P0-03：精确复现 1120x620 框选 A+S -> A 退出真实清理 -> WM_TIMER 6 自动滚动一行 -> 松手后仍保批量意图、绝不降级成单独重启 Shell！
            {
                ProcSnapshot mSnap{};mSnap.atMs=2000;mSnap.vramSupported=true;
                // 构造 18 个 App（第 0 行为 App 分类标题，第 1..17 行常规 App，第 18 行为普通组 A，第 19 行为 Shell 组 S），外加 1 个 Background 组生成第 20 行分类标题
                for(int i=0;i<18;i++) {
                    ProcGroup gx{};gx.key=fmt(L"s1:a%02d",i);gx.name=fmt(L"App_%02d",i);
                    gx.category=ProcCategory::App;gx.sessionId=mySess;
                    ProcItem px{};px.pid=DWORD(5000+i);px.createTime=95000+i;px.sessionId=mySess;px.displayName=gx.name;px.imageLower=L"app.exe";
                    gx.children={px};
                    mSnap.groups.push_back(std::move(gx));
                }
                ProcGroup gShellM=gExp;gShellM.key=L"s1:z_shell";gShellM.name=L"Z_Explorer";gShellM.category=ProcCategory::App;
                // 仅保留真 Shell 进程项，确保测试 VK_DELETE 同源分发时 100% 零副作用且绝不误进入重启分支
                gShellM.children.erase(
                    std::remove_if(gShellM.children.begin(),gShellM.children.end(),
                                   [](const ProcItem& it){return !it.isShellExplorer;}),
                    gShellM.children.end());
                mSnap.groups.push_back(gShellM);
                ProcGroup gBgTail=gBg;gBgTail.key=L"s1:bg_tail";gBgTail.name=L"BgTail";gBgTail.category=ProcCategory::Background;
                mSnap.groups.push_back(gBgTail);

                app.action(ScaleBase+2); // 切到 1120x620 精确逻辑坐标
                app.v.page=Page::Processes;app.v.procSnap=mSnap;
                app.v.procSortCol=ProcSortCol::Name;app.v.procSortAsc=true;
                app.v.procExpanded.clear();app.v.procSelected.clear();app.v.procScroll=0;
                app.setProcFrozen(false);app.rebuildProcRows();
                // 确认行 18 为 App_17，行 19 为 Z_Explorer，行 20 为 Background 分类标题
                bool layoutExact=(app.v.procRows.size()>=22&&
                                  app.v.procRows[18].selectKey==L"G:s1:a17"&&
                                  app.v.procRows[19].selectKey==L"G:s1:z_shell"&&
                                  app.v.procRows[20].kind==ProcFlatRow::Kind::Header);
                RECT rcM{};GetClientRect(app.hwnd,&rcM);float km=max(1L,rcM.right)/1120.f;
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(uiRoundPx(340.f*km),uiRoundPx(550.f*km)));
                SendMessageW(app.hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(uiRoundPx(380.f*km),uiRoundPx(584.f*km)));
                bool bothPicked=(app.v.procSelected.size()==2&&app.v.procSelectionWasBatch);
                // 普通组 A (a17) 退出并走真实冻结刷新 + 清理
                ProcSnapshot mSnapGone=mSnap;
                mSnapGone.groups.erase(
                    std::remove_if(mSnapGone.groups.begin(),mSnapGone.groups.end(),
                                   [](const ProcGroup& x){return x.key==L"s1:a17";}),
                    mSnapGone.groups.end());
                app.v.procSnap=mSnapGone;
                app.updateFrozenProcMetrics();
                // 模拟鼠标拉到底部外沿并触发 WM_TIMER 6 向下自动滚动一行，再松开鼠标！
                SendMessageW(app.hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(uiRoundPx(380.f*km),uiRoundPx(596.f*km)));
                SendMessageW(app.hwnd,WM_TIMER,6,0);
                SendMessageW(app.hwnd,WM_LBUTTONUP,0,MAKELPARAM(uiRoundPx(380.f*km),uiRoundPx(596.f*km)));
                auto ctxAfterAutoScroll=evaluateProcContext(app.v.procRows,app.v.procSelected,app.v.procSelectionWasBatch);
                test(layoutExact&&bothPicked&&app.v.procScroll>=1&&app.v.procSelected.size()==1&&app.v.procSelectionWasBatch&&
                     !ctxAfterAutoScroll.isRestartExplorer&&ctxAfterAutoScroll.skippedShellInBatch,
                     "P0 H04-A marquee auto-scroll (Timer 6) after stale purge preserves batch intent and never morphs Shell into Restart");

                // P0-D：松开重建后 Shell 在索引 18、Background 分类标题在索引 19（scroll==1），按住 Ctrl 点击 (340,550) 命中分类标题！
                // 选中集合未变时必须保留批量意图，发送真实 VK_DELETE 绝不降级为重启 Explorer！
                const Rect tblD=procTableRect(app.v.logicalH);
                int ctrlHdrIdx=tableRowAtClientY(uiRoundPx(550.f*km),tblD,26.f,km,app.v.clampedProcScroll(),int(app.v.procRows.size()));
                bool hitBgHeader=(ctrlHdrIdx>=0&&size_t(ctrlHdrIdx)<app.v.procRows.size()&&
                                  app.v.procRows[ctrlHdrIdx].kind==ProcFlatRow::Kind::Header);
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL,MAKELPARAM(uiRoundPx(340.f*km),uiRoundPx(550.f*km)));
                SendMessageW(app.hwnd,WM_LBUTTONUP,MK_CONTROL,MAKELPARAM(uiRoundPx(340.f*km),uiRoundPx(550.f*km)));
                auto ctxAfterCtrlHdr=evaluateProcContext(app.v.procRows,app.v.procSelected,app.v.procSelectionWasBatch);
                SendMessageW(app.hwnd,WM_KEYDOWN,VK_DELETE,0);
                test(hitBgHeader&&app.v.procSelected.size()==1&&app.v.procSelectionWasBatch&&
                     !ctxAfterCtrlHdr.isRestartExplorer&&ctxAfterCtrlHdr.skippedShellInBatch&&!ctxAfterCtrlHdr.canEndTask&&
                     !app.procAct->explorerRestarting.load()&&!app.procAct->busy.load(),
                     "P0-D Ctrl-click on category header keeps batch intent and VK_DELETE never downgrades to single Shell Restart");
                app.setProcFrozen(false);app.v.procSelected.clear();app.syncProcBatchIntent();
                app.action(ScaleBase+3); // 恢复 1328 宽度
            }

            // H04-B：独立恢复按钮点击命中测试（不依赖旧 Shell 行）
            app.v.explorerNeedsRecovery=true;
            Rect recR=procRecoverShellRect(app.v.logicalH);
            test(app.v.hitClient(uiRoundPx((recR.x+20.f)*1.f),uiRoundPx((recR.y+10.f)*1.f),1.f,app.data)==ProcCtxRecoverShell,
                 "P0 H04 independent Recover Desktop Shell button hit works without any Shell row");
            app.v.explorerNeedsRecovery=false;

            // P0-E/H05 全分支三一致决策矩阵 + 令牌获取/复制/校验/SID提取/释放完整生命周期 + 新 Shell SID 严格复验测试（零触碰真实桌面！）
            {
                // 构造两个真实合法但不同的 Windows SID（S-1-5-18 LocalSystem 与 S-1-5-19 LocalService）用于严格校验
                auto makeKnownSid=[](WELL_KNOWN_SID_TYPE kind)->vector<BYTE> {
                    DWORD sz=SECURITY_MAX_SID_SIZE;
                    vector<BYTE> b(sz,0);
                    if(!CreateWellKnownSid(kind,nullptr,b.data(),&sz))return {};
                    b.resize(sz);
                    return b;
                };
                vector<BYTE> sidSys=makeKnownSid(WinLocalSystemSid);
                vector<BYTE> sidSvc=makeKnownSid(WinLocalServiceSid);
                vector<BYTE> sidBad{0x01,0x02,0x03};
                vector<BYTE> sidEmpty;

                int liveToks=0;
                uintptr_t nextTok=100;
                auto makePrepOps=[&](bool acqOk,bool dupOk,bool verifyOk,bool sidOk)->ExplorerRecoveryPrepOps {
                    ExplorerRecoveryPrepOps pOps{};
                    pOps.queryPriv=[](){return PrivState::Elevated;};
                    pOps.queryElevType=[](TOKEN_ELEVATION_TYPE& et){et=TokenElevationTypeFull;return true;};
                    pOps.verifySelfMatchesShell=[](DWORD,bool){return false;};
                    pOps.acquireLinkedNonElevToken=[&,acqOk](uintptr_t& out){
                        if(!acqOk)return false;
                        out=++nextTok;++liveToks;return true;
                    };
                    pOps.duplicateToPrimary=[&,dupOk](uintptr_t,uintptr_t& out){
                        if(!dupOk)return false;
                        out=++nextTok;++liveToks;return true;
                    };
                    pOps.verifyTokenMatchesShell=[verifyOk](DWORD,uintptr_t){return verifyOk;};
                    pOps.extractTargetSid=[sidOk,sidSys](uintptr_t,vector<BYTE>& out){
                        if(!sidOk){out.clear();return false;}
                        out=sidSys;return true;
                    };
                    pOps.releaseToken=[&](uintptr_t tok){if(tok)--liveToks;};
                    return pOps;
                };
                uintptr_t held=0;vector<BYTE> gotSid;wstring rsn;
                // 1) 获取关联令牌失败 -> Abort 且 0 泄漏
                auto dFailAcq=prepareExplorerRecoveryWithOps(3001,3001,makePrepOps(false,true,true,true),held,&gotSid,&rsn);
                bool tAcq=(dFailAcq==ShellRecoveryDecision::AbortBeforeTerminate&&held==0&&liveToks==0&&gotSid.empty());
                // 2) 复制主令牌失败 -> Abort 且已持关联令牌正确释放 (liveToks==0)
                auto dFailDup=prepareExplorerRecoveryWithOps(3001,3001,makePrepOps(true,false,true,true),held,&gotSid,&rsn);
                bool tDup=(dFailDup==ShellRecoveryDecision::AbortBeforeTerminate&&held==0&&liveToks==0&&gotSid.empty());
                // 3) 获取+复制成功但身份不匹配 -> Abort 且两个令牌均正确释放 (liveToks==0)
                auto dFailVer=prepareExplorerRecoveryWithOps(3001,3001,makePrepOps(true,true,false,true),held,&gotSid,&rsn);
                bool tVer=(dFailVer==ShellRecoveryDecision::AbortBeforeTerminate&&held==0&&liveToks==0&&gotSid.empty());
                // 4) P0-E：SID 提取/保存失败 -> 严禁放行！必须返回 AbortBeforeTerminate 且释放全部已持令牌 (liveToks==0)
                auto dFailSid=prepareExplorerRecoveryWithOps(3001,3001,makePrepOps(true,true,true,false),held,&gotSid,&rsn);
                bool tSidFail=(dFailSid==ShellRecoveryDecision::AbortBeforeTerminate&&held==0&&liveToks==0&&gotSid.empty());
                // 5) 全部通过 -> WaitAndRecoverWithHeldToken、保存非空合法 SID、且仅保留 1 个主令牌句柄，外部释放后 liveToks==0
                auto okOps=makePrepOps(true,true,true,true);
                auto dOk=prepareExplorerRecoveryWithOps(3001,3001,okOps,held,&gotSid,&rsn);
                bool tOk=(dOk==ShellRecoveryDecision::WaitAndRecoverWithHeldToken&&held!=0&&liveToks==1&&gotSid==sidSys);
                if(held){okOps.releaseToken(held);held=0;}
                test(tAcq&&tDup&&tVer&&tSidFail&&tOk&&liveToks==0,
                     "P0-E/H05 prepareExplorerRecoveryWithOps covers acquire/duplicate/verify/SID-fail/release lifecycle with zero handle leak");

                // P0-E：新 Shell 身份复验严格拒绝空 SID、短截断、8B 错子授权计数、错版本号、超限计数、多余尾字节及不同 SID，仅同合法 SID 才放行！
                vector<BYTE> sid8BadCount{0x01,0x01,0,0,0,0,0,5}; // 声明 1 个子授权(需 12B)但只有 8B
                vector<BYTE> sidBadRev=sidSys;if(!sidBadRev.empty())sidBadRev[0]=0x02;
                vector<BYTE> sidTooManySub=sidSys;if(sidTooManySub.size()>1)sidTooManySub[1]=16;
                vector<BYTE> sidTrailing=sidSys;sidTrailing.push_back(0);sidTrailing.push_back(0);sidTrailing.push_back(0);sidTrailing.push_back(0);
                test(!sidSys.empty()&&!sidSvc.empty()&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidEmpty,sidSys)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidSys,sidEmpty)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidBad,sidBad)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sid8BadCount,sid8BadCount)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidBadRev,sidBadRev)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidTooManySub,sidTooManySub)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidTrailing,sidTrailing)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidSys,sidSvc)&&
                     !verifyNewShellIdentityMatch(3001,3001,1,1,false,false,sidSys,sidSys)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,2,false,false,sidSys,sidSys)&&
                     !verifyNewShellIdentityMatch(3001,4002,1,1,false,true,sidSys,sidSys)&&
                     verifyNewShellIdentityMatch(3001,4002,1,1,false,false,sidSys,sidSys),
                     "P0-E/H05 verifyNewShellIdentityMatch rejects empty/truncated/malformed/trailing/different SID and accepts only exact valid SID");
            }
            test(decideExplorerRecoveryPlan(PrivState::Unknown,true,true,true,true,true)==ShellRecoveryDecision::AbortBeforeTerminate&&
                 decideExplorerRecoveryPlan(PrivState::Standard,true,true,false,false,false)==ShellRecoveryDecision::AbortBeforeTerminate&&
                 decideExplorerRecoveryPlan(PrivState::Elevated,false,false,true,true,false)==ShellRecoveryDecision::AbortBeforeTerminate&&
                 decideExplorerRecoveryPlan(PrivState::Elevated,true,true,true,false,false)==ShellRecoveryDecision::AbortBeforeTerminate&&
                 decideExplorerRecoveryPlan(PrivState::Elevated,true,true,true,true,false)==ShellRecoveryDecision::WaitAndRecoverWithHeldToken&&
                 decideExplorerRecoveryPlan(PrivState::Elevated,true,true,true,false,true)==ShellRecoveryDecision::WaitAndRecoverDirect&&
                 decideExplorerRecoveryPlan(PrivState::Standard,true,true,true,false,false)==ShellRecoveryDecision::WaitAndRecoverDirect,
                 "P0 H05 recovery plan enforces user/session/elevation verification across Standard and Elevated branches");

            // 故障注入 1：前置拒绝 -> 绝不调 terminateOld
            int termCalls=0;
            ExplorerRestartFlowOps opsAbort{};
            opsAbort.terminateOld=[&](){++termCalls;return true;};
            auto rAbort=runExplorerRestartFlow(ShellRecoveryDecision::AbortBeforeTerminate,opsAbort);
            test(!rAbort.terminatedOld&&!rAbort.recovered&&termCalls==0,
                 "P0 H05 fault-injection: AbortBeforeTerminate never terminates existing Shell");

            // 故障注入 2：旧进程退出超时 + 首次拉起失败 -> 重试第 2 次拉起并恢复成功！
            int launchCalls=0;
            ExplorerRestartFlowOps opsRetry{};
            opsRetry.terminateOld=[&](){return true;};
            opsRetry.waitOldExit=[&](DWORD){return false;}; // 模拟旧进程 3s 超时未退出
            opsRetry.isNewShellReady=[&](){return launchCalls>=2;};
            opsRetry.launchShell=[&](wstring* err){++launchCalls;if(launchCalls==1){if(err)*err=L"模拟首次失败";return false;}return true;};
            opsRetry.sleepMs=[](DWORD){};
            auto rRetry=runExplorerRestartFlow(ShellRecoveryDecision::WaitAndRecoverWithHeldToken,opsRetry);
            test(rRetry.terminatedOld&&rRetry.recovered&&rRetry.launchAttempts==2&&rRetry.launchCallSucceeded,
                 "P0 H04/H05 fault-injection: old exit timeout + first launch failure retries second launch and recovers");

            // 故障注入 3：两次拉起均失败 -> 返回 recovered=false 但 terminatedOld=true 且带可重试提示
            int failCalls=0;
            ExplorerRestartFlowOps opsFail{};
            opsFail.terminateOld=[&](){return true;};
            opsFail.waitOldExit=[&](DWORD){return true;};
            opsFail.isNewShellReady=[&](){return false;};
            opsFail.launchShell=[&](wstring* err){++failCalls;if(err)*err=L"模拟令牌启动失败";return false;};
            opsFail.sleepMs=[](DWORD){};
            auto rFail=runExplorerRestartFlow(ShellRecoveryDecision::WaitAndRecoverWithHeldToken,opsFail);
            test(rFail.terminatedOld&&!rFail.recovered&&!rFail.launchCallSucceeded&&failCalls==2&&!rFail.reason.empty(),
                 "P0 H04/H05 fault-injection: total launch failure reports terminatedOld with actionable recovery reason");
        }

        // P0 · H06 + P1 · M07 (XmlLite 严格命名空间/父子层次/EOF) + M08 (无短路双回读) + M09 + R02 (丢完成消息兜底)
        {
            wstring longBase(1020,L'a');
            wstring idA=makeStartupItemId(StartupSource::HkcuRun,longBase+L"A");
            wstring idB=makeStartupItemId(StartupSource::HkcuRun,longBase+L"B");
            test(idA.size()==1024&&idB.size()==1024&&idA!=idB,
                 "P0 H06 dynamic startup ID avoids 1024-char truncation collision");

            bool en=false,ed=true;uint8_t lead=0;
            test(!parseStartupApprovedState(nullptr,0,en,lead,ed)&&!ed,
                 "P1 M09 zero-byte StartupApproved value treated as read-only");
            BYTE b06[12]={0x06,0,0,0,0,0,0,0,0,0,0,0};
            parseStartupApprovedState(b06,12,en,lead,ed);
            test(en&&ed&&lead==0x06,"P1 M09 parses 0x06 enabled editable state");
            auto b07=buildStartupApprovedBytes(false,0x01DB2B4FD3ED74F9ull,lead);
            auto b06Back=buildStartupApprovedBytes(true,0,b07[0]);
            test(b07[0]==0x07&&b06Back[0]==0x06,"P1 M09 toggling preserves 0x06/0x07 encoding without degrading to 0x02");

            // M07：XmlLite 严格命名空间白名单、直接父子层级、实体解码、注释忽略与尾部损坏拒收
            std::string xmlCommentedOnly =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\">"
                "<Applications><Application Id=\"App1\" Executable=\"Main.exe\"><Extensions>"
                "<!-- <desktop:Extension Category=\"windows.startupTask\" Executable=\"NoLongerHere.exe\">"
                "<desktop:StartupTask TaskId=\"GhostTask\"/></desktop:Extension> -->"
                "</Extensions></Application></Applications></Package>";
            std::string xmlEntityAndShadow =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/windows10/5\">"
                "<Applications><Application Id=\"App1\" Executable=\"A&amp;B.exe\"><Extensions>"
                "<!-- <uap5:Extension Category=\"windows.startupTask\" Executable=\"Old.exe\">"
                "<uap5:StartupTask TaskId=\"SameId\"/></uap5:Extension> -->"
                "<uap5:Extension Category=\"windows.startupTask\" Executable=\"New.exe\">"
                "<uap5:StartupTask TaskId=\"SameId\"/></uap5:Extension>"
                "<uap5:Extension Category=\"windows.startupTask\">"
                "<uap5:StartupTask TaskId=\"EntityTask\"/></uap5:Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlNoNamespace =
                "<Package><Applications><Application Id=\"App1\" Executable=\"Bad.exe\"><Extensions>"
                "<Extension Category=\"windows.startupTask\"><StartupTask TaskId=\"T1\"/></Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlFakeNsSubstring =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:d=\"http://evil.example/schemas.microsoft.com/appx/manifest/desktop/windows10\">"
                "<Applications><Application Id=\"App1\" Executable=\"Bad.exe\"><Extensions>"
                "<d:Extension Category=\"windows.startupTask\"><d:StartupTask TaskId=\"T1\"/></d:Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlBadHierarchy =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\">"
                "<Applications><Application Id=\"App1\" Executable=\"Bad.exe\"><Extensions>"
                "<desktop:Extension Category=\"windows.startupTask\"><Wrapper>"
                "<desktop:StartupTask TaskId=\"T1\"/></Wrapper></desktop:Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlTruncatedTail =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\">"
                "<Applications><Application Id=\"App1\" Executable=\"Ok.exe\"><Extensions>"
                "<desktop:Extension Category=\"windows.startupTask\"><desktop:StartupTask TaskId=\"T1\"/></desktop:Extension>"
                "</Extensions></Application></Applications><BrokenTag";
            std::string xmlUpperNsCase =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:uap5=\"http://schemas.microsoft.com/appx/manifest/uap/WINDOWS10/5\">"
                "<Applications><Application Id=\"App1\" Executable=\"Bad.exe\"><Extensions>"
                "<uap5:Extension Category=\"windows.startupTask\"><uap5:StartupTask TaskId=\"T1\"/></uap5:Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlLowerAttrCase =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\" "
                "xmlns:desktop=\"http://schemas.microsoft.com/appx/manifest/desktop/windows10\">"
                "<Applications><Application Id=\"App1\" Executable=\"Bad.exe\"><Extensions>"
                "<desktop:Extension Category=\"windows.startupTask\"><desktop:StartupTask taskid=\"T1\"/></desktop:Extension>"
                "</Extensions></Application></Applications></Package>";
            std::string xmlMetaGood =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\">"
                "<Properties><DisplayName>GoodApp</DisplayName><PublisherDisplayName>GoodPub</PublisherDisplayName></Properties></Package>";
            std::string xmlMetaTruncatedTail =
                "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\">"
                "<Properties><DisplayName>BadApp</DisplayName><PublisherDisplayName>BadPub</PublisherDisplayName></Properties><Broken";
            wstring relExe, mdName, mdPub;
            test(!findUwpStartupTaskInManifest(xmlCommentedOnly,L"GhostTask",relExe),
                 "P1 M07 XmlLite ignores commented-out startupTask");
            test(findUwpStartupTaskInManifest(xmlEntityAndShadow,L"EntityTask",relExe)&&relExe==L"A&B.exe",
                 "P1 M07 XmlLite decodes &amp; XML entity in Executable");
            test(findUwpStartupTaskInManifest(xmlEntityAndShadow,L"SameId",relExe)&&relExe==L"New.exe",
                 "P1 M07 XmlLite commented old TaskId never shadows live declaration");
            test(!findUwpStartupTaskInManifest(xmlNoNamespace,L"T1",relExe)&&
                 !findUwpStartupTaskInManifest(xmlFakeNsSubstring,L"T1",relExe)&&
                 !findUwpStartupTaskInManifest(xmlBadHierarchy,L"T1",relExe)&&
                 !findUwpStartupTaskInManifest(xmlTruncatedTail,L"T1",relExe)&&
                 !findUwpStartupTaskInManifest(xmlUpperNsCase,L"T1",relExe)&&
                 !findUwpStartupTaskInManifest(xmlLowerAttrCase,L"T1",relExe),
                 "P1 M07 XmlLite enforces case-sensitive namespaces/attributes, strict hierarchy, and EOF integrity");
            test(readUwpManifestDisplayMetadata(xmlMetaGood,mdName,mdPub)&&mdName==L"GoodApp"&&mdPub==L"GoodPub"&&
                 !readUwpManifestDisplayMetadata(xmlMetaTruncatedTail,mdName,mdPub)&&mdName.empty()&&mdPub.empty(),
                 "P1 M07 readUwpManifestDisplayMetadata requires full EOF before committing metadata");

            // M08：UWP 双项无短路回读裁决故障注入
            StartupToggleItemResult uwpRes{};
            evaluateUwpToggleOutcome(true,ERROR_SUCCESS,ERROR_ACCESS_DENIED,true,2u,true,0u,uwpRes);
            test(!uwpRes.ok&&uwpRes.err==StartupToggleItemResult::Err::PartialFailure&&
                 uwpRes.finalEnabled&&uwpRes.stateVerified&&!uwpRes.onceVerified,
                 "P1 M08 fault-injection: State write ok + UserEnabledStartupOnce write fail reports PartialFailure with true readback state");
            StartupToggleItemResult uwpOk{};
            evaluateUwpToggleOutcome(true,ERROR_SUCCESS,ERROR_SUCCESS,true,2u,true,1u,uwpOk);
            test(uwpOk.ok&&uwpOk.finalEnabled&&uwpOk.stateVerified&&uwpOk.onceVerified,
                 "P1 M08 both State and UserEnabledStartupOnce verified reports success");

            // H06：UWP uwpRelExe 变化与未验证快捷方式拦截 + 只读项可打开位置 + 快照缩短防越界
            vector<StartupItem> oldList(4);
            oldList[0].id=L"s0";oldList[0].entryName=L"A";oldList[0].command=L"a.exe";oldList[0].pathValid=true;oldList[0].exePath=L"C:\\a.exe";
            oldList[1].id=L"s1";oldList[1].entryName=L"B";oldList[1].command=L"b.exe";oldList[1].policyLocked=true;oldList[1].pathValid=true;oldList[1].exePath=L"C:\\b.exe";
            oldList[2].id=L"s2";oldList[2].source=StartupSource::UwpTask;oldList[2].uwpPackageFamily=L"Pkg_1";oldList[2].entryName=L"Task1";
            oldList[2].uwpRelExe=L"Old.exe";oldList[2].command=L"Pkg_1 (Task1)";oldList[2].enabled=true;
            oldList[3].id=L"s3";oldList[3].source=StartupSource::UserFolder;oldList[3].entryName=L"bad.lnk";oldList[3].command=L"C:\\bad.lnk";oldList[3].shortcutVerified=false;
            auto scLocked=evaluateStartupContext(oldList,{L"s1"},true);
            test(scLocked.canOpenLocation&&!scLocked.canEnable&&!scLocked.canDisable&&
                 resolveVerifiedStartupTargets(oldList,scLocked.snapshotTargets,true).empty()&&
                 resolveVerifiedStartupTargets(oldList,scLocked.snapshotTargets,false).size()==1,
                 "P0 H06 policy-locked startup item blocks write but still allows openFileLocation");
            auto uwpChanged=oldList;
            uwpChanged[2].uwpRelExe=L"Replaced.exe";
            test(resolveVerifiedStartupTargets(uwpChanged,{oldList[2]},true).empty(),
                 "P0 H06 UWP target fails verification when uwpRelExe changes even with same ID and command");
            test(resolveVerifiedStartupTargets(oldList,{oldList[3]},true).empty(),
                 "P0 H06 unverified/truncated shortcut target is blocked from write");
            // P1-04：双向校验 locked.shortcutVerified != live.shortcutVerified（false->true 与 true->false 均必须拒收！）
            {
                auto liveVerified=oldList;
                liveVerified[3].shortcutVerified=true;
                auto lockedVerified=oldList[3];
                lockedVerified.shortcutVerified=true;
                test(resolveVerifiedStartupTargets(liveVerified,{oldList[3]},true).empty()&&
                     resolveVerifiedStartupTargets(oldList,{lockedVerified},true).empty(),
                     "P1 H06 resolveVerifiedStartupTargets rejects both false->true and true->false shortcutVerified drift");
            }

            // P1-B.2/R02 双故障注入：隔离 NewSample 干扰，同时抑制 PostMessageW 且不启动 Timer 7 ->
            // 通过正式共用 pumpOneStep(100) 验证严格由 asyncOpDoneEv 完成事件分支独立触发回收并递增 asyncReapByEventCount！
            const int oldR02Int=app.feed.intervalMs.exchange(5000);
            SetEvent(app.feed.changed);
            pump();
            vector<StartupItem> roOnly={oldList[1]}; // policyLocked=true，不写任何真实注册表！
            ResetEvent(app.asyncOpDoneEv);
            if(app.opPollTimer){KillTimer(app.hwnd,7);app.opPollTimer=false;}
            uint64_t reapBefore=app.asyncReapByEventCount;
            uint64_t fGen=app.startupMgr.applyEnabledAsync(roOnly,false,app.hwnd,StartupActionDone,true);
            test(fGen>0&&app.startupMgr.isApplying()&&!app.opPollTimer,
                 "P0 R02 dual-fault: async write enters applying with suppressed PostMessage and Timer 7 absent");
            ULONGLONG r02t0=GetTickCount64();
            while(GetTickCount64()-r02t0<2500&&app.startupMgr.isApplying()) {
                app.pumpOneStep(100); // 绝不手动调 pollPendingAsyncOps()！纯走正式消息循环共用入口自动回收！
            }
            app.feed.intervalMs.store(oldR02Int);
            SetEvent(app.feed.changed);
            test(!app.startupMgr.isApplying()&&app.asyncReapByEventCount>reapBefore,
                 "P1-B2/R02 dual-fault: shared launch() pumpOneStep strictly reaps via asyncOpDoneEv branch without PostMessage, Timer 7, or NewSample");
        }

        // P0 · M10 / L04 / M11：合成真实 Perflib 二进制块（含剩余尾字节 cur!=end 校验 VRAM 与 Engine）+ 100ns 零提前容差
        {
            auto makePerfBlock=[&](bool nullTerm,bool alignedData,bool truncateSecond,ULONG overrideInstCount)->vector<BYTE> {
                auto appendInst=[&](vector<BYTE>& b,const wstring& name,uint64_t valBytes,bool badNul,bool badAlign){
                    size_t nameBytes=(name.size()+1)*sizeof(wchar_t);
                    size_t instSz=(sizeof(PERF_INSTANCE_HEADER)+nameBytes+7)&~size_t(7);
                    size_t start=b.size();b.resize(start+instSz,0);
                    auto* ih=reinterpret_cast<PERF_INSTANCE_HEADER*>(b.data()+start);
                    ih->Size=ULONG(instSz);ih->InstanceId=1;
                    memcpy(ih+1,name.c_str(),name.size()*sizeof(wchar_t));
                    if(badNul) {
                        auto* ch=reinterpret_cast<wchar_t*>(ih+1);
                        size_t mc=(instSz-sizeof(PERF_INSTANCE_HEADER))/sizeof(wchar_t);
                        for(size_t k=name.size();k<mc;k++)ch[k]=L'X';
                    }
                    size_t dataSz=badAlign?(sizeof(PERF_COUNTER_DATA)+12):(sizeof(PERF_COUNTER_DATA)+8);
                    size_t ds=b.size();b.resize(ds+dataSz,0);
                    auto* cd=reinterpret_cast<PERF_COUNTER_DATA*>(b.data()+ds);
                    cd->dwDataSize=8;cd->dwSize=ULONG(dataSz);
                    memcpy(cd+1,&valBytes,8);
                };
                vector<BYTE> body;
                appendInst(body,L"pid_101_luid_0x00000000_0x00001111_phys_0",512ull*1024*1024,false,false);
                appendInst(body,L"pid_202_luid_0x00000000_0x00002222_phys_0",256ull*1024*1024,!nullTerm,!alignedData);
                if(truncateSecond&&body.size()>12)body.resize(body.size()-12);
                size_t multiSz=sizeof(PERF_MULTI_INSTANCES)+body.size();
                size_t multiPadded=(multiSz+7)&~size_t(7);
                size_t cntSz=sizeof(PERF_COUNTER_HEADER)+multiPadded;
                size_t totSz=sizeof(PERF_DATA_HEADER)+cntSz;
                vector<BYTE> full(totSz,0);
                auto* dh=reinterpret_cast<PERF_DATA_HEADER*>(full.data());
                dh->dwTotalSize=ULONG(totSz);dh->dwNumCounters=1;
                auto* ch=reinterpret_cast<PERF_COUNTER_HEADER*>(full.data()+sizeof(PERF_DATA_HEADER));
                ch->dwStatus=ERROR_SUCCESS;ch->dwType=PERF_MULTIPLE_INSTANCES;ch->dwSize=ULONG(cntSz);
                auto* mi=reinterpret_cast<PERF_MULTI_INSTANCES*>(ch+1);
                mi->dwTotalSize=ULONG(multiPadded);mi->dwInstances=overrideInstCount;
                memcpy(mi+1,body.data(),body.size());
                return full;
            };
            auto goodBlk=makePerfBlock(true,true,false,2);
            auto trailingBlk=makePerfBlock(true,true,false,1); // 声明 1 条但保留 2 条数据 -> 112 字节未消费尾字节！
            std::unordered_map<DWORD,double> parsed;
            std::unordered_set<uint64_t> noDisc;
            std::unordered_set<uint64_t> discOnly{0x0000000000001111ull};
            test(!parsePerflibVramMultiBlock(goodBlk.data(),DWORD(goodBlk.size()),noDisc,parsed),
                 "P1 M10 real Perflib parser returns false (VRAM NA) when system has no confirmed discrete GPU");
            test(parsePerflibVramMultiBlock(goodBlk.data(),DWORD(goodBlk.size()),discOnly,parsed)&&
                 parsed.size()==1&&parsed.count(101)==1&&parsed.count(202)==0&&fabs(parsed[101]-512.0)<0.1,
                 "P1 M10 real Perflib parser filters strictly to discrete LUID and excludes integrated GPU LUID");
            auto badNulBlk=makePerfBlock(false,true,false,2);
            auto badAlignBlk=makePerfBlock(true,false,false,2);
            auto truncBlk=makePerfBlock(true,true,true,2);
            test(!parsePerflibVramMultiBlock(badNulBlk.data(),DWORD(badNulBlk.size()),discOnly,parsed)&&parsed.empty()&&
                 !parsePerflibVramMultiBlock(badAlignBlk.data(),DWORD(badAlignBlk.size()),discOnly,parsed)&&parsed.empty()&&
                 !parsePerflibVramMultiBlock(truncBlk.data(),DWORD(truncBlk.size()),discOnly,parsed)&&parsed.empty()&&
                 !parsePerflibVramMultiBlock(trailingBlk.data(),DWORD(trailingBlk.size()),discOnly,parsed)&&parsed.empty()&&
                 validatePerflibEngineMultiBlock(goodBlk.data(),DWORD(goodBlk.size()))&&
                 !validatePerflibEngineMultiBlock(trailingBlk.data(),DWORD(trailingBlk.size())),
                 "P1 L04 VRAM & Engine Perflib parsers reject non-NUL, unaligned, truncated, and trailing-byte blocks atomically");
            // M11：严格零提前容差（100ns 临界反例：早于创建时间 100ns 即拒收！）
            test(isEtwEventTimestampValidForProcess(10000000ull,10000000ull)&&
                 isEtwEventTimestampValidForProcess(10000000ull,10000001ull)&&
                 !isEtwEventTimestampValidForProcess(10000000ull,9999999ull)&&
                 !isEtwEventTimestampValidForProcess(0,10000000ull),
                 "P1 M11 ETW timestamp check enforces zero early tolerance (100ns earlier rejected)");
        }

        // P0 · H07 & L03：全部 6 档宽度（896/1008/1120/1328/1456/1680）外层表格首末像素与相邻像素、行边界、浮层首末像素全量核验 + 双击同名改命令拦截！
        {
            const Rect pTbl=procTableRect(620.f);
            const Rect sTbl=startupTableRect(620.f);
            const Rect ov620=shutdownOverlayRect(620.f);
            bool allWidthsOuterAndOverlayOk=true;
            for(int wVal:Widths) {
                float sc=float(wVal)/1120.f;
                const PxRect pPx=toPxRect(pTbl,sc);
                const PxRect sPx=toPxRect(sTbl,sc);
                const PxRect ovPx=toPxRect(ov620,sc);
                const int pX=uiRoundPx((pTbl.x+40.f)*sc);
                const int sX=uiRoundPx((sTbl.x+40.f)*sc);
                const int ovX=uiRoundPx((ov620.x+120.f)*sc);
                app.v.logicalH=620.f;app.v.viewScale=sc;app.v.shutdownDeadline=0;
                app.v.page=Page::Processes;
                int hPt=app.v.hitClient(pX,pPx.t,sc,app.data), hPtM1=app.v.hitClient(pX,pPx.t-1,sc,app.data);
                int hPb=app.v.hitClient(pX,pPx.b-1,sc,app.data), hPbP=app.v.hitClient(pX,pPx.b,sc,app.data);
                int rP0=tableRowAtClientY(pPx.t,pTbl,26.f,sc,0,25), rPM1=tableRowAtClientY(pPx.t-1,pTbl,26.f,sc,0,25);
                if(hPt!=ProcTableArea||hPtM1==ProcTableArea||hPb!=ProcTableArea||hPbP==ProcTableArea||rP0!=0||rPM1!=-1) {
                    fprintf(report,"H07_PROC_MISMATCH w=%d attr=%d hPt=%d hPtM1=%d hPb=%d hPbP=%d rP0=%d rPM1=%d\n",
                            wVal,app.v.attribution?1:0,hPt,hPtM1,hPb,hPbP,rP0,rPM1);
                    allWidthsOuterAndOverlayOk=false;
                }
                app.v.page=Page::Startup;
                int hSt=app.v.hitClient(sX,sPx.t,sc,app.data), hStM1=app.v.hitClient(sX,sPx.t-1,sc,app.data);
                int hSb=app.v.hitClient(sX,sPx.b-1,sc,app.data), hSbP=app.v.hitClient(sX,sPx.b,sc,app.data);
                int rS0=tableRowAtClientY(sPx.t,sTbl,27.f,sc,0,25), rSM1=tableRowAtClientY(sPx.t-1,sTbl,27.f,sc,0,25);
                if(hSt!=StartupTableArea||hStM1==StartupTableArea||hSb!=StartupTableArea||hSbP==StartupTableArea||rS0!=0||rSM1!=-1) {
                    fprintf(report,"H07_STARTUP_MISMATCH w=%d attr=%d hSt=%d hStM1=%d hSb=%d hSbP=%d rS0=%d rSM1=%d\n",
                            wVal,app.v.attribution?1:0,hSt,hStM1,hSb,hSbP,rS0,rSM1);
                    allWidthsOuterAndOverlayOk=false;
                }
                // L03：倒计时浮层首末像素与相邻像素在全部 6 档宽度（含 896 与 1456）精确一致，绝不穿透为表格！
                app.v.page=Page::Processes;app.v.shutdownDeadline=GetTickCount64()+15000ull;
                int hOt=app.v.hitClient(ovX,ovPx.t,sc,app.data), hOtM1=app.v.hitClient(ovX,ovPx.t-1,sc,app.data);
                int hOb=app.v.hitClient(ovX,ovPx.b-1,sc,app.data), hObP=app.v.hitClient(ovX,ovPx.b,sc,app.data);
                if(hOt!=CreditBody||hOtM1!=ProcTableArea||hOb!=CreditBody||hObP==CreditBody) {
                    fprintf(report,"L03_OV_MISMATCH w=%d attr=%d hOt=%d hOtM1=%d hOb=%d hObP=%d\n",
                            wVal,app.v.attribution?1:0,hOt,hOtM1,hOb,hObP);
                    allWidthsOuterAndOverlayOk=false;
                }
                app.v.shutdownDeadline=0;
            }
            test(allWidthsOuterAndOverlayOk,
                 "P0 H07/L03 all 6 UI widths match exact rendered first/last/adjacent pixels for tables and shutdown overlay");

            const float s1328=1328.f/1120.f;
            test(tableRowAtClientY(114,pTbl,26.f,s1328,0,25)==0&&tableRowAtClientY(115,pTbl,26.f,s1328,0,25)==1,
                 "P0 H07 at width 1328 process table pixel 115 hits rendered row 1 (not row 0)");
            test(tableRowAtClientY(115,sTbl,27.f,s1328,0,25)==0&&tableRowAtClientY(116,sTbl,27.f,s1328,0,25)==1,
                 "P0 H07 at width 1328 startup table pixel 116 hits rendered row 1 (not row 0)");
            const Rect pTbl624=procTableRect(624.f);
            int botPx=uiRoundPx(pTbl624.bottom()*1.f);
            test(tableClampedRowAtClientY(botPx+30,pTbl624,26.f,1.f,0,25)==19,
                 "P0 H07 marquee clamped at logicalH=624 bottom stops at visible row 19 and never selects hidden row 20");

            app.v.page=Page::Startup;
            app.v.startupSnap={};app.v.startupSnap.atMs=1000;
            app.v.startupSnap.items.clear();
            for(int i=0;i<32;i++) {
                StartupItem it{};it.id=fmt(L"item_%02d",i);it.name=fmt(L"App %02d",i);
                it.entryName=it.name;it.command=fmt(L"C:\\app%02d.exe",i);it.enabled=true;
                app.v.startupSnap.items.push_back(std::move(it));
            }
            app.v.startupSortCol=StartupSortCol::Name;app.v.startupSortAsc=true;
            app.v.logicalH=620.f;app.rebuildStartupOrder();
            app.v.startupScroll=app.v.startupScrollLimit();
            test(app.v.startupScroll==13,"P0 H07 32 items at logicalH=620 clamps max scroll to 13");
            app.v.logicalH=800.f;app.clampAllScrolls();
            test(app.v.startupScroll==7&&app.v.clampedStartupScroll()==7,"P0 H07 stretching to logicalH=800 clamps startupScroll to 7");
            RECT wr{};GetWindowRect(app.hwnd,&wr);
            int curW=wr.right-wr.left;
            SetWindowPos(app.hwnd,nullptr,0,0,curW,int(lround(curW*800./1120.)),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            RECT rc800{};GetClientRect(app.hwnd,&rc800);
            float k800=max(1L,rc800.right)/1120.f;
            Rect stbl=startupTableRect(app.v.logicalH);
            SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(int((stbl.x+40)*k800),int((stbl.y+10)*k800)));
            SendMessageW(app.hwnd,WM_LBUTTONUP,0,MAKELPARAM(int((stbl.x+40)*k800),int((stbl.y+10)*k800)));
            test(app.v.startupSelected.size()==1&&app.v.startupSelected.count(L"item_07")==1,
                 "P0 H07 clicking top row after vertical stretch hits rendered item_07 rather than stale item_13");

            // H06：同名同 ID 启动项在两次点击间 command 被修改并刷新 -> 双击逐字段比对必须取消切换！
            SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(int((stbl.x+40)*k800),int((stbl.y+10)*k800)));
            SendMessageW(app.hwnd,WM_LBUTTONUP,0,MAKELPARAM(int((stbl.x+40)*k800),int((stbl.y+10)*k800)));
            app.v.startupSnap.items[7].command=L"C:\\hijacked_same_id.exe";
            app.v.banner.clear();
            SendMessageW(app.hwnd,WM_LBUTTONDBLCLK,MK_LBUTTON,MAKELPARAM(int((stbl.x+40)*k800),int((stbl.y+10)*k800)));
            test(app.v.banner.find(L"发生变化")!=wstring::npos,
                 "P0 H06 startup double-click cancels when same-ID item command changes between clicks");

            app.opt.extraH=0;app.position();
            app.v.startupSelected.clear();app.v.startupSnap={};app.v.startupOrder.clear();
        }

        // P1 · L03 & P1-03：从实际 1328 渲染像素差定位倒计时浮层全部绘制像素（含 1.5px 红色描边）逐像素验证零外溢、零穿透 + 表头列分隔线悬停/点击一致！
        {
            ProcSnapshot bigSnap{};bigSnap.atMs=500;bigSnap.vramSupported=true;
            for(int i=0;i<25;i++) {
                ProcGroup gg{};gg.key=fmt(L"s1:ov%02d",i);gg.name=fmt(L"OverlayProc %02d",i);
                gg.category=ProcCategory::App;gg.cpuPct=double(50-i);
                ProcItem p1{};p1.pid=DWORD(4000+i*2);p1.createTime=80000+i*2;p1.displayName=gg.name;
                ProcItem p2{};p2.pid=DWORD(4001+i*2);p2.createTime=80001+i*2;p2.displayName=gg.name;
                gg.children={p1,p2};
                bigSnap.groups.push_back(std::move(gg));
            }
            app.action(ScaleBase+3); // 1328x735
            app.v.page=Page::Processes;app.v.procSnap=bigSnap;
            app.v.procSortCol=ProcSortCol::Cpu;app.v.procSortAsc=false;
            app.v.procExpanded.clear();app.v.procSelected.clear();app.v.procScroll=0;
            app.v.attribution=false;app.v.banner.clear();app.v.mx=app.v.my=-1;app.v.mxPx=app.v.myPx=-1;
            app.v.shutdownDeadline=0;
            app.rebuildProcRows();
            draw(1328,nullptr);
            const int sw=app.surface.width, sh=app.surface.height;
            vector<uint32_t> pxNoOv(app.surface.pixels(),app.surface.pixels()+size_t(sw)*sh);

            app.v.shutdownDeadline=GetTickCount64()+15000ull;
            draw(1328,nullptr);
            const uint32_t* pxWithOv=app.surface.pixels();
            const float s1328=float(sw)/1120.f;
            const PxRect ovPx=toPxRect(shutdownOverlayRect(app.v.logicalH),s1328);

            int minX=sw,maxX=-1,minY=sh,maxY=-1,diffCount=0,outsideCount=0;
            for(int y=0;y<sh;y++) {
                for(int x=0;x<sw;x++) {
                    if(pxWithOv[size_t(y)*sw+x]!=pxNoOv[size_t(y)*sw+x]) {
                        ++diffCount;
                        if(x<minX)minX=x;
                        if(x>maxX)maxX=x;
                        if(y<minY)minY=y;
                        if(y>maxY)maxY=y;
                        if(!ovPx.has(x,y))++outsideCount;
                    }
                }
            }
            fprintf(report,"L03 overlay pixel diff: count=%d bbox=[%d..%d,%d..%d] hitRect=[%d..%d,%d..%d) outside=%d\n",
                    diffCount,minX,maxX,minY,maxY,ovPx.l,ovPx.r,ovPx.t,ovPx.b,outsideCount);
            test(diffCount>1000&&outsideCount==0,
                 "P1 L03 rendered 16Pin overlay (including 1.5px red border AA) has zero pixels outside unified hit PxRect");

            // 对最顶、最底、左右实际绘制边界像素均发真实左单击、双击、右键消息，验证 100% 拦截且不选中/展开底层行！
            int probePts[4][2]={{(minX+maxX)/2,minY},{(minX+maxX)/2,maxY},{minX,(minY+maxY)/2},{maxX,(minY+maxY)/2}};
            bool allEdgesIntercepted=true;
            for(auto& pt:probePts) {
                int hRes=app.v.hitClient(pt[0],pt[1],s1328,app.data);
                if(hRes!=CreditBody&&hRes!=AbortPinShutdown)allEdgesIntercepted=false;
                if(!app.overOverlayPx(pt[0],pt[1],s1328))allEdgesIntercepted=false;
                LPARAM lp=MAKELPARAM(pt[0],pt[1]);
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,lp);
                SendMessageW(app.hwnd,WM_LBUTTONUP,0,lp);
                SendMessageW(app.hwnd,WM_LBUTTONDBLCLK,MK_LBUTTON,lp);
                SendMessageW(app.hwnd,WM_RBUTTONUP,0,lp);
            }
            test(allEdgesIntercepted&&app.v.procSelected.empty()&&app.v.procExpanded.empty(),
                 "P1 L03 click/dblclick/rclick on actual rendered overlay border pixels never pierce underlying expandable rows");

            // P1-03：1328 宽进程页与启动应用页表头每一条列分隔线两侧像素：toPxRect 悬停与 hitClient 点击列 100% 一致！
            app.v.shutdownDeadline=0;
            bool hdrColsOk=true;
            {
                app.v.page=Page::Processes;
                static constexpr float pColW[ProcColCount]={246.f,62.f,86.f,84.f,84.f,62.f,88.f,108.f};
                Rect ph=procHeaderRect();int py=uiRoundPx((ph.y+ph.h*0.5f)*s1328);
                float cx=ph.x;
                for(int c=0;c<ProcColCount;c++) {
                    PxRect pr=toPxRect({cx,ph.y,pColW[c],ph.h},s1328);
                    if(app.v.hitClient(pr.l,py,s1328,app.data)!=ProcColSortBase+c||
                       app.v.hitClient(pr.r-1,py,s1328,app.data)!=ProcColSortBase+c)hdrColsOk=false;
                    cx+=pColW[c];
                }
                // 显式核验报告指出的 1328 宽进程页 X=608 (列0/列1分界) 与启动页 X=589 (列0/列1分界)
                if(app.v.hitClient(607,py,s1328,app.data)!=ProcColSortBase+0||
                   app.v.hitClient(608,py,s1328,app.data)!=ProcColSortBase+1)hdrColsOk=false;
                app.v.page=Page::Startup;
                static constexpr float sColW[StartupColCount]={230.f,160.f,80.f,110.f,240.f};
                Rect shdr=startupHeaderRect();int sy=uiRoundPx((shdr.y+shdr.h*0.5f)*s1328);
                float sx=shdr.x;
                for(int c=0;c<StartupColCount;c++) {
                    PxRect sr=toPxRect({sx,shdr.y,sColW[c],shdr.h},s1328);
                    if(app.v.hitClient(sr.l,sy,s1328,app.data)!=StartupColSortBase+c||
                       app.v.hitClient(sr.r-1,sy,s1328,app.data)!=StartupColSortBase+c)hdrColsOk=false;
                    sx+=sColW[c];
                }
                if(app.v.hitClient(588,sy,s1328,app.data)!=StartupColSortBase+0||
                   app.v.hitClient(589,sy,s1328,app.data)!=StartupColSortBase+1)hdrColsOk=false;
            }
            test(hdrColsOk,
                 "P1 H07 process and startup table header dividers match exact pixel boundaries (607/608 and 588/589 at 1328w)");
        }

        // B. 顶部新导航栏点击 + 进程页模拟拖拽框选多行
        app.v.page=Page::Home;
        click(navTabRect(1).x+20.f,navTabRect(1).y+15.f);
        test(app.v.page==Page::Processes,"v4 top nav tab switches to Processes");
        click(navTabRect(2).x+20.f,navTabRect(2).y+15.f);
        test(app.v.page==Page::Startup,"v4 top nav tab switches to Startup");
        click(navTabRect(0).x+20.f,navTabRect(0).y+15.f);
        test(app.v.page==Page::Home,"v4 top nav tab switches back to Home");

        app.v.page=Page::Processes;
        app.v.procSnap=mock;app.v.procSortCol=ProcSortCol::GpuVram;app.v.procSortAsc=false;
        app.v.procExpanded.clear();app.v.procSelected.clear();app.rebuildProcRows();
        RECT rc{};GetClientRect(app.hwnd,&rc);
        float k=max(1L,rc.right)/1120.f;
        Rect tbl=procTableRect(app.v.logicalH);
        SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(int((tbl.x+60)*k),int((tbl.y+8)*k)));
        test(app.v.procFrozen,"P1 L03 mouse down immediately freezes process order before 4px threshold");
        SendMessageW(app.hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(int((tbl.x+200)*k),int((tbl.y+66)*k)));
        test(app.v.procMarquee&&app.v.procSelected.size()==3,"v4 mouse marquee selects spanned process rows");
        SendMessageW(app.hwnd,WM_LBUTTONUP,0,MAKELPARAM(int((tbl.x+200)*k),int((tbl.y+66)*k)));
        test(!app.v.procMarquee&&!app.v.procFrozen&&app.v.procSelected.size()==3,"v4 releasing mouse keeps marquee selection and unfreezes");
        app.v.procSortCol=ProcSortCol::Name;app.v.procSortAsc=true;app.v.procSelected.clear();

        // P0 · R03 故障注入：中途查询失败不推进时间基准并清空差分历史，恢复首帧零尖峰！
        test(verifyR03QueryFailureResetsBaseline(),
             "P0 R03 fault-injection: query failure clears baseline/history and recovery first tick produces zero spike");

        // P0-06 · 16Pin 真实高危保护与全类型模态框组合端到端测试：
        // 分别覆盖 ① 进程 MB_YESNO 确认框、② 通用 AIDA64 MB_YESNO 确认框 (showModalBox)、③ 普通 MB_OK 说明框 (showModalBox)
        // 并在确认框自动退回后，校验窗口重新启用且经真实 WM_LBUTTONDOWN + WM_LBUTTONUP 鼠标点击红色「取消关机」按钮取消倒计时！
        {
            const bool oldAuto=app.v.pinCfg.autoShutdown;
            const auto oldSeries=app.data.series;
            // 合成高危倒计时自检期间拉长真实 Feed 周期至 5s，避免 500ms 真实安全读数穿插解除合成倒计时造成测试抖动
            const int oldFeedInt=app.feed.intervalMs.exchange(5000);
            SetEvent(app.feed.changed);
            pump();
            auto runModalCountdownCase=[&](UINT boxFlags,int expectedRet,bool setProcConfirmFlag)->bool {
                pump();
                app.pinGuard=PinGuard{}; // 完整重置单测夹具，避免前一条单测点击「取消关机」留下的 5 分钟 cancelUntilMs 冷却阻断后续测试
                app.v.pinCfg.autoShutdown=true;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                if(setProcConfirmFlag)app.procConfirmOpen=true;
                static App* gModalApp=nullptr;
                static bool gModalTriggered=false;
                static ULONGLONG modalTimerAt=0,modalCancelAt=0;
                modalTimerAt=modalCancelAt=0;
                gModalApp=&app;
                gModalTriggered=false;
                const ULONGLONG t0=GetTickCount64();
                UINT_PTR tid=SetTimer(nullptr,0,80,[](HWND,UINT,UINT_PTR id,DWORD) noexcept {
                    KillTimer(nullptr,id);
                    if(!gModalApp)return;
                    modalTimerAt=GetTickCount64();
                    try {
                        const ULONGLONG base=GetTickCount64();
                        const int holdSec=max(1,gModalApp->v.pinCfg.criticalHoldSec);
                        const int steps=holdSec+2;
                        GpuData gs{};gs.identity=verifyCard(304).identity();gs.pins.available=true;gs.pins.trustedNative=true;
                        gs.pins.volts={12.0,12.0,12.0,12.0,12.0,12.0};
                        gs.pins.amps={13.5,8.0,8.0,8.0,8.0,8.0};
                        gs.pins.totalAmps=53.5;gs.pins.totalWatts=642.0;
                        const ULONGLONG tStart=base>ULONGLONG(steps)*1000ull?(base-ULONGLONG(steps)*1000ull):1000ull;
                        ULONGLONG lastMs=tStart;
                        for(int s=0;s<=steps;s++) {
                            Sample tk{};
                            tk.ms=tStart+ULONGLONG(s)*1000ull;
                            tk.intervalMs=1000;
                            tk.epoch=gModalApp->feed.epoch.load();
                            tk.gpus={gs};
                            gModalApp->data.series.push_back(tk);
                            lastMs=tk.ms;
                        }
                        gModalApp->evaluatePinsBatch(size_t(steps+1),lastMs);
                        modalCancelAt=GetTickCount64();
                        gModalTriggered=true;
                    } catch(...) {
                    }
                });
                if(!tid)return false;
                int mbRet=app.showModalBox(L"[CornerScope 自动化自检] 验证 16Pin 真实高危倒计时到达时自动关闭全部模态框。",
                                           L"CornerScope · 模态自检",boxFlags);
                if(tid)KillTimer(nullptr,tid);
                const ULONGLONG elapsed=GetTickCount64()-t0;
                if(setProcConfirmFlag)app.procConfirmOpen=false;
                const bool winEnabled=(IsWindowEnabled(app.hwnd)!=FALSE);
                const bool hadRealCountdown=(app.v.shutdownDeadline!=0&&!app.v.pinDrillActive);
                // 倒计时期间尝试再次弹窗必须被 showModalBox 门控拦截返回 IDCANCEL
                const bool blockedNewModal=hadRealCountdown&&(app.showModalBox(L"不应弹出",L"拦截检验",MB_OK)==IDCANCEL);
                // 走真实客户区像素坐标 + WM_LBUTTONDOWN + WM_LBUTTONUP 点击红色「取消关机」按钮！
                RECT rcBtn{};GetClientRect(app.hwnd,&rcBtn);
                float kb=max(1L,rcBtn.right)/1120.f;
                app.v.viewScale=kb;app.v.logicalH=max(620.f,rcBtn.bottom/kb);
                Rect cb=shutdownCancelRect(app.v.logicalH);
                int bx=uiRoundPx((cb.x+cb.w*0.5f)*kb), by=uiRoundPx((cb.y+cb.h*0.5f)*kb);
                bool hitCancelBtn=(app.v.hitClient(bx,by,kb,app.data)==AbortPinShutdown);
                LPARAM blp=MAKELPARAM(bx,by);
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,blp);
                SendMessageW(app.hwnd,WM_LBUTTONUP,0,blp);
                bool cancelledByMouse=(app.v.shutdownDeadline==0&&!app.pinGuard.hasActiveShutdown());
                app.pinGuard=PinGuard{};
                app.data.series=oldSeries;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                app.v.banner.clear();
                fprintf(report,"Dialog times firstDispatch=%llu evaluation=%llu close=%llu\n",
                        modalTimerAt-t0,modalCancelAt-modalTimerAt,t0+elapsed-modalCancelAt);
                fprintf(report,"Dialog test proc=%d fired=%d result=%d expected=%d took=%llu enabled=%d countdown=%d blocked=%d hit=%d cancelled=%d\n",
                        setProcConfirmFlag,gModalTriggered,mbRet,expectedRet,elapsed,winEnabled,hadRealCountdown,blockedNewModal,hitCancelBtn,cancelledByMouse);
                return gModalTriggered&&mbRet==expectedRet&&elapsed<2000&&winEnabled&&hadRealCountdown&&
                       blockedNewModal&&hitCancelBtn&&cancelledByMouse;
            };
            const DWORD gdiBeforeModal=gdiCount();
            // 用独立的 Win32 线程和静态控件作对照，不触发本程序绘制或应用菜单逻辑。
            auto nativeDialogs=[](HWND owner,UINT flags) -> bool {
                static thread_local bool dismissed=false;
                dismissed=false;
                auto closeBox=SetTimer(nullptr,0,60,[](HWND,UINT,UINT_PTR id,DWORD) noexcept {
                    EnumThreadWindows(GetCurrentThreadId(),[](HWND dlg,LPARAM) noexcept -> BOOL {
                        wchar_t name[32]{};
                        if(GetClassNameW(dlg,name,32)&&wcscmp(name,L"#32770")==0)
                            dismissed=EndDialog(dlg,IDOK)!=FALSE;
                        return !dismissed;
                    },0);
                    if(dismissed)KillTimer(nullptr,id);
                });
                int ret=closeBox?MessageBoxW(owner,L"Win32",L"Verify",flags):0;
                if(closeBox)KillTimer(nullptr,closeBox);
                HMENU popup=CreatePopupMenu();
                if(popup)AppendMenuW(popup,MF_STRING,1,L"Win32");
                static thread_local bool cancelled=false;
                cancelled=false;
                auto closeMenu=SetTimer(nullptr,0,60,[](HWND,UINT,UINT_PTR id,DWORD) noexcept {
                    KillTimer(nullptr,id);
                    cancelled=EndMenu()!=FALSE;
                });
                if(popup&&closeMenu)TrackPopupMenu(popup,TPM_RETURNCMD|TPM_NONOTIFY,4,4,0,owner,nullptr);
                if(closeMenu)KillTimer(nullptr,closeMenu);
                if(popup)DestroyMenu(popup);
                return dismissed&&ret==IDOK&&cancelled;
            };
            // 在同一条专用 UI 线程上重复，避免把第二次新建线程当成弹窗热路径。
            struct NativeResults {
                array<bool,8> ok{};
                array<DWORD,8> counts{};
                array<ULONGLONG,8> times{};
            };
            auto native=std::make_shared<NativeResults>();
            std::thread comparison([native,nativeDialogs] {
                HWND owner=CreateWindowExW(0,L"STATIC",L"Verify",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                if(!owner)return;
                for(size_t i=0;i<native->ok.size();++i) {
                    const auto begin=GetTickCount64();
                    native->ok[i]=nativeDialogs(owner,i%2?MB_OK|MB_ICONINFORMATION:MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING);
                    native->times[i]=GetTickCount64()-begin;
                    native->counts[i]=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
                }
                DestroyWindow(owner);
            });
            HANDLE nativeThread=reinterpret_cast<HANDLE>(comparison.native_handle());
            const auto compareDeadline=GetTickCount64()+16000;
            DWORD waitResult=WAIT_TIMEOUT;
            for(;;) {
                const auto now=GetTickCount64();
                if(now>=compareDeadline){waitResult=WaitForSingleObject(nativeThread,0);break;}
                waitResult=MsgWaitForMultipleObjects(1,&nativeThread,FALSE,DWORD(compareDeadline-now),QS_ALLINPUT);
                if(waitResult!=WAIT_OBJECT_0+1)break;
                pump();
            }
            test(waitResult==WAIT_OBJECT_0,"native control thread finished within its single deadline");
            if(waitResult!=WAIT_OBJECT_0) {
                // 线程仅持有私有结果和 Win32 控件，不引用验证栈。失败时不再读取其数组。
                comparison.detach();
                fclose(report);
                return 13;
            }
            comparison.join();
            const auto& nativeOk=native->ok;
            const auto& nativeCounts=native->counts;
            const auto& nativeTimes=native->times;
            test(std::all_of(nativeOk.begin(),nativeOk.end(),[](bool ok){return ok;}),
                 "isolated Win32 modal/menu close without application painting");
            test(std::all_of(nativeCounts.begin(),nativeCounts.end(),[](DWORD n){return n>0;}),
                 "native GDI queries all succeeded");
            test(std::all_of(nativeCounts.begin()+4,nativeCounts.end(),[&](DWORD n){return n<=nativeCounts[3];}),
                 "native raw GDI count never exceeds warm count for four repetitions after two warmups of both dialog types");
            fprintf(report,"GDI native-only before=%lu afterThread=%lu (count/ms)",gdiBeforeModal,gdiCount());
            for(size_t i=0;i<nativeOk.size();++i)fprintf(report," %lu/%llu",nativeCounts[i],nativeTimes[i]);
            fprintf(report,"\n");
            test(runModalCountdownCase(MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING,IDNO,true),
                 "P0 16Pin real countdown auto-dismisses process MB_YESNO confirm and cancels via real mouse click");
            test(runModalCountdownCase(MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION,IDNO,false),
                 "P0 16Pin real countdown auto-dismisses generic AIDA64 MB_YESNO modal and cancels via real mouse click");
            test(runModalCountdownCase(MB_OK|MB_ICONINFORMATION,IDOK,false),
                 "P0 16Pin real countdown auto-dismisses generic MB_OK info dialog and cancels via real mouse click");
            const DWORD gdiAfterModal=gdiCount();

            // P1-A：三类真实弹出菜单（通用 popup、进程右键 showProcContextMenu、启动项右键 showStartupContextMenu）
            // 在 16Pin 真实高危倒计时到来时自动退出 + 倒计时期间 SamplingFailed 非阻塞拦截不关窗 + 鼠标消息点击「取消关机」！
            auto runMenuCountdownCase=[&](int menuKind)->bool {
                pump();
                app.pinGuard=PinGuard{};
                app.v.pinCfg.autoShutdown=true;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                if(menuKind==1) {
                    app.v.page=Page::Processes;app.v.procSnap=mock;app.rebuildProcRows();
                    if(!app.v.procRows.empty())app.v.procSelected={app.v.procRows.back().selectKey};
                } else if(menuKind==2) {
                    app.v.page=Page::Startup;
                    if(app.v.startupSnap.items.empty()) {
                        StartupItem si{};si.id=L"menu_s0";si.name=L"MenuTestApp";si.enabled=true;
                        app.v.startupSnap.items={si};app.rebuildStartupOrder();
                    }
                    app.v.startupSelected={app.v.startupSnap.items[0].id};
                }
                static App* gMenuApp=nullptr;
                static bool gMenuTriggered=false;
                gMenuApp=&app;gMenuTriggered=false;
                const ULONGLONG t0=GetTickCount64();
                UINT_PTR tid=SetTimer(nullptr,0,40,[](HWND,UINT,UINT_PTR id,DWORD) noexcept {
                    KillTimer(nullptr,id);
                    if(!gMenuApp)return;
                    try {
                        const ULONGLONG base=GetTickCount64();
                        const int holdSec=max(1,gMenuApp->v.pinCfg.criticalHoldSec);
                        const int steps=holdSec+2;
                        GpuData gs{};gs.identity=verifyCard(305).identity();gs.pins.available=true;gs.pins.trustedNative=true;
                        gs.pins.volts={12.0,12.0,12.0,12.0,12.0,12.0};
                        gs.pins.amps={13.6,8.0,8.0,8.0,8.0,8.0};
                        gs.pins.totalAmps=53.6;gs.pins.totalWatts=643.2;
                        const ULONGLONG tStart=base>ULONGLONG(steps)*1000ull?(base-ULONGLONG(steps)*1000ull):1000ull;
                        ULONGLONG lastMs=tStart;
                        for(int s=0;s<=steps;s++) {
                            Sample tk{};tk.ms=tStart+ULONGLONG(s)*1000ull;tk.intervalMs=1000;
                            tk.epoch=gMenuApp->feed.epoch.load();tk.gpus={gs};
                            gMenuApp->data.series.push_back(tk);lastMs=tk.ms;
                        }
                        gMenuApp->evaluatePinsBatch(size_t(steps+1),lastMs);
                        gMenuTriggered=true;
                    } catch(...) {
                    }
                });
                if(!tid)return false;
                if(menuKind==0) {
                    HMENU hm=CreatePopupMenu();
                    AppendMenuW(hm,MF_STRING,About,L"CornerScope Menu Test");
                    app.popup(hm);
                } else if(menuKind==1) {
                    app.showProcContextMenu();
                } else {
                    app.showStartupContextMenu();
                }
                if(tid)KillTimer(nullptr,tid);
                const ULONGLONG elapsed=GetTickCount64()-t0;
                const bool menusClosed=!app.anyMenuOpen&&!app.procMenuOpen&&!app.startupMenuOpen;
                const bool winEnabled=(IsWindowEnabled(app.hwnd)!=FALSE);
                const bool hadRealCountdown=(app.v.shutdownDeadline!=0&&!app.v.pinDrillActive);
                const bool blockedModalInCountdown=hadRealCountdown&&(app.showModalBox(L"不应弹出",L"门控检验",MB_OK)==IDCANCEL);
                // 真实鼠标点击红色「取消关机」按钮解除倒计时
                RECT rcBtn{};GetClientRect(app.hwnd,&rcBtn);
                float kb=max(1L,rcBtn.right)/1120.f;
                app.v.viewScale=kb;app.v.logicalH=max(620.f,rcBtn.bottom/kb);
                Rect cb=shutdownCancelRect(app.v.logicalH);
                int bx=uiRoundPx((cb.x+cb.w*0.5f)*kb), by=uiRoundPx((cb.y+cb.h*0.5f)*kb);
                bool hitCancelBtn=(app.v.hitClient(bx,by,kb,app.data)==AbortPinShutdown);
                LPARAM blp=MAKELPARAM(bx,by);
                SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,blp);
                SendMessageW(app.hwnd,WM_LBUTTONUP,0,blp);
                bool cancelledByMouse=(app.v.shutdownDeadline==0&&!app.pinGuard.hasActiveShutdown());
                app.pinGuard=PinGuard{};app.data.series=oldSeries;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                app.v.banner.clear();app.v.procSelected.clear();app.v.startupSelected.clear();
                return gMenuTriggered&&elapsed<2000&&menusClosed&&winEnabled&&hadRealCountdown&&
                       blockedModalInCountdown&&hitCancelBtn&&cancelledByMouse;
            };
            test(runMenuCountdownCase(0),
                 "P1-A 16Pin real countdown auto-dismisses generic popup menu, blocks modal re-entry, and cancels via mouse");
            test(runMenuCountdownCase(1),
                 "P1-A 16Pin real countdown auto-dismisses process context menu, blocks modal re-entry, and cancels via mouse");
            test(runMenuCountdownCase(2),
                 "P1-A 16Pin real countdown auto-dismisses startup context menu, blocks modal re-entry, and cancels via mouse");
            const DWORD gdiAfterMenu=gdiCount();
            fprintf(report,"GDI application first modal=%lu menu=%lu\n",gdiAfterModal,gdiAfterMenu);
            DWORD priorRaw=gdiAfterMenu;
            for(int run=1;run<=3;run++) {
                bool dialogs=runModalCountdownCase(MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING,IDNO,true);
                dialogs&=runModalCountdownCase(MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION,IDNO,false);
                dialogs&=runModalCountdownCase(MB_OK|MB_ICONINFORMATION,IDOK,false);
                DWORD afterDialogs=gdiCount();
                bool menus=true;
                for(int kind=0;kind<3;kind++)menus&=runMenuCountdownCase(kind);
                DWORD afterMenus=gdiCount();
                fprintf(report,"GDI repeat %d modal=%lu menu=%lu dialogs=%d menus=%d\n",
                        run,afterDialogs,afterMenus,dialogs,menus);
                test(dialogs&&menus,"repeat prompt, menu and cancellation interactions finish");
                test(afterDialogs<=priorRaw&&afterMenus<=priorRaw,
                     "raw GDI count never grows between repeated application modal/menu and cancellation cycles");
                priorRaw=afterMenus;
            }

            // P1-A 真实采集线程异常退出端到端回归：
            // 1) 真实倒计时进行中向真实 Feed 线程注入异常使其经 catch(...) 退出并投递真实 SamplingFailed；
            // 2) 验证旧保护计时与倒计时安全失效（绝不凭过期死读数误关机）、面板不关闭且持续显示可见琥珀告警条（不被倒计时遮蔽）；
            // 3) 真实像素核验告警条可见，并通过真实鼠标点击「重启采集」按钮重启 Feed 线程恢复产出新硬件帧！
            {
                app.pinGuard=PinGuard{};
                app.v.pinCfg.autoShutdown=true;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;
                const ULONGLONG nowF=GetTickCount64();
                const int holdF=max(1,app.v.pinCfg.criticalHoldSec);
                const ULONGLONG t0F=nowF>ULONGLONG(holdF+2)*1000ull?(nowF-ULONGLONG(holdF+2)*1000ull):1000ull;
                GpuData gsF{};gsF.identity=verifyCard(302).identity();gsF.pins.available=true;gsF.pins.trustedNative=true;
                gsF.pins.volts={12.0,12.0,12.0,12.0,12.0,12.0};gsF.pins.amps={13.5,8.0,8.0,8.0,8.0,8.0};
                gsF.pins.totalAmps=53.5;gsF.pins.totalWatts=642.0;
                for(int s=0;s<=holdF+2;s++) {
                    Sample tk{};tk.ms=t0F+ULONGLONG(s)*1000ull;tk.intervalMs=1000;
                    tk.epoch=app.feed.epoch.load();tk.gpus={gsF};
                    app.data.series.push_back(tk);
                }
                app.evaluatePinsBatch(size_t(holdF+3),t0F+ULONGLONG(holdF+2)*1000ull);
                bool armedBeforeThrow=(app.v.shutdownDeadline!=0&&app.pinGuard.hasActiveShutdown());

                auto throwHk=std::make_shared<Feed::TestHook>(false,true);
                app.feed.setTestHook(throwHk);
                app.feed.intervalMs.store(200);
                SetEvent(app.feed.changed);
                bool hitThrow=(WaitForSingleObject(throwHk->doneEv,2500)==WAIT_OBJECT_0);
                ULONGLONG tw0=GetTickCount64();
                while(GetTickCount64()-tw0<2500&&(!app.feed.threadExited.load()||!app.v.samplingFailed)) {
                    MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_ALLINPUT);pump();
                }
                app.feed.setTestHook(nullptr);
                bool safeInvalidated=(app.feed.threadExited.load()&&app.v.samplingFailed&&
                                      app.v.shutdownDeadline==0&&!app.pinGuard.hasActiveShutdown()&&
                                      !app.pinGuard.hasActiveCritical()&&IsWindow(app.hwnd)&&app.modalDialogDepth==0);
                // P1-1 三大采集异常边界补充验证：
                // (1) 首帧到达前 (data.series.empty()) 发生异常，依然渲染可见琥珀告警条与「重启采集」命中区；
                // (2) 高危演习 (pinDrillActive) 期间发生异常，强制中止演习清空倒计时，露出琥珀告警条；
                // (3) abortPendingShutdown 与重启采集 (Feed::restart) 必须清空旧代残留 throttleMask，绝不跨代降功耗！
                auto countAmberPixels=[&](int& outBg,int& outBtn) {
                    outBg=0;outBtn=0;
                    app.v.page=Page::Home;app.v.mx=-1;app.v.my=-1;app.v.mxPx=-1;app.v.myPx=-1;
                    draw(1328,nullptr);
                    float scA=1328.f/1120.f;
                    PxRect bPx=toPxRect(samplingFailedOverlayRect(app.v.logicalH),scA);
                    PxRect btnP=toPxRect(samplingRetryRect(app.v.logicalH),scA);
                    const Color* pb=app.surface.pixels();
                    for(int py=bPx.t;py<bPx.b;py++) {
                        for(int px=bPx.l;px<bPx.r;px++) {
                            Color c0=pb[py*1328+px];
                            if(c0==0x3B2107)++outBg;
                            if(btnP.has(px,py)&&c0==0xF59E0B)++outBtn;
                        }
                    }
                };
                int preBg=0, preBtn=0;
                app.data.series.clear();
                app.v.samplingFailed=true;
                countAmberPixels(preBg,preBtn);
                float scPre=1328.f/1120.f;
                Rect rBtnPre=samplingRetryRect(app.v.logicalH);
                bool preFirstFrameHit=(app.v.hitClient(uiRoundPx((rBtnPre.x+rBtnPre.w*0.5f)*scPre),
                                                       uiRoundPx((rBtnPre.y+rBtnPre.h*0.5f)*scPre),scPre,app.data)==RetrySampling);
                app.data.series=oldSeries;

                // 场景 (2)：高危演习进行中收到真实 SamplingFailed -> 立刻中止演习并完整露出告警条！
                app.v.samplingFailed=false;
                app.startPinDrill(3);
                bool drillWasOn=(app.v.pinDrillActive&&app.drillMode==3&&app.v.shutdownDeadline!=0);
                SendMessageW(app.hwnd,SamplingFailed,0,0);
                bool drillAborted=(!app.v.pinDrillActive&&app.drillMode==0&&app.v.shutdownDeadline==0&&app.v.samplingFailed);
                int drillFailBg=0, drillFailBtn=0;
                countAmberPixels(drillFailBg,drillFailBtn);

                for(int id:{PinDrillWarm,PinDrillRisk,PinDrillCrit})app.action(id);
                SendMessageW(app.hwnd,TriggerDrill,3,0);
                test(!app.drillMode&&!app.v.pinDrillActive&&!app.v.shutdownDeadline&&app.v.samplingFailed,
                     "failed sampler rejects every drill action and the direct drill message");
                // 仅已确认采集线程退出后才模拟遗留队列。验证目标在硬件层也没有写入函数。
                const bool mayInject=hitThrow&&safeInvalidated&&app.feed.threadExited.load()&&
                                     app.feed.thread.joinable()&&
                                     WaitForSingleObject(reinterpret_cast<HANDLE>(app.feed.thread.native_handle()),1000)==WAIT_OBJECT_0;
                bool abortClearedThrottle=false;
                if(mayInject){
                    app.feed.throttleMask.store(0x3u);
                    app.abortPendingShutdown(true);
                    abortClearedThrottle=!app.feed.throttleMask.load();
                    app.feed.throttleMask.store(0x5u);
                    app.feed.throttleOkMask.store(0u);
                }
                test(mayInject&&abortClearedThrottle,"failed-feed injection requires a confirmed native thread exit");

                // 常规有数据场景像素复核 + 点击「重启采集」真实恢复
                int amberBgCount=0, amberBtnCount=0;
                countAmberPixels(amberBgCount,amberBtnCount);
                bool alertRendered=(amberBgCount>1000&&amberBtnCount>500&&preBg>1000&&preBtn>500&&preFirstFrameHit&&
                                    drillWasOn&&drillAborted&&drillFailBg>1000&&drillFailBtn>500);
                fprintf(report,"P1-A feed fail overlay: armed=%d hitThrow=%d safeInv=%d amberBg=%d amberBtn=%d preBg=%d drillBg=%d\n",
                        armedBeforeThrow?1:0,hitThrow?1:0,safeInvalidated?1:0,amberBgCount,amberBtnCount,preBg,drillFailBg);
                RECT rcW{};GetClientRect(app.hwnd,&rcW);
                float kw=max(1L,rcW.right)/1120.f;
                app.v.viewScale=kw;app.v.logicalH=max(620.f,rcW.bottom/kw);
                Rect rBtnW=samplingRetryRect(app.v.logicalH);
                app.data.series.clear();
                app.v.shutdownDeadline=GetTickCount64()+10000;
                app.v.pinDrillActive=true;
                countAmberPixels(preBg,preBtn);
                app.v.viewScale=kw;app.v.logicalH=max(620.f,rcW.bottom/kw);
                int wx=uiRoundPx((rBtnW.x+rBtnW.w*0.5f)*kw), wy=uiRoundPx((rBtnW.y+rBtnW.h*0.5f)*kw);
                bool hitRetry=(app.v.hitClient(wx,wy,kw,app.data)==RetrySampling);
                uint64_t pubBeforeRestart=app.feed.publishedCount.load();
                LPARAM rlp=MAKELPARAM(wx,wy);
                if(mayInject&&hitRetry) {
                    SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,rlp);
                    SendMessageW(app.hwnd,WM_LBUTTONUP,0,rlp);
                }
                ULONGLONG rw0=GetTickCount64();
                while(GetTickCount64()-rw0<3500&&(app.feed.threadExited.load()||app.feed.publishedCount.load()<=pubBeforeRestart)) {
                    MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_ALLINPUT);pump();
                }
                bool restartedClean=(!app.v.samplingFailed&&!app.feed.threadExited.load()&&
                                     app.feed.publishedCount.load()>pubBeforeRestart&&
                                     abortClearedThrottle&&verifyPowerCalls().calls==0&&!app.v.pinDrillActive&&
                                     !app.v.shutdownDeadline&&preBg>1000&&preBtn>500&&app.feed.throttleMask.load()==0u&&app.feed.throttleOkMask.load()==0u);
                // 保留刚收到的真实帧，第二次中断单独验证有历史数据时的恢复按钮。
                bool historyRestarted=false;
                if(restartedClean) {
                    pump();
                    auto second=std::make_shared<Feed::TestHook>(false,true);
                    const auto previousGeneration=app.feed.activeReader.load();
                    app.feed.setTestHook(second);SetEvent(app.feed.changed);
                    const bool triggered=WaitForSingleObject(second->doneEv,2500)==WAIT_OBJECT_0;
                    const auto until=GetTickCount64()+2500;
                    while(GetTickCount64()<until&&(!app.feed.threadExited.load()||!app.v.samplingFailed)) {
                        MsgWaitForMultipleObjects(0,nullptr,FALSE,40,QS_ALLINPUT);pump();
                    }
                    app.feed.setTestHook(nullptr);
                    const bool hit=triggered&&previousGeneration&&app.feed.threadExited.load()&&app.v.samplingFailed&&
                                   !app.data.series.empty()&&app.v.hitClient(wx,wy,kw,app.data)==RetrySampling;
                    if(hit) {
                        SendMessageW(app.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,rlp);
                        SendMessageW(app.hwnd,WM_LBUTTONUP,0,rlp);
                        const auto untilFrame=GetTickCount64()+4000;
                        while(GetTickCount64()<untilFrame&&(app.data.series.empty()||
                              app.data.series.back().readerGeneration<=previousGeneration)) {
                            MsgWaitForMultipleObjects(0,nullptr,FALSE,40,QS_ALLINPUT);pump();
                        }
                        historyRestarted=!app.v.samplingFailed&&!app.feed.threadExited.load()&&!app.data.series.empty()&&
                                         app.data.series.back().readerGeneration>previousGeneration;
                    }
                }
                test(historyRestarted,"populated view retry receives a newer Reader generation after a second sampler failure");
                app.pinGuard=PinGuard{};app.data.series=oldSeries;
                app.v.shutdownDeadline=0;app.v.shutdownGpu=-1;app.v.banner.clear();
                test(armedBeforeThrow&&hitThrow&&safeInvalidated&&alertRendered&&hitRetry&&restartedClean,
                     "P1-A/P1-1 real Feed exception exit covers pre-first-frame, active drill abort, clears stale throttleMask across restart, and recovers via RetrySampling");
            }
            app.feed.intervalMs.store(oldFeedInt);
            SetEvent(app.feed.changed);
            app.v.pinCfg.autoShutdown=oldAuto;
        }

        // P0 · M01 / R01 / H08：独立 Verify ETW 前缀 + 5 μs 级中位切换耗时 + 确定性 Stopping 同步点重入！
        test(app.procMgr.etwSessionName().rfind(L"CornerScope_VerifyIO_",0)==0,
             "P0 M01 Verify binary uses isolated CornerScope_VerifyIO_ ETW prefix");

        app.v.procSnap=ProcSnapshot{};app.v.procRows.clear();
        app.procMgr.setHardware(h.gpus,t.ram.total);
        LARGE_INTEGER qf{},q0{},q1{};QueryPerformanceFrequency(&qf);
        vector<double> toggleUs;
        toggleUs.reserve(21);
        for(int i=0;i<21;i++) {
            QueryPerformanceCounter(&q0);
            app.procMgr.setActive((i&1)==0,app.hwnd,ProcUpdated);
            QueryPerformanceCounter(&q1);
            toggleUs.push_back(double(q1.QuadPart-q0.QuadPart)*1e6/double(qf.QuadPart));
        }
        app.procMgr.setActive(false,nullptr,0);
        app.procMgr.stopAndWaitBounded(1500);
        std::sort(toggleUs.begin(),toggleUs.end());
        double medianToggleUs=toggleUs[toggleUs.size()/2];
        double maxToggleUs=toggleUs.back();
        test(medianToggleUs<5.0&&maxToggleUs<1000.0,
             "P0 H08 ProcessManager::setActive median < 5 us and max < 1 ms without blocking UI");

        // R01 + H08 确定性 Stopping 同步点重入：先启动拿到第 1 帧 -> 挂 Stopping 同步点 -> setActive(false) 后确认 isStopping()==true
        // 再在 Stopping 态正中重入 setActive(true) -> 放行同步点 -> 证实平滑重启并持续产出新帧！
        app.procMgr.setActive(true,app.hwnd,ProcUpdated);
        auto w1=GetTickCount64();
        while(GetTickCount64()-w1<3000&&(!app.procMgr.isWorkerRunning()||app.v.procSnap.atMs==0)) {
            MsgWaitForMultipleObjects(0,nullptr,FALSE,80,QS_ALLINPUT);pump();
        }
        ULONGLONG atBeforeFlip=app.v.procSnap.atMs;
        auto stopEvents=std::make_shared<SyncEvents>();
        HANDLE stopSig=stopEvents->entered;
        HANDLE stopWait=stopEvents->resume;
        HANDLE stopDone=stopEvents->done;
        ProcMgrTestHooks stopHk{};
        stopHk.lifetime=stopEvents;
        stopHk.onEnterStoppingSignal=stopSig;
        stopHk.onEnterStoppingWait=stopWait;
        stopHk.onWaitDoneSignal=stopDone;
        app.procMgr.setTestHooksForVerify(stopHk);
        app.procMgr.setActive(false,nullptr,0);
        bool hitExactStopping=(WaitForSingleObject(stopSig,2000)==WAIT_OBJECT_0)&&app.procMgr.isStopping();
        app.procMgr.setTestHooksForVerify(ProcMgrTestHooks{});
        app.procMgr.setActive(true,app.hwnd,ProcUpdated); // 在精确 Stopping 状态窗口中发起重入！
        SetEvent(stopWait);
        bool stopDoneOk=(WaitForSingleObject(stopDone,2500)==WAIT_OBJECT_0);


        auto pStart=GetTickCount64();
        int procTicksAfterFlip=0;
        ULONGLONG lastProcAt=atBeforeFlip;
        double peakDiskBps=0.0, peakNetBps=0.0, selfDiskPeakBps=0.0;
        const DWORD myPid=GetCurrentProcessId();
        bool ioProbeIssued=false;
        bool ioProbeWriteOk=false;
        const char* ioProbeMode="NONE";
        auto runOwnDiskProbe=[&]() {
            wstring ioProbe=dir+L"\\etw_io_probe.tmp";
            constexpr DWORD kBytes=512*1024;
            void* alignedBuf=VirtualAlloc(nullptr,kBytes,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
            if(alignedBuf) {
                memset(alignedBuf,0x5A,kBytes);
                HANDLE hf=CreateFileW(ioProbe.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,
                                      FILE_FLAG_NO_BUFFERING|FILE_FLAG_WRITE_THROUGH,nullptr);
                if(hf!=INVALID_HANDLE_VALUE) {
                    ioProbeMode="NO_BUFFERING";
                } else {
                    hf=CreateFileW(ioProbe.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_FLAG_WRITE_THROUGH,nullptr);
                    if(hf!=INVALID_HANDLE_VALUE)ioProbeMode="WRITE_THROUGH";
                }
                if(hf!=INVALID_HANDLE_VALUE) {
                    DWORD wr=0;
                    BOOL ok=WriteFile(hf,alignedBuf,kBytes,&wr,nullptr);
                    FlushFileBuffers(hf);
                    CloseHandle(hf);
                    DeleteFileW(ioProbe.c_str());
                    ioProbeWriteOk=(ok!=FALSE&&wr==kBytes);
                }
                VirtualFree(alignedBuf,0,MEM_RELEASE);
            }
        };
        while(GetTickCount64()-pStart<6500&&(procTicksAfterFlip<2||(elevated()&&selfDiskPeakBps<=1024.0&&procTicksAfterFlip<4))) {
            MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);pump();
            if(app.v.procSnap.atMs&&app.v.procSnap.atMs!=lastProcAt&&app.v.procSnap.totalProcesses>0) {
                lastProcAt=app.v.procSnap.atMs;
                peakDiskBps=max(peakDiskBps,app.v.procSnap.totalDiskBps);
                if(good(app.v.procSnap.totalNetBps))peakNetBps=max(peakNetBps,app.v.procSnap.totalNetBps);
                for(const auto& gp:app.v.procSnap.groups) {
                    for(const auto& ch:gp.children) {
                        if(ch.pid==myPid)selfDiskPeakBps=max(selfDiskPeakBps,ch.diskBps);
                    }
                }
                ++procTicksAfterFlip;
                if(!ioProbeIssued&&(!elevated()||app.v.procSnap.etwActive)) {
                    ioProbeIssued=true;
                    runOwnDiskProbe();
                }
            }
        }
        test(atBeforeFlip>0&&hitExactStopping&&stopDoneOk&&procTicksAfterFlip>=2,
             "P0 R01/H08 deterministic exact-Stopping sync-point re-entry keeps ProcessManager sampling cleanly");

        const bool etwWasActive=app.v.procSnap.etwActive;
        const bool vramSupp=app.v.procSnap.vramSupported;
        const double totalVram=app.v.procSnap.totalVramMB;
        const double totalDisk=max(peakDiskBps,app.v.procSnap.totalDiskBps);
        const double totalNet=good(app.v.procSnap.totalNetBps)?max(peakNetBps,app.v.procSnap.totalNetBps):peakNetBps;
        const int liveProcs=app.v.procSnap.totalProcesses;
        const size_t liveGroups=app.v.procSnap.groups.size();
        int iconCount=0;
        for(const auto& g:app.v.procSnap.groups)if(g.hasIcon)++iconCount;

        // 真实启停 + 新帧产出 + 切页 GDI 稳定性校验（每次循环均断言 stopAndWaitBounded 与采样时间戳和 GDI 记录）
        app.v.page=Page::Home;draw(1328,nullptr);
        app.v.page=Page::Processes;draw(1328,nullptr);
        auto gdiLiveBefore=gdiCount();
        int liveCyclesNewFrames=0;
        bool allCycleStopsOk=true;
        for(int cyc=0;cyc<2;cyc++) {
            if(!app.procMgr.stopAndWaitBounded(1500))allCycleStopsOk=false;
            app.v.page=Page::Home;draw(1328,nullptr);
            ULONGLONG prevAt=app.v.procSnap.atMs;
            app.v.page=Page::Processes;
            app.procMgr.setActive(true,app.hwnd,ProcUpdated);
            auto cw=GetTickCount64();
            while(GetTickCount64()-cw<2500&&app.v.procSnap.atMs==prevAt) {
                MsgWaitForMultipleObjects(0,nullptr,FALSE,80,QS_ALLINPUT);pump();
            }
            if(app.v.procSnap.atMs!=prevAt)++liveCyclesNewFrames;
            draw(1328,nullptr);
            fprintf(report,"v4 live GDI cycle %d: snapAt=%llu gdi=%lu\n",
                    cyc+1,app.v.procSnap.atMs,gdiCount());
        }
        bool stoppedClean=app.procMgr.stopAndWaitBounded(2000);
        auto gdiLiveAfter=gdiCount();
        fprintf(report,"v4 live GDI summary: before=%lu after=%lu\n",gdiLiveBefore,gdiLiveAfter);
        test(allCycleStopsOk&&liveCyclesNewFrames==2&&stoppedClean&&gdiLiveAfter<=gdiLiveBefore+2,
             "v4 raw GDI objects stay stable across live ProcessManager start/sample/stop cycles");

        auto queryEtwExists=[&](const wstring& sname)->ULONG {
            size_t needBytes=sizeof(EVENT_TRACE_PROPERTIES)+(sname.size()+1)*sizeof(wchar_t)+64;
            vector<BYTE> qbuf(needBytes,0);
            auto* qp=reinterpret_cast<EVENT_TRACE_PROPERTIES*>(qbuf.data());
            qp->Wnode.BufferSize=ULONG(needBytes);
            qp->LoggerNameOffset=sizeof(EVENT_TRACE_PROPERTIES);
            return ControlTraceW(0,sname.c_str(),qp,EVENT_TRACE_CONTROL_QUERY);
        };
        bool etwSessionGone=!elevated()||(queryEtwExists(app.procMgr.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND);
        fprintf(report,"v4 live procs=%d groups=%zu icons=%d etw=%d etwGone=%d medToggleUs=%.2f maxToggleUs=%.1f probeMode=%s probeOk=%d selfDisk=%.1f KB/s disk=%.1f KB/s net=%.2f Mbps vramLocalSum=%.1f MB\n",
                liveProcs,liveGroups,iconCount,etwWasActive?1:0,etwSessionGone?1:0,medianToggleUs,maxToggleUs,
                ioProbeMode,ioProbeWriteOk?1:0,selfDiskPeakBps/1024.0,totalDisk/1024.0,good(totalNet)?totalNet*8.0/1e6:-1.0,good(totalVram)?totalVram:-1.0);
        test(liveProcs>30&&liveGroups>15&&iconCount>10&&!app.procMgr.isActive()&&app.procMgr.isStopped()&&app.procMgr.isEtwFullyClean(),
             "v4 live process collector samples multi-tick with icons and cleanly stops worker");
        if(elevated()) {
            test(etwWasActive,"v4 elevated process monitor enables conflict-free system ETW");
            test(ioProbeWriteOk&&selfDiskPeakBps>1024.0,"P1 M11 live kernel ETW + timestamp attribution credits physical disk I/O to Verify own PID");
            test(etwSessionGone&&app.procMgr.etwSessionConfirmedGone()&&app.procMgr.isEtwFullyClean(),
                 "P0 M01/M02/H08 kernel ETW session and consumer confirmed fully cleaned after deactivation");
        }
        double allDiscreteCap=0.0;bool anyDiscrete=false;
        for(const auto& gi:h.gpus)if(gi.kind==GpuKind::Discrete&&good(gi.vramTotal)){allDiscreteCap+=gi.vramTotal;anyDiscrete=true;}
        if(anyDiscrete&&allDiscreteCap>512.0) {
            test(vramSupp&&good(totalVram)&&totalVram>10.0&&totalVram<=allDiscreteCap*1.25,
                 "P1 M10 physical VRAM Local Usage positive and bounded by total discrete GPU capacity");
        }

        // P0-01：采样线程阻塞 >1000ms 时严禁 detach 释放共享资源、严禁发布 Stopped、严禁启动第二个采样线程，且交接有界拒绝！
        {
            ProcessManager pmBlock(true);
            pmBlock.setHardware(h.gpus,t.ram.total);
            auto bEvents=std::make_shared<SyncEvents>();
            HANDLE bSig=bEvents->entered;
            HANDLE bRel=bEvents->resume;
            HANDLE bDone=bEvents->done;
            ProcMgrTestHooks bhk{};
            bhk.lifetime=bEvents;
            bhk.onSampleBlockSignal=bSig;
            bhk.onSampleBlockWait=bRel;
            bhk.onWaitDoneSignal=bDone;
            pmBlock.setTestHooksForVerify(bhk);
            pmBlock.setActive(true,app.hwnd,ProcUpdated);
            bool enteredSample=(WaitForSingleObject(bSig,2500)==WAIT_OBJECT_0);
            pmBlock.setActive(false,nullptr,0);
            Sleep(1100); // 超过旧版 1000ms 阈值，验证绝不 detach、不发 Stopped、不启第二线程！
            bool stayedStopping=pmBlock.isStopping()&&!pmBlock.isStopped()&&(pmBlock.workerStartCount()==1);
            pmBlock.setActive(true,app.hwnd,ProcUpdated);
            Sleep(60);
            bool noSecondWorker=(pmBlock.workerStartCount()==1)&&pmBlock.isStopping();
            bool handoffRejectedWhileBlocked=!pmBlock.prepareForHandoff(150);
            pmBlock.cancelHandoffHold();
            pmBlock.setTestHooksForVerify(ProcMgrTestHooks{});
            SetEvent(bRel);
            bool bDoneOk=(WaitForSingleObject(bDone,2500)==WAIT_OBJECT_0);
            bool cleanAfterRelease=pmBlock.stopAndWaitBounded(2000)&&pmBlock.isStopped()&&pmBlock.isEtwFullyClean();

            test(enteredSample&&bDoneOk&&stayedStopping&&noSecondWorker&&handoffRejectedWhileBlocked&&cleanAfterRelease,
                 "P0 H08 blocked sampler >1100ms stays Stopping without detaching/releasing resources or spawning second worker");
        }

        // P0-A：ETW 消费线程超时阻塞时，必须经历至少两轮真实内部 600ms 超时 (etwConsumerTimeoutCount>=2) 仍绝不 detach/伪造退出，放行后才确认全清！
        if(elevated()) {
            ProcessManager pmCons(true);
            pmCons.setHardware(h.gpus,t.ram.total);
            auto consEvents=std::make_shared<SyncEvents>();
            HANDLE consRel=consEvents->resume;
            HANDLE consDone=consEvents->done;
            ProcMgrTestHooks chk{};
            chk.lifetime=consEvents;
            chk.onConsumerExitBlockWait=consRel;
            chk.onWaitDoneSignal=consDone;
            pmCons.setTestHooksForVerify(chk);
            pmCons.setActive(true,app.hwnd,ProcUpdated);
            ULONGLONG cw0=GetTickCount64();
            ProcSnapshot cs{};
            bool gotActiveEtw=false;
            while(GetTickCount64()-cw0<3000) {
                if(pmCons.pull(cs)&&cs.etwActive){gotActiveEtw=true;break;}
                Sleep(40);
            }
            bool stop1Fail=!pmCons.stopAndWaitBounded(700)&&!pmCons.isEtwFullyClean()&&pmCons.isStopping();
            // 等到内部协调器明确完成至少两轮真实 600ms WAIT_TIMEOUT 等待超时（累计 >= 1000ms 且零等待错误）！
            ULONGLONG tw2=GetTickCount64();
            while(GetTickCount64()-tw2<2200&&pmCons.etwConsumerTimeoutCount()<2)Sleep(40);
            uint64_t timeouts=pmCons.etwConsumerTimeoutCount();
            uint64_t timeoutWaitMs=pmCons.etwConsumerTimeoutWaitMs();
            uint64_t waitErrs=pmCons.etwConsumerWaitErrorCount();
            bool stop2StillFail=(timeouts>=2&&timeoutWaitMs>=1000&&waitErrs==0)&&
                                !pmCons.stopAndWaitBounded(200)&&!pmCons.isEtwFullyClean()&&!pmCons.isStopped();
            bool handoffStillRej=!pmCons.prepareForHandoff(120);
            pmCons.setTestHooksForVerify(ProcMgrTestHooks{});
            SetEvent(consRel);
            bool consDoneOk=(WaitForSingleObject(consDone,2500)==WAIT_OBJECT_0);
            bool stop3Clean=pmCons.stopAndWaitBounded(2000)&&pmCons.isStopped()&&pmCons.isEtwFullyClean();

            fprintf(report,"P0-A/P1-2 blocked consumer timeouts=%llu waitMs=%llu waitErrs=%llu\n",timeouts,timeoutWaitMs,waitErrs);
            test(gotActiveEtw&&stop1Fail&&stop2StillFail&&handoffStillRej&&consDoneOk&&stop3Clean,
                 "P0-A/P1-2 blocked ETW consumer records >=2 strict WAIT_TIMEOUT rounds (>=1000ms, 0 wait errors) without detaching and clears after real OS thread exit");
        }

        // P0-I：ETW 消费线程在 Running 状态下意外退出（模拟外部停止内核会话）-> isEtwHealthy() 立即撤销，下一帧发布 etwActive=false 并切入系统 I/O 回退！
        if(elevated()) {
            ProcessManager pmDrop(true);
            pmDrop.setHardware(h.gpus,t.ram.total);
            pmDrop.setActive(true,app.hwnd,ProcUpdated);
            ULONGLONG d0=GetTickCount64();
            ProcSnapshot ds1{};
            bool gotEtw1=false;
            while(GetTickCount64()-d0<3000) {
                if(pmDrop.pull(ds1)&&ds1.etwActive&&pmDrop.isEtwHealthy()){gotEtw1=true;break;}
                Sleep(40);
            }
            // 在管理器仍处于 Running 期间从外部直接停掉该测试 ETW 会话，迫使消费线程自行退出 ProcessTrace！
            wstring dropName=pmDrop.etwSessionName();
            size_t needB=sizeof(EVENT_TRACE_PROPERTIES)+(dropName.size()+1)*sizeof(wchar_t)+64;
            vector<BYTE> sbuf(needB,0);
            auto* sp=reinterpret_cast<EVENT_TRACE_PROPERTIES*>(sbuf.data());
            sp->Wnode.BufferSize=ULONG(needB);
            sp->LoggerNameOffset=sizeof(EVENT_TRACE_PROPERTIES);
            ULONG stopRc=ControlTraceW(0,dropName.c_str(),sp,EVENT_TRACE_CONTROL_STOP);
            // 等待消费线程退出并在 Running 态下采样出新帧，核实立即撤销健康状态与 etwActive=false！
            ULONGLONG d1=GetTickCount64();
            bool unhealthyWhileRunning=false;
            bool fallbackSnapSeen=false;
            pmDrop.requestImmediateRefresh();
            while(GetTickCount64()-d1<3000) {
                if(!pmDrop.isEtwHealthy()&&pmDrop.isWorkerRunning())unhealthyWhileRunning=true;
                ProcSnapshot ds2{};
                if(unhealthyWhileRunning&&pmDrop.pull(ds2)&&ds2.atMs>ds1.atMs&&!ds2.etwActive&&ds2.totalProcesses>30) {
                    fallbackSnapSeen=true;break;
                }
                pmDrop.requestImmediateRefresh();
                Sleep(60);
            }
            bool dropCleaned=pmDrop.stopAndWaitBounded(1500)&&pmDrop.isStopped()&&pmDrop.isEtwFullyClean();
            test(gotEtw1&&stopRc==ERROR_SUCCESS&&unhealthyWhileRunning&&fallbackSnapSeen&&dropCleaned,
                 "P0-I unexpected ETW consumer exit while Running immediately revokes isEtwHealthy and falls back to etwActive=false");
        }

        // P0-C：ETW 清理失败停在 Stopping 期间用户重新激活 -> 解除故障后无需再次切页即可自动完成清理并重启产出新帧！
        {
            ProcessManager pmStopRe(true);
            pmStopRe.setHardware(h.gpus,t.ram.total);
            pmStopRe.setActive(true,app.hwnd,ProcUpdated);
            ULONGLONG t0=GetTickCount64();
            ProcSnapshot s1{};
            while(GetTickCount64()-t0<3000&&!pmStopRe.pull(s1))Sleep(40);
            uint64_t starts1=pmStopRe.workerStartCount();
            ProcMgrTestHooks ehk{};ehk.injectEtwNotClean=true;
            pmStopRe.setTestHooksForVerify(ehk);
            pmStopRe.setActive(false,nullptr,0);
            ULONGLONG t1=GetTickCount64();
            while(GetTickCount64()-t1<1500&&!pmStopRe.isStopping())Sleep(25);
            Sleep(180);
            bool stuckStopping=pmStopRe.isStopping()&&!pmStopRe.isEtwFullyClean();
            // 清理失败停留在 Stopping 期间用户重新切入进程页！
            pmStopRe.setActive(true,app.hwnd,ProcUpdated);
            Sleep(160);
            bool stillWaitClean=pmStopRe.isStopping()&&(pmStopRe.workerStartCount()==starts1);
            // 仅解除底层故障（绝不再调 setActive 或切页！），验证协调器自行推进 Stopping -> Stopped -> 自动重启并产出新帧！
            pmStopRe.setTestHooksForVerify(ProcMgrTestHooks{});
            ULONGLONG t2=GetTickCount64();
            ProcSnapshot s2{};bool gotNewFrame=false;
            while(GetTickCount64()-t2<3000) {
                if(pmStopRe.workerStartCount()>starts1&&pmStopRe.pull(s2)&&s2.atMs>s1.atMs){gotNewFrame=true;break;}
                Sleep(40);
            }
            bool cleanEnd=pmStopRe.stopAndWaitBounded(1500)&&pmStopRe.isStopped()&&pmStopRe.isEtwFullyClean();
            test(s1.atMs>0&&stuckStopping&&stillWaitClean&&gotNewFrame&&cleanEnd,
                 "P0-C re-activating during Stopping ETW cleanup failure auto-recovers and produces new frames once fault clears without page switch");
        }

        // P1 · M09 确定性同步点并发验证：用 testScanEnteredSignal/ResumeWait 把第 1 轮稳稳钉在扫描正中，再入队第 2 轮，彻底消除竞态假阳性！
        uint64_t scansBefore=app.startupMgr.scanCompletedCount();
        auto scanEvents=std::make_shared<SyncEvents>();
        HANDLE scanSig=scanEvents->entered,scanRel=scanEvents->resume;
        app.startupMgr.setScanSyncHooksForTest(scanSig,scanRel,scanEvents);
        app.startupMgr.scanAsync(app.hwnd,StartupUpdated);
        bool pinnedInFlight=(WaitForSingleObject(scanSig,2000)==WAIT_OBJECT_0)&&
                            app.startupMgr.isScanning()&&(app.startupMgr.scanCompletedCount()==scansBefore);
        app.startupMgr.scanAsync(app.hwnd,StartupUpdated); // 确定性在首轮扫描正中入队第 2 次刷新！
        SetEvent(scanRel);
        auto sStart=GetTickCount64();
        while(GetTickCount64()-sStart<6000&&(app.startupMgr.isScanning()||app.startupMgr.scanCompletedCount()<scansBefore+2)) {
            MsgWaitForMultipleObjects(0,nullptr,FALSE,80,QS_ALLINPUT);pump();
        }

        uint64_t scansAfter=app.startupMgr.scanCompletedCount();
        fprintf(report,"v4 live startup items=%zu scansCompleted=%llu pinnedOverlap=%d\n",
                app.v.startupSnap.items.size(),scansAfter-scansBefore,pinnedInFlight?1:0);
        test(pinnedInFlight&&app.v.startupSnap.atMs>0&&!app.v.startupSnap.items.empty()&&scansAfter>=scansBefore+2,
             "P1 M09 sync-point pinned in-flight startup scanAsync executes queued rescan without losing last refresh");
    }

    // 8. 全 8 页 × 6 档固定宽度 + 纵向拉伸渲染与 GDI 零泄漏校验
    app.v.attribution=false;app.v.banner.clear();app.v.mx=app.v.my=-1;app.v.mxPx=app.v.myPx=-1;
    for(int i=0;i<Pages;i++) {
        app.v.page=Page(i);
        for(int w:Widths) {
            draw(w,w==1328?PageKeys[i]:nullptr);
            if(!app.surface.clipped.empty())for(auto& z:app.surface.clipped)fprintf(report,"CLIP page=%d w=%d %s\n",i,w,utf8(z).c_str());
            test(app.surface.clipped.empty(),"fit at each offered size");
        }
    }
    app.v.page=Page::Home;
    drawAt(1328,200,L"overview-plus200");
    drawAt(1328,500,L"overview-plus500");
    app.v.page=Page::Gpu;
    drawAt(1328,0,L"gpu-16pin");

    // 8.5 深色模式全 8 页 × 6 档宽度渲染 + 背景像素验证 + 0 文字截断 + ThemeAuto 跟随系统 + 深色四档 16Pin 实拍验证
    app.action(ThemeDark);
    app.v.banner.clear();
    test(app.v.darkTheme&&app.surface.isDark(),"dark theme active on view and canvas");
    for(int i=0;i<Pages;i++) {
        app.v.page=Page(i);
        for(int w:Widths) {
            wstring darkName=wstring(PageKeys[i])+L"-dark";
            draw(w,w==1328?darkName.c_str():nullptr);
            test(app.surface.clipped.empty(),"dark theme fit at each offered width");
            if(w==1328)test(app.surface.pixels()[0]==paletteFor(true).bg,"dark theme canvas background pixel");
        }
    }
    app.action(ThemeAuto);app.v.banner.clear();
    test(app.v.themeMode==ThemeMode::Auto&&app.v.darkTheme==systemUsesDarkTheme(),"ThemeAuto follows Windows system theme");
    app.action(ThemeDark);app.v.banner.clear();
    app.v.page=Page::Home;
    app.startPinDrill(1);app.v.banner.clear();draw(1328,L"dark-pin-warm");
    app.startPinDrill(2);app.v.banner.clear();draw(1328,L"dark-pin-risk");
    app.startPinDrill(3);app.v.banner.clear();draw(1328,L"dark-pin-crit");
    app.startPinDrill(0);app.v.banner.clear();
    app.action(ThemeLight);app.v.banner.clear();
    test(!app.v.darkTheme&&!app.surface.isDark(),"light theme restored cleanly");

    auto pass=[&](){for(int i=0;i<Pages;i++){app.v.page=Page(i);draw(1120,nullptr);}};
    auto cold=gdiCount();
    pass();
    auto gdi=gdiCount();
    for(int i=0;i<20;i++)pass();
    auto after=gdiCount();
    fprintf(report,"GDI initial=%lu warm=%lu after160=%lu\n",cold,gdi,after);
    test(after==gdi&&gdi>0,"GDI resource stability without subtractions");

    // 9. 后台暂停/遮挡/退出恢复测试
    app.select(Page::Home);
    app.action(ProfileBase);
    auto end=GetTickCount64()+4800;
    while(GetTickCount64()<end){
        MsgWaitForMultipleObjects(0,nullptr,FALSE,120,QS_ALLINPUT);pump();
        if(app.data.series.back().gpu.status==L"Windows")break;
    }
    test(!app.data.series.back().gpu.collecting&&!app.data.series.back().gpu.hasGpm,"release worker on Windows mode");

    // 10. P0 M03 + 16Pin WM_ENDSESSION(TRUE) 收尾：先独立证实 ETW 存在，再发 WM_ENDSESSION 销毁并测启动中立即停机！
    {
        auto queryEtw=[&](const wstring& sname)->ULONG {
            size_t needBytes=sizeof(EVENT_TRACE_PROPERTIES)+(sname.size()+1)*sizeof(wchar_t)+64;
            vector<BYTE> qbuf(needBytes,0);
            auto* qp=reinterpret_cast<EVENT_TRACE_PROPERTIES*>(qbuf.data());
            qp->Wnode.BufferSize=ULONG(needBytes);
            qp->LoggerNameOffset=sizeof(EVENT_TRACE_PROPERTIES);
            return ControlTraceW(0,sname.c_str(),qp,EVENT_TRACE_CONTROL_QUERY);
        };
        bool existedBeforeEndSession=false;
        if(elevated()) {
            app.procMgr.setActive(true,app.hwnd,ProcUpdated);
            auto ew=GetTickCount64();
            while(GetTickCount64()-ew<2500&&queryEtw(app.procMgr.etwSessionName())!=ERROR_SUCCESS)Sleep(20);
            existedBeforeEndSession=(queryEtw(app.procMgr.etwSessionName())==ERROR_SUCCESS);
            test(existedBeforeEndSession,"P0 M03 pre-check confirms active kernel ETW session exists before WM_ENDSESSION");
        }
        auto tmpLog=dir+L"\\fake_shutdown_log.txt";
        app.opt.shutdownLog=tmpLog;
        app.pendingShutdownLog=L"should_not_write";
        SendMessageW(app.hwnd,WM_ENDSESSION,TRUE,ENDSESSION_LOGOFF);
        SendMessageW(app.hwnd,WM_ENDSESSION,TRUE,ENDSESSION_CLOSEAPP);
        test(GetFileAttributesW(tmpLog.c_str())==INVALID_FILE_ATTRIBUTES,
             "WM_ENDSESSION logoff/closeapp does not write fake shutdown log");
        app.opt.shutdownLog.clear();app.pendingShutdownLog.clear();app.shutdownSubmittedAtMs=0;

        if(elevated()) {
            // 停机后故意尝试重新激活，核实永久 shuttingDown 标志阻止反向重启 ETW
            app.procMgr.setActive(true,app.hwnd,ProcUpdated);
            Sleep(120);
            ULONG qrc=queryEtw(app.procMgr.etwSessionName());
            test(existedBeforeEndSession&&qrc==ERROR_WMI_INSTANCE_NOT_FOUND&&
                 app.procMgr.isStopped()&&app.procMgr.etwSessionConfirmedGone(),
                 "P0 M03 WM_ENDSESSION(TRUE) destroys confirmed active ETW session and permanently blocks restart");

            // M03 确定性同步点测试：将 pmStartingRace 精确钉在 Starting 状态（尚未调用 etw.start），再发 stopForShutdown！
            ProcessManager pmStartingRace(true);
            pmStartingRace.setHardware(h.gpus,t.ram.total);
            auto stEvents=std::make_shared<SyncEvents>();
            HANDLE stSig=stEvents->entered;
            HANDLE stRel=stEvents->resume;
            HANDLE stDone=stEvents->done;
            ProcMgrTestHooks stHk{};
            stHk.lifetime=stEvents;
            stHk.onEnterStartingSignal=stSig;
            stHk.onEnterStartingWait=stRel;
            stHk.onWaitDoneSignal=stDone;
            pmStartingRace.setTestHooksForVerify(stHk);
            pmStartingRace.setActive(true,app.hwnd,ProcUpdated);
            bool hitExactStarting=(WaitForSingleObject(stSig,2000)==WAIT_OBJECT_0)&&pmStartingRace.isStarting();
            pmStartingRace.setTestHooksForVerify(ProcMgrTestHooks{});
            // 在精确 Starting 态发起 stopForShutdown，同时另线程放行 Starting 同步点模拟真实并发中止！
            std::thread relTh([stRel](){Sleep(20);SetEvent(stRel);});
            bool shutOk=pmStartingRace.stopForShutdown(1500);
            relTh.join();
            bool stDoneOk=(WaitForSingleObject(stDone,2500)==WAIT_OBJECT_0);

            test(pmStartingRace.etwSessionName()!=app.procMgr.etwSessionName(),
                 "distinct process monitors in the same PID use independent ETW session names");
            test(hitExactStarting&&stDoneOk&&shutOk&&pmStartingRace.isStopped()&&pmStartingRace.isEtwFullyClean()&&
                 pmStartingRace.etwStartTraceCallCount()==0&&
                 queryEtw(pmStartingRace.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND,
                 "P0 M03 sync-point pinned stopForShutdown during Starting guarantees Stopped and zero StartTraceW calls");
            // P0-F/M03 内部精确同步点 1：把 etw.start() 钉在 lifeMtx 锁内 StartTraceW 前最后一刻 ->
            // stopForShutdown(100) 必须诚实返回 false，放行后零次调用 StartTraceW (etwStartTraceCallCount==0) 并彻底收敛！
            {
                ProcessManager pmPreStart(true);
                pmPreStart.setHardware(h.gpus,t.ram.total);
                auto psEvents=std::make_shared<SyncEvents>();
                HANDLE psSig=psEvents->entered;
                HANDLE psRel=psEvents->resume;
                HANDLE psDone=psEvents->done;
                ProcMgrTestHooks pshk{};
                pshk.lifetime=psEvents;
                pshk.onBeforeStartTraceSignal=psSig;
                pshk.onBeforeStartTraceWait=psRel;
                pshk.onWaitDoneSignal=psDone;
                pmPreStart.setTestHooksForVerify(pshk);
                pmPreStart.setActive(true,app.hwnd,ProcUpdated);
                bool hitPreStart=(WaitForSingleObject(psSig,2500)==WAIT_OBJECT_0);
                // 同步点未放行期间 stopForShutdown(100) 必须超时诚实返回 false！
                bool timedOutHonest=!pmPreStart.stopForShutdown(100);
                pmPreStart.setTestHooksForVerify(ProcMgrTestHooks{});
                SetEvent(psRel);
                bool psDoneOk=(WaitForSingleObject(psDone,2500)==WAIT_OBJECT_0);
                bool convergedClean=pmPreStart.stopForShutdown(1500)&&pmPreStart.isStopped()&&pmPreStart.isEtwFullyClean()&&
                                    pmPreStart.etwStartTraceCallCount()==0&&
                                    queryEtw(pmPreStart.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND;

                test(hitPreStart&&psDoneOk&&timedOutHonest&&convergedClean,
                     "P0-F/M03 exact pre-StartTraceW sync-point: timed-out stopForShutdown returns false honestly and converges with StartTraceW==0");
            }
            // P0-3 精确调度窗口验证：把 etw.start() 钉在“最终取消许可之后、StartTraceW 之前” ->
            // UI 调 stopForShutdown(120) 严格按单截止时间有界返回 false (<350ms、零同步系统调用)，
            // 放行后协调器实调 1 次 StartTraceW 并立即感知 permanentStop 当场回滚清理，二次 stopForShutdown(1500) 彻底收口！
            {
                ProcessManager pmAfterCancel(true);
                pmAfterCancel.setHardware(h.gpus,t.ram.total);
                auto acEvents=std::make_shared<SyncEvents>();
                HANDLE acSig=acEvents->entered;
                HANDLE acRel=acEvents->resume;
                HANDLE acDone=acEvents->done;
                ProcMgrTestHooks achk{};
                achk.lifetime=acEvents;
                achk.onAfterFinalCancelCheckSignal=acSig;
                achk.onAfterFinalCancelCheckWait=acRel;
                achk.onWaitDoneSignal=acDone;
                pmAfterCancel.setTestHooksForVerify(achk);
                pmAfterCancel.setActive(true,app.hwnd,ProcUpdated);
                bool hitAfterCancel=(WaitForSingleObject(acSig,2500)==WAIT_OBJECT_0);
                ULONGLONG st0=GetTickCount64();
                bool boundedHonestFalse=!pmAfterCancel.stopForShutdown(120);
                ULONGLONG stDt=GetTickCount64()-st0;
                pmAfterCancel.setTestHooksForVerify(ProcMgrTestHooks{});
                SetEvent(acRel);
                bool acDoneOk=(WaitForSingleObject(acDone,2500)==WAIT_OBJECT_0);
                const bool coordinated=pmAfterCancel.stopForShutdown(1800);
                const auto life=pmAfterCancel.etwLifecycle();
                const bool exactRollback=life.startResult==ERROR_SUCCESS&&life.created!=0&&
                    life.rollbackTarget==life.created&&pmAfterCancel.etwLastStoppedHandle()==life.created&&
                    life.rollbackConfirmed&&life.stopResult==ERROR_SUCCESS&&life.stopCalls==1;
                fprintf(report,"ETW final permission create=%lu handle=%llu rollback=%llu stopped=%llu result=%lu confirmed=%d\n",
                        life.startResult,life.created,life.rollbackTarget,pmAfterCancel.etwLastStoppedHandle(),life.stopResult,life.rollbackConfirmed);
                bool rolledBackClean=coordinated&&exactRollback&&pmAfterCancel.isStopped()&&
                                     pmAfterCancel.isEtwFullyClean()&&pmAfterCancel.etwStartTraceCallCount()==1&&
                                     queryEtw(pmAfterCancel.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND;

                fprintf(report,"P0-3 after-final-cancel window: hit=%d dt=%llums calls=%llu clean=%d\n",
                        hitAfterCancel?1:0,stDt,pmAfterCancel.etwStartTraceCallCount(),rolledBackClean?1:0);
                test(hitAfterCancel&&boundedHonestFalse&&stDt>=80&&stDt<350&&acDoneOk&&rolledBackClean,
                     "P0-3 after-final-cancel scheduling window: stopForShutdown(120) stays strictly bounded (<350ms), single StartTraceW rolls back immediately and converges clean");
            }
            // P0-F/M03 内部故障注入 2：旧同名会话 QUERY 返回真实 ERROR_ACCESS_DENIED 错误码 -> 记录真实错误、保持未清洁并零次调用 StartTraceW！
            {
                ProcessManager pmOldFail(true);
                pmOldFail.setHardware(h.gpus,t.ram.total);
                ProcMgrTestHooks ohk{};ohk.injectOldSessionQueryError=ERROR_ACCESS_DENIED;
                pmOldFail.setTestHooksForVerify(ohk);
                pmOldFail.setActive(true,app.hwnd,ProcUpdated);
                ULONGLONG t0=GetTickCount64();
                while(GetTickCount64()-t0<2000&&pmOldFail.isEtwFullyClean())Sleep(30);
                bool markedUnclean=!pmOldFail.isEtwFullyClean()&&!pmOldFail.etwSessionConfirmedGone()&&
                                   pmOldFail.etwLastError()==ERROR_ACCESS_DENIED&&
                                   pmOldFail.etwStartTraceCallCount()==0;
                pmOldFail.setTestHooksForVerify(ProcMgrTestHooks{});
                bool cleanAfter=pmOldFail.stopForShutdown(1500)&&pmOldFail.isStopped()&&pmOldFail.isEtwFullyClean()&&
                                queryEtw(pmOldFail.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND;
                test(markedUnclean&&cleanAfter&&pmOldFail.etwLifecycle().queryErrors>0,
                     "injected QUERY ERROR_ACCESS_DENIED blocks creation, counts the error and cleans on retry");
            }
            // P0-F/M03 内部故障注入 3：StartTraceW 后回滚清理失败 -> 保留非零 sessionHandle 且重试清理精准传入原句柄停止并清零！
            {
                ProcessManager pmRbFail(true);
                pmRbFail.setHardware(h.gpus,t.ram.total);
                ProcMgrTestHooks rhk{};rhk.injectRollbackCleanupFail=true;
                pmRbFail.setTestHooksForVerify(rhk);
                pmRbFail.setActive(true,app.hwnd,ProcUpdated);
                ULONGLONG t0=GetTickCount64();
                while(GetTickCount64()-t0<2500&&!pmRbFail.etwLifecycle().rollbackFailureInjected)Sleep(20);
                const auto fault=pmRbFail.etwLifecycle();
                uint64_t retainedHandle=pmRbFail.etwRetainedSessionHandle();
                bool rbUnclean=(fault.rollbackFailureInjected&&fault.rollbackTarget==retainedHandle&&
                                fault.startResult==ERROR_SUCCESS&&fault.created==retainedHandle&&fault.stopCalls==0&&
                                retainedHandle!=0&&!pmRbFail.isEtwFullyClean()&&!pmRbFail.etwSessionConfirmedGone()&&
                                pmRbFail.etwStartTraceCallCount()==1);
                pmRbFail.setTestHooksForVerify(ProcMgrTestHooks{});
                bool rbCleaned=pmRbFail.stopForShutdown(1500)&&pmRbFail.isStopped()&&pmRbFail.isEtwFullyClean()&&
                               pmRbFail.etwRetainedSessionHandle()==0&&
                               pmRbFail.etwLastStoppedHandle()==retainedHandle&&
                               queryEtw(pmRbFail.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND;
                test(rbUnclean&&rbCleaned,
                     "P0-F/M03 post-StartTraceW rollback failure retains exact non-zero sessionHandle and retry passes exact handle to ControlTraceW STOP");
            }
            {
                ProcessManager post(true);
                post.setHardware(h.gpus,t.ram.total);
                post.setActive(true,app.hwnd,ProcUpdated);
                ULONGLONG start=GetTickCount64();
                while(GetTickCount64()-start<3000&&!post.isEtwHealthy())Sleep(15);
                const auto liveHandle=post.etwRetainedSessionHandle();
                const bool active=post.isEtwHealthy()&&liveHandle!=0;
                ProcMgrTestHooks hk{};hk.injectPostStopQueryError=ERROR_ACCESS_DENIED;
                post.setTestHooksForVerify(hk);
                const bool first=!post.stopAndWaitBounded(450);
                const bool second=!post.stopAndWaitBounded(300);
                const auto life=post.etwLifecycle();
                const bool released=life.stopCalls==1&&life.stopResult==ERROR_SUCCESS&&
                    life.queryErrors>=2&&!post.etwSessionConfirmedGone()&&!post.isEtwFullyClean()&&
                    post.etwRetainedSessionHandle()==0&&post.etwLastStoppedHandle()==liveHandle;
                post.setTestHooksForVerify({});
                bool recovered=post.stopForShutdown(1800)&&post.etwLifecycle().stopCalls==1&&
                               queryEtw(post.etwSessionName())==ERROR_WMI_INSTANCE_NOT_FOUND;
                fprintf(report,"ETW post-STOP query fault handle=%llu stops=%llu queryErrors=%llu retired=%d recovered=%d\n",
                        liveHandle,life.stopCalls,life.queryErrors,released,recovered);
                test(active&&first&&second&&released&&recovered,
                     "successful STOP retires its handle even when subsequent QUERY fails; no second STOP on retry");
            }
            {
                // 先阻塞协调器，连续两次限时停机，再在它仍被阻塞时销毁 UI 所有者。
                auto events=std::make_shared<SyncEvents>();
                auto owner=std::make_unique<ProcessManager>(true);
                owner->setHardware(h.gpus,t.ram.total);
                ProcMgrTestHooks hk{};hk.lifetime=events;
                hk.onEnterStoppingSignal=events->entered;hk.onEnterStoppingWait=events->resume;
                hk.onWaitDoneSignal=events->done;hk.onCoordinatorClean=events->clean;
                owner->setTestHooksForVerify(hk);
                const auto name=owner->etwSessionName();
                owner->setActive(true,app.hwnd,ProcUpdated);
                const auto start=GetTickCount64();
                while(GetTickCount64()-start<3000&&!owner->isEtwHealthy())Sleep(15);
                const bool active=owner->isEtwHealthy()&&queryEtw(name)==ERROR_SUCCESS;
                owner->setActive(false,nullptr,0);
                const bool hit=WaitForSingleObject(events->entered,2000)==WAIT_OBJECT_0;
                const auto t0=GetTickCount64();
                const bool fail1=!owner->stopForShutdown(100);
                const auto t1=GetTickCount64();
                const bool fail2=!owner->stopForShutdown(100)&&!owner->isEtwFullyClean()&&owner->isStopping();
                const auto t2=GetTickCount64();
                owner.reset();
                const auto t3=GetTickCount64();
                const bool stillOwned=WaitForSingleObject(events->clean,0)==WAIT_TIMEOUT&&
                                      queryEtw(name)==ERROR_SUCCESS;
                SetEvent(events->resume);
                const bool done=WaitForSingleObject(events->done,2500)==WAIT_OBJECT_0;
                const bool drained=WaitForSingleObject(events->clean,3500)==WAIT_OBJECT_0&&
                                   queryEtw(name)==ERROR_WMI_INSTANCE_NOT_FOUND;
                fprintf(report,"ETW coordinator blocked: first=%llu second=%llu destructor=%llu owned=%d clean=%d\n",
                        t1-t0,t2-t1,t3-t2,stillOwned,drained);
                test(active&&hit&&fail1&&fail2&&t1-t0<320&&t2-t1<320&&t3-t2<180&&stillOwned&&done&&drained,
                     "two permanent shutdown timeouts and UI destruction leave the blocked coordinator sole ETW owner until clean");
            }
        }
    }

    // 11. P1-B.2/R02：WM_CLOSE 遇到双故障（PostMessage 抑制 + Timer 7 缺失）但异步结果刚就绪时同步回收，绝不误延迟关闭！
    {
        StartupItem roEnd{};roEnd.id=L"s_end_ro";roEnd.entryName=L"B";roEnd.command=L"b.exe";roEnd.policyLocked=true;
        ResetEvent(app.asyncOpDoneEv);
        if(app.opPollTimer){KillTimer(app.hwnd,7);app.opPollTimer=false;}
        uint64_t gEnd=app.startupMgr.applyEnabledAsync({roEnd},false,app.hwnd,StartupActionDone,true);
        bool doneReady=(gEnd>0&&WaitForSingleObject(app.asyncOpDoneEv,2000)==WAIT_OBJECT_0);
        // 故意不跑 pumpOneStep/pollPendingAsyncOps，直接发真实 WM_CLOSE 验证 WM_CLOSE 首行立即回收并直接关闭窗口！
        SendMessageW(app.hwnd,WM_CLOSE,0,0);
        test(doneReady&&!app.startupMgr.isApplying()&&!app.closeDeferredForOp&&
             (!IsWindow(app.hwnd)||app.target==WindowTarget::Closed),
             "P1-B2/R02 WM_CLOSE immediately reaps completed dual-fault async startup op without falsely deferring close");
    }

    const auto writer=verifyPowerCalls();
    fprintf(report,"Power execution calls=%llu lastGeneration=%llu lastSlot=%d\n",writer.calls,writer.generation,writer.gpuIndex);
    test(writer.calls==0,"zero calls reached the hardware power control boundary");
    if(IsWindow(app.hwnd))DestroyWindow(app.hwnd);
    fprintf(report,"failures=%d\n",failed);fclose(report);return failed?13:0;
}
