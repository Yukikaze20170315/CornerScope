#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <taskschd.h>
#include <sddl.h>
#include <aclapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace startup {
using Microsoft::WRL::ComPtr;
using std::array;
using std::wstring;
using std::vector;

struct BstrGuard {
    BSTR value=nullptr;
    explicit BstrGuard(const wstring& s){value=SysAllocString(s.c_str());}
    ~BstrGuard(){if(value)SysFreeString(value);}
    BstrGuard(const BstrGuard&)=delete;
    BstrGuard& operator=(const BstrGuard&)=delete;
    operator BSTR() const {return value;}
};

struct VariantGuard : VARIANT {
    VariantGuard(){VariantInit(this);}
    explicit VariantGuard(const wstring& s){
        VariantInit(this);
        vt=VT_BSTR;
        bstrVal=SysAllocString(s.c_str());
    }
    ~VariantGuard(){VariantClear(this);}
    VariantGuard(const VariantGuard&)=delete;
    VariantGuard& operator=(const VariantGuard&)=delete;
};

inline bool isElevated() {
    HANDLE tok=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&tok))return false;
    TOKEN_ELEVATION elev{};
    DWORD cb=0;
    bool ok=GetTokenInformation(tok,TokenElevation,&elev,sizeof(elev),&cb)!=0;
    CloseHandle(tok);
    return ok&&elev.TokenIsElevated!=0;
}

inline wstring currentUserSid() {
    HANDLE tok=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&tok))return {};
    DWORD need=0;
    GetTokenInformation(tok,TokenUser,nullptr,0,&need);
    if(!need){CloseHandle(tok);return {};}
    vector<BYTE> buf(need);
    wstring out;
    if(GetTokenInformation(tok,TokenUser,buf.data(),need,&need)) {
        auto* tu=reinterpret_cast<const TOKEN_USER*>(buf.data());
        LPWSTR s=nullptr;
        if(ConvertSidToStringSidW(tu->User.Sid,&s)&&s) {
            out=s;
            LocalFree(s);
        }
    }
    CloseHandle(tok);
    return out;
}

inline bool isValidSidString(const wstring& sid) {
    if(sid.size()<6||sid.size()>128||sid[0]!=L'S'||sid[1]!=L'-')return false;
    for(wchar_t ch:sid) {
        if(!((ch>=L'0'&&ch<=L'9')||ch==L'-'||ch==L'S'))return false;
    }
    PSID p=nullptr;
    if(!ConvertStringSidToSidW(sid.c_str(),&p)||!p)return false;
    LocalFree(p);
    return true;
}

inline wstring sidShortHash(const wstring& sid) {
    uint64_t h=14695981039346656037ull;
    for(wchar_t ch:sid) {
        h^=uint64_t(ch);
        h*=1099511628211ull;
    }
    wchar_t hex[20]{};
    swprintf_s(hex,L"%016llX",(unsigned long long)h);
    return hex;
}

inline wstring autoStartTaskName(const wstring& sid) {
    return L"CornerScope_AutoStart_"+sidShortHash(sid);
}

inline wstring elevLaunchTaskName(const wstring& sid) {
    return L"CornerScope_ElevatedLaunch_"+sidShortHash(sid);
}

inline wstring normalizePath(const wstring& p) {
    if(p.empty())return {};
    DWORD n=GetFullPathNameW(p.c_str(),0,nullptr,nullptr);
    if(!n)return p;
    wstring out(n,L'\0');
    DWORD got=GetFullPathNameW(p.c_str(),n,out.data(),nullptr);
    if(!got)return p;
    out.resize(got);
    while(out.size()>3&&(out.back()==L'\\'||out.back()==L'/'))out.pop_back();
    return out;
}

inline bool isSamePath(const wstring& a,const wstring& b) {
    if(a.empty()||b.empty())return false;
    return _wcsicmp(normalizePath(a).c_str(),normalizePath(b).c_str())==0;
}

inline wstring managedInstallDir() {
    PWSTR pf=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,nullptr,&pf))||!pf)return {};
    wstring dir=wstring(pf)+L"\\CornerScope";
    CoTaskMemFree(pf);
    return normalizePath(dir);
}

inline wstring managedExePath() {
    auto d=managedInstallDir();
    return d.empty()?wstring():(d+L"\\CornerScope.exe");
}

inline bool isReparsePoint(const wstring& path) {
    DWORD a=GetFileAttributesW(path.c_str());
    return a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
}

inline bool fileExistsNoReparse(const wstring& path) {
    DWORD a=GetFileAttributesW(path.c_str());
    return a!=INVALID_FILE_ATTRIBUTES&&!(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);
}

