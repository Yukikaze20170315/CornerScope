#pragma once
#include "model.h"

// 只有用户在菜单选择原生增强输出时才占用 AIDA64 的导入槽。
// 槽值与上次写入不同就停止输出。退出只回收仍属于本进程的值，不清空键。
class NativeOutput {
    struct Value {
        DWORD type=REG_NONE;
        vector<BYTE> data;
    };
    HKEY key=nullptr;
    std::map<wstring,Value> owned;
    bool unchanged(const wstring& name) const {
        DWORD type=0,n=0;
        LONG rc=RegQueryValueExW(key,name.c_str(),nullptr,&type,nullptr,&n);
        auto it=owned.find(name);
        if(it==owned.end())return rc==ERROR_FILE_NOT_FOUND;
        auto& expected=it->second;
        if(rc!=ERROR_SUCCESS||type!=expected.type||n!=expected.data.size())return false;
        vector<BYTE> data(n);
        return RegQueryValueExW(key,name.c_str(),nullptr,&type,data.data(),&n)==ERROR_SUCCESS&&
               type==expected.type&&n==expected.data.size()&&data==expected.data;
    }
    bool update(const wstring& name,DWORD type,const void* data,DWORD n) {
        if(!unchanged(name))return false;
        auto it=owned.find(name);
        if(type==REG_NONE) {
            if(it==owned.end())return true;
            if(RegDeleteValueW(key,name.c_str())!=ERROR_SUCCESS)return false;
            owned.erase(it);
            return true;
        }
        auto b=(const BYTE*)data;
        if(it!=owned.end()&&it->second.type==type&&it->second.data.size()==n&&!memcmp(it->second.data.data(),b,n))
            return true;
        if(RegSetValueExW(key,name.c_str(),0,type,b,n)!=ERROR_SUCCESS)return false;
        owned[name]={type,vector<BYTE>(b,b+n)};
        return true;
    }
    bool put(int id,double v) {
        auto num=L"DW"+to_wstring(id),name=L"Str"+to_wstring(id);
        DWORD hundredths=good(v)?DWORD(std::lround(percent(v)*100)):0;
        if(!update(num,good(v)?REG_DWORD:REG_NONE,&hundredths,sizeof(hundredths)))return false;
        auto label=good(v)?(v>0&&v<.01?wstring(L"<0.01%"):fmt(L"%.2f%%",v)):wstring(L"--");
        return update(name,REG_SZ,label.c_str(),DWORD((label.size()+1)*sizeof(wchar_t)));
    }
public:
    bool active() const {return key!=nullptr;}
    bool start(HKEY root=HKEY_CURRENT_USER,const wchar_t* path=LR"(Software\FinalWire\AIDA64\ImportValues)") {
        if(key)return true;
        if(RegCreateKeyExW(root,path,0,nullptr,REG_OPTION_VOLATILE,KEY_QUERY_VALUE|KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)
            return false;
        for(int i=1;i<=9;i++)if(!unchanged(L"DW"+to_wstring(i))||!unchanged(L"Str"+to_wstring(i))) {
            stop();return false;
        }
        if(!unchanged(L"Str10")){stop();return false;}
        return true;
    }
    bool send(const Sample& s) {
        if(!key)return false;
        const auto& g=s.gpu;
        double values[]={g.enc[0],g.enc[1],g.enc[2],g.dec[0],g.dec[1],g.unit[0],g.unit[1],g.unit[2],g.unit[3]};
        for(int i=0;i<9;i++)if(!put(i+1,values[i])){stop();return false;}
        auto& t=s.time;
        auto text=fmt(L"%02u:%02u:%02u",t.wHour,t.wMinute,t.wSecond);
        if(!update(L"Str10",REG_SZ,text.c_str(),DWORD((text.length()+1)*sizeof(wchar_t)))){stop();return false;}
        return true;
    }
    void stop() {
        if(!key)return;
        for(auto& x:owned)if(unchanged(x.first))RegDeleteValueW(key,x.first.c_str());
        owned.clear();RegCloseKey(key);key=nullptr;
    }
    ~NativeOutput(){stop();}
};