inline bool computeFileSha256(const wstring& path,array<uint8_t,32>& out) {
    out.fill(0);
    HANDLE hf=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                          nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(hf==INVALID_HANDLE_VALUE)return false;
    BCRYPT_ALG_HANDLE alg=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    bool ok=false;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0&&
       BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)==0) {
        vector<BYTE> buf(65536);
        DWORD rd=0;
        ok=true;
        while(ReadFile(hf,buf.data(),DWORD(buf.size()),&rd,nullptr)&&rd>0) {
            if(BCryptHashData(hash,buf.data(),rd,0)!=0){ok=false;break;}
        }
        if(ok&&BCryptFinishHash(hash,out.data(),DWORD(out.size()),0)!=0)ok=false;
    }
    if(hash)BCryptDestroyHash(hash);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    CloseHandle(hf);
    return ok;
}

inline bool sameFileContent(const wstring& a,const wstring& b) {
    if(isSamePath(a,b))return fileExistsNoReparse(a);
    WIN32_FILE_ATTRIBUTE_DATA da{},db{};
    if(!GetFileAttributesExW(a.c_str(),GetFileExInfoStandard,&da)||
       !GetFileAttributesExW(b.c_str(),GetFileExInfoStandard,&db))return false;
    if((da.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
       (db.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return false;
    if(da.nFileSizeHigh!=db.nFileSizeHigh||da.nFileSizeLow!=db.nFileSizeLow)return false;
    array<uint8_t,32> ha{},hb{};
    return computeFileSha256(a,ha)&&computeFileSha256(b,hb)&&ha==hb;
}

// 仅剥离 Windows 兼容性中的 RUNASADMIN 令牌，保留其他用户可能设置的兼容标志（如 HIGHDPIAWARE）
inline wstring stripRunAsAdminFlag(const wstring& raw) {
    vector<wstring> tokens;
    size_t i=0,n=raw.size();
    while(i<n) {
        while(i<n&&(raw[i]==L' '||raw[i]==L'\t'))i++;
        if(i>=n)break;
        size_t j=i;
        while(j<n&&raw[j]!=L' '&&raw[j]!=L'\t')j++;
        wstring tok=raw.substr(i,j-i);
        if(_wcsicmp(tok.c_str(),L"RUNASADMIN")!=0)tokens.push_back(std::move(tok));
        i=j;
    }
    if(tokens.empty()||(tokens.size()==1&&tokens[0]==L"~"))return {};
    wstring out;
    for(size_t k=0;k<tokens.size();k++) {
        if(k)out.push_back(L' ');
        out+=tokens[k];
    }
    return out;
}

inline bool clearRunAsAdminCompatForPath(const wstring& path) {
    if(path.empty())return false;
    const wstring norm=normalizePath(path);
    HKEY key=nullptr;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers",
                     0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key)!=ERROR_SUCCESS)return false;
    bool changed=false;
    DWORD type=0,cb=0;
    if(RegQueryValueExW(key,norm.c_str(),nullptr,&type,nullptr,&cb)==ERROR_SUCCESS&&type==REG_SZ&&cb>=sizeof(wchar_t)) {
        wstring cur(cb/sizeof(wchar_t),L'\0');
        if(RegQueryValueExW(key,norm.c_str(),nullptr,&type,reinterpret_cast<LPBYTE>(cur.data()),&cb)==ERROR_SUCCESS) {
            while(!cur.empty()&&cur.back()==L'\0')cur.pop_back();
            wstring next=stripRunAsAdminFlag(cur);
            if(next!=cur) {
                if(next.empty())RegDeleteValueW(key,norm.c_str());
                else RegSetValueExW(key,norm.c_str(),0,REG_SZ,reinterpret_cast<const BYTE*>(next.c_str()),
                                    DWORD((next.size()+1)*sizeof(wchar_t)));
                changed=true;
            }
        }
    }
    RegCloseKey(key);
    return changed;
}

inline void clearLegacyRunKey() {
    HKEY key=nullptr;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                     0,KEY_SET_VALUE,&key)==ERROR_SUCCESS) {
        RegDeleteValueW(key,L"CornerScope");
        RegCloseKey(key);
    }
}

// 固化托管目录权限：仅 SYSTEM / Administrators 可修改，Users / Authenticated Users 仅只读执行 (0x1200a9)
inline bool hardenDirectoryAcl(const wstring& dir) {
    if(dir.empty()||isReparsePoint(dir))return false;
    const wchar_t* sddl=L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)(A;OICI;0x1200a9;;;AU)";
    PSECURITY_DESCRIPTOR sd=nullptr;
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl,SDDL_REVISION_1,&sd,nullptr)||!sd)return false;
    BOOL present=FALSE,def=FALSE;
    PACL dacl=nullptr;
    bool ok=false;
    if(GetSecurityDescriptorDacl(sd,&present,&dacl,&def)&&present&&dacl) {
        DWORD rc=SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()),SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,
                                       nullptr,nullptr,dacl,nullptr);
        ok=(rc==ERROR_SUCCESS);
    }
    LocalFree(sd);
    return ok;
}

inline bool atomicCopyProtectedFile(const wstring& src,const wstring& dst) {
    if(!fileExistsNoReparse(src))return false;
    if(isReparsePoint(dst))return false;
    if(sameFileContent(src,dst))return true;
    wstring tmp=dst+L".tmp";
    wstring old=dst+L".old";
    DeleteFileW(tmp.c_str());
    DeleteFileW(old.c_str());
    if(!CopyFileW(src.c_str(),tmp.c_str(),FALSE))return false;
    if(MoveFileExW(tmp.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    // 若目标 EXE 正在运行占用，先重命名旧文件再原子落位新文件
    if(MoveFileExW(dst.c_str(),old.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        if(MoveFileExW(tmp.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            MoveFileExW(old.c_str(),nullptr,MOVEFILE_DELAY_UNTIL_REBOOT);
            return true;
        }
        MoveFileExW(old.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING);
    }
    DeleteFileW(tmp.c_str());
    return false;
}

inline bool syncManagedInstall(const wstring& srcExe,wstring* errOut=nullptr) {
    auto fail=[&](const wstring& msg){if(errOut)*errOut=msg;return false;};
    if(!isElevated())return fail(L"需要管理员权限才能部署受保护目录");
    const wstring dstDir=managedInstallDir();
    const wstring dstExe=managedExePath();
    if(dstDir.empty()||dstExe.empty())return fail(L"未能解析 Program Files 目录");
    auto pfDir=std::filesystem::path(dstDir).parent_path().wstring();
    if(isReparsePoint(pfDir)||isReparsePoint(dstDir))return fail(L"目标目录存在异常链接，已拒绝部署");
    if(!CreateDirectoryW(dstDir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)
        return fail(L"无法创建受保护目录");
    if(!hardenDirectoryAcl(dstDir))return fail(L"无法应用受保护目录安全权限");

    if(!isSamePath(srcExe,dstExe)) {
        if(!atomicCopyProtectedFile(srcExe,dstExe))return fail(L"复制 CornerScope.exe 到受保护目录失败");
        auto srcDir=std::filesystem::path(srcExe).parent_path();
        for(const wchar_t* extra:{L"CornerScope.spzip",L"CornerScope-Plus.spzip",L"使用说明.md"}) {
            auto sf=(srcDir/extra).wstring();
            if(fileExistsNoReparse(sf))atomicCopyProtectedFile(sf,(std::filesystem::path(dstDir)/extra).wstring());
        }
        auto srcRt=(srcDir/L"runtime").wstring();
        DWORD ra=GetFileAttributesW(srcRt.c_str());
        if(ra!=INVALID_FILE_ATTRIBUTES&&(ra&FILE_ATTRIBUTE_DIRECTORY)&&!(ra&FILE_ATTRIBUTE_REPARSE_POINT)) {
            auto dstRt=(std::filesystem::path(dstDir)/L"runtime").wstring();
            if(isReparsePoint(dstRt))return fail(L"目标 runtime 目录异常");
            if(!CreateDirectoryW(dstRt.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)
                return fail(L"无法创建受保护 runtime 目录");
            WIN32_FIND_DATAW fd{};
            HANDLE hFind=FindFirstFileW((srcRt+L"\\*").c_str(),&fd);
            if(hFind==INVALID_HANDLE_VALUE) {
                if(GetLastError()!=ERROR_FILE_NOT_FOUND)return fail(L"遍历源 runtime 目录失败");
            } else {
                bool copyOk=true;
                wstring badName;
                do {
                    if(fd.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
                    wstring name=fd.cFileName;
                    if(name.empty()||name[0]==L'.')continue;
                    if(!atomicCopyProtectedFile(srcRt+L"\\"+name,dstRt+L"\\"+name)) {
                        copyOk=false;badName=name;break;
                    }
                } while(FindNextFileW(hFind,&fd));
                DWORD findErr=GetLastError();
                FindClose(hFind);
                if(!copyOk)return fail(L"复制必要 GPU 运行库失败: "+badName);
                if(findErr!=ERROR_NO_MORE_FILES)return fail(L"读取源 runtime 目录失败");
            }
        }
    }
    // 清理之前替换可能残留的 .old 文件
    DeleteFileW((dstExe+L".old").c_str());
    return hardenDirectoryAcl(dstDir);
}

struct TaskStatus {
    bool autoStartEnabled=false;
    bool elevLaunchEnabled=false;
    wstring autoStartTarget;
    wstring elevLaunchTarget;
    bool managedExeExists=false;
    bool runningFromManaged=false;
    bool matchesManagedBinary=false;
};

inline bool inspectSingleTask(ITaskFolder* root,const wstring& name,bool& enabledOut,wstring& pathOut) {
    enabledOut=false;pathOut.clear();
    if(!root)return false;
    ComPtr<IRegisteredTask> task;
    BstrGuard bName(name);
    if(FAILED(root->GetTask(bName,&task))||!task)return false;
    VARIANT_BOOL en=VARIANT_FALSE;
    if(SUCCEEDED(task->get_Enabled(&en)))enabledOut=(en==VARIANT_TRUE);
    ComPtr<ITaskDefinition> def;
    ComPtr<IActionCollection> acts;
    ComPtr<IAction> act;
    ComPtr<IExecAction> exec;
    if(SUCCEEDED(task->get_Definition(&def))&&def&&
       SUCCEEDED(def->get_Actions(&acts))&&acts&&
       SUCCEEDED(acts->get_Item(1,&act))&&act&&
       SUCCEEDED(act.As(&exec))&&exec) {
        BSTR p=nullptr;
        if(SUCCEEDED(exec->get_Path(&p))&&p){pathOut=p;SysFreeString(p);}
    }
    return true;
}

inline TaskStatus queryStatus(const wstring& selfExe,const wstring& overrideSid=L"") {
    TaskStatus st{};
    const wstring mExe=managedExePath();
    st.managedExeExists=!mExe.empty()&&fileExistsNoReparse(mExe)&&!isReparsePoint(managedInstallDir());
    st.runningFromManaged=!mExe.empty()&&isSamePath(selfExe,mExe);
    st.matchesManagedBinary=st.managedExeExists&&(st.runningFromManaged||sameFileContent(selfExe,mExe));

    const wstring sid=overrideSid.empty()?currentUserSid():overrideSid;
    if(sid.empty())return st;

    ComPtr<ITaskService> svc;
    if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)))||!svc)return st;
    VariantGuard empty;
    if(FAILED(svc->Connect(empty,empty,empty,empty)))return st;
    ComPtr<ITaskFolder> root;
    BstrGuard rootPath(L"\\");
    if(FAILED(svc->GetFolder(rootPath,&root))||!root)return st;

    bool ae=false,ee=false;
    wstring ap,ep;
    if(inspectSingleTask(root.Get(),autoStartTaskName(sid),ae,ap)) {
        st.autoStartTarget=ap;
        st.autoStartEnabled=ae&&!mExe.empty()&&isSamePath(ap,mExe);
    }
    if(inspectSingleTask(root.Get(),elevLaunchTaskName(sid),ee,ep)) {
        st.elevLaunchTarget=ep;
        st.elevLaunchEnabled=ee&&!mExe.empty()&&isSamePath(ep,mExe);
    }
    return st;
}

inline bool registerManagedTask(bool isAutoStart,const wstring& userSid,const wstring& targetExe,wstring* errOut=nullptr) {
    auto fail=[&](const wstring& msg){if(errOut)*errOut=msg;return false;};
    if(!isElevated())return fail(L"需要管理员权限");
    if(!isValidSidString(userSid))return fail(L"用户 SID 无效");
    if(!fileExistsNoReparse(targetExe))return fail(L"目标程序不存在");

    ComPtr<ITaskService> svc;
    if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)))||!svc)
        return fail(L"无法连接 Windows 任务计划程序");
    VariantGuard empty;
    if(FAILED(svc->Connect(empty,empty,empty,empty)))return fail(L"连接任务计划程序服务失败");
    ComPtr<ITaskFolder> root;
    BstrGuard rootPath(L"\\");
    if(FAILED(svc->GetFolder(rootPath,&root))||!root)return fail(L"无法打开任务计划程序根目录");

    ComPtr<ITaskDefinition> td;
    if(FAILED(svc->NewTask(0,&td))||!td)return fail(L"创建任务定义失败");

    ComPtr<IRegistrationInfo> regInfo;
    if(SUCCEEDED(td->get_RegistrationInfo(&regInfo))&&regInfo) {
        BstrGuard author(L"CornerScope");
        BstrGuard desc(isAutoStart
            ? L"CornerScope 管理员开机自启任务（免 UAC，受保护目录）"
            : L"CornerScope 免 UAC 管理员按需启动任务（受保护目录）");
        regInfo->put_Author(author);
        regInfo->put_Description(desc);
    }

    ComPtr<IPrincipal> principal;
    if(FAILED(td->get_Principal(&principal))||!principal)return fail(L"设置任务主体失败");
    BstrGuard bSid(userSid);
    if(FAILED(principal->put_UserId(bSid))||
       FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN))||
       FAILED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)))
        return fail(L"配置管理员交互式运行级别失败");

    ComPtr<ITaskSettings> settings;
    if(FAILED(td->get_Settings(&settings))||!settings)return fail(L"获取任务设置失败");
    BstrGuard noLimit(L"PT0S");
    if(FAILED(settings->put_Enabled(VARIANT_TRUE))||
       FAILED(settings->put_AllowDemandStart(VARIANT_TRUE))||
       FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE))||
       FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE))||
       FAILED(settings->put_StartWhenAvailable(VARIANT_TRUE))||
       FAILED(settings->put_ExecutionTimeLimit(noLimit))||
       FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW))||
       FAILED(settings->put_Priority(6)))
        return fail(L"写入任务运行策略失败");

    if(isAutoStart) {
        ComPtr<ITriggerCollection> triggers;
        ComPtr<ITrigger> trig;
        ComPtr<ILogonTrigger> logon;
        if(FAILED(td->get_Triggers(&triggers))||!triggers||
           FAILED(triggers->Create(TASK_TRIGGER_LOGON,&trig))||!trig||
           FAILED(trig.As(&logon))||!logon)
            return fail(L"创建登录触发器失败");
        BstrGuard trigId(L"LogonTrigger");
        BstrGuard delay(L"PT3S");
        logon->put_Id(trigId);
        logon->put_UserId(bSid);
        logon->put_Delay(delay);
        logon->put_Enabled(VARIANT_TRUE);
    }

    ComPtr<IActionCollection> actions;
    ComPtr<IAction> act;
    ComPtr<IExecAction> exec;
    if(FAILED(td->get_Actions(&actions))||!actions||
       FAILED(actions->Create(TASK_ACTION_EXEC,&act))||!act||
       FAILED(act.As(&exec))||!exec)
        return fail(L"创建任务动作失败");
    BstrGuard bPath(targetExe);
    BstrGuard bDir(std::filesystem::path(targetExe).parent_path().wstring());
    BstrGuard bArgs(isAutoStart?L"--autostart --elevated-launch":L"--elevated-launch --replace-existing");
    if(FAILED(exec->put_Path(bPath))||FAILED(exec->put_WorkingDirectory(bDir))||FAILED(exec->put_Arguments(bArgs)))
        return fail(L"写入任务执行路径失败");

    const wstring taskName=isAutoStart?autoStartTaskName(userSid):elevLaunchTaskName(userSid);
    // 开机自启任务仅授当前用户只读 (GR)；按需免 UAC 任务授当前用户只读+执行 (GRGX)，严禁写/删权限
    const wstring sddl=isAutoStart
        ? (L"D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;GR;;;"+userSid+L")")
        : (L"D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;GRGX;;;"+userSid+L")");
    BstrGuard bTaskName(taskName);
    VariantGuard vSddl(sddl);
    ComPtr<IRegisteredTask> regTask;
    HRESULT hr=root->RegisterTaskDefinition(bTaskName,td.Get(),TASK_CREATE_OR_UPDATE,
                                            empty,empty,TASK_LOGON_INTERACTIVE_TOKEN,vSddl,&regTask);
    if(FAILED(hr))return fail(L"注册任务计划程序失败");
    return true;
}

inline bool deleteManagedTask(bool isAutoStart,const wstring& userSid) {
    if(!isElevated()||!isValidSidString(userSid))return false;
    ComPtr<ITaskService> svc;
    if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)))||!svc)return false;
    VariantGuard empty;
    if(FAILED(svc->Connect(empty,empty,empty,empty)))return false;
    ComPtr<ITaskFolder> root;
    BstrGuard rootPath(L"\\");
    if(FAILED(svc->GetFolder(rootPath,&root))||!root)return false;
    BstrGuard bName(isAutoStart?autoStartTaskName(userSid):elevLaunchTaskName(userSid));
    HRESULT hr=root->DeleteTask(bName,0);
    return SUCCEEDED(hr)||hr==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)||hr==HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

inline bool triggerElevatedLaunchTask(const wstring& selfExe) {
    const wstring sid=currentUserSid();
    if(sid.empty())return false;
    const auto st=queryStatus(selfExe,sid);
    if(!st.elevLaunchEnabled||!st.managedExeExists||!st.matchesManagedBinary)return false;
    ComPtr<ITaskService> svc;
    if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)))||!svc)return false;
    VariantGuard empty;
    if(FAILED(svc->Connect(empty,empty,empty,empty)))return false;
    ComPtr<ITaskFolder> root;
    BstrGuard rootPath(L"\\");
    if(FAILED(svc->GetFolder(rootPath,&root))||!root)return false;
    ComPtr<IRegisteredTask> task;
    BstrGuard bName(elevLaunchTaskName(sid));
    if(FAILED(root->GetTask(bName,&task))||!task)return false;
    ComPtr<IRunningTask> running;
    return SUCCEEDED(task->Run(empty,&running));
}

inline bool clearShortcutRunAsForTarget(const wstring& lnkPath,const wstring& targetA,const wstring& targetB) {
    if(!fileExistsNoReparse(lnkPath))return false;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> pf;
    ComPtr<IShellLinkDataList> dl;
    if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))||!link||
       FAILED(link.As(&pf))||!pf||FAILED(link.As(&dl))||!dl)return false;
    if(FAILED(pf->Load(lnkPath.c_str(),STGM_READWRITE)))return false;
    wchar_t target[MAX_PATH*2]{};
    if(FAILED(link->GetPath(target,_countof(target),nullptr,0)))return false;
    if(!isSamePath(target,targetA)&&!isSamePath(target,targetB))return false;
    DWORD flags=0;
    if(FAILED(dl->GetFlags(&flags))||!(flags&SLDF_RUNAS_USER))return false;
    if(FAILED(dl->SetFlags(flags&~SLDF_RUNAS_USER)))return false;
    return SUCCEEDED(pf->Save(lnkPath.c_str(),TRUE));
}

inline void clearDesktopShortcutRunAs(const wstring& selfExe,const wstring& managedExe) {
    PWSTR desk=nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop,0,nullptr,&desk))&&desk) {
        clearShortcutRunAsForTarget(wstring(desk)+L"\\CornerScope.lnk",selfExe,managedExe);
        CoTaskMemFree(desk);
    }
}

inline bool anyUserManagedTaskExists() {
    ComPtr<ITaskService> svc;
    if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)))||!svc)return true;
    VariantGuard empty;
    if(FAILED(svc->Connect(empty,empty,empty,empty)))return true;
    ComPtr<ITaskFolder> root;
    BstrGuard rootPath(L"\\");
    if(FAILED(svc->GetFolder(rootPath,&root))||!root)return true;
    ComPtr<IRegisteredTaskCollection> list;
    if(FAILED(root->GetTasks(TASK_ENUM_HIDDEN,&list))||!list)return true;
    LONG count=0;
    if(FAILED(list->get_Count(&count)))return true;
    for(LONG i=1;i<=count;i++) {
        ComPtr<IRegisteredTask> t;
        VARIANT idx;VariantInit(&idx);idx.vt=VT_I4;idx.lVal=i;
        if(SUCCEEDED(list->get_Item(idx,&t))&&t) {
            BSTR b=nullptr;
            if(SUCCEEDED(t->get_Name(&b))&&b) {
                wstring n=b;SysFreeString(b);
                if(n.rfind(L"CornerScope_AutoStart_",0)==0||n.rfind(L"CornerScope_ElevatedLaunch_",0)==0)return true;
            }
        }
    }
    return false;
}

// 仅按受控安装清单逐项删除已知部署文件，非递归 RemoveDirectoryW 仅在目录严格为空时删除，绝不误删第三方文件
inline void cleanupKnownManagedFiles(const wstring& dir) {
    if(dir.empty()||isReparsePoint(dir))return;
    const std::filesystem::path base(dir);
    auto rmFile=[](const std::filesystem::path& p){
        auto s=p.wstring();
        if(fileExistsNoReparse(s))DeleteFileW(s.c_str());
    };
    const auto rt=base/L"runtime";
    if(!isReparsePoint(rt.wstring())) {
        for(const wchar_t* f:{L"cupti64_13.dll",L"cupti64_13.dll.tmp",L"cupti64_13.dll.old",
                              L"nvperf_host.dll",L"nvperf_host.dll.tmp",L"nvperf_host.dll.old",
                              L"NVIDIA-CUDA-LICENSE.txt",L"NVIDIA-CUDA-LICENSE.txt.tmp"}) {
            rmFile(rt/f);
        }
        RemoveDirectoryW(rt.c_str()); // 仅空目录时成功
    }
    for(const wchar_t* f:{L"CornerScope.exe",L"CornerScope.exe.tmp",L"CornerScope.exe.old",
                          L"CornerScope.spzip",L"CornerScope.spzip.tmp",
                          L"CornerScope-Plus.spzip",L"CornerScope-Plus.spzip.tmp",
                          L"使用说明.md",L"使用说明.md.tmp"}) {
        rmFile(base/f);
    }
    RemoveDirectoryW(base.c_str()); // 仅空目录时成功
}

inline void tryCleanupManagedDirIfUnused(const wstring& selfExe,const wstring& userSid) {
    const auto st=queryStatus(selfExe,userSid);
    if(st.autoStartEnabled||st.elevLaunchEnabled||st.runningFromManaged)return;
    if(anyUserManagedTaskExists())return;
    cleanupKnownManagedFiles(managedInstallDir());
}

inline int runElevatedMaintenanceOp(const wstring& op,const wstring& selfExe,const wstring& targetSid) {
    if(!isElevated())return 5;
    const wstring sid=isValidSidString(targetSid)?targetSid:currentUserSid();
    if(sid.empty())return 6;
    const wstring mExe=managedExePath();
    if(op==L"autostart-on") {
        if(!syncManagedInstall(selfExe))return 10;
        if(!registerManagedTask(true,sid,mExe))return 11;
        clearLegacyRunKey();
        clearRunAsAdminCompatForPath(selfExe);
        clearRunAsAdminCompatForPath(mExe);
        return 0;
    }
    if(op==L"autostart-off") {
        if(!deleteManagedTask(true,sid))return 12;
        clearLegacyRunKey();
        tryCleanupManagedDirIfUnused(selfExe,sid);
        return 0;
    }
    if(op==L"elevlaunch-on") {
        if(!syncManagedInstall(selfExe))return 20;
        if(!registerManagedTask(false,sid,mExe))return 21;
        clearRunAsAdminCompatForPath(selfExe);
        clearRunAsAdminCompatForPath(mExe);
        return 0;
    }
    if(op==L"elevlaunch-off") {
        if(!deleteManagedTask(false,sid))return 22;
        tryCleanupManagedDirIfUnused(selfExe,sid);
        return 0;
    }
    if(op==L"sync-managed") {
        const auto st=queryStatus(selfExe,sid);
        if(!syncManagedInstall(selfExe))return 30;
        if(st.autoStartEnabled&&!registerManagedTask(true,sid,mExe))return 31;
        if(st.elevLaunchEnabled&&!registerManagedTask(false,sid,mExe))return 32;
        clearRunAsAdminCompatForPath(selfExe);
        clearRunAsAdminCompatForPath(mExe);
        return 0;
    }
    return 2;
}

inline bool invokeMaintenanceWithUac(HWND hwnd,const wstring& op,const wstring& selfExe,
                                     bool& userCancelled,HANDLE cancelEvent=nullptr) {
    userCancelled=false;
    const wstring sid=currentUserSid();
    wstring params=L"--setup-op="+op;
    if(isValidSidString(sid))params+=L" --target-sid="+sid;
    HANDLE proc=nullptr;
    if(isElevated()) {
        // 即使当前已是管理员，也将写入副作用隔离到独立子进程执行，防止主进程退出时 ExitProcess 中断文件原子替换
        wstring cmd=L"\""+selfExe+L"\" "+params;
        STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESHOWWINDOW;si.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION pi{};
        if(!CreateProcessW(selfExe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                           nullptr,std::filesystem::path(selfExe).parent_path().c_str(),&si,&pi)) {
            return false;
        }
        CloseHandle(pi.hThread);
        proc=pi.hProcess;
    } else {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize=sizeof(sei);
        sei.fMask=SEE_MASK_NOCLOSEPROCESS;
        sei.hwnd=hwnd;
        sei.lpVerb=L"runas";
        sei.lpFile=selfExe.c_str();
        sei.lpParameters=params.c_str();
        sei.nShow=SW_HIDE;
        if(!ShellExecuteExW(&sei)) {
            if(GetLastError()==ERROR_CANCELLED)userCancelled=true;
            return false;
        }
        proc=sei.hProcess;
    }
    DWORD code=1;
    if(proc) {
        DWORD wr=WAIT_TIMEOUT;
        if(cancelEvent) {
            HANDLE hs[2]={proc,cancelEvent};
            wr=WaitForMultipleObjects(2,hs,FALSE,20000);
        } else {
            wr=WaitForSingleObject(proc,20000);
        }
        if(wr==WAIT_OBJECT_0)GetExitCodeProcess(proc,&code);
        else code=258;
        CloseHandle(proc);
    }
    bool ok=(code==0);
    // 无论是否经过跨账号 UAC，都在当前桌面用户 HKCU 清理 RUNASADMIN、桌面快捷方式管理员标志与旧 Run 冲突项
    if(ok) {
        if(op==L"autostart-on"||op==L"autostart-off")clearLegacyRunKey();
        if(op==L"autostart-on"||op==L"elevlaunch-on"||op==L"sync-managed") {
            clearRunAsAdminCompatForPath(selfExe);
            clearRunAsAdminCompatForPath(managedExePath());
            clearDesktopShortcutRunAs(selfExe,managedExePath());
        }
    }
    return ok;
}

// 跨进程原子交接闸门（Mutex + AbortEvent + CommitEvent）：在任意调度延迟或超时下保证数学不变式 AliveCount == 1
struct HandoffGate {
    HANDLE mtx=nullptr, evAbort=nullptr, evCommit=nullptr;
    static wstring nameFor(DWORD pid,const wchar_t* tag) {
        wchar_t buf[96]{};
        swprintf_s(buf,L"Local\\CornerScope.Handoff.%lu.%s",(unsigned long)pid,tag);
        return buf;
    }
    bool create(DWORD pid) {
        close();
        SECURITY_ATTRIBUTES sa{};
        PSECURITY_DESCRIPTOR sd=nullptr;
        const wstring sid=currentUserSid();
        if(isValidSidString(sid)) {
            // 允许当前登录用户（含 Medium IL 旧进程）加锁与置位事件
            const wstring sddl=L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x001F0003;;;"+sid+L")";
            if(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&sd,nullptr)&&sd) {
                sa.nLength=sizeof(sa);sa.lpSecurityDescriptor=sd;sa.bInheritHandle=FALSE;
            }
        }
        auto* psa=sd?&sa:nullptr;
        mtx=CreateMutexW(psa,FALSE,nameFor(pid,L"M").c_str());
        evAbort=CreateEventW(psa,TRUE,FALSE,nameFor(pid,L"A").c_str());
        evCommit=CreateEventW(psa,TRUE,FALSE,nameFor(pid,L"C").c_str());
        if(sd)LocalFree(sd);
        if(!mtx||!evAbort||!evCommit){close();return false;}
        ResetEvent(evAbort);ResetEvent(evCommit);
        return true;
    }
    // 旧实例在 CloseForHandoff 中尝试原子提交：仅当未 Abort 且 SetEvent(c) 明确成功时才提交
    static bool tryOldCommit(DWORD newPid,bool allowCommit) {
        if(!newPid||!allowCommit)return false;
        HANDLE m=OpenMutexW(SYNCHRONIZE,FALSE,nameFor(newPid,L"M").c_str());
        HANDLE a=OpenEventW(SYNCHRONIZE,FALSE,nameFor(newPid,L"A").c_str());
        HANDLE c=OpenEventW(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,nameFor(newPid,L"C").c_str());
        bool committed=false;
        if(m&&a&&c) {
            DWORD w=WaitForSingleObject(m,1500);
            if(w==WAIT_OBJECT_0||w==WAIT_ABANDONED) {
                if(WaitForSingleObject(a,0)==WAIT_TIMEOUT && SetEvent(c)!=FALSE) {
                    committed=true;
                }
                ReleaseMutex(m);
            }
        }
        if(c)CloseHandle(c);
        if(a)CloseHandle(a);
        if(m)CloseHandle(m);
        return committed;
    }
    // 新实例在 SendMessageTimeoutW 返回或超时后原子裁决：
    // 只有持锁明确读到 Commit (返回 true) 或持锁明确置位 Abort 成功 (返回 false) 才退出裁决，绝不在未定态放锁导致双退出
    bool finalizeNewDecision() {
        if(!mtx||!evAbort||!evCommit)return false;
        while(true) {
            DWORD w=WaitForSingleObject(mtx,INFINITE);
            if(w==WAIT_OBJECT_0||w==WAIT_ABANDONED) {
                const DWORD cw=WaitForSingleObject(evCommit,0);
                if(cw==WAIT_OBJECT_0) {
                    ReleaseMutex(mtx);
                    return true;
                }
                if(cw==WAIT_TIMEOUT&&SetEvent(evAbort)!=FALSE) {
                    ReleaseMutex(mtx);
                    return false;
                }
                ReleaseMutex(mtx);
            }
            Sleep(20);
        }
    }
    void close() {
        if(evCommit){CloseHandle(evCommit);evCommit=nullptr;}
        if(evAbort){CloseHandle(evAbort);evAbort=nullptr;}
        if(mtx){CloseHandle(mtx);mtx=nullptr;}
    }
    ~HandoffGate(){close();}
    HandoffGate()=default;
    HandoffGate(const HandoffGate&)=delete;
    HandoffGate& operator=(const HandoffGate&)=delete;
};

// 创建带当前用户 SYNCHRONIZE 权限的跨完整性级别单实例互斥锁，防止管理员实例已运行时普通进程双开
inline HANDLE createSingleInstanceMutex(bool& alreadyExists) {
    alreadyExists=false;
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR sd=nullptr;
    const wstring sid=currentUserSid();
    if(isValidSidString(sid)) {
        const wstring sddl=L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100001;;;"+sid+L")";
        if(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&sd,nullptr)&&sd) {
            sa.nLength=sizeof(sa);
            sa.lpSecurityDescriptor=sd;
            sa.bInheritHandle=FALSE;
        }
    }
    HANDLE h=CreateMutexW(sd?&sa:nullptr,FALSE,L"Local\\CornerScope.Desktop.Public");
    DWORD err=GetLastError();
    if(sd)LocalFree(sd);
    if((h&&err==ERROR_ALREADY_EXISTS)||(!h&&err==ERROR_ACCESS_DENIED)) {
        alreadyExists=true;
    }
    return h;
}
}
