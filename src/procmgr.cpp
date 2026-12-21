#define INITGUID
#include "procmgr.h"
#include <evntrace.h>
#include <evntcons.h>
#include <perflib.h>
#include <psapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <dwmapi.h>
#include <winver.h>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <deque>
#include <condition_variable>

#pragma comment(lib, "version.lib")

// P0-E：在调用 IsValidSid/EqualSid 前先校验字节缓冲区完整长度（避免截断 SID 越界读取或误判通过）
static bool isSafeValidSidBuffer(const vector<BYTE>& buf) {
    if (buf.size() < 8) return false;
    if (buf[0] != SID_REVISION || buf[1] > SID_MAX_SUB_AUTHORITIES) return false;
    const size_t expectedBytes = 8u + size_t(buf[1]) * sizeof(DWORD);
    if (buf.size() != expectedBytes) return false;
    PSID sid = const_cast<BYTE*>(buf.data());
    return IsValidSid(sid) != FALSE && GetLengthSid(sid) == buf.size();
}

namespace {

struct ScopedHandle {
    HANDLE h = nullptr;
    ScopedHandle() = default;
    explicit ScopedHandle(HANDLE v) : h(v) {}
    ~ScopedHandle() { reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& o) noexcept : h(o.h) { o.h = nullptr; }
    ScopedHandle& operator=(ScopedHandle&& o) noexcept {
        if (this != &o) { reset(); h = o.h; o.h = nullptr; }
        return *this;
    }
    void reset(HANDLE nv = nullptr) {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = nv;
    }
    bool valid() const { return h != nullptr && h != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return h; }
    HANDLE* put() { reset(); return &h; }
};

inline wstring toLowerW(wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

inline wstring stripExeExt(const wstring& name) {
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0)
        return name.substr(0, name.size() - 4);
    return name;
}

inline wstring getWinDirLower() {
    static const wstring cached = []() {
        wchar_t buf[MAX_PATH]{};
        UINT n = GetWindowsDirectoryW(buf, MAX_PATH);
        wstring s = n ? wstring(buf, n) : wstring(L"C:\\Windows");
        if (!s.empty() && s.back() != L'\\') s.push_back(L'\\');
        return toLowerW(s);
    }();
    return cached;
}

inline bool queryCurrentSessionId(DWORD& outSession) {
    outSession = 0xFFFFFFFFu;
    return ProcessIdToSessionId(GetCurrentProcessId(), &outSession) != FALSE;
}

inline bool isKernelVirtualName(const wstring& lower) {
    return lower == L"system" || lower == L"registry" ||
           lower == L"memory compression" || lower == L"system idle process" ||
           lower == L"secure system" || lower == L"vmmem" || lower == L"vmmemwsl";
}

inline bool isHardProtectedName(const wstring& lower) {
    return isKernelVirtualName(lower) ||
           lower == L"smss.exe" || lower == L"csrss.exe" ||
           lower == L"wininit.exe" || lower == L"lsass.exe" ||
           lower == L"lsaiso.exe" || lower == L"services.exe" ||
           lower == L"lsm.exe" || lower == L"fontdrvhost.exe" ||
           lower == L"winlogon.exe" || lower == L"logonui.exe" ||
           lower == L"conhost.exe";
}

inline bool isCriticalWarnName(const wstring& lower) {
    return lower == L"svchost.exe" || lower == L"dwm.exe" ||
           lower == L"sihost.exe" || lower == L"ctfmon.exe";
}

inline bool isKnownWindowsComponentName(const wstring& lower) {
    static const std::unordered_set<wstring> names = {
        L"system", L"registry", L"memory compression", L"secure system",
        L"smss.exe", L"csrss.exe", L"wininit.exe", L"winlogon.exe", L"logonui.exe",
        L"services.exe", L"lsass.exe", L"lsaiso.exe", L"svchost.exe",
        L"dwm.exe", L"sihost.exe", L"fontdrvhost.exe", L"ctfmon.exe",
        L"conhost.exe", L"taskhostw.exe", L"runtimebroker.exe",
        L"dllhost.exe", L"spoolsv.exe", L"audiodg.exe", L"wmiprvse.exe",
        L"searchindexer.exe", L"searchprotocolhost.exe", L"searchfilterhost.exe",
        L"searchhost.exe", L"startmenuexperiencehost.exe", L"shellexperiencehost.exe",
        L"shellhost.exe", L"textinputhost.exe", L"tabtip.exe", L"lockapp.exe",
        L"applicationframehost.exe", L"systemsettingsbroker.exe", L"securityhealthservice.exe",
        L"securityhealthsystray.exe", L"msmpeng.exe", L"nissrv.exe", L"mpdefendercoreservice.exe",
        L"smartscreen.exe", L"consent.exe", L"backgroundtaskhost.exe",
        L"werfault.exe", L"wudfhost.exe", L"dashost.exe",
        L"unsecapp.exe", L"msiexec.exe", L"trustedinstaller.exe",
        L"tiworker.exe", L"usoclient.exe", L"mousocoreworker.exe", L"wuauclt.exe",
        L"compattelrunner.exe", L"aggregatorhost.exe", L"widgets.exe",
        L"widgetservice.exe", L"crossdeviceresume.exe", L"phoneexperiencehost.exe",
        L"useroobebroker.exe", L"comppkgsrv.exe", L"openconsole.exe", L"explorer.exe"
    };
    return names.count(lower) > 0;
}

wstring fallbackFriendlyName(const wstring& imageName, const wstring& lower) {
    if (lower == L"explorer.exe") return L"Windows 资源管理器";
    if (lower == L"dwm.exe") return L"桌面窗口管理器";
    if (lower == L"csrss.exe") return L"客户端服务器运行时进程";
    if (lower == L"svchost.exe") return L"服务主机";
    if (lower == L"lsass.exe") return L"本地安全机构进程";
    if (lower == L"winlogon.exe") return L"Windows 登录应用程序";
    if (lower == L"wininit.exe") return L"Windows 启动应用程序";
    if (lower == L"services.exe") return L"服务和控制器应用";
    if (lower == L"smss.exe") return L"Windows 会话管理器";
    if (lower == L"sihost.exe") return L"Shell Infrastructure Host";
    if (lower == L"runtimebroker.exe") return L"Runtime Broker";
    if (lower == L"taskhostw.exe") return L"Windows 任务的主机进程";
    if (lower == L"conhost.exe") return L"控制台窗口主机";
    if (lower == L"ctfmon.exe") return L"CTF 加载程序";
    if (lower == L"audiodg.exe") return L"Windows 音频设备图形隔离";
    if (lower == L"spoolsv.exe") return L"后台处理程序子系统应用";
    if (lower == L"fontdrvhost.exe") return L"用户模式字体驱动程序主机";
    if (lower == L"searchhost.exe") return L"搜索";
    if (lower == L"startmenuexperiencehost.exe") return L"开始";
    if (lower == L"system") return L"System";
    if (lower == L"registry") return L"Registry";
    if (lower == L"memory compression") return L"Memory Compression";
    return stripExeExt(imageName);
}

bool queryIsCriticalOrPpl(HANDLE h, bool& outCritical, bool& outPpl) {
    outCritical = true;
    outPpl = true;
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    BOOL crit = FALSE;
    if (!IsProcessCritical(h, &crit)) return false;
    outCritical = (crit != FALSE);

    PROCESS_PROTECTION_LEVEL_INFORMATION pli{};
    bool ok = GetProcessInformation(h, ProcessProtectionLevelInfo, &pli, sizeof(pli)) != FALSE;
    if (!evaluateProtectionLevelResult(ok, pli.ProtectionLevel, outPpl)) return false;
    return true;
}

std::atomic<uint32_t> gFixedDriveMask{0};
std::atomic<ULONGLONG> gFixedDriveMaskAtMs{0};

uint32_t refreshFixedDriveMask() {
    uint32_t mask = 0;
    DWORD logical = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(logical & (1u << i))) continue;
        wchar_t root[4] = {wchar_t(L'A' + i), L':', L'\\', L'\0'};
        UINT dt = GetDriveTypeW(root);
        if (dt == DRIVE_FIXED || dt == DRIVE_RAMDISK) mask |= (1u << i);
    }
    gFixedDriveMask.store(mask, std::memory_order_release);
    gFixedDriveMaskAtMs.store(GetTickCount64(), std::memory_order_release);
    return mask;
}

bool isLocalFastPathCached(const wstring& path) {
    if (path.size() < 3) return false;
    if (path[0] == L'\\' && path[1] == L'\\') return false;
    wchar_t c = path[0];
    int idx = -1;
    if (c >= L'A' && c <= L'Z') idx = c - L'A';
    else if (c >= L'a' && c <= L'z') idx = c - L'a';
    if (idx < 0 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;
    uint32_t mask = gFixedDriveMask.load(std::memory_order_acquire);
    if (!mask && gFixedDriveMaskAtMs.load(std::memory_order_acquire) == 0) {
        mask = refreshFixedDriveMask();
    }
    return (mask & (1u << idx)) != 0;
}

bool rasterizeIcon16(HICON hIcon, array<uint32_t, 256>& out) {
    if (!hIcon) return false;
    HDC mem = CreateCompatibleDC(nullptr);
    if (!mem) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 16;
    bi.bmiHeader.biHeight = -16;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    uint32_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    std::fill_n(bits, 256, 0x00000000u);
    DrawIconEx(mem, 0, 0, hIcon, 16, 16, 0, nullptr, DI_NORMAL);
    GdiFlush();
    array<uint32_t, 256> onBlack{};
    memcpy(onBlack.data(), bits, 256 * sizeof(uint32_t));

    std::fill_n(bits, 256, 0x00FFFFFFu);
    DrawIconEx(mem, 0, 0, hIcon, 16, 16, 0, nullptr, DI_NORMAL);
    GdiFlush();
    array<uint32_t, 256> onWhite{};
    memcpy(onWhite.data(), bits, 256 * sizeof(uint32_t));

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);

    bool anyOpaque = false;
    for (int i = 0; i < 256; i++) {
        uint32_t b = onBlack[i], w = onWhite[i];
        int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
        int wr = (w >> 16) & 255, wg = (w >> 8) & 255, wb = w & 255;
        int aR = 255 - std::clamp(wr - br, 0, 255);
        int aG = 255 - std::clamp(wg - bg, 0, 255);
        int aB = 255 - std::clamp(wb - bb, 0, 255);
        int a = std::clamp((aR + aG + aB + 1) / 3, 0, 255);
        if (a <= 2) {
            out[i] = 0;
        } else {
            anyOpaque = true;
            int r = std::clamp((br * 255 + a / 2) / a, 0, 255);
            int g = std::clamp((bg * 255 + a / 2) / a, 0, 255);
            int bl = std::clamp((bb * 255 + a / 2) / a, 0, 255);
            out[i] = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(bl);
        }
    }
    return anyOpaque;
}

static bool retryResourceQuery(DWORD error) {
    return error==ERROR_SHARING_VIOLATION||error==ERROR_LOCK_VIOLATION||
           error==ERROR_NOT_READY||error==ERROR_BUSY||error==ERROR_IO_DEVICE||
           error==ERROR_OPERATION_ABORTED||error==ERROR_FILE_NOT_FOUND||error==ERROR_ACCESS_DENIED;
}
wstring readFileDescription(const wstring& path, bool* retry=nullptr) {
    if (!isLocalFastPathCached(path)) return {};
    DWORD handle = 0;
    SetLastError(ERROR_SUCCESS);
    DWORD sz = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!sz || sz > 2 * 1024 * 1024) {
        if(!sz&&retry&&retryResourceQuery(GetLastError())) *retry=true;
        return {};
    }
    vector<BYTE> buf(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, buf.data())) {
        if(retry&&retryResourceQuery(GetLastError())) *retry=true;
        return {};
    }
    struct LangCp { WORD lang, cp; };
    LangCp* trans = nullptr;
    UINT transLen = 0;
    auto queryStr = [&](WORD lang, WORD cp, const wchar_t* field) -> wstring {
        wchar_t sub[128]{};
        _snwprintf_s(sub, _countof(sub), _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\%s", lang, cp, field);
        wchar_t* val = nullptr;
        UINT len = 0;
        if (VerQueryValueW(buf.data(), sub, reinterpret_cast<void**>(&val), &len) && val && len > 0) {
            return trim(wstring(val, wcsnlen(val, len)));
        }
        return {};
    };
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&trans), &transLen) &&
        trans && transLen >= sizeof(LangCp)) {
        size_t cnt = transLen / sizeof(LangCp);
        for (size_t pass = 0; pass < 2; pass++) {
            for (size_t i = 0; i < cnt; i++) {
                if (pass == 0 && trans[i].lang != 0x0804) continue;
                wstring d = queryStr(trans[i].lang, trans[i].cp, L"FileDescription");
                if (!d.empty()) return d;
                wstring p = queryStr(trans[i].lang, trans[i].cp, L"ProductName");
                if (!p.empty()) return p;
            }
        }
    }
    for (WORD lang : {WORD(0x0804), WORD(0x0409)}) {
        wstring d = queryStr(lang, 0x04B0, L"FileDescription");
        if (!d.empty()) return d;
    }
    return {};
}

struct MetaEntry {
    wstring description;
    array<uint32_t, 256> icon{};
    uint64_t fileSize = 0;
    uint64_t fileMtime = 0;
    ULONGLONG checkedAtMs = 0;
    bool hasIcon = false;
    bool resolved = false;
};

static bool queryFileStamp(const wstring& path, uint64_t& outSize, uint64_t& outMtime) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    outSize = (uint64_t(fad.nFileSizeHigh) << 32) | uint64_t(fad.nFileSizeLow);
    outMtime = (uint64_t(fad.ftLastWriteTime.dwHighDateTime) << 32) | uint64_t(fad.ftLastWriteTime.dwLowDateTime);
    return true;
}

bool extractPeOrDefaultIcon16(const wstring& path, array<uint32_t, 256>& out, bool& retry) {
    HICON hIcon = nullptr;
    SetLastError(ERROR_SUCCESS);
    UINT got = PrivateExtractIconsW(path.c_str(), 0, 16, 16, &hIcon, nullptr, 1, 0);
    if ((!got||got==UINT_MAX)&&retryResourceQuery(GetLastError())) retry=true;
    if (got != 0 && got != 0xFFFFFFFFu && hIcon) {
        bool ok = rasterizeIcon16(hIcon, out);
        DestroyIcon(hIcon);
        if (ok) return true;
    }
    static std::once_flag defOnce;
    static array<uint32_t, 256> defIcon{};
    static bool defOk = false;
    std::call_once(defOnce, []() {
        HICON hDef = reinterpret_cast<HICON>(LoadImageW(nullptr, IDI_APPLICATION, IMAGE_ICON, 16, 16, LR_SHARED));
        if (hDef) defOk = rasterizeIcon16(hDef, defIcon);
    });
    if (defOk) {
        out = defIcon;
        return true;
    }
    return false;
}

// 纯 CPU 内存图标/版本文本缓存（零 Win32/GDI 句柄、零线程），跨 WorkerSession 复用避免切页重复读盘
struct SharedMetaStore {
    static constexpr size_t MaxEntries = 512;
    std::mutex mtx;
    std::unordered_map<wstring, MetaEntry> map;
};

class ProcMetaCache {
    struct Shared {
        std::mutex mtx;
        std::condition_variable cv;
        std::shared_ptr<SharedMetaStore> store;
        std::unordered_map<wstring, MetaEntry> cache;
        std::deque<wstring> queue;
        std::unordered_set<wstring> queued;
        std::atomic<bool> stoppingFlag{false};
        bool stopping = false;
        HANDLE onProgressEv = nullptr;
        static constexpr size_t MaxEntries = 512;
#ifdef SCOPE_VERIFY
        std::function<void()> beforeStore, workerExited;
        std::atomic<DWORD> resourceFault{ERROR_SUCCESS};
#endif
    };

    std::mutex lifeMtx;
    std::shared_ptr<SharedMetaStore> backingStore;
    std::shared_ptr<Shared> shared;
    std::thread worker;
    HANDLE progressEv = nullptr;

    static void loop(std::shared_ptr<Shared> st) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#ifdef SCOPE_VERIFY
        struct ExitSignal {
            std::shared_ptr<Shared> state;
            ~ExitSignal(){ if(state->workerExited)state->workerExited(); }
        } signal{st};
#endif
        try {
            int batchCount = 0;
            while (true) {
                wstring lowerKey, origPath;
                bool queueEmptyAfter = false;
                {
                    std::unique_lock<std::mutex> lk(st->mtx);
                    st->cv.wait(lk, [&]() { return st->stopping || !st->queue.empty(); });
                    if (st->stopping) break;
                    origPath = std::move(st->queue.front());
                    st->queue.pop_front();
                    lowerKey = toLowerW(origPath);
                    queueEmptyAfter = st->queue.empty();
                }
                MetaEntry entry{};
                uint64_t endSize=0,endTime=0;
                if (isLocalFastPathCached(origPath) && queryFileStamp(origPath,entry.fileSize,entry.fileMtime)) {
                    // 版本或图标读取失败不代表文件真的没有资源，避免把临时默认图标作为长期命中。
                    bool retry=false;
                    entry.description = readFileDescription(origPath,&retry);
                    entry.hasIcon = extractPeOrDefaultIcon16(origPath,entry.icon,retry);
#ifdef SCOPE_VERIFY
                    retry|=retryResourceQuery(st->resourceFault.exchange(ERROR_SUCCESS));
#endif
                    entry.resolved = !retry && queryFileStamp(origPath,endSize,endTime) &&
                                     endSize==entry.fileSize && endTime==entry.fileMtime;
                }
                if (!entry.resolved) entry={};
                entry.checkedAtMs=GetTickCount64();
                // P1-4：若本代元数据线程已停止（包括超时脱离后的旧线程），严禁向跨代共享缓存写入陈旧结果！
                if (st->stoppingFlag.load()) break;
#ifdef SCOPE_VERIFY
                if (st->beforeStore) st->beforeStore();
#endif
                if (st->store) {
                    std::lock_guard<std::mutex> blk(st->store->mtx);
                    if (st->stoppingFlag.load()) break;
                    if (!entry.resolved) {
                        st->store->map.erase(lowerKey);
                    } else {
                        if (st->store->map.size() >= SharedMetaStore::MaxEntries) {
                            auto it = st->store->map.begin();
                            for (size_t k = 0; k < SharedMetaStore::MaxEntries / 4 && it != st->store->map.end(); k++) it = st->store->map.erase(it);
                        }
                        st->store->map[lowerKey] = entry;
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(st->mtx);
                    if (st->stopping || st->stoppingFlag.load()) break;
                    st->queued.erase(lowerKey);
                    if (st->cache.size() >= Shared::MaxEntries) {
                        auto it = st->cache.begin();
                        for (size_t k = 0; k < Shared::MaxEntries / 4 && it != st->cache.end(); k++) it = st->cache.erase(it);
                    }
                    st->cache[lowerKey] = std::move(entry);
                    ++batchCount;
                    if (st->onProgressEv && (queueEmptyAfter || batchCount >= 16)) {
                        SetEvent(st->onProgressEv);
                        batchCount = 0;
                    }
                }
            }
        } catch (...) {
        }
    }

public:
    void setBackingStore(std::shared_ptr<SharedMetaStore> s) {
        std::lock_guard<std::mutex> lk(lifeMtx);
        backingStore = std::move(s);
    }
    void setProgressEvent(HANDLE ev) {
        std::lock_guard<std::mutex> lk(lifeMtx);
        progressEv = ev;
        if (shared) {
            std::lock_guard<std::mutex> slk(shared->mtx);
            shared->onProgressEv = ev;
        }
    }
    void start() {
        std::lock_guard<std::mutex> lk(lifeMtx);
        if (shared) return;
        refreshFixedDriveMask();
        auto st = std::make_shared<Shared>();
        st->store = backingStore;
        st->onProgressEv = progressEv;
        shared = st;
        worker = std::thread(&ProcMetaCache::loop, st);
    }
    void stop(DWORD maxWaitMs = 80) {
        std::shared_ptr<Shared> st;
        std::thread th;
        {
            std::lock_guard<std::mutex> lk(lifeMtx);
            st = std::move(shared);
            th = std::move(worker);
        }
        if (st) {
            // P1-4：在共享缓存互斥锁下串行置位 stoppingFlag，数学上保证 stop() 返回后已停止旧代线程绝对零写回共享缓存！
            if (st->store) {
                std::lock_guard<std::mutex> blk(st->store->mtx);
                st->stoppingFlag.store(true);
            } else {
                st->stoppingFlag.store(true);
            }
            {
                std::lock_guard<std::mutex> slk(st->mtx);
                st->stopping = true;
                st->onProgressEv = nullptr;
                st->queue.clear();
                st->queued.clear();
            }
            st->cv.notify_all();
        }
        if (th.joinable()) {
            HANDLE nativeH = reinterpret_cast<HANDLE>(th.native_handle());
            if (nativeH && WaitForSingleObject(nativeH, maxWaitMs) == WAIT_OBJECT_0) {
                th.join();
            } else {
                th.detach();
            }
        }
    }
    ~ProcMetaCache() { stop(80); }
#ifdef SCOPE_VERIFY
    static MetaCacheChecks verifyCache(const wstring& dir) {
        MetaCacheChecks result;
        wchar_t self[MAX_PATH]{}, sys[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr,self,MAX_PATH)||!GetSystemDirectoryW(sys,MAX_PATH))return result;
        // 所有夹具只在验证器新建的私有输出目录内，既有文件一律不覆盖。
        const auto file=dir+L"\\metadata-fixture.exe";
        const auto saved=dir+L"\\metadata-original.exe";
        const auto moved=dir+L"\\metadata-away.exe";
        const auto replacement=wstring(sys)+L"\\kernel32.dll";
        if(!CopyFileW(self,file.c_str(),TRUE))return result;
        auto store=std::make_shared<SharedMetaStore>();
        const auto key=toLowerW(file);
        ScopedHandle ready(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        ProcMetaCache cache;
        cache.setBackingStore(store);
        cache.setProgressEvent(ready.get());
        cache.start();
        wstring desc;
        array<uint32_t,256> icon{};
        bool hasIcon=false;
        auto lookup=[&]{return cache.lookupOrQueue(file,desc,icon,hasIcon);};
        auto complete=[&]{return WaitForSingleObject(ready.get(),3000)==WAIT_OBJECT_0;};
        auto expire=[&] {
            std::lock_guard<std::mutex> lock(cache.shared->mtx);
            auto it=cache.shared->cache.find(key);
            if(it!=cache.shared->cache.end())it->second.checkedAtMs=GetTickCount64()-11000ull;
        };
        result.loaded=!lookup()&&complete()&&lookup()&&hasIcon&&!desc.empty();
        if (!result.loaded)return result;
        const auto original=desc;
        if(!MoveFileW(file.c_str(),saved.c_str())||!CopyFileW(replacement.c_str(),file.c_str(),TRUE))return result;
        expire();
        const bool invalidated=!lookup()&&desc.empty()&&!hasIcon;
        const bool readyAgain=complete()&&lookup();
        uint64_t actualSize=0,actualStamp=0;
        const bool stamp=queryFileStamp(file,actualSize,actualStamp);
        const auto direct=readFileDescription(file);
        {
            std::lock_guard<std::mutex> lock(store->mtx);
            const auto it=store->map.find(key);
            // Windows 版本资源可根据文件所在目录寻找语言包，比较同一目标路径的直接读取值。
            result.replaced=invalidated&&readyAgain&&desc!=original&&desc==direct&&
                stamp&&it!=store->map.end()&&it->second.resolved&&it->second.description==desc&&
                it->second.fileSize==actualSize&&it->second.fileMtime==actualStamp&&it->second.icon==icon;
        }
        if(!MoveFileW(file.c_str(),moved.c_str()))return result;
        expire();
        result.missing=!lookup()&&desc.empty()&&!hasIcon&&complete()&&!lookup()&&desc.empty()&&!hasIcon;
        {
            std::lock_guard<std::mutex> lock(store->mtx);
            result.missing=result.missing&&!store->map.count(key);
        }
        if(!MoveFileW(saved.c_str(),file.c_str()))return result;
        expire();
        result.recovered=!lookup()&&complete()&&lookup()&&desc==original&&hasIcon;
        {
            std::lock_guard<std::mutex> guard(cache.shared->mtx);
            cache.shared->cache.clear();
        }
        { std::lock_guard<std::mutex> guard(store->mtx);store->map.clear(); }
        cache.shared->resourceFault.store(ERROR_SHARING_VIOLATION);
        const bool failedRead=!lookup()&&complete()&&!lookup()&&!hasIcon&&desc.empty()&&
                              cache.shared->resourceFault.load()==ERROR_SUCCESS;
        expire();
        result.resources=failedRead&&!lookup()&&complete()&&lookup()&&desc==original&&hasIcon&&
            !retryResourceQuery(ERROR_RESOURCE_TYPE_NOT_FOUND);
        cache.stop(1000);

        // 将一个完成读取的旧任务卡在取共享锁之前，停止后才允许其继续。
        struct Gate {
            ScopedHandle entered{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
            ScopedHandle resume{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
            ScopedHandle exited{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
            std::atomic<bool> released{false};
        };
        auto gate=std::make_shared<Gate>();
        ProcMetaCache late;
        auto other=std::make_shared<SharedMetaStore>();
        late.setBackingStore(other);
        late.start();
        {
            std::lock_guard<std::mutex> lock(late.shared->mtx);
            late.shared->beforeStore=[gate] {
                SetEvent(gate->entered.get());
                gate->released.store(WaitForSingleObject(gate->resume.get(),3000)==WAIT_OBJECT_0);
            };
            late.shared->workerExited=[gate]{SetEvent(gate->exited.get());};
        }
        late.lookupOrQueue(file,desc,icon,hasIcon);
        const bool hit=WaitForSingleObject(gate->entered.get(),3000)==WAIT_OBJECT_0;
        late.stop(0);
        SetEvent(gate->resume.get());
        const bool exited=WaitForSingleObject(gate->exited.get(),3000)==WAIT_OBJECT_0;
        std::lock_guard<std::mutex> lock(other->mtx);
        result.stopped=hit&&exited&&gate->released.load()&&other->map.empty();
        return result;
    }
#endif

    bool lookupOrQueue(const wstring& path, wstring& outDesc, array<uint32_t, 256>& outIcon, bool& outHasIcon, bool highPriority = false) {
        outDesc.clear(); outHasIcon=false;
        if (path.empty()) return false;
        std::shared_ptr<Shared> st;
        {
            std::lock_guard<std::mutex> lk(lifeMtx);
            st = shared;
        }
        if (!st) return false;
        wstring key = toLowerW(path);
        const ULONGLONG nowMs = GetTickCount64();
        {
            MetaEntry localHit{};
            bool foundLocal = false;
            bool needRecheck = false;
            {
                std::lock_guard<std::mutex> slk(st->mtx);
                auto it = st->cache.find(key);
                if (it != st->cache.end()) {
                    localHit = it->second;
                    foundLocal = true;
                    // 负缓存仅限本代，最多一秒后重新查询，避免每个进程行都重复打开同一个不可用文件。
                    if (!localHit.resolved && nowMs-localHit.checkedAtMs<1000ull) return false;
                    needRecheck = !localHit.resolved || nowMs-localHit.checkedAtMs>=10000ull;
                }
            }
            if (foundLocal) {
                bool stillValid = localHit.resolved;
                if (needRecheck) {
                    uint64_t curSz = 0, curMt = 0;
                    if (!localHit.resolved || !isLocalFastPathCached(path) || !queryFileStamp(path,curSz,curMt) ||
                        curSz!=localHit.fileSize || curMt!=localHit.fileMtime) {
                        stillValid = false;
                        {
                            std::lock_guard<std::mutex> slk(st->mtx);
                            st->cache.erase(key);
                        }
                        if (st->store) {
                            std::lock_guard<std::mutex> blk(st->store->mtx);
                            st->store->map.erase(key);
                        }
                    } else {
                        std::lock_guard<std::mutex> slk(st->mtx);
                        auto it = st->cache.find(key);
                        if (it != st->cache.end()) it->second.checkedAtMs = nowMs;
                    }
                }
                if (stillValid) {
                    outDesc = localHit.description;
                    outIcon = localHit.icon;
                    outHasIcon = localHit.hasIcon;
                    return true;
                }
            }
        }
        if (st->store && isLocalFastPathCached(path)) {
            uint64_t curSz = 0, curMt = 0;
            if (queryFileStamp(path, curSz, curMt)) {
                MetaEntry cached{};
                bool hit = false;
                {
                    std::lock_guard<std::mutex> blk(st->store->mtx);
                    auto bit = st->store->map.find(key);
                    if (bit != st->store->map.end() && bit->second.resolved && bit->second.fileSize == curSz && bit->second.fileMtime == curMt) {
                        cached = bit->second;
                        cached.checkedAtMs = nowMs;
                        hit = true;
                    }
                }
                if (hit) {
                    {
                        std::lock_guard<std::mutex> slk(st->mtx);
                        if (!st->stopping && st->cache.size() < Shared::MaxEntries) st->cache[key] = cached;
                    }
                    outDesc = cached.description;
                    outIcon = cached.icon;
                    outHasIcon = cached.hasIcon;
                    return true;
                }
            }
        }
        std::lock_guard<std::mutex> slk(st->mtx);
        auto it = st->cache.find(key);
        if (it != st->cache.end()) {
            if (!it->second.resolved) return false;
            outDesc = it->second.description;
            outIcon = it->second.icon;
            outHasIcon = it->second.hasIcon;
            return true;
        }
        if (!st->stopping && isLocalFastPathCached(path) && st->queued.size() < 256 && st->queued.insert(key).second) {
            if (highPriority) st->queue.push_front(path);
            else st->queue.push_back(path);
            st->cv.notify_one();
        }
        return false;
    }
};

struct EtwEventSample {
    DWORD pid = 0;
    DWORD tid = 0;
    uint64_t ft100ns = 0;
    uint32_t bytes = 0;
    uint8_t kind = 0; // 1 = Disk, 2 = Net
};

// M01/M02/M03/H08：统一清理校验（明确 QUERY == ERROR_WMI_INSTANCE_NOT_FOUND 才认定消失）+ 消费者 shared_ptr 有界回收
class ProcEtwTracker {
    static constexpr GUID TcpIpGuid  = {0x9a280ac0, 0xc8e0, 0x11d1, {0x84,0xe2,0x00,0xc0,0x4f,0xb9,0x98,0xa2}};
    static constexpr GUID UdpIpGuid  = {0xbf3a50c5, 0xa9c9, 0x4988, {0xa0,0x05,0x2d,0xf0,0xb7,0xc8,0x0f,0x80}};
    static constexpr GUID DiskIoGuid = {0x3d6fa8d4, 0xfe05, 0x11d0, {0x9d,0xda,0x00,0xc0,0x4f,0xd7,0xba,0x7c}};
    static constexpr size_t MaxQueuedEvents = 65536;

    enum class PidLiveness { Alive, ConfirmedDead, Unknown };

    struct Shared {
        std::mutex dataMtx;
        vector<EtwEventSample> pendingEvents;
        std::atomic<ULONG> lastProcessTraceErr{ERROR_SUCCESS};
        std::atomic<uint64_t> eventsLostTotal{0};
        // P0-I：由当前代消费线程 CAS 维护实时健康代号，本代意外退出立即清零，旧代延迟退出绝不污染新代！
        std::atomic<uint64_t> healthyConsumerGenId{0};
        Shared() { pendingEvents.reserve(4096); }
    };

    // P0-A/P0-I：每代 ETW 消费线程独立封装 ConsumerGen（各自独立 genId、active 健康位与 exitedEv），
    // 绝不在 stop() 中 detach 伪造退出，本代意外退出立即撤销 healthyConsumerGenId 且绝不跨代污染！
    struct ConsumerGen {
        std::shared_ptr<Shared> shared;
        uint64_t genId = 0;
        std::atomic<bool> active{true};
        std::atomic<bool> exited{false};
        ScopedHandle exitedEv;
        std::thread th;
        explicit ConsumerGen(std::shared_ptr<Shared> s, uint64_t gid) : shared(std::move(s)), genId(gid) {
            exitedEv.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        }
    };

    wstring sessName;
    wstring orphanPrefix;
    const std::shared_ptr<Shared> sh = std::make_shared<Shared>();

    // 会话和消费者线程只由协调器创建、停止和回收。
    TRACEHANDLE sessionHandle = 0;
    TRACEHANDLE traceHandle = INVALID_PROCESSTRACE_HANDLE;
    std::shared_ptr<ConsumerGen> activeConsumer;
    std::atomic<uint64_t> nextConsumerGenId{0};
    std::atomic<uint64_t> startTraceCallCount{0};
    std::atomic<uint64_t> consumerTimeoutCount{0};
    std::atomic<uint64_t> consumerTimeoutWaitMs{0};
    std::atomic<uint64_t> consumerWaitErrorCount{0};
    std::atomic<uint64_t> retainedSessionHandleVal{0};
    std::atomic<uint64_t> lastStoppedHandleVal{0};
    std::atomic<ULONG> startResult{ERROR_IO_PENDING},stopResult{ERROR_IO_PENDING};
    std::atomic<uint64_t> created{0},rollbackTarget{0},stopCalls{0},queryErrors{0};
    std::atomic<bool> rollbackConfirmed{false},rollbackFailureInjected{false};
    std::atomic<bool> sessionActive{false};
    std::atomic<bool> permanentStop{false};
    std::atomic<bool> sessionConfirmedGone{true};
    std::atomic<bool> traceHandleClosed{true};
    std::atomic<bool> consumerExited{true};
    std::atomic<bool> injectNotCleanForTest{false};
    std::atomic<bool> injectOldCleanupFailForTest{false};
    std::atomic<bool> injectRollbackCleanupFailForTest{false};
    std::atomic<ULONG> injectQueryErrorCode{ERROR_SUCCESS};
    std::atomic<ULONG> injectPostStopQueryError{ERROR_SUCCESS};
    std::shared_ptr<const ProcMgrTestHooks> testHooks;
    std::atomic<ULONG> lastStopOrCloseErr{ERROR_SUCCESS};

    static PidLiveness probePidLiveness(DWORD pid) {
        if (!pid) return PidLiveness::Unknown;
        ScopedHandle h(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!h.valid()) {
            DWORD err = GetLastError();
            if (err == ERROR_INVALID_PARAMETER) return PidLiveness::ConfirmedDead;
            return PidLiveness::Unknown;
        }
        DWORD code = STILL_ACTIVE;
        if (GetExitCodeProcess(h.get(), &code) && code != STILL_ACTIVE) return PidLiveness::ConfirmedDead;
        DWORD wr = WaitForSingleObject(h.get(), 0);
        if (wr == WAIT_OBJECT_0) return PidLiveness::ConfirmedDead;
        if (wr == WAIT_TIMEOUT) return PidLiveness::Alive;
        return PidLiveness::Unknown;
    }

    static vector<BYTE> makePropsFor(const wstring& name) {
        const size_t nameBytes = (name.size() + 1) * sizeof(wchar_t);
        const size_t total = sizeof(EVENT_TRACE_PROPERTIES) + nameBytes + 64;
        vector<BYTE> buf(total, 0);
        auto* prop = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buf.data());
        prop->Wnode.BufferSize = ULONG(total);
        prop->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        prop->Wnode.ClientContext = 1;
        prop->LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE;
        prop->BufferSize = 64;
        prop->MinimumBuffers = 8;
        prop->MaximumBuffers = 32;
        prop->FlushTimer = 1;
        prop->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        memcpy(buf.data() + prop->LoggerNameOffset, name.c_str(), nameBytes);
        return buf;
    }

    // 成功 STOP 立即使该句柄失效。具名 QUERY 只用于确认会话消失，
    // 查询失败时保留未清洁状态，不能用旧句柄或同名的另一会话做第二次 STOP。
    bool stopAndVerifySession(TRACEHANDLE& hSess, const wstring& name, bool beforeStart = false) {
        if (hSess) {
            auto sb = makePropsFor(name);
            auto* sp = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(sb.data());
            const auto handle = hSess;
            lastStoppedHandleVal.store(uint64_t(handle));
            stopCalls.fetch_add(1);
            ULONG rc = ControlTraceW(handle, nullptr, sp, EVENT_TRACE_CONTROL_STOP);
            stopResult.store(rc);
            if (rc == ERROR_SUCCESS) sh->eventsLostTotal.fetch_add(sp->EventsLost, std::memory_order_relaxed);
            if (rc == ERROR_SUCCESS || rc == ERROR_MORE_DATA || rc == ERROR_WMI_INSTANCE_NOT_FOUND ||
                rc == ERROR_INVALID_HANDLE) {
                hSess = 0;
                retainedSessionHandleVal.store(0);
            }
            if (rc != ERROR_SUCCESS && rc != ERROR_WMI_INSTANCE_NOT_FOUND) lastStopOrCloseErr.store(rc);
        }
        ULONG qrc = beforeStart ? injectQueryErrorCode.load() : injectPostStopQueryError.load();
        if (beforeStart && injectOldCleanupFailForTest.load()) qrc=ERROR_ACCESS_DENIED;
        if (qrc == ERROR_SUCCESS) {
            auto qb = makePropsFor(name);
            qrc = ControlTraceW(0, name.c_str(), reinterpret_cast<EVENT_TRACE_PROPERTIES*>(qb.data()),
                                EVENT_TRACE_CONTROL_QUERY);
        }
        if (qrc == ERROR_WMI_INSTANCE_NOT_FOUND) {
            hSess = 0;
            retainedSessionHandleVal.store(0);
            return true;
        }
        if (qrc != ERROR_SUCCESS) {
            lastStopOrCloseErr.store(qrc);
            queryErrors.fetch_add(1);
        }
        return false;
    }

    void cleanupDeadOrphanSessions() const {
        constexpr size_t EntrySize = sizeof(EVENT_TRACE_PROPERTIES) + 1024;
        ULONG cap = 64;
        vector<BYTE> storage;
        vector<PEVENT_TRACE_PROPERTIES> ptrs;
        ULONG count = 0;
        ULONG rc = ERROR_MORE_DATA;
        while (cap <= 512) {
            storage.assign(size_t(cap) * EntrySize, 0);
            ptrs.assign(cap, nullptr);
            for (ULONG i = 0; i < cap; i++) {
                auto* p = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(storage.data() + size_t(i) * EntrySize);
                p->Wnode.BufferSize = ULONG(EntrySize);
                p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
                p->LogFileNameOffset = sizeof(EVENT_TRACE_PROPERTIES) + 512;
                ptrs[i] = p;
            }
            count = 0;
            rc = QueryAllTracesW(ptrs.data(), cap, &count);
            if (rc == ERROR_SUCCESS) break;
            if (rc != ERROR_MORE_DATA) return;
            cap *= 2;
        }
        if (rc != ERROR_SUCCESS) return;
        for (ULONG i = 0; i < count && i < ptrs.size(); i++) {
            auto* p = ptrs[i];
            if (!p->LoggerNameOffset || p->LoggerNameOffset >= p->Wnode.BufferSize) continue;
            const wchar_t* nm = reinterpret_cast<const wchar_t*>(reinterpret_cast<const BYTE*>(p) + p->LoggerNameOffset);
            size_t maxChars = (p->Wnode.BufferSize - p->LoggerNameOffset) / sizeof(wchar_t);
            size_t len = wcsnlen(nm, maxChars);
            if (len >= maxChars) continue;
            wstring sname(nm, len);
            if (sname.rfind(orphanPrefix, 0) != 0) continue;
            wstring tail = sname.substr(orphanPrefix.size());
            if (tail.empty()) continue;
            wchar_t* endPtr = nullptr;
            unsigned long oldPid = wcstoul(tail.c_str(), &endPtr, 10);
            if (!endPtr || endPtr==tail.c_str() || oldPid==0 || oldPid==GetCurrentProcessId()) continue;
            if (*endPtr) {
                if (*endPtr!=L'_' || !endPtr[1]) continue;
                const auto suffix=endPtr+1;
                if (wcsspn(suffix,L"0123456789")!=wcslen(suffix))continue;
            }
            if (probePidLiveness(DWORD(oldPid)) == PidLiveness::ConfirmedDead) {
                auto sb = makePropsFor(sname);
                ControlTraceW(0, sname.c_str(), reinterpret_cast<EVENT_TRACE_PROPERTIES*>(sb.data()),
                              EVENT_TRACE_CONTROL_STOP);
            }
        }
    }

    static void WINAPI onEvent(PEVENT_RECORD rec) noexcept {
        try {
            if (!rec || !rec->UserContext || !rec->UserData) return;
            auto* cg = static_cast<ConsumerGen*>(rec->UserContext);
            if (!cg->active.load(std::memory_order_relaxed)) return;
            auto* st = cg->shared.get();
            if (!st) return;
            const GUID& prov = rec->EventHeader.ProviderId;
            const UCHAR op = rec->EventHeader.EventDescriptor.Opcode;
            const UCHAR ver = rec->EventHeader.EventDescriptor.Version;
            const USHORT len = rec->UserDataLength;
            const BYTE* data = static_cast<const BYTE*>(rec->UserData);
            const uint64_t tsFt = rec->EventHeader.TimeStamp.QuadPart > 0
                                      ? uint64_t(rec->EventHeader.TimeStamp.QuadPart) : 0ULL;

            EtwEventSample ev{};
            ev.ft100ns = tsFt;

            if (IsEqualGUID(prov, TcpIpGuid) || IsEqualGUID(prov, UdpIpGuid)) {
                if ((op == 10 || op == 11 || op == 26 || op == 27) && ver >= 2 && len >= 8) {
                    uint32_t pid = 0, sz = 0;
                    memcpy(&pid, data, 4);
                    memcpy(&sz, data + 4, 4);
                    if (pid && pid != 0xFFFFFFFFu && sz > 0 && sz < 64u * 1024 * 1024) {
                        ev.pid = pid;
                        ev.bytes = sz;
                        ev.kind = 2;
                    }
                }
            } else if (IsEqualGUID(prov, DiskIoGuid)) {
                if ((op == 10 || op == 11) && ver >= 2 && len >= 12) {
                    uint32_t transferSize = 0;
                    memcpy(&transferSize, data + 8, 4);
                    if (transferSize == 0 || transferSize >= 256u * 1024 * 1024) return;
                    DWORD pid = rec->EventHeader.ProcessId;
                    DWORD tid = 0;
                    if (pid == 0 || pid == 0xFFFFFFFFu) {
                        pid = 0;
                        if (ver >= 3 && len >= 52) memcpy(&tid, data + 48, 4);
                        if (!tid || tid == 0xFFFFFFFFu) tid = rec->EventHeader.ThreadId;
                        if (tid == 0xFFFFFFFFu) tid = 0;
                    }
                    if (pid != 0 || tid != 0) {
                        ev.pid = pid;
                        ev.tid = tid;
                        ev.bytes = transferSize;
                        ev.kind = 1;
                    }
                }
            }

            if (ev.kind != 0) {
                std::lock_guard<std::mutex> lk(st->dataMtx);
                if (st->pendingEvents.size() < MaxQueuedEvents) {
                    st->pendingEvents.push_back(ev);
                } else {
                    st->eventsLostTotal.fetch_add(1, std::memory_order_relaxed);
                }
            }
        } catch (...) {
        }
    }

public:
    explicit ProcEtwTracker(bool verifyMode) {
        orphanPrefix = verifyMode ? L"CornerScope_VerifyIO_" : L"CornerScope_ProcIO_";
        // PID 在进程退出后可能重用。加入实例标识，旧会话不会占用当前实例的名字。
        static std::atomic<unsigned> instance{0};
        FILETIME stamp{};
        GetSystemTimePreciseAsFileTime(&stamp);
        const auto moment=(uint64_t(stamp.dwHighDateTime)<<32)|stamp.dwLowDateTime;
        sessName = orphanPrefix + to_wstring(GetCurrentProcessId()) + L"_" +
                   to_wstring(moment) + L"0" + to_wstring(++instance);
    }

    ~ProcEtwTracker() = default;

    wstring sessionName() const { return sessName; }
    bool isSessionActive() const { return sessionActive.load(); }
    bool isSessionConfirmedGone() const { return sessionConfirmedGone.load() && !injectNotCleanForTest.load(); }
    bool isFullyClean() const {
        return !injectNotCleanForTest.load() && !sessionActive.load() &&
               sessionConfirmedGone.load() && traceHandleClosed.load() && consumerExited.load();
    }
    void markPermanentStop() { permanentStop.store(true); }
    void setTestFlags(const ProcMgrTestHooks& hooks) {
        injectNotCleanForTest.store(hooks.injectEtwNotClean);
        injectOldCleanupFailForTest.store(hooks.injectOldSessionCleanupFail);
        injectRollbackCleanupFailForTest.store(hooks.injectRollbackCleanupFail);
        injectQueryErrorCode.store(hooks.injectOldSessionQueryError);
        injectPostStopQueryError.store(hooks.injectPostStopQueryError);
        std::atomic_store(&testHooks,std::make_shared<const ProcMgrTestHooks>(hooks));
    }
    EtwLifecycle lifecycle() const {
        return {startResult.load(),stopResult.load(),created.load(),rollbackTarget.load(),
                stopCalls.load(),queryErrors.load(),rollbackConfirmed.load(),rollbackFailureInjected.load()};
    }
    uint64_t getStartTraceCallCount() const { return startTraceCallCount.load(); }
    uint64_t getConsumerTimeoutCount() const { return consumerTimeoutCount.load(); }
    uint64_t getConsumerTimeoutWaitMs() const { return consumerTimeoutWaitMs.load(); }
    uint64_t getConsumerWaitErrorCount() const { return consumerWaitErrorCount.load(); }
    uint64_t getRetainedSessionHandle() const { return retainedSessionHandleVal.load(); }
    uint64_t getLastStoppedHandle() const { return lastStoppedHandleVal.load(); }
    uint64_t eventsLost() const { return sh->eventsLostTotal.load(); }
    ULONG lastError() const {
        ULONG e = lastStopOrCloseErr.load();
        return e != ERROR_SUCCESS ? e : sh->lastProcessTraceErr.load();
    }

    // start 和 stop 的唯一调用者是拥有本对象的 Core 的协调器。
    bool start(const std::atomic<bool>& stopFlagA, const std::atomic<bool>& stopFlagB) {
        auto isCancelled = [&]() { return permanentStop.load() || stopFlagA.load() || stopFlagB.load(); };
        if (isCancelled()) return false;
        if (queryPrivilegeState() != PrivState::Elevated) return false;

        // 提前完成所有堆分配与属性缓冲构造，避免在最终许可检查和 StartTraceW 之间引入额外延迟
        auto propsBuf = makePropsFor(sessName);
        auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propsBuf.data());

        if (isCancelled()) return false;
        const auto sync = std::atomic_load(&testHooks);
        if (sessionActive.load()) return activeConsumer && activeConsumer->active.load();
        if (!traceHandleClosed.load() || !consumerExited.load() || activeConsumer) return false;

        cleanupDeadOrphanSessions();
        if (isCancelled()) return false;
        {
            TRACEHANDLE dummy = 0;
            bool oldGone = stopAndVerifySession(dummy, sessName, true);
            if (!oldGone) {
                // P0-F：旧同名会话清理未确认消失（或 QUERY 报错），保留未清洁态与真实错误码并拒绝创建！
                sessionConfirmedGone.store(false);
                return false;
            }
            sessionConfirmedGone.store(true);
        }

        // P0-F 确定性内部同步点（仅 verifyMode 使用，位于 StartTraceW 之前最后一刻，退出前必发 done 回执）
        {
            HANDLE ps = sync ? sync->onBeforeStartTraceSignal : nullptr;
            HANDLE pw = sync ? sync->onBeforeStartTraceWait : nullptr;
            HANDLE pd = sync ? sync->onWaitDoneSignal : nullptr;
            if (ps) SetEvent(ps);
            if (pw) {
                struct WaitDone { HANDLE ev; ~WaitDone() { if (ev) SetEvent(ev); } } wd{pd};
                WaitForSingleObject(pw, 3000);
            }
        }

        // 最后一次检查与系统调用之间仍可请求取消。成功创建后必须再次复查并回滚。
        if (isCancelled()) return false;

        // P0-3 确定性调度窗口测试同步点（仅 verifyMode 使用，位于最终取消检查之后、StartTraceW 之前，验证永久停机超时与创建后当场回滚！）
        {
            HANDLE as = sync ? sync->onAfterFinalCancelCheckSignal : nullptr;
            HANDLE aw = sync ? sync->onAfterFinalCancelCheckWait : nullptr;
            HANDLE ad = sync ? sync->onWaitDoneSignal : nullptr;
            if (as) SetEvent(as);
            if (aw) {
                struct WaitDone { HANDLE ev; ~WaitDone() { if (ev) SetEvent(ev); } } wd{ad};
                WaitForSingleObject(aw, 3000);
            }
        }

        TRACEHANDLE hSess = 0;
        startTraceCallCount.fetch_add(1ull);
        ULONG rc = StartTraceW(&hSess, sessName.c_str(), props);
        startResult.store(rc);
        created.store(rc==ERROR_SUCCESS?uint64_t(hSess):0);
        rollbackTarget.store(0);
        rollbackConfirmed.store(false);
        rollbackFailureInjected.store(false);
        stopResult.store(ERROR_IO_PENDING);
        if (rc != ERROR_SUCCESS) {
            lastStopOrCloseErr.store(rc);
            return false;
        }
        sessionHandle = hSess;
        retainedSessionHandleVal.store(uint64_t(hSess));
        sessionConfirmedGone.store(false);

        auto failRollbackSess = [&]() {
            rollbackTarget.store(uint64_t(sessionHandle));
            const bool inject=injectRollbackCleanupFailForTest.load();
            bool gone = !inject && stopAndVerifySession(sessionHandle, sessName);
            retainedSessionHandleVal.store(uint64_t(sessionHandle));
            rollbackConfirmed.store(gone);
            sessionConfirmedGone.store(gone);
            if(inject)rollbackFailureInjected.store(true);
        };

        if (isCancelled()) {
            failRollbackSess();
            return false;
        }

        rc = EnableTraceEx2(hSess, &SystemIoProviderGuid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                            TRACE_LEVEL_INFORMATION, SYSTEM_IO_KW_DISK | SYSTEM_IO_KW_NETWORK, 0, 0, nullptr);
        if (rc != ERROR_SUCCESS || isCancelled() || injectRollbackCleanupFailForTest.load()) {
            if (rc != ERROR_SUCCESS) lastStopOrCloseErr.store(rc);
            failRollbackSess();
            return false;
        }

        {
            std::lock_guard<std::mutex> dlk(sh->dataMtx);
            sh->pendingEvents.clear();
        }
        sh->lastProcessTraceErr.store(ERROR_SUCCESS);

        const uint64_t gid = nextConsumerGenId.fetch_add(1ull) + 1ull;
        auto cg = std::make_shared<ConsumerGen>(sh, gid);
        EVENT_TRACE_LOGFILEW log{};
        log.LoggerName = const_cast<LPWSTR>(sessName.c_str());
        log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        log.EventRecordCallback = onEvent;
        log.Context = cg.get();
        TRACEHANDLE hTrace = OpenTraceW(&log);
        if (hTrace == INVALID_PROCESSTRACE_HANDLE) {
            lastStopOrCloseErr.store(GetLastError());
            failRollbackSess();
            return false;
        }

        if (isCancelled()) {
            ULONG crc = CloseTrace(hTrace);
            bool closed = (crc == ERROR_SUCCESS || crc == ERROR_CTX_CLOSE_PENDING);
            traceHandleClosed.store(closed);
            if (!closed) { traceHandle = hTrace; lastStopOrCloseErr.store(crc); }
            failRollbackSess();
            return false;
        }

        traceHandle = hTrace;
        traceHandleClosed.store(false);
        consumerExited.store(false);
        lastStopOrCloseErr.store(ERROR_SUCCESS);
        sessionActive.store(true);
        sh->healthyConsumerGenId.store(gid);
        activeConsumer = cg;
        HANDLE blockEv = sync ? sync->onConsumerExitBlockWait : nullptr;
        HANDLE doneEv = sync ? sync->onWaitDoneSignal : nullptr;
        cg->th = std::thread([cg, hTrace, blockEv, doneEv, sync]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            ULONG err = ERROR_SUCCESS;
            try {
                TRACEHANDLE h = hTrace;
                err = ProcessTrace(&h, 1, nullptr, nullptr);
            } catch (...) {
                err = ERROR_UNHANDLED_EXCEPTION;
            }
            if (blockEv) {
                struct WaitDone { HANDLE ev; ~WaitDone() { if (ev) SetEvent(ev); } } wd{doneEv};
                WaitForSingleObject(blockEv, 4000);
            }
            // P0-I：消费线程一旦退出（含 ProcessTrace 意外返回），立即 CAS 撤销本代健康号；
            // 若新代已覆盖则 CAS 失败不误清，彻底杜绝假健康与跨代污染！
            cg->active.store(false);
            uint64_t expectedGid = cg->genId;
            cg->shared->healthyConsumerGenId.compare_exchange_strong(expectedGid, 0ull);
            cg->shared->lastProcessTraceErr.store(err);
            cg->exited.store(true);
            if (cg->exitedEv.valid()) SetEvent(cg->exitedEv.get());
        });
        return true;
    }

    // UI 不参与停止。协调器仅在已观察到线程对象有信号时 join，
    // WAIT_TIMEOUT 和 WAIT_FAILED 均保留本代消费者，供同一协调器后续重试。
    bool stop(DWORD maxConsumerWaitMs = 1000) {
        const ULONGLONG tStart = GetTickCount64();
        if (activeConsumer) {
            activeConsumer->active.store(false);
            uint64_t expectedGid = activeConsumer->genId;
            sh->healthyConsumerGenId.compare_exchange_strong(expectedGid, 0ull);
        }
        const bool hadAny = sessionActive.load() || !sessionConfirmedGone.load() ||
                            !traceHandleClosed.load() || !consumerExited.load() ||
                            sessionHandle != 0 || traceHandle != INVALID_PROCESSTRACE_HANDLE || activeConsumer != nullptr;
        if (!hadAny) {
            sessionConfirmedGone.store(true);
            traceHandleClosed.store(true);
            consumerExited.store(true);
            retainedSessionHandleVal.store(0ull);
            return !injectNotCleanForTest.load();
        }
        bool gone = stopAndVerifySession(sessionHandle, sessName, false);
        retainedSessionHandleVal.store(uint64_t(sessionHandle));
        sessionConfirmedGone.store(gone);
        if (gone) sessionActive.store(false);

        bool closed = true;
        if (traceHandle != INVALID_PROCESSTRACE_HANDLE) {
            ULONG crc = CloseTrace(traceHandle);
            if (crc == ERROR_SUCCESS || crc == ERROR_CTX_CLOSE_PENDING) {
                traceHandle = INVALID_PROCESSTRACE_HANDLE;
                closed = true;
            } else {
                lastStopOrCloseErr.store(crc);
                closed = false;
            }
        } else {
            closed = traceHandleClosed.load();
        }
        traceHandleClosed.store(closed);
        bool joined = !activeConsumer || !activeConsumer->th.joinable();
        if (!joined) {
            const auto elapsed = GetTickCount64() - tStart;
            const DWORD remain = elapsed >= maxConsumerWaitMs ? 0 : DWORD(maxConsumerWaitMs - elapsed);
            HANDLE thread = reinterpret_cast<HANDLE>(activeConsumer->th.native_handle());
            const auto t0 = GetTickCount64();
            const DWORD wr = thread ? WaitForSingleObject(thread,remain) : WAIT_FAILED;
            const DWORD error = wr==WAIT_FAILED && thread ? GetLastError() : ERROR_INVALID_HANDLE;
            if (wr == WAIT_OBJECT_0) {
                activeConsumer->th.join();
                joined = true;
            } else if (wr == WAIT_TIMEOUT) {
                if (remain > 0) {
                    consumerTimeoutWaitMs.fetch_add(GetTickCount64()-t0);
                    consumerTimeoutCount.fetch_add(1);
                }
                lastStopOrCloseErr.store(ERROR_TIMEOUT);
            } else {
                consumerWaitErrorCount.fetch_add(1);
                lastStopOrCloseErr.store(error);
            }
        }
        if (joined) activeConsumer.reset();
        consumerExited.store(joined);
        {
            std::unique_lock<std::mutex> dlk(sh->dataMtx, std::try_to_lock);
            if (dlk.owns_lock()) sh->pendingEvents.clear();
        }
        return !injectNotCleanForTest.load() && gone && closed && joined;
    }

    bool fullyReleasedByOwner() const {
        return isFullyClean() && sessionHandle == 0 &&
               traceHandle == INVALID_PROCESSTRACE_HANDLE && !activeConsumer;
    }

    bool isHealthy() const {
        // P0-I：直接校验当前代消费线程实时健康代号（ProcessTrace 意外返回立即清 0，零跨代污染）
        return sessionActive.load() && !permanentStop.load() &&
               !sessionConfirmedGone.load() && sh->healthyConsumerGenId.load() != 0ull;
    }

    void drain(vector<EtwEventSample>& outEvents) {
        outEvents.clear();
        std::lock_guard<std::mutex> lk(sh->dataMtx);
        outEvents.swap(sh->pendingEvents);
    }

    void discardPending() {
        std::lock_guard<std::mutex> lk(sh->dataMtx);
        sh->pendingEvents.clear();
    }
};

bool parseDecU32(const wchar_t* s, size_t len, size_t& pos, uint32_t& out) {
    uint64_t v = 0;
    size_t start = pos;
    while (pos < len && s[pos] >= L'0' && s[pos] <= L'9') {
        v = v * 10u + uint64_t(s[pos] - L'0');
        if (v > 0xFFFFFFFFull) return false;
        ++pos;
    }
    if (pos == start) return false;
    out = uint32_t(v);
    return true;
}

bool parseHex32(const wchar_t* s, size_t len, size_t& pos, uint32_t& out) {
    if (pos + 2 >= len || s[pos] != L'0' || (s[pos + 1] != L'x' && s[pos + 1] != L'X')) return false;
    pos += 2;
    uint64_t v = 0;
    size_t digits = 0;
    while (pos < len) {
        wchar_t c = s[pos];
        uint32_t d = 0;
        if (c >= L'0' && c <= L'9') d = uint32_t(c - L'0');
        else if (c >= L'A' && c <= L'F') d = uint32_t(c - L'A' + 10);
        else if (c >= L'a' && c <= L'f') d = uint32_t(c - L'a' + 10);
        else break;
        if (++digits > 8) return false;
        v = (v << 4) | d;
        ++pos;
    }
    if (digits == 0) return false;
    out = uint32_t(v);
    return true;
}

bool validatePerflibMultiBlock(const BYTE* base, DWORD retSize, const PERF_MULTI_INSTANCES*& outMulti, const BYTE*& outEnd) {
    if (!base || retSize < sizeof(PERF_DATA_HEADER) + sizeof(PERF_COUNTER_HEADER) + sizeof(PERF_MULTI_INSTANCES)) return false;
    const auto* hdr = reinterpret_cast<const PERF_DATA_HEADER*>(base);
    if (hdr->dwTotalSize < sizeof(PERF_DATA_HEADER) || hdr->dwTotalSize > retSize || hdr->dwNumCounters == 0) return false;
    const size_t dataEndOff = hdr->dwTotalSize;
    if (sizeof(PERF_DATA_HEADER) + sizeof(PERF_COUNTER_HEADER) > dataEndOff) return false;
    const auto* block = reinterpret_cast<const PERF_COUNTER_HEADER*>(base + sizeof(PERF_DATA_HEADER));
    if (block->dwStatus != ERROR_SUCCESS || block->dwType != PERF_MULTIPLE_INSTANCES) return false;
    if (block->dwSize < sizeof(PERF_COUNTER_HEADER) + sizeof(PERF_MULTI_INSTANCES) ||
        (block->dwSize % 8u) != 0 ||
        sizeof(PERF_DATA_HEADER) + block->dwSize > dataEndOff) return false;
    const auto* multi = reinterpret_cast<const PERF_MULTI_INSTANCES*>(block + 1);
    const size_t blockLimit = sizeof(PERF_DATA_HEADER) + block->dwSize;
    if (multi->dwTotalSize < sizeof(PERF_MULTI_INSTANCES) ||
        (multi->dwTotalSize % 8u) != 0 ||
        sizeof(PERF_DATA_HEADER) + sizeof(PERF_COUNTER_HEADER) + multi->dwTotalSize > blockLimit) return false;
    outMulti = multi;
    outEnd = base + sizeof(PERF_DATA_HEADER) + sizeof(PERF_COUNTER_HEADER) + multi->dwTotalSize;
    return true;
}

class ProcGpuReader {
    static constexpr GUID GpuProcMemGuid = {0xf802502b, 0x77b4, 0x4713, {0x81,0xb3,0x3b,0xe0,0x57,0x59,0xda,0x5d}};
    static constexpr GUID GpuEngineGuid  = {0x978c167d, 0x4764, 0x4d9c, {0x98,0x24,0x14,0x74,0x73,0x51,0xdc,0x81}};

    struct EngKey {
        uint64_t luid = 0;
        uint32_t phys = 0;
        DWORD pid = 0;
        uint64_t createTime = 0;
        uint32_t engId = 0;
        bool operator==(const EngKey& o) const {
            return luid == o.luid && phys == o.phys && pid == o.pid &&
                   createTime == o.createTime && engId == o.engId;
        }
    };
    struct EngKeyHash {
        size_t operator()(const EngKey& k) const noexcept {
            size_t h = std::hash<uint64_t>{}(k.luid);
            h ^= std::hash<uint64_t>{}((uint64_t(k.pid) << 32) | k.engId) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<uint64_t>{}(k.createTime ^ k.phys) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
    struct EngPrev { uint64_t ticks = 0, seq = 0; };

    HANDLE qMem = nullptr;
    HANDLE qEng = nullptr;
    vector<BYTE> bufMem, bufEng;
    std::unordered_map<EngKey, EngPrev, EngKeyHash> prevEng;
    std::unordered_map<uint64_t, size_t> luidToGpu;
    std::unordered_set<uint64_t> discreteLuids;
    vector<wstring> gpuLabels;
    uint64_t seq = 0;

    static inline uint64_t luidKey(LUID l) {
        return (uint64_t(uint32_t(l.HighPart)) << 32) | uint32_t(l.LowPart);
    }
    static wstring friendlyEngType(wstring raw) {
        while (!raw.empty() && raw.back() == L'\0') raw.pop_back();
        if (raw == L"VideoEncode") return L"Video Encode";
        if (raw == L"VideoDecode") return L"Video Decode";
        if (raw == L"VideoProcessing") return L"Video Proc";
        if (raw == L"HighPriority3D") return L"3D (High)";
        if (raw == L"Compute_0" || raw == L"Compute_1") return L"Compute";
        return raw.empty() ? L"3D" : raw;
    }

public:
    ~ProcGpuReader() { close(); }

    void resetHistory() {
        prevEng.clear();
        seq = 0;
    }

    void configure(const vector<GpuInfo>& gpus) {
        luidToGpu.clear();
        discreteLuids.clear();
        gpuLabels.clear();
        for (size_t i = 0; i < gpus.size(); i++) {
            uint64_t lk = luidKey(gpus[i].luid);
            if (!lk) continue;
            luidToGpu[lk] = i;
            gpuLabels.push_back(gpus[i].shortLabel.empty() ? fmt(L"GPU %zu", i) : gpus[i].shortLabel);
            if (gpus[i].kind == GpuKind::Discrete) discreteLuids.insert(lk);
        }
    }

    bool open() {
        if (qMem || qEng) return true;
        struct Spec { PERF_COUNTER_IDENTIFIER key; WCHAR pattern[4]; };
        if (PerfOpenQueryHandle(nullptr, &qMem) == ERROR_SUCCESS) {
            Spec s{};
            s.key.CounterSetGuid = GpuProcMemGuid;
            s.key.Size = sizeof(s);
            s.key.CounterId = 2; // Local memory used
            s.key.InstanceId = 0xFFFFFFFFu;
            s.pattern[0] = L'*';
            if (PerfAddCounters(qMem, &s.key, sizeof(s)) != ERROR_SUCCESS || s.key.Status != ERROR_SUCCESS) {
                PerfCloseQueryHandle(qMem);
                qMem = nullptr;
            } else {
                bufMem.resize(128 * 1024);
            }
        }
        if (PerfOpenQueryHandle(nullptr, &qEng) == ERROR_SUCCESS) {
            Spec s{};
            s.key.CounterSetGuid = GpuEngineGuid;
            s.key.Size = sizeof(s);
            s.key.CounterId = 1;
            s.key.InstanceId = 0xFFFFFFFFu;
            s.pattern[0] = L'*';
            if (PerfAddCounters(qEng, &s.key, sizeof(s)) != ERROR_SUCCESS || s.key.Status != ERROR_SUCCESS) {
                PerfCloseQueryHandle(qEng);
                qEng = nullptr;
            } else {
                bufEng.resize(256 * 1024);
            }
        }
        resetHistory();
        return qMem != nullptr || qEng != nullptr;
    }

    void close() {
        if (qMem) { PerfCloseQueryHandle(qMem); qMem = nullptr; }
        if (qEng) { PerfCloseQueryHandle(qEng); qEng = nullptr; }
        vector<BYTE>().swap(bufMem);
        vector<BYTE>().swap(bufEng);
        resetHistory();
    }

    struct PidGpuStat {
        double vramMB = 0.0;
        bool hasVram = false;
        double gpuPct = 0.0;
        wstring engine;
    };

    bool sample(
        std::unordered_map<DWORD, PidGpuStat>& out,
        const std::unordered_map<DWORD, uint64_t>& pidCreateTimes,
        double dt,
        bool& outVramReady, bool& enginesReady) {
        out.clear();
        outVramReady = false;
        enginesReady = false;

        if (qMem && !discreteLuids.empty()) {
            DWORD size = 0;
            auto pull = [&]() { return PerfQueryCounterData(qMem, reinterpret_cast<PPERF_DATA_HEADER>(bufMem.data()), DWORD(bufMem.size()), &size); };
            ULONG rc = pull();
            if (rc == ERROR_NOT_ENOUGH_MEMORY || rc == ERROR_MORE_DATA || rc == ERROR_INSUFFICIENT_BUFFER) {
                if (size > bufMem.size() && size <= 16u * 1024 * 1024) {
                    bufMem.resize(size + 32 * 1024);
                    rc = pull();
                }
            }
            std::unordered_map<DWORD, double> tmpVram;
            if (rc == ERROR_SUCCESS && size <= bufMem.size() &&
                parsePerflibVramMultiBlock(bufMem.data(), size, discreteLuids, tmpVram)) {
                outVramReady = true;
                for (const auto& kv : tmpVram) {
                    auto& dst = out[kv.first];
                    dst.hasVram = true;
                    dst.vramMB = kv.second;
                }
            }
        }

        if (qEng && !luidToGpu.empty()) {
            DWORD size = 0;
            auto pull = [&]() { return PerfQueryCounterData(qEng, reinterpret_cast<PPERF_DATA_HEADER>(bufEng.data()), DWORD(bufEng.size()), &size); };
            ULONG rc = pull();
            if (rc == ERROR_NOT_ENOUGH_MEMORY || rc == ERROR_MORE_DATA || rc == ERROR_INSUFFICIENT_BUFFER) {
                if (size > bufEng.size() && size <= 16u * 1024 * 1024) {
                    bufEng.resize(size + 64 * 1024);
                    rc = pull();
                }
            }
            const PERF_MULTI_INSTANCES* m = nullptr;
            const BYTE* end = nullptr;
            bool engBlockOk = false;
            struct ParsedEngEntry {
                EngKey key;
                size_t gIdx = 0;
                wstring engType;
                uint64_t ticks = 0;
            };
            vector<ParsedEngEntry> parsed;
            if (rc == ERROR_SUCCESS && size <= bufEng.size() && validatePerflibMultiBlock(bufEng.data(), size, m, end)) {
                engBlockOk = true;
                parsed.reserve(min<ULONG>(m->dwInstances, 4096u));
                const BYTE* cur = reinterpret_cast<const BYTE*>(m + 1);
                for (ULONG j = 0; j < m->dwInstances; j++) {
                    if (size_t(end - cur) < sizeof(PERF_INSTANCE_HEADER)) { engBlockOk = false; break; }
                    const auto* inst = reinterpret_cast<const PERF_INSTANCE_HEADER*>(cur);
                    if (inst->Size < sizeof(*inst) + sizeof(wchar_t) || (inst->Size % 8u) != 0 || inst->Size > size_t(end - cur)) {
                        engBlockOk = false;
                        break;
                    }
                    const wchar_t* label = reinterpret_cast<const wchar_t*>(inst + 1);
                    size_t maxChars = (inst->Size - sizeof(*inst)) / sizeof(wchar_t);
                    size_t chars = wcsnlen(label, maxChars);
                    if (chars >= maxChars) { engBlockOk = false; break; }
                    cur += inst->Size;

                    if (size_t(end - cur) < sizeof(PERF_COUNTER_DATA)) { engBlockOk = false; break; }
                    const auto* val = reinterpret_cast<const PERF_COUNTER_DATA*>(cur);
                    if (val->dwSize > size_t(end - cur) || val->dwSize < sizeof(*val) + 8 ||
                        (val->dwSize % 8u) != 0 || val->dwDataSize != 8) {
                        engBlockOk = false;
                        break;
                    }
                    cur += val->dwSize;

                    if (chars < 34 || wcsncmp(label, L"pid_", 4) != 0) continue;
                    size_t pos = 4;
                    uint32_t pid = 0;
                    if (!parseDecU32(label, chars, pos, pid) || !pid) continue;
                    auto itCt = pidCreateTimes.find(pid);
                    if (itCt == pidCreateTimes.end()) continue;
                    if (pos + 6 >= chars || wcsncmp(label + pos, L"_luid_", 6) != 0) continue;
                    pos += 6;
                    uint32_t hi = 0, lo = 0;
                    if (!parseHex32(label, chars, pos, hi) || pos >= chars || label[pos++] != L'_' || !parseHex32(label, chars, pos, lo)) continue;
                    uint64_t lk = (uint64_t(hi) << 32) | lo;
                    auto itGpu = luidToGpu.find(lk);
                    if (itGpu == luidToGpu.end()) continue;
                    size_t gIdx = itGpu->second;

                    if (pos + 6 >= chars || wcsncmp(label + pos, L"_phys_", 6) != 0) continue;
                    pos += 6;
                    uint32_t phys = 0;
                    if (!parseDecU32(label, chars, pos, phys)) continue;
                    if (pos + 5 >= chars || wcsncmp(label + pos, L"_eng_", 5) != 0) continue;
                    pos += 5;
                    uint32_t engId = 0;
                    if (!parseDecU32(label, chars, pos, engId) || engId >= 256) continue;

                    wstring engType;
                    if (pos + 9 < chars && wcsncmp(label + pos, L"_engtype_", 9) == 0) {
                        pos += 9;
                        engType = friendlyEngType(wstring(label + pos, chars - pos));
                    }
                    uint64_t ticks = 0;
                    memcpy(&ticks, val + 1, 8);
                    parsed.push_back({EngKey{lk, phys, pid, itCt->second, engId}, gIdx, std::move(engType), ticks});
                }
                // L04：强制核验全部实例严格消费完数据块，存在未消费尾字节整块拒绝！
                if (cur != end) engBlockOk = false;
            }
            if (engBlockOk) {
                ++seq;
                for (const auto& pe : parsed) {
                    auto& prev = prevEng[pe.key];
                    double pct = 0.0;
                    if (dt > 0.05 && dt < 7.5 && prev.seq && prev.seq + 1 == seq && pe.ticks >= prev.ticks) {
                        enginesReady = true;
                    pct = std::clamp((pe.ticks - prev.ticks) / (dt * 100000.0), 0.0, 100.0);
                    }
                    prev = {pe.ticks, seq};
                    if (pct > 0.0) {
                        auto& dst = out[pe.key.pid];
                        if (pct > dst.gpuPct) {
                            dst.gpuPct = pct;
                            if (pct >= 0.05) {
                                wstring gl = pe.gIdx < gpuLabels.size() ? gpuLabels[pe.gIdx] : fmt(L"GPU %zu", pe.gIdx);
                                dst.engine = gl + L" - " + (pe.engType.empty() ? L"3D" : pe.engType);
                            }
                        }
                    }
                }
                if (seq % 20 == 0) {
                    for (auto it = prevEng.begin(); it != prevEng.end();) {
                        if (it->second.seq != seq) it = prevEng.erase(it);
                        else ++it;
                    }
                }
            } else {
                resetHistory();
            }
        }
        return true;
    }
};

struct VisibleWinInfo {
    std::unordered_set<DWORD> appPids;
    std::unordered_set<DWORD> explorerFolderPids;
    DWORD shellPid = 0;
};

VisibleWinInfo collectVisibleAppWindows() {
    VisibleWinInfo info{};
    HWND shellWnd = GetShellWindow();
    if (shellWnd) GetWindowThreadProcessId(shellWnd, &info.shellPid);

    EnumWindows([](HWND hwnd, LPARAM lp) noexcept -> BOOL {
        try {
            if (!IsWindowVisible(hwnd)) return TRUE;
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (ex & WS_EX_TOOLWINDOW) return TRUE;
            if (GetWindow(hwnd, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW)) return TRUE;
            RECT rc{};
            if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 4 || (rc.bottom - rc.top) < 4) return TRUE;
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (!pid) return TRUE;

            wchar_t cls[128]{};
            GetClassNameW(hwnd, cls, _countof(cls));
            auto* out = reinterpret_cast<VisibleWinInfo*>(lp);

            if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
                _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
                return TRUE;
            }
            if (_wcsicmp(cls, L"CabinetWClass") == 0 || _wcsicmp(cls, L"ExploreWClass") == 0) {
                out->explorerFolderPids.insert(pid);
                return TRUE;
            }
            if (_wcsicmp(cls, L"ApplicationFrameWindow") == 0) {
                struct ChildCtx { DWORD hostPid; DWORD realPid; } ctx{pid, 0};
                EnumChildWindows(hwnd, [](HWND child, LPARAM clp) noexcept -> BOOL {
                    try {
                        auto* c = reinterpret_cast<ChildCtx*>(clp);
                        DWORD cp = 0;
                        GetWindowThreadProcessId(child, &cp);
                        if (cp && cp != c->hostPid) { c->realPid = cp; return FALSE; }
                    } catch (...) {
                    }
                    return TRUE;
                }, LPARAM(&ctx));
                if (ctx.realPid) out->appPids.insert(ctx.realPid);
                else out->appPids.insert(pid);
                return TRUE;
            }
            out->appPids.insert(pid);
        } catch (...) {
        }
        return TRUE;
    }, LPARAM(&info));
    return info;
}

struct ProcProbeCacheEntry {
    uint64_t createTime = 0;
    wstring exePath;
    bool isCritical = true;
    bool isPpl = true;
    bool probeOk = false;
};

void probeProcessStaticInfo(DWORD pid, uint64_t createTime, ProcProbeCacheEntry& out) {
    out = {};
    out.createTime = createTime;
    out.isCritical = true;
    out.isPpl = true;
    out.probeOk = false;
    if (!pid || pid == 4) return;
    ScopedHandle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!h.valid()) return;
    wchar_t buf[1024]{};
    DWORD len = _countof(buf);
    bool pathOk = QueryFullProcessImageNameW(h.get(), 0, buf, &len) != FALSE && len > 0;
    if (pathOk) out.exePath.assign(buf, len);
    bool critPplOk = queryIsCriticalOrPpl(h.get(), out.isCritical, out.isPpl);
    out.probeOk = pathOk && critPplOk;
}

std::unordered_set<DWORD> collectSelfTreePids(const vector<ProcItem>& items) {
    std::unordered_set<DWORD> self;
    self.insert(GetCurrentProcessId());
    bool added = true;
    while (added) {
        added = false;
        for (const auto& it : items) {
            if (it.pid && self.count(it.parentPid) && self.insert(it.pid).second) {
                added = true;
            }
        }
    }
    return self;
}

// H03：完整区分 Process32NextW 正常结束（ERROR_NO_MORE_FILES）与中途异常中止，无法确认完整枚举一律拒绝！
bool isSelfOrDescendantLive(DWORD targetPid, bool& outQueryOk) {
    outQueryOk = false;
    const DWORD myPid = GetCurrentProcessId();
    if (targetPid == myPid) { outQueryOk = true; return true; }
    ScopedHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap.valid()) return true;
    std::unordered_map<DWORD, DWORD> parentOf;
    parentOf.reserve(512);
    PROCESSENTRY32W pe{sizeof(pe)};
    SetLastError(ERROR_SUCCESS);
    if (!Process32FirstW(snap.get(), &pe)) return true;
    while (true) {
        if (pe.th32ProcessID) parentOf[pe.th32ProcessID] = pe.th32ParentProcessID;
        SetLastError(ERROR_SUCCESS);
        if (!Process32NextW(snap.get(), &pe)) {
            if (GetLastError() != ERROR_NO_MORE_FILES) return true; // 中途枚举出错，保持 outQueryOk=false 拒绝操作！
            break;
        }
    }
    outQueryOk = true;

    std::unordered_set<DWORD> visited;
    DWORD cur = targetPid;
    for (int depth = 0; depth < 128 && cur != 0; depth++) {
        if (cur == myPid) return true;
        if (!visited.insert(cur).second) break;
        auto it = parentOf.find(cur);
        if (it == parentOf.end() || it->second == cur) break;
        cur = it->second;
    }
    return false;
}

wstring computeGroupKey(DWORD sessionId, const wstring& imgLower, const wstring& pathLower) {
    if (isKernelVirtualName(imgLower)) return fmt(L"s%lu:kern:%s", sessionId, imgLower.c_str());
    if (!pathLower.empty()) return fmt(L"s%lu:path:%s", sessionId, pathLower.c_str());
    return fmt(L"s%lu:img:%s", sessionId, imgLower.c_str());
}

int compareWStrCI(const wstring& a, const wstring& b) {
    int r = _wcsicmp(a.c_str(), b.c_str());
    return r != 0 ? r : a.compare(b);
}

int64_t quantizeSortKey(ProcSortCol col, double cpu, double mem, double disk, double net, double gpu, double vram) {
    auto q = [](double v, double scale) -> int64_t {
        if (!good(v)) return -1;
        double scaled = std::clamp(v * scale, 0.0, 4.0e15);
        return int64_t(llround(scaled));
    };
    switch (col) {
        case ProcSortCol::Cpu: return q(cpu, 100000.0);
        case ProcSortCol::Mem: return q(mem, 1000.0);
        case ProcSortCol::Disk: return q(disk, 10.0);
        case ProcSortCol::Net: return q(net, 10.0);
        case ProcSortCol::Gpu: return q(gpu, 100000.0);
        case ProcSortCol::GpuVram: return q(vram, 1000.0);
        default: return 0;
    }
}

bool queryTokenUserSid(HANDLE hTok, vector<BYTE>& outBuf, PSID& outSid) {
    outBuf.clear();
    outSid = nullptr;
    DWORD need = 0;
    GetTokenInformation(hTok, TokenUser, nullptr, 0, &need);
    if (need < sizeof(TOKEN_USER) || need > 64 * 1024) return false;
    outBuf.resize(need);
    if (!GetTokenInformation(hTok, TokenUser, outBuf.data(), need, &need)) return false;
    auto* tu = reinterpret_cast<TOKEN_USER*>(outBuf.data());
    if (!tu->User.Sid || !IsValidSid(tu->User.Sid)) return false;
    outSid = tu->User.Sid;
    return true;
}

bool queryTokenIsElevated(HANDLE hTok, bool& outElev) {
    outElev = false;
    TOKEN_ELEVATION te{};
    DWORD ret = 0;
    if (!GetTokenInformation(hTok, TokenElevation, &te, sizeof(te), &ret)) return false;
    outElev = (te.TokenIsElevated != 0);
    return true;
}

bool queryTokenSessionId(HANDLE hTok, DWORD& outSess) {
    outSess = 0xFFFFFFFFu;
    DWORD ret = 0;
    return GetTokenInformation(hTok, TokenSessionId, &outSess, sizeof(outSess), &ret) != FALSE;
}

// H05：在全部权限分支下同等核验目标 Shell 与恢复令牌的「用户 SID + 会话 ID + 提权状态」三一致！
bool verifyShellMatchesTokenIdentity(DWORD shellPid, HANDLE refTok, DWORD curSess, bool expectShellElevated) {
    if (!shellPid || !refTok) return false;
    DWORD shSess = 0xFFFFFFFFu, refSess = 0xFFFFFFFFu;
    if (!ProcessIdToSessionId(shellPid, &shSess) || shSess != curSess) return false;
    if (!queryTokenSessionId(refTok, refSess) || refSess != curSess) return false;
    ScopedHandle hShell(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid));
    if (!hShell.valid()) return false;
    ScopedHandle shTok;
    if (!OpenProcessToken(hShell.get(), TOKEN_QUERY, shTok.put())) return false;

    bool shElev = false;
    if (!queryTokenIsElevated(shTok.get(), shElev) || shElev != expectShellElevated) return false;

    vector<BYTE> refBuf, shBuf;
    PSID refSid = nullptr, shSid = nullptr;
    if (!queryTokenUserSid(refTok, refBuf, refSid) || !queryTokenUserSid(shTok.get(), shBuf, shSid)) return false;
    return EqualSid(refSid, shSid) != FALSE;
}

// H04-B：独立持久化保存已核实通过的安全恢复上下文（含目标会话/用户 SID/权限期望，供新 Shell 身份复验与独立重试恢复）
struct PendingShellRecoveryContext {
    std::mutex mtx;
    bool active = false;
    bool syntheticForTest = false;
    DWORD prevShellPid = 0;
    DWORD sessionId = 0;
    bool expectShellElevated = false;
    vector<BYTE> expectedSidBytes;
    ShellRecoveryDecision decision = ShellRecoveryDecision::AbortBeforeTerminate;
    ScopedHandle heldNonElevToken;
};
PendingShellRecoveryContext gShellRecovery;

bool isVerifiedNewShellReady(DWORD prevShellPid, DWORD expectedSessionId, const vector<BYTE>& expectedSidBytes, bool expectShellElevated) {
    // P0-E：空 SID、截断或无效预期 SID 一律拒放，绝不跳过用户身份复验！
    if (!isSafeValidSidBuffer(expectedSidBytes)) return false;
    HWND nw = GetShellWindow();
    if (!nw) return false;
    DWORD npid = 0;
    GetWindowThreadProcessId(nw, &npid);
    if (npid == 0 || npid == prevShellPid) return false;
    DWORD nsess = 0xFFFFFFFFu;
    if (!ProcessIdToSessionId(npid, &nsess)) return false;
    ScopedHandle hNew(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, npid));
    if (!hNew.valid()) return false;
    ScopedHandle nTok;
    if (!OpenProcessToken(hNew.get(), TOKEN_QUERY, nTok.put())) return false;
    bool nElev = false;
    if (!queryTokenIsElevated(nTok.get(), nElev)) return false;
    vector<BYTE> curBuf;
    PSID curSid = nullptr;
    if (!queryTokenUserSid(nTok.get(), curBuf, curSid) || !curSid || !IsValidSid(curSid)) return false;
    DWORD curLen = GetLengthSid(curSid);
    vector<BYTE> actualSidBytes(reinterpret_cast<const BYTE*>(curSid),
                                reinterpret_cast<const BYTE*>(curSid) + curLen);
    return verifyNewShellIdentityMatch(
        prevShellPid, npid, expectedSessionId, nsess,
        expectShellElevated, nElev, expectedSidBytes, actualSidBytes);
}

ShellRecoveryDecision prepareExplorerRecovery(
    DWORD shellPid,
    DWORD targetPid,
    DWORD curSess,
    ScopedHandle& outHeldPrimaryNonElevToken,
    vector<BYTE>& outExpectedSidBytes,
    bool& outExpectShellElevated,
    wstring* reasonOut) {
    outHeldPrimaryNonElevToken.reset();
    outExpectedSidBytes.clear();
    outExpectShellElevated = false;

    ScopedHandle selfTok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, selfTok.put())) {
        if (reasonOut) *reasonOut = L"无法查询当前进程令牌，已中止重启";
        return ShellRecoveryDecision::AbortBeforeTerminate;
    }

    ExplorerRecoveryPrepOps ops{};
    ops.queryPriv = []() { return queryPrivilegeState(); };
    ops.queryElevType = [&](TOKEN_ELEVATION_TYPE& et) {
        DWORD ret = 0;
        return GetTokenInformation(selfTok.get(), TokenElevationType, &et, sizeof(et), &ret) != FALSE;
    };
    ops.verifySelfMatchesShell = [&](DWORD spid, bool expectElev) {
        bool ok = verifyShellMatchesTokenIdentity(spid, selfTok.get(), curSess, expectElev);
        if (ok) outExpectShellElevated = expectElev;
        return ok;
    };
    ops.acquireLinkedNonElevToken = [&](uintptr_t& outLinked) {
        TOKEN_LINKED_TOKEN lt{};
        DWORD ret = 0;
        if (!GetTokenInformation(selfTok.get(), TokenLinkedToken, &lt, sizeof(lt), &ret) || !lt.LinkedToken) return false;
        bool linkedElev = true;
        if (!queryTokenIsElevated(lt.LinkedToken, linkedElev) || linkedElev) {
            CloseHandle(lt.LinkedToken);
            return false;
        }
        outLinked = reinterpret_cast<uintptr_t>(lt.LinkedToken);
        return true;
    };
    ops.duplicateToPrimary = [&](uintptr_t linked, uintptr_t& outDup) {
        HANDLE dup = nullptr;
        if (!DuplicateTokenEx(reinterpret_cast<HANDLE>(linked), MAXIMUM_ALLOWED, nullptr,
                              SecurityImpersonation, TokenPrimary, &dup) || !dup) return false;
        outDup = reinterpret_cast<uintptr_t>(dup);
        return true;
    };
    ops.verifyTokenMatchesShell = [&](DWORD spid, uintptr_t primTok) {
        bool ok = verifyShellMatchesTokenIdentity(spid, reinterpret_cast<HANDLE>(primTok), curSess, false);
        if (ok) outExpectShellElevated = false;
        return ok;
    };
    ops.extractTargetSid = [&](uintptr_t refTok, vector<BYTE>& outSid) {
        HANDLE hRef = refTok ? reinterpret_cast<HANDLE>(refTok) : selfTok.get();
        vector<BYTE> sidBuf;
        PSID sidPtr = nullptr;
        if (!queryTokenUserSid(hRef, sidBuf, sidPtr) || !sidPtr || !IsValidSid(sidPtr)) return false;
        DWORD sidLen = GetLengthSid(sidPtr);
        outSid.assign(reinterpret_cast<const BYTE*>(sidPtr),
                      reinterpret_cast<const BYTE*>(sidPtr) + sidLen);
        return !outSid.empty();
    };
    ops.releaseToken = [](uintptr_t tok) {
        if (tok) CloseHandle(reinterpret_cast<HANDLE>(tok));
    };

    uintptr_t heldRaw = 0;
    ShellRecoveryDecision dec = prepareExplorerRecoveryWithOps(
        shellPid, targetPid, ops, heldRaw, &outExpectedSidBytes, reasonOut);
    if (heldRaw) outHeldPrimaryNonElevToken.reset(reinterpret_cast<HANDLE>(heldRaw));
    if (dec == ShellRecoveryDecision::AbortBeforeTerminate) {
        outHeldPrimaryNonElevToken.reset();
        outExpectedSidBytes.clear();
    }
    return dec;
}

bool launchExplorerWithDecision(ShellRecoveryDecision dec, HANDLE heldNonElevToken, wstring* reasonOut) {
    wchar_t winDir[MAX_PATH]{};
    UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    wstring exe = (n ? wstring(winDir, n) : wstring(L"C:\\Windows")) + L"\\explorer.exe";

    if (dec == ShellRecoveryDecision::WaitAndRecoverWithHeldToken) {
        if (!heldNonElevToken || heldNonElevToken == INVALID_HANDLE_VALUE) {
            if (reasonOut) *reasonOut = L"降权恢复令牌无效，已禁止高权限回退";
            return false;
        }
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessWithTokenW(heldNonElevToken, LOGON_WITH_PROFILE, exe.c_str(), nullptr,
                                     0, nullptr, nullptr, &si, &pi)) {
            if (reasonOut) *reasonOut = L"降权拉起资源管理器失败，已禁止高权限回退";
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    if (dec == ShellRecoveryDecision::WaitAndRecoverDirect) {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            if (reasonOut) *reasonOut = L"拉起资源管理器进程失败";
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    if (reasonOut) *reasonOut = L"无安全恢复方案，已取消拉起";
    return false;
}

} // namespace
#ifdef SCOPE_VERIFY
MetaCacheChecks verifyProcMetaCache(const wstring& scratch) {
    return ProcMetaCache::verifyCache(scratch);
}
#endif

bool evaluateProtectionLevelResult(bool querySucceeded, DWORD protectionLevel, bool& outPpl) {
    if (!querySucceeded) {
        outPpl = true;
        return false;
    }
    outPpl = (protectionLevel != PROTECTION_LEVEL_NONE);
    return true;
}

// M11：零提前容差，事件发生时间严格不得早于进程/线程创建时间！
bool isEtwEventTimestampValidForProcess(uint64_t procCreateTime100ns, uint64_t eventTime100ns) {
    if (procCreateTime100ns == 0 || eventTime100ns == 0) return false;
    return eventTime100ns >= procCreateTime100ns;
}

// H05：全部恢复分支均要求 shellUserAndElevVerified == true
ShellRecoveryDecision decideExplorerRecoveryPlan(
    PrivState privState,
    bool hasValidShellPid,
    bool shellPidMatchesTarget,
    bool shellUserAndElevVerified,
    bool hasHeldLinkedToken,
    bool defaultElevMatchesShell) {
    if (!hasValidShellPid || !shellPidMatchesTarget || !shellUserAndElevVerified) {
        return ShellRecoveryDecision::AbortBeforeTerminate;
    }
    if (privState == PrivState::Unknown) return ShellRecoveryDecision::AbortBeforeTerminate;
    if (privState == PrivState::Standard) return ShellRecoveryDecision::WaitAndRecoverDirect;
    if (hasHeldLinkedToken) return ShellRecoveryDecision::WaitAndRecoverWithHeldToken;
    if (defaultElevMatchesShell) return ShellRecoveryDecision::WaitAndRecoverDirect;
    return ShellRecoveryDecision::AbortBeforeTerminate;
}

// H05/P0-E：新 Shell 身份三一致复验核心（空 SID / 非法 SID / 异 SID 均严拒，绝不跳过比对！）
bool verifyNewShellIdentityMatch(
    DWORD prevShellPid,
    DWORD newShellPid,
    DWORD expectedSessionId,
    DWORD actualSessionId,
    bool expectedElevated,
    bool actualElevated,
    const vector<BYTE>& expectedSidBytes,
    const vector<BYTE>& actualSidBytes) {
    if (newShellPid == 0 || newShellPid == prevShellPid) return false;
    if (actualSessionId != expectedSessionId) return false;
    if (actualElevated != expectedElevated) return false;
    if (!isSafeValidSidBuffer(expectedSidBytes) || !isSafeValidSidBuffer(actualSidBytes)) return false;
    PSID expSid = const_cast<BYTE*>(expectedSidBytes.data());
    PSID actSid = const_cast<BYTE*>(actualSidBytes.data());
    return EqualSid(expSid, actSid) != FALSE;
}

// H05/P0-E：可注入令牌准备与释放生命周期的恢复前置检查（强制保存有效目标用户 SID，失败立即释放并中止！）
ShellRecoveryDecision prepareExplorerRecoveryWithOps(
    DWORD shellPid,
    DWORD targetPid,
    const ExplorerRecoveryPrepOps& ops,
    uintptr_t& outHeldPrimaryTok,
    vector<BYTE>* outExpectedSidBytes,
    wstring* reasonOut) {
    outHeldPrimaryTok = 0;
    if (outExpectedSidBytes) outExpectedSidBytes->clear();
    PrivState priv = ops.queryPriv ? ops.queryPriv() : PrivState::Unknown;
    const bool hasValidShell = (shellPid != 0);
    const bool matchesTarget = hasValidShell && (shellPid == targetPid);

    if (priv == PrivState::Unknown || !hasValidShell || !matchesTarget) {
        if (reasonOut) *reasonOut = L"无法确认当前桌面外壳或权限状态，已中止重启";
        return ShellRecoveryDecision::AbortBeforeTerminate;
    }

    ShellRecoveryDecision dec = ShellRecoveryDecision::AbortBeforeTerminate;

    if (priv == PrivState::Standard) {
        bool stdVerified = ops.verifySelfMatchesShell && ops.verifySelfMatchesShell(shellPid, false);
        dec = decideExplorerRecoveryPlan(priv, hasValidShell, matchesTarget, stdVerified, false, false);
    } else {
        TOKEN_ELEVATION_TYPE et = TokenElevationTypeDefault;
        if (!ops.queryElevType || !ops.queryElevType(et)) {
            if (reasonOut) *reasonOut = L"无法读取 UAC 令牌类型，已中止重启";
            return ShellRecoveryDecision::AbortBeforeTerminate;
        }

        bool hasHeldLinked = false;
        bool defaultMatchesShell = false;
        bool identityVerified = false;

        if (et == TokenElevationTypeFull) {
            uintptr_t linked = 0;
            if (ops.acquireLinkedNonElevToken && ops.acquireLinkedNonElevToken(linked) && linked != 0) {
                uintptr_t dup = 0;
                bool dupOk = ops.duplicateToPrimary && ops.duplicateToPrimary(linked, dup) && dup != 0;
                if (ops.releaseToken) ops.releaseToken(linked);
                if (dupOk) {
                    if (ops.verifyTokenMatchesShell && ops.verifyTokenMatchesShell(shellPid, dup)) {
                        outHeldPrimaryTok = dup;
                        hasHeldLinked = true;
                        identityVerified = true;
                    } else {
                        if (ops.releaseToken) ops.releaseToken(dup);
                    }
                }
            }
        } else if (et == TokenElevationTypeDefault) {
            defaultMatchesShell = ops.verifySelfMatchesShell && ops.verifySelfMatchesShell(shellPid, true);
            identityVerified = defaultMatchesShell;
        }

        dec = decideExplorerRecoveryPlan(
            priv, hasValidShell, matchesTarget, identityVerified, hasHeldLinked, defaultMatchesShell);
    }

    // P0-E：必须在此阶段提取并验证有效目标 SID，提取失败或 SID 为空一律释放已持令牌并返回 AbortBeforeTerminate！
    if (dec != ShellRecoveryDecision::AbortBeforeTerminate) {
        vector<BYTE> sidTmp;
        bool sidOk = ops.extractTargetSid && ops.extractTargetSid(outHeldPrimaryTok, sidTmp) &&
                     isSafeValidSidBuffer(sidTmp);
        if (!sidOk) {
            if (outHeldPrimaryTok && ops.releaseToken) {
                ops.releaseToken(outHeldPrimaryTok);
                outHeldPrimaryTok = 0;
            }
            if (outExpectedSidBytes) outExpectedSidBytes->clear();
            if (reasonOut) *reasonOut = L"无法保存目标桌面用户的有效 SID 供恢复校验，已禁止终止桌面外壳";
            return ShellRecoveryDecision::AbortBeforeTerminate;
        }
        if (outExpectedSidBytes) *outExpectedSidBytes = std::move(sidTmp);
    }

    if (dec == ShellRecoveryDecision::AbortBeforeTerminate) {
        if (outHeldPrimaryTok && ops.releaseToken) {
            ops.releaseToken(outHeldPrimaryTok);
            outHeldPrimaryTok = 0;
        }
        if (reasonOut && reasonOut->empty()) {
            *reasonOut = L"无法安全获取与原桌面用户、会话及权限一致的恢复令牌，已禁止终止桌面外壳";
        }
    }
    return dec;
}

// H04/H05：可注入测试的 Explorer 重启与恢复完整状态机
ExplorerRestartFlowResult runExplorerRestartFlow(
    ShellRecoveryDecision plan,
    const ExplorerRestartFlowOps& ops) {
    ExplorerRestartFlowResult res{};
    if (plan == ShellRecoveryDecision::AbortBeforeTerminate) {
        res.reason = L"前置安全条件未满足，已拒绝终止旧桌面外壳";
        return res;
    }
    if (!ops.terminateOld || !ops.terminateOld()) {
        res.reason = L"结束旧资源管理器进程失败";
        return res;
    }
    res.terminatedOld = true;

    // 1. 等待旧进程退出（即使超时也继续履行受控恢复责任！）
    bool oldExited = ops.waitOldExit ? ops.waitOldExit(3000) : true;

    // 2. 先等 Winlogon 自动恢复（最多 15 * 100ms）
    for (int i = 0; i < 15; i++) {
        if (ops.sleepMs) ops.sleepMs(100);
        if (!oldExited && ops.waitOldExit && ops.waitOldExit(0)) oldExited = true;
        if (ops.isNewShellReady && ops.isNewShellReady()) {
            res.recovered = true;
            return res;
        }
    }
    if (!oldExited && ops.waitOldExit && ops.waitOldExit(2000)) oldExited = true;
    if (ops.isNewShellReady && ops.isNewShellReady()) {
        res.recovered = true;
        return res;
    }

    // 3. 系统未自动恢复：区分「拉起 API 失败（重试最多 2 次）」与「拉起成功等待桌面就绪」
    wstring lastLaunchErr;
    for (int attempt = 0; attempt < 2; attempt++) {
        res.launchAttempts++;
        wstring err;
        bool launched = ops.launchShell && ops.launchShell(&err);
        if (!launched) {
            lastLaunchErr = err;
            if (attempt == 0 && ops.sleepMs) ops.sleepMs(250);
            continue;
        }
        res.launchCallSucceeded = true;
        for (int i = 0; i < 25; i++) {
            if (ops.sleepMs) ops.sleepMs(100);
            if (ops.isNewShellReady && ops.isNewShellReady()) {
                res.recovered = true;
                return res;
            }
        }
    }
    if (res.launchCallSucceeded) {
        res.reason = oldExited
            ? L"资源管理器已重新启动，但桌面外壳尚未就绪，可点击「恢复桌面外壳」重试"
            : L"旧资源管理器退出缓慢且桌面外壳尚未就绪，可点击「恢复桌面外壳」重试";
    } else {
        res.reason = !lastLaunchErr.empty()
            ? (lastLaunchErr + L"，可点击「恢复桌面外壳」重试")
            : L"安全拉起资源管理器失败，可点击「恢复桌面外壳」重试";
    }
    return res;
}

// L04/M10：整块严格校验 Perflib Local memory used（含 cur == end 完整消费核验！）
bool parsePerflibVramMultiBlock(
    const BYTE* base,
    DWORD retSize,
    const std::unordered_set<uint64_t>& discreteLuids,
    std::unordered_map<DWORD, double>& outPidVramMB) {
    outPidVramMB.clear();
    if (discreteLuids.empty()) return false;
    const PERF_MULTI_INSTANCES* m = nullptr;
    const BYTE* end = nullptr;
    if (!validatePerflibMultiBlock(base, retSize, m, end)) return false;

    std::unordered_map<DWORD, double> tmp;
    const BYTE* cur = reinterpret_cast<const BYTE*>(m + 1);
    for (ULONG j = 0; j < m->dwInstances; j++) {
        if (size_t(end - cur) < sizeof(PERF_INSTANCE_HEADER)) return false;
        const auto* inst = reinterpret_cast<const PERF_INSTANCE_HEADER*>(cur);
        if (inst->Size < sizeof(*inst) + sizeof(wchar_t) || (inst->Size % 8u) != 0 || inst->Size > size_t(end - cur)) {
            return false;
        }
        const wchar_t* label = reinterpret_cast<const wchar_t*>(inst + 1);
        size_t maxChars = (inst->Size - sizeof(*inst)) / sizeof(wchar_t);
        size_t chars = wcsnlen(label, maxChars);
        if (chars >= maxChars) return false;
        cur += inst->Size;

        if (size_t(end - cur) < sizeof(PERF_COUNTER_DATA)) return false;
        const auto* val = reinterpret_cast<const PERF_COUNTER_DATA*>(cur);
        if (val->dwSize > size_t(end - cur) || val->dwSize < sizeof(*val) + 8 ||
            (val->dwSize % 8u) != 0 || val->dwDataSize != 8) {
            return false;
        }
        cur += val->dwSize;

        if (chars < 28 || wcsncmp(label, L"pid_", 4) != 0) continue;
        size_t pos = 4;
        uint32_t pid = 0;
        if (!parseDecU32(label, chars, pos, pid) || !pid) continue;
        if (pos + 6 >= chars || wcsncmp(label + pos, L"_luid_", 6) != 0) continue;
        pos += 6;
        uint32_t hi = 0, lo = 0;
        if (!parseHex32(label, chars, pos, hi) || pos >= chars || label[pos++] != L'_' || !parseHex32(label, chars, pos, lo)) continue;
        uint64_t lk = (uint64_t(hi) << 32) | lo;
        if (discreteLuids.count(lk) == 0) continue;
        uint64_t bytesVal = 0;
        memcpy(&bytesVal, val + 1, 8);
        tmp[pid] += double(bytesVal) / MiB;
    }
    // L04：强制核验全部实例恰好消费到声明块末尾，剩余尾字节一律整块拒绝！
    if (cur != end) return false;
    outPidVramMB.swap(tmp);
    return true;
}

// L04：GPU 引擎多实例块结构与 cur == end 完整性核验（供单测直接验证）
bool validatePerflibEngineMultiBlock(const BYTE* base, DWORD retSize) {
    const PERF_MULTI_INSTANCES* m = nullptr;
    const BYTE* end = nullptr;
    if (!validatePerflibMultiBlock(base, retSize, m, end)) return false;
    const BYTE* cur = reinterpret_cast<const BYTE*>(m + 1);
    for (ULONG j = 0; j < m->dwInstances; j++) {
        if (size_t(end - cur) < sizeof(PERF_INSTANCE_HEADER)) return false;
        const auto* inst = reinterpret_cast<const PERF_INSTANCE_HEADER*>(cur);
        if (inst->Size < sizeof(*inst) + sizeof(wchar_t) || (inst->Size % 8u) != 0 || inst->Size > size_t(end - cur))
            return false;
        const wchar_t* label = reinterpret_cast<const wchar_t*>(inst + 1);
        size_t maxChars = (inst->Size - sizeof(*inst)) / sizeof(wchar_t);
        if (wcsnlen(label, maxChars) >= maxChars) return false;
        cur += inst->Size;

        if (size_t(end - cur) < sizeof(PERF_COUNTER_DATA)) return false;
        const auto* val = reinterpret_cast<const PERF_COUNTER_DATA*>(cur);
        if (val->dwSize > size_t(end - cur) || val->dwSize < sizeof(*val) + 8 ||
            (val->dwSize % 8u) != 0 || val->dwDataSize != 8)
            return false;
        cur += val->dwSize;
    }
    return cur == end;
}

ProcCategory classifyProcess(
    const wstring& imageLower,
    const wstring& pathLower,
    const wstring& winDirLower,
    bool hasVisibleWindow,
    bool isKernelVirtual,
    bool isExplorerWithFolder) {
    if (isKernelVirtual) return ProcCategory::Windows;
    if (imageLower == L"explorer.exe") {
        return isExplorerWithFolder ? ProcCategory::App : ProcCategory::Windows;
    }
    if (hasVisibleWindow) return ProcCategory::App;
    if (isKnownWindowsComponentName(imageLower)) return ProcCategory::Windows;
    if (!pathLower.empty() && !winDirLower.empty()) {
        if (pathLower.rfind(winDirLower + L"system32\\", 0) == 0 ||
            pathLower.rfind(winDirLower + L"syswow64\\", 0) == 0 ||
            pathLower.rfind(winDirLower + L"winsxs\\", 0) == 0 ||
            pathLower.rfind(winDirLower + L"systemapps\\", 0) == 0 ||
            pathLower == winDirLower + L"explorer.exe") {
            return ProcCategory::Windows;
        }
    }
    return ProcCategory::Background;
}

bool verifyProcessIdentity(HANDLE hProcess, const ProcTarget& target, DWORD curSession) {
    if (!hProcess || hProcess == INVALID_HANDLE_VALUE || !target.pid || target.pid == 4) return false;
    if (curSession == 0xFFFFFFFFu) return false;
    if (target.pid == GetCurrentProcessId()) return false;
    if (target.sessionId != curSession) return false;

    bool treeOk = false;
    if (isSelfOrDescendantLive(target.pid, treeOk) || !treeOk) return false;

    DWORD realSession = 0xFFFFFFFFu;
    if (!ProcessIdToSessionId(target.pid, &realSession) || realSession != curSession) return false;

    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    if (!GetProcessTimes(hProcess, &ftCreate, &ftExit, &ftKernel, &ftUser)) return false;
    uint64_t actualCreate = (uint64_t(ftCreate.dwHighDateTime) << 32) | ftCreate.dwLowDateTime;
    if (target.createTime == 0 || actualCreate != target.createTime) return false;

    wchar_t path[1024]{};
    DWORD len = _countof(path);
    if (!QueryFullProcessImageNameW(hProcess, 0, path, &len) || len == 0) return false;
    wstring pstr(path, len);
    size_t sl = pstr.find_last_of(L"\\/");
    wstring actualImg = toLowerW(sl == wstring::npos ? pstr : pstr.substr(sl + 1));
    if (!target.imageLower.empty() && actualImg != target.imageLower) return false;
    if (isHardProtectedName(actualImg)) return false;

    bool isCrit = true, isPpl = true;
    if (!queryIsCriticalOrPpl(hProcess, isCrit, isPpl) || isCrit || isPpl) return false;

    return true;
}

vector<ProcFlatRow> buildProcDisplayRows(
    const ProcSnapshot& snap,
    ProcSortCol sortCol,
    bool sortAsc,
    const std::unordered_set<wstring>& expandedGroups,
    const std::unordered_map<wstring, vector<ProcTarget>>* frozenGroupTargets) {
    vector<ProcFlatRow> rows;
    if (snap.groups.empty()) return rows;
    rows.reserve(snap.groups.size() + 32);

    auto cmpGroup = [&](int ia, int ib) -> bool {
        const auto& a = snap.groups[ia];
        const auto& b = snap.groups[ib];
        if (sortCol == ProcSortCol::Name) {
            int d = compareWStrCI(a.name, b.name);
            if (d != 0) return sortAsc ? (d < 0) : (d > 0);
            return a.key < b.key;
        }
        if (sortCol == ProcSortCol::GpuEngine) {
            bool ae = a.gpuEngine.empty(), be = b.gpuEngine.empty();
            if (ae != be) return !ae;
            int d = compareWStrCI(a.gpuEngine, b.gpuEngine);
            if (d != 0) return sortAsc ? (d < 0) : (d > 0);
            int64_t ga = quantizeSortKey(ProcSortCol::Gpu, a.cpuPct, a.memMB, a.diskBps, a.netBps, a.gpuPct, a.vramMB);
            int64_t gb = quantizeSortKey(ProcSortCol::Gpu, b.cpuPct, b.memMB, b.diskBps, b.netBps, b.gpuPct, b.vramMB);
            if (ga != gb) return ga > gb;
            int nd = compareWStrCI(a.name, b.name);
            return nd != 0 ? (nd < 0) : (a.key < b.key);
        }
        int64_t va = quantizeSortKey(sortCol, a.cpuPct, a.memMB, a.diskBps, a.netBps, a.gpuPct, a.vramMB);
        int64_t vb = quantizeSortKey(sortCol, b.cpuPct, b.memMB, b.diskBps, b.netBps, b.gpuPct, b.vramMB);
        if (va != vb) return sortAsc ? (va < vb) : (va > vb);
        int nd = compareWStrCI(a.name, b.name);
        return nd != 0 ? (nd < 0) : (a.key < b.key);
    };

    auto appendGroup = [&](int gi) {
        const auto& g = snap.groups[gi];
        const bool multi = g.children.size() > 1;
        const bool exp = multi && expandedGroups.count(g.key) > 0;
        ProcFlatRow r{};
        r.kind = ProcFlatRow::Kind::Group;
        r.category = g.category;
        r.selectKey = L"G:" + g.key;
        r.groupKey = g.key;
        r.name = g.name;
        r.exePath = g.exePath;
        r.sessionId = g.sessionId;
        r.pid = g.children.empty() ? 0 : g.children[0].pid;
        r.createTime = g.children.empty() ? 0 : g.children[0].createTime;
        r.childCount = int(g.children.size());
        r.expanded = exp;
        r.isExplorer = g.isExplorer;
        r.isShellExplorer = g.isShellExplorer;
        r.isProtected = g.isProtected;
        r.isCriticalWarn = g.isCriticalWarn;
        r.isSelf = g.isSelf;
        r.cpuPct = g.cpuPct;
        r.memMB = g.memMB;
        r.diskBps = g.diskBps;
        r.netBps = g.netBps;
        r.gpuPct = g.gpuPct;
        r.vramMB = g.vramMB;
        r.gpuEngine = g.gpuEngine;
        r.icon = g.icon;
        r.hasIcon = g.hasIcon;

        const vector<ProcTarget>* lockedList = nullptr;
        if (frozenGroupTargets) {
            auto flIt = frozenGroupTargets->find(g.key);
            if (flIt != frozenGroupTargets->end()) lockedList = &flIt->second;
        }
        r.targets.reserve(g.children.size());
        for (const auto& ch : g.children) {
            if (ch.isShellExplorer) {
                r.pid = ch.pid;
                r.createTime = ch.createTime;
            }
            if (lockedList) {
                bool inLocked = false;
                for (const auto& lt : *lockedList) {
                    if (lt.pid == ch.pid && lt.createTime == ch.createTime) { inLocked = true; break; }
                }
                if (!inLocked) continue;
            }
            r.targets.push_back(ch.toTarget());
        }
        if (lockedList && r.targets.empty()) {
            r.stale = true;
        }
        rows.push_back(std::move(r));

        if (exp) {
            vector<int> cOrder(g.children.size());
            for (size_t i = 0; i < cOrder.size(); i++) cOrder[i] = int(i);
            std::stable_sort(cOrder.begin(), cOrder.end(), [&](int ca, int cb) {
                const auto& a = g.children[ca];
                const auto& b = g.children[cb];
                if (sortCol == ProcSortCol::Name) {
                    int d = compareWStrCI(a.displayName, b.displayName);
                    if (d != 0) return sortAsc ? (d < 0) : (d > 0);
                    return a.pid != b.pid ? (a.pid < b.pid) : (a.createTime < b.createTime);
                }
                if (sortCol == ProcSortCol::GpuEngine) {
                    bool ae = a.gpuEngine.empty(), be = b.gpuEngine.empty();
                    if (ae != be) return !ae;
                    int d = compareWStrCI(a.gpuEngine, b.gpuEngine);
                    if (d != 0) return sortAsc ? (d < 0) : (d > 0);
                    return a.pid != b.pid ? (a.pid < b.pid) : (a.createTime < b.createTime);
                }
                int64_t va = quantizeSortKey(sortCol, a.cpuPct, a.memMB, a.diskBps, a.netBps, a.gpuPct, a.vramMB);
                int64_t vb = quantizeSortKey(sortCol, b.cpuPct, b.memMB, b.diskBps, b.netBps, b.gpuPct, b.vramMB);
                if (va != vb) return sortAsc ? (va < vb) : (va > vb);
                return a.pid != b.pid ? (a.pid < b.pid) : (a.createTime < b.createTime);
            });
            for (int ci : cOrder) {
                const auto& ch = g.children[ci];
                ProcFlatRow cr{};
                cr.kind = ProcFlatRow::Kind::Child;
                cr.category = g.category;
                cr.selectKey = fmt(L"P:%lu:%llu", ch.pid, ch.createTime);
                cr.groupKey = g.key;
                cr.name = ch.displayName + fmt(L"  (PID %lu)", ch.pid);
                cr.exePath = ch.exePath;
                cr.pid = ch.pid;
                cr.createTime = ch.createTime;
                cr.sessionId = ch.sessionId;
                cr.childCount = 1;
                cr.isExplorer = ch.isExplorer;
                cr.isShellExplorer = ch.isShellExplorer;
                cr.isProtected = ch.isProtected;
                cr.isCriticalWarn = ch.isCriticalWarn;
                cr.isSelf = ch.isSelf;
                cr.cpuPct = ch.cpuPct;
                cr.memMB = ch.memMB;
                cr.diskBps = ch.diskBps;
                cr.netBps = ch.netBps;
                cr.gpuPct = ch.gpuPct;
                cr.vramMB = ch.vramMB;
                cr.gpuEngine = ch.gpuEngine;
                cr.icon = ch.hasIcon ? ch.icon : g.icon;
                cr.hasIcon = ch.hasIcon || g.hasIcon;
                cr.targets.push_back(ch.toTarget());
                rows.push_back(std::move(cr));
            }
        }
    };

    if (sortCol == ProcSortCol::Name) {
        array<vector<int>, 3> buckets;
        for (int i = 0; i < int(snap.groups.size()); i++) {
            int cat = std::clamp(int(snap.groups[i].category), 0, 2);
            buckets[cat].push_back(i);
        }
        static constexpr const wchar_t* CatNames[] = {L"应用", L"后台进程", L"Windows 进程"};
        for (int c = 0; c < 3; c++) {
            if (buckets[c].empty()) continue;
            std::stable_sort(buckets[c].begin(), buckets[c].end(), cmpGroup);
            ProcFlatRow hdr{};
            hdr.kind = ProcFlatRow::Kind::Header;
            hdr.category = ProcCategory(c);
            hdr.headerCount = int(buckets[c].size());
            hdr.name = fmt(L"%s (%d)", CatNames[c], hdr.headerCount);
            rows.push_back(std::move(hdr));
            for (int gi : buckets[c]) appendGroup(gi);
        }
    } else {
        vector<int> all(snap.groups.size());
        for (size_t i = 0; i < all.size(); i++) all[i] = int(i);
        std::stable_sort(all.begin(), all.end(), cmpGroup);
        for (int gi : all) appendGroup(gi);
    }
    return rows;
}

void refreshFrozenProcRows(vector<ProcFlatRow>& rows, const ProcSnapshot& snap) {
    std::unordered_map<wstring, const ProcGroup*> gMap;
    struct PidCtKey {
        DWORD pid; uint64_t ct;
        bool operator==(const PidCtKey& o) const { return pid == o.pid && ct == o.ct; }
    };
    struct PidCtHash {
        size_t operator()(const PidCtKey& k) const noexcept {
            return std::hash<uint64_t>{}(k.ct) ^ (std::hash<DWORD>{}(k.pid) << 1);
        }
    };
    std::unordered_map<PidCtKey, const ProcItem*, PidCtHash> pMap;
    for (const auto& g : snap.groups) {
        gMap[g.key] = &g;
        for (const auto& ch : g.children) pMap[{ch.pid, ch.createTime}] = &ch;
    }
    for (auto& r : rows) {
        if (r.kind == ProcFlatRow::Kind::Header) continue;
        if (r.kind == ProcFlatRow::Kind::Group) {
            auto it = gMap.find(r.groupKey);
            if (it == gMap.end()) {
                r.stale = true;
                r.cpuPct = 0.0; r.diskBps = 0.0; r.gpuPct = 0.0;
                if (good(r.netBps)) r.netBps = 0.0;
                r.targets.clear();
            } else {
                const auto& g = *it->second;
                r.stale = false;
                r.cpuPct = g.cpuPct; r.memMB = g.memMB; r.diskBps = g.diskBps; r.netBps = g.netBps;
                r.gpuPct = g.gpuPct; r.vramMB = g.vramMB; r.gpuEngine = g.gpuEngine;
                if (!r.hasIcon && g.hasIcon) { r.icon = g.icon; r.hasIcon = true; }
                r.targets.erase(
                    std::remove_if(r.targets.begin(), r.targets.end(),
                                   [&](const ProcTarget& t) { return pMap.find({t.pid, t.createTime}) == pMap.end(); }),
                    r.targets.end());
                if (r.targets.empty()) r.stale = true;
            }
        } else if (r.kind == ProcFlatRow::Kind::Child) {
            auto it = pMap.find({r.pid, r.createTime});
            if (it == pMap.end()) {
                r.stale = true;
                r.cpuPct = 0.0; r.diskBps = 0.0; r.gpuPct = 0.0;
                if (good(r.netBps)) r.netBps = 0.0;
                r.targets.clear();
            } else {
                const auto& c = *it->second;
                r.stale = false;
                r.cpuPct = c.cpuPct; r.memMB = c.memMB; r.diskBps = c.diskBps; r.netBps = c.netBps;
                r.gpuPct = c.gpuPct; r.vramMB = c.vramMB; r.gpuEngine = c.gpuEngine;
                if (!r.hasIcon && c.hasIcon) { r.icon = c.icon; r.hasIcon = true; }
            }
        }
    }
}

// H04：独立尊重 selectionWasBatch，即使清理失效项后只剩 Shell 一行也绝不降级成单独重启 Shell！
ProcContextState evaluateProcContext(
    const vector<ProcFlatRow>& rows,
    const std::unordered_set<wstring>& selectedKeys,
    bool selectionWasBatch) {
    ProcContextState st{};
    if (selectedKeys.empty()) return st;

    const bool singleIntent = !selectionWasBatch && (selectedKeys.size() == 1);
    vector<const ProcFlatRow*> selRows;
    for (const auto& r : rows) {
        if (r.kind != ProcFlatRow::Kind::Header && !r.stale && selectedKeys.count(r.selectKey)) {
            selRows.push_back(&r);
        }
    }
    if (selRows.empty()) return st;

    std::unordered_set<wstring> seenToggle;
    int expandable = 0, collapsible = 0;
    for (const auto* r : selRows) {
        if (r->kind == ProcFlatRow::Kind::Group && r->childCount > 1) {
            if (r->expanded) ++collapsible;
            else ++expandable;
            if (seenToggle.insert(r->groupKey).second) st.toggleGroupKeys.push_back(r->groupKey);
        }
    }
    st.canExpand = expandable > 0;
    st.canCollapse = collapsible > 0;
    st.showCollapseLabel = (collapsible > 0 && expandable == 0);

    if (singleIntent && selRows.size() == 1 && selRows[0]->isShellExplorer) {
        for (const auto& t : selRows[0]->targets) {
            if (t.isShellExplorer && !t.isProtected && !t.isSelf) {
                st.isRestartExplorer = true;
                st.canEndTask = true;
                st.shellTarget = t;
                break;
            }
        }
    }
    if (!st.isRestartExplorer) {
        struct Key { DWORD pid; uint64_t ct; };
        vector<Key> seen;
        auto already = [&](DWORD pid, uint64_t ct) {
            for (const auto& k : seen) if (k.pid == pid && k.ct == ct) return true;
            return false;
        };
        for (const auto* r : selRows) {
            for (const auto& t : r->targets) {
                if (t.isShellExplorer) {
                    st.skippedShellInBatch = true;
                    continue;
                }
                if (!t.isProtected && !t.isSelf && t.pid != 0 && t.createTime != 0) {
                    if (!already(t.pid, t.createTime)) {
                        seen.push_back({t.pid, t.createTime});
                        st.targets.push_back(t);
                    }
                    if (t.isCriticalWarn) st.hasCriticalWarn = true;
                }
            }
        }
        st.canEndTask = !st.targets.empty();
    }

    if (singleIntent && selRows.size() == 1 && !selRows[0]->exePath.empty()) {
        st.canOpenLocation = true;
        st.openPath = selRows[0]->exePath;
    }
    return st;
}

// R01/M03/H08/P0-01：每轮采样线程独占独立 WorkerSession（由 shared_ptr 托管），超时绝不释放共享资源或发布 Stopped！
struct ProcessManager::Impl {
    enum class WorkerState : int { Stopped = 0, Starting = 1, Running = 2, Stopping = 3 };

    struct CpuPrev { uint64_t createTime = 0, cpu100ns = 0, ioBytes = 0; };

    struct WorkerSession {
        uint64_t sessionGen = 0;
        ScopedHandle stopEv;
        ScopedHandle wakeEv;
        ScopedHandle metaEv;
        ScopedHandle exitedEv;
        std::atomic<bool> exited{false};
        ProcMetaCache metaCache;
        ProcGpuReader gpuReader;
        std::unordered_map<DWORD, CpuPrev> prevStats;
        std::unordered_map<DWORD, ProcProbeCacheEntry> probeCache;
        LARGE_INTEGER prevQpc{};
        vector<BYTE> sysBuf;
        vector<EtwEventSample> etwScratch;

        explicit WorkerSession(uint64_t gen, std::shared_ptr<SharedMetaStore> store = nullptr) : sessionGen(gen) {
            stopEv.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            wakeEv.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            metaEv.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            exitedEv.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            metaCache.setBackingStore(std::move(store));
            metaCache.setProgressEvent(metaEv.get());
        }
        ~WorkerSession() {
            gpuReader.close();
            metaCache.stop(80);
        }
    };

    struct Core {
        const bool isVerifyMode = false;

        std::mutex cfgMtx;
        vector<GpuInfo> gpus;
        double ramTotalMB = 0.0;
        bool gpusDirty = false;

        std::mutex snapMtx;
        std::shared_ptr<const ProcSnapshot> latestSnap;
        bool hasNew = false;

        std::atomic<WorkerState> state{WorkerState::Stopped};
        ScopedHandle stoppedEv;
        std::atomic<bool> finalClean{false};

        std::mutex hooksMtx;
        ProcMgrTestHooks hooks{};

        std::atomic<bool> desiredActive{false};
        std::atomic<bool> handoffHold{false};
        std::atomic<bool> shuttingDown{false};
        std::atomic<bool> refreshRequested{false};
        std::atomic<uint64_t> currentSessionGen{0};
        std::atomic<uint64_t> startedWorkers{0};
        std::atomic<HWND> notifyHwnd{nullptr};
        std::atomic<UINT> notifyMsg{0};

        ScopedHandle ctrlEv;
        std::shared_ptr<SharedMetaStore> metaStore = std::make_shared<SharedMetaStore>();
        std::shared_ptr<WorkerSession> activeSession;
        std::thread sampler;

        ProcEtwTracker etw;
        LARGE_INTEGER qpcFreq{};
        DWORD logicalCpus = 1;
        DWORD mySession = 0xFFFFFFFFu;
        bool mySessionOk = false;

        explicit Core(bool verifyMode) : isVerifyMode(verifyMode), etw(verifyMode) {
            QueryPerformanceFrequency(&qpcFreq);
            DWORD cnt = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
            if (!cnt) {
                SYSTEM_INFO si{};
                GetNativeSystemInfo(&si);
                cnt = max(1ul, si.dwNumberOfProcessors);
            }
            logicalCpus = cnt;
            mySessionOk = queryCurrentSessionId(mySession);
            ctrlEv.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            stoppedEv.reset(CreateEventW(nullptr, TRUE, TRUE, nullptr));
        }

        ProcMgrTestHooks snapshotHooks() {
            if (!isVerifyMode) return {};
            std::lock_guard<std::mutex> lk(hooksMtx);
            return hooks;
        }

        void setState(WorkerState next) {
            if (next!=WorkerState::Stopped && stoppedEv.valid()) ResetEvent(stoppedEv.get());
            state.store(next);
            if (next==WorkerState::Stopped && stoppedEv.valid()) SetEvent(stoppedEv.get());
        }
        WorkerState getState() const { return state.load(); }
        static DWORD remaining(ULONGLONG deadline) {
            const ULONGLONG now=GetTickCount64();
            return now<deadline?DWORD(deadline-now):0u;
        }
        bool waitUntilStoppedAndClean(ULONGLONG deadline) const {
            if (getState()==WorkerState::Stopped && etw.isFullyClean()) return true;
            return stoppedEv.valid() && WaitForSingleObject(stoppedEv.get(),remaining(deadline))==WAIT_OBJECT_0 &&
                   getState()==WorkerState::Stopped && etw.isFullyClean();
        }
        void requestShutdown() {
            shuttingDown.store(true);
            etw.markPermanentStop();
            desiredActive.store(false);
            notifyHwnd.store(nullptr);
            if (ctrlEv.valid()) SetEvent(ctrlEv.get());
        }

        static void coordLoop(std::shared_ptr<Core> c) {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            try {
                while (true) {
                    if (c->refreshRequested.exchange(false) && c->activeSession && c->activeSession->wakeEv.valid()) {
                        SetEvent(c->activeSession->wakeEv.get());
                    }

                    // P0-C：优先无条件推进 Stopping 清理（无论 want 为真或假），上一代清理完毕回到 Stopped 后自动按最新 want 决定是否重启！
                    bool want = c->desiredActive.load() && !c->shuttingDown.load() && !c->handoffHold.load();
                    WorkerState st = c->getState();
                    bool needCleanup = (st == WorkerState::Stopping) ||
                                       (c->activeSession && c->activeSession->exited.load()) ||
                                       (!want && (st != WorkerState::Stopped || c->sampler.joinable() || !c->etw.isFullyClean()));
                    if (needCleanup) {
                        c->stopWorkerInternal();
                    } else if (want && st == WorkerState::Stopped && !c->sampler.joinable() && c->etw.isFullyClean()) {
                        c->startWorkerInternal(c);
                    }

                    if (c->shuttingDown.load() && c->getState() == WorkerState::Stopped &&
                        !c->sampler.joinable() && c->etw.isFullyClean()) {
                        break;
                    }

                    bool wantNow = c->desiredActive.load() && !c->shuttingDown.load() && !c->handoffHold.load();
                    WorkerState stNow = c->getState();
                    bool exitedNow = c->activeSession && c->activeSession->exited.load();
                    if ((wantNow && stNow == WorkerState::Stopped && !c->sampler.joinable() && c->etw.isFullyClean()) ||
                        (!wantNow && (stNow == WorkerState::Running || stNow == WorkerState::Starting || exitedNow))) {
                        continue;
                    }

                    HANDLE waits[2] = {c->ctrlEv.get(), nullptr};
                    DWORD cnt = 1;
                    if (c->activeSession && c->activeSession->exitedEv.valid()) {
                        waits[cnt++] = c->activeSession->exitedEv.get();
                    }
                    // P1-4：仅在 Stopping 或 Stopped 但未清洁时以 50ms 推进收尾；Running 正常采集期严格 INFINITE 零多余唤醒！
                    DWORD waitTimeout = (stNow == WorkerState::Stopping ||
                                         (stNow == WorkerState::Stopped && !c->etw.isFullyClean())) ? 50u : INFINITE;
                    DWORD wr = WaitForMultipleObjects(cnt, waits, FALSE, waitTimeout);
                    if (wr == WAIT_FAILED) break;
                    if (c->shuttingDown.load() && !c->sampler.joinable() && c->etw.isFullyClean() &&
                        c->getState() == WorkerState::Stopped) {
                        break;
                    }
                }
            } catch (...) {
                // 异常后也只能由本线程收尾，不能释放仍有 joinable 线程的 Core。
            }
            c->requestShutdown();
            for (;;) {
                try {
                    c->stopWorkerInternal();
                    if (!c->sampler.joinable() && !c->activeSession &&
                        c->getState()==WorkerState::Stopped && c->etw.fullyReleasedByOwner()) break;
                } catch (...) {}
                WaitForSingleObject(c->ctrlEv.get(),100);
            }
            c->finalClean.store(true);
            const auto hook=c->snapshotHooks();
            if (hook.onCoordinatorClean) SetEvent(hook.onCoordinatorClean);
        }

        // M03：启动每一步前后均核验取消标志（并透传至 etw.start 内部），支持 verifyMode 确定性 Starting 同步点
        void startWorkerInternal(const std::shared_ptr<Core>& selfRef) {
            if (getState() != WorkerState::Stopped || sampler.joinable()) return;
            setState(WorkerState::Starting);

            auto hk = snapshotHooks();
            if (hk.onEnterStartingSignal) SetEvent(hk.onEnterStartingSignal);
            if (hk.onEnterStartingWait) {
                struct Done { HANDLE ev; ~Done() { if (ev) SetEvent(ev); } } dg{hk.onWaitDoneSignal};
                WaitForSingleObject(hk.onEnterStartingWait, 3000);
            }

            auto cancelled = [&]() {
                return shuttingDown.load() || handoffHold.load() || !desiredActive.load();
            };

            uint64_t gen = currentSessionGen.fetch_add(1ull) + 1ull;
            auto sess = std::make_shared<WorkerSession>(gen, metaStore);

            auto rollback = [&]() {
                setState(WorkerState::Stopping);
                sess.reset();
                bool etwClean = etw.stop(400);
                if (etwClean) setState(WorkerState::Stopped);
            };

            if (cancelled() || !sess->stopEv.valid() || !sess->wakeEv.valid() ||
                !sess->metaEv.valid() || !sess->exitedEv.valid()) {
                rollback();
                return;
            }
            {
                std::lock_guard<std::mutex> lk(snapMtx);
                hasNew = false;
            }

            sess->metaCache.start();
            if (cancelled()) { rollback(); return; }
            {
                std::lock_guard<std::mutex> lk(cfgMtx);
                sess->gpuReader.configure(gpus);
                gpusDirty = false;
            }
            sess->gpuReader.open();
            if (cancelled()) { rollback(); return; }

            if (cancelled()) { rollback(); return; }
            etw.start(shuttingDown, handoffHold);
            if (cancelled()) { rollback(); return; }

            activeSession = sess;
            startedWorkers.fetch_add(1ull);
            setState(WorkerState::Running);
            sampler = std::thread([selfRef, sess]() { selfRef->runLoop(sess); });
        }

        // P0-01/H08/M02：采样线程未真正退出前绝不 detach、绝不释放其拥有的 WorkerSession、绝不发布 Stopped！
        void stopWorkerInternal() {
            if (getState() == WorkerState::Stopped && !sampler.joinable() && !activeSession && etw.isFullyClean()) {
                return;
            }
            setState(WorkerState::Stopping);

            auto hk = snapshotHooks();
            if (hk.onEnterStoppingSignal) SetEvent(hk.onEnterStoppingSignal);
            if (hk.onEnterStoppingWait) {
                struct Done { HANDLE ev; ~Done() { if (ev) SetEvent(ev); } } dg{hk.onWaitDoneSignal};
                WaitForSingleObject(hk.onEnterStoppingWait, 3000);
            }

            if (activeSession) {
                if (activeSession->stopEv.valid()) SetEvent(activeSession->stopEv.get());
                if (activeSession->wakeEv.valid()) SetEvent(activeSession->wakeEv.get());
            }

            if (sampler.joinable()) {
                HANDLE nativeH = reinterpret_cast<HANDLE>(sampler.native_handle());
                DWORD wr = nativeH ? WaitForSingleObject(nativeH, 300) : WAIT_TIMEOUT;
                if (wr == WAIT_OBJECT_0) {
                    sampler.join();
                } else {
                    // 即使进程快照被系统阻塞，永久退出仍可由协调器先停止 ETW 事件生产。
                    if (shuttingDown.load() && !etw.isFullyClean()) etw.stop(0);
                    // P0-01：旧采样线程仍未退出！严禁 detach、严禁清理 activeSession、保持 Stopping 等待下次唤醒！
                    return;
                }
            }

            // 此时已 100% 确认采样线程彻底退出，安全销毁本代 WorkerSession 并核验 ETW 三状态全部干净
            activeSession.reset();
            if (etw.stop(600)) setState(WorkerState::Stopped);
        }

        void enrichLatestMetadata(WorkerSession& s) {
            if (s.sessionGen != currentSessionGen.load()) return;
            std::shared_ptr<const ProcSnapshot> cur;
            {
                std::lock_guard<std::mutex> lk(snapMtx);
                cur = latestSnap;
            }
            if (!cur || cur->groups.empty()) return;

            bool anyChange = false;
            auto next = std::make_shared<ProcSnapshot>(*cur);
            for (auto& g : next->groups) {
                wstring desc;
                array<uint32_t, 256> ic{};
                bool hasIc = false;
                if (!g.exePath.empty() && s.metaCache.lookupOrQueue(g.exePath, desc, ic, hasIc)) {
                    if (!desc.empty() && g.name != desc) { g.name = desc; anyChange = true; }
                    if (hasIc && (!g.hasIcon || g.icon!=ic)) { g.icon = ic; g.hasIcon = true; anyChange = true; }
                }
                for (auto& ch : g.children) {
                    wstring cd;
                    array<uint32_t, 256> cic{};
                    bool chas = false;
                    if (!ch.exePath.empty() && s.metaCache.lookupOrQueue(ch.exePath, cd, cic, chas)) {
                        if (!cd.empty() && ch.displayName != cd) { ch.displayName = cd; anyChange = true; }
                        if (chas && (!ch.hasIcon || ch.icon!=cic)) { ch.icon = cic; ch.hasIcon = true; anyChange = true; }
                    }
                }
            }
            if (!anyChange || s.sessionGen != currentSessionGen.load()) return;

            bool published = false;
            {
                std::lock_guard<std::mutex> lk(snapMtx);
                if (latestSnap == cur && s.sessionGen == currentSessionGen.load()) {
                    latestSnap = std::move(next);
                    hasNew = true;
                    published = true;
                }
            }
            if (published && desiredActive.load() && !shuttingDown.load() && !handoffHold.load()) {
                HWND w = notifyHwnd.load();
                UINT msg = notifyMsg.load();
                if (w && msg) PostMessageW(w, msg, 0, 0);
            }
        }

        void runLoop(std::shared_ptr<WorkerSession> sess) {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            struct ExitSignal {
                std::shared_ptr<WorkerSession> s;
                HANDLE ctrl;
                ~ExitSignal() {
                    if (s) {
                        s->exited.store(true);
                        if (s->exitedEv.valid()) SetEvent(s->exitedEv.get());
                    }
                    if (ctrl) SetEvent(ctrl);
                }
            } exitSig{sess, ctrlEv.get()};

            try {
                HANDLE waits[] = {sess->stopEv.get(), sess->wakeEv.get(), sess->metaEv.get()};
                sampleOnce(*sess);
                ULONGLONG nextSample = GetTickCount64() + 1000ull;
                while (WaitForSingleObject(sess->stopEv.get(), 0) != WAIT_OBJECT_0) {
                    ULONGLONG now = GetTickCount64();
                    DWORD timeout = now < nextSample ? DWORD(nextSample - now) : 0u;
                    DWORD wr = WaitForMultipleObjects(3, waits, FALSE, timeout);
                    if (wr == WAIT_OBJECT_0 || wr == WAIT_FAILED) break;
                    if (shuttingDown.load() || handoffHold.load()) break;
                    if (wr == WAIT_OBJECT_0 + 2) {
                        enrichLatestMetadata(*sess);
                        continue;
                    }
                    sampleOnce(*sess);
                    nextSample = GetTickCount64() + 1000ull;
                }
            } catch (...) {
            }
        }

        void resetSamplingBaseline(WorkerSession& s) {
            s.prevQpc.QuadPart = 0;
            s.prevStats.clear();
            s.gpuReader.resetHistory();
            etw.discardPending();
        }

        void sampleOnce(WorkerSession& s, bool injectQueryFail = false) {
            auto hk = snapshotHooks();
            if (hk.onSampleBlockSignal) SetEvent(hk.onSampleBlockSignal);
            if (hk.onSampleBlockWait) {
                struct Done { HANDLE ev; ~Done() { if (ev) SetEvent(ev); } } dg{hk.onWaitDoneSignal};
                WaitForSingleObject(hk.onSampleBlockWait, 4000);
            }

            auto& sysBuf = s.sysBuf;
            auto& etwScratch = s.etwScratch;
            auto& prevStats = s.prevStats;
            auto& probeCache = s.probeCache;
            auto& prevQpc = s.prevQpc;
            auto& gpuReader = s.gpuReader;
            auto& metaCache = s.metaCache;

            double totalRamMB = 0.0;
            {
                std::lock_guard<std::mutex> lk(cfgMtx);
                totalRamMB = ramTotalMB;
                if (gpusDirty) {
                    gpuReader.configure(gpus);
                    gpusDirty = false;
                }
            }
            if (totalRamMB <= 0.0) {
                MEMORYSTATUSEX ms{sizeof(ms)};
                if (GlobalMemoryStatusEx(&ms)) totalRamMB = double(ms.ullTotalPhys) / MiB;
            }

            if (injectQueryFail) {
                resetSamplingBaseline(s);
                return;
            }
            if (sysBuf.empty()) sysBuf.resize(2 * 1024 * 1024);
            ULONG needed = 0;
            NTSTATUS st = 0;
            for (int pass = 0; pass < 3; pass++) {
                st = NtQuerySystemInformation(SystemProcessInformation, sysBuf.data(), ULONG(sysBuf.size()), &needed);
                if (st >= 0) break;
                if (ULONG(st) != 0xC0000004UL || needed > 96u * 1024 * 1024) {
                    resetSamplingBaseline(s);
                    return;
                }
                sysBuf.resize(needed + 512 * 1024);
            }
            if (st < 0 || needed < sizeof(SYSTEM_PROCESS_INFORMATION)) {
                resetSamplingBaseline(s);
                return;
            }

            LARGE_INTEGER nowQpc{};
            QueryPerformanceCounter(&nowQpc);
            FILETIME ftNow{};
            GetSystemTimeAsFileTime(&ftNow);
            const uint64_t nowFt100ns = (uint64_t(ftNow.dwHighDateTime) << 32) | ftNow.dwLowDateTime;

            double dt = prevQpc.QuadPart ? double(nowQpc.QuadPart - prevQpc.QuadPart) / double(qpcFreq.QuadPart) : 0.0;
            prevQpc = nowQpc;
            if (dt > 7.5 || dt < 0.05) dt = 0.0;

            std::unordered_map<DWORD, uint64_t> pidCreateMap;
            pidCreateMap.reserve(768);
            struct TidOwner { DWORD pid = 0; uint64_t threadCreateTime = 0; };
            std::unordered_map<DWORD, TidOwner> tidOwnerMap;
            const bool useEtw = etw.isHealthy();
            if (useEtw) tidOwnerMap.reserve(8192);

            for (size_t off = 0; off + sizeof(SYSTEM_PROCESS_INFORMATION) <= needed;) {
                const auto* sp = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(sysBuf.data() + off);
                const DWORD pid = DWORD(reinterpret_cast<uintptr_t>(sp->UniqueProcessId));
                if (pid != 0) {
                    uint64_t ct = 0;
                    memcpy(&ct, sp->Reserved1 + 24, 8);
                    pidCreateMap[pid] = ct;
                    if (useEtw && sp->NumberOfThreads > 0) {
                        size_t thOff = off + sizeof(SYSTEM_PROCESS_INFORMATION);
                        size_t limit = sp->NextEntryOffset ? min<size_t>(needed, off + sp->NextEntryOffset) : needed;
                        for (ULONG t = 0; t < sp->NumberOfThreads && thOff + sizeof(SYSTEM_THREAD_INFORMATION) <= limit; t++) {
                            const auto* ti = reinterpret_cast<const SYSTEM_THREAD_INFORMATION*>(sysBuf.data() + thOff);
                            DWORD tid = DWORD(reinterpret_cast<uintptr_t>(ti->ClientId.UniqueThread));
                            if (tid) {
                                uint64_t tct = uint64_t(ti->Reserved1[2].QuadPart);
                                tidOwnerMap[tid] = {pid, tct};
                            }
                            thOff += sizeof(SYSTEM_THREAD_INFORMATION);
                        }
                    }
                }
                if (!sp->NextEntryOffset) break;
                off += sp->NextEntryOffset;
            }

            VisibleWinInfo wins = collectVisibleAppWindows();
            std::unordered_map<DWORD, std::pair<uint64_t, uint64_t>> etwDelta;
            if (useEtw) {
                etw.drain(etwScratch);
                constexpr uint64_t MaxEventAge100ns = 100000000ULL;
                constexpr uint64_t MaxFutureSkew100ns = 5000000ULL;
                for (const auto& ev : etwScratch) {
                    uint64_t evFt100ns = ev.ft100ns;
                    if (evFt100ns == 0) continue;
                    if (evFt100ns > nowFt100ns + MaxFutureSkew100ns) continue;
                    if (nowFt100ns > evFt100ns + MaxEventAge100ns) continue;

                    DWORD targetPid = ev.pid;
                    if (targetPid == 0) {
                        auto itT = tidOwnerMap.find(ev.tid);
                        if (itT == tidOwnerMap.end()) continue;
                        if (!isEtwEventTimestampValidForProcess(itT->second.threadCreateTime, evFt100ns)) continue;
                        targetPid = itT->second.pid;
                    }
                    auto itP = pidCreateMap.find(targetPid);
                    if (itP == pidCreateMap.end()) continue;
                    if (!isEtwEventTimestampValidForProcess(itP->second, evFt100ns)) continue;

                    auto& acc = etwDelta[targetPid];
                    if (ev.kind == 1) acc.first += ev.bytes;
                    else if (ev.kind == 2) acc.second += ev.bytes;
                }
            }

            std::unordered_map<DWORD, ProcGpuReader::PidGpuStat> gpuMap;
            bool vramReady = false, enginesReady = false;
            gpuReader.sample(gpuMap, pidCreateMap, dt, vramReady, enginesReady);

            std::unordered_map<DWORD, CpuPrev> nextPrev;
            nextPrev.reserve(768);
            vector<ProcItem> items;
            items.reserve(600);
            const wstring winDir = getWinDirLower();
            double sumCpu = 0.0, sumMemMB = 0.0, sumDisk = 0.0, sumNet = 0.0, sumGpu = 0.0, sumVram = 0.0;
            int procCount = 0;

            for (size_t off = 0; off + sizeof(SYSTEM_PROCESS_INFORMATION) <= needed;) {
                const auto* sp = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(sysBuf.data() + off);
                const DWORD pid = DWORD(reinterpret_cast<uintptr_t>(sp->UniqueProcessId));
                const DWORD ppid = DWORD(reinterpret_cast<uintptr_t>(sp->Reserved2));

                if (pid != 0) {
                    ++procCount;
                    ProcItem it{};
                    it.pid = pid;
                    it.parentPid = ppid;
                    it.sessionId = sp->SessionId;
                    if (sp->ImageName.Buffer && sp->ImageName.Length) {
                        it.imageName.assign(sp->ImageName.Buffer, sp->ImageName.Length / 2);
                    } else {
                        it.imageName = (pid == 4) ? L"System" : fmt(L"PID %lu", pid);
                    }
                    it.imageLower = toLowerW(it.imageName);

                    LONGLONG wsPriv = 0;
                    uint64_t createTime = 0, userTime = 0, kernelTime = 0;
                    memcpy(&wsPriv, sp->Reserved1 + 0, 8);
                    memcpy(&createTime, sp->Reserved1 + 24, 8);
                    memcpy(&userTime, sp->Reserved1 + 32, 8);
                    memcpy(&kernelTime, sp->Reserved1 + 40, 8);
                    it.createTime = createTime;
                    uint64_t totalCpu = userTime + kernelTime;
                    uint64_t ioTotal = uint64_t(max(0LL, sp->Reserved7[3].QuadPart)) +
                                       uint64_t(max(0LL, sp->Reserved7[4].QuadPart));

                    if (wsPriv >= 0 && uint64_t(wsPriv) <= sp->WorkingSetSize + MiB) {
                        it.memMB = double(wsPriv) / MiB;
                    } else {
                        it.memMB = double(sp->WorkingSetSize) / MiB;
                    }

                    auto itPrev = prevStats.find(pid);
                    if (dt > 0.0 && itPrev != prevStats.end() && itPrev->second.createTime == createTime) {
                        if (totalCpu >= itPrev->second.cpu100ns) {
                            double d100ns = double(totalCpu - itPrev->second.cpu100ns);
                            it.cpuPct = std::clamp(d100ns / (dt * 1e7 * double(logicalCpus)) * 100.0, 0.0, 100.0);
                        }
                        if (!useEtw && ioTotal >= itPrev->second.ioBytes) {
                            it.diskBps = double(ioTotal - itPrev->second.ioBytes) / dt;
                        }
                    }
                    nextPrev[pid] = {createTime, totalCpu, ioTotal};

                    if (useEtw) {
                        auto itE = etwDelta.find(pid);
                        if (dt > 0.0 && itE != etwDelta.end()) {
                            it.diskBps = double(itE->second.first) / dt;
                            it.netBps = double(itE->second.second) / dt;
                        } else {
                            it.diskBps = 0.0;
                            it.netBps = 0.0;
                        }
                    } else {
                        it.netBps = NA;
                    }

                    it.vramMB = vramReady ? 0.0 : NA;
                    auto itG = gpuMap.find(pid);
                    if (itG != gpuMap.end()) {
                        if (vramReady && itG->second.hasVram) it.vramMB = itG->second.vramMB;
                        it.gpuPct = itG->second.gpuPct;
                        it.gpuEngine = itG->second.engine;
                    }

                    auto itPr = probeCache.find(pid);
                    if (itPr == probeCache.end() || itPr->second.createTime != createTime) {
                        ProcProbeCacheEntry pe{};
                        if (!isKernelVirtualName(it.imageLower)) probeProcessStaticInfo(pid, createTime, pe);
                        probeCache[pid] = std::move(pe);
                        itPr = probeCache.find(pid);
                    }
                    const auto& pe = itPr->second;
                    it.exePath = pe.exePath;

                    const wstring pathLower = toLowerW(it.exePath);
                    it.isExplorer = (it.imageLower == L"explorer.exe");
                    it.isShellExplorer = mySessionOk && it.isExplorer && (wins.shellPid != 0) &&
                                         (pid == wins.shellPid) && (it.sessionId == mySession);
                    it.isProtected = !mySessionOk || isHardProtectedName(it.imageLower) || pe.isCritical || pe.isPpl ||
                                     (it.sessionId != mySession) || (!pe.probeOk && !isKernelVirtualName(it.imageLower));
                    it.isCriticalWarn = !it.isProtected && isCriticalWarnName(it.imageLower);
                    it.hasVisibleWindow = wins.appPids.count(pid) > 0;
                    const bool explorerFolder = it.isExplorer && wins.explorerFolderPids.count(pid) > 0;
                    it.category = classifyProcess(it.imageLower, pathLower, winDir, it.hasVisibleWindow,
                                                  isKernelVirtualName(it.imageLower), explorerFolder);
                    it.isWindows = (it.category == ProcCategory::Windows);
                    it.groupKey = computeGroupKey(it.sessionId, it.imageLower, pathLower);

                    wstring desc;
                    if (metaCache.lookupOrQueue(it.exePath, desc, it.icon, it.hasIcon, it.category == ProcCategory::App) && !desc.empty()) {
                        it.displayName = desc;
                    } else {
                        it.displayName = fallbackFriendlyName(it.imageName, it.imageLower);
                    }

                    sumCpu += it.cpuPct;
                    sumMemMB += it.memMB;
                    sumDisk += it.diskBps;
                    if (useEtw) sumNet += max(0.0, it.netBps);
                    sumGpu = max(sumGpu, it.gpuPct);
                    if (vramReady && good(it.vramMB)) sumVram += it.vramMB;
                    items.push_back(std::move(it));
                }
                if (!sp->NextEntryOffset) break;
                off += sp->NextEntryOffset;
            }

            prevStats.swap(nextPrev);
            for (auto it = probeCache.begin(); it != probeCache.end();) {
                auto f = pidCreateMap.find(it->first);
                if (f == pidCreateMap.end() || f->second != it->second.createTime) it = probeCache.erase(it);
                else ++it;
            }

            auto selfPids = collectSelfTreePids(items);
            for (auto& it : items) {
                if (selfPids.count(it.pid)) {
                    it.isSelf = true;
                    it.isProtected = true;
                }
            }

            std::unordered_map<wstring, size_t> groupIdx;
            groupIdx.reserve(items.size());
            vector<ProcGroup> groups;
            groups.reserve(items.size() / 2 + 16);

            for (auto& it : items) {
                auto f = groupIdx.find(it.groupKey);
                if (f == groupIdx.end()) {
                    size_t idx = groups.size();
                    groupIdx[it.groupKey] = idx;
                    ProcGroup g{};
                    g.key = it.groupKey;
                    g.name = it.displayName;
                    g.exePath = it.exePath;
                    g.sessionId = it.sessionId;
                    g.category = it.category;
                    g.isExplorer = it.isExplorer;
                    g.isShellExplorer = it.isShellExplorer;
                    g.isProtected = it.isProtected;
                    g.isCriticalWarn = it.isCriticalWarn;
                    g.isSelf = it.isSelf;
                    g.cpuPct = it.cpuPct;
                    g.memMB = it.memMB;
                    g.diskBps = it.diskBps;
                    g.netBps = it.netBps;
                    g.gpuPct = it.gpuPct;
                    g.vramMB = it.vramMB;
                    g.gpuEngine = it.gpuEngine;
                    g.icon = it.icon;
                    g.hasIcon = it.hasIcon;
                    g.children.push_back(std::move(it));
                    groups.push_back(std::move(g));
                } else {
                    auto& g = groups[f->second];
                    if (int(it.category) < int(g.category)) g.category = it.category;
                    if (g.exePath.empty() && !it.exePath.empty()) g.exePath = it.exePath;
                    if (!g.hasIcon && it.hasIcon) { g.icon = it.icon; g.hasIcon = true; }
                    g.isExplorer = g.isExplorer || it.isExplorer;
                    g.isShellExplorer = g.isShellExplorer || it.isShellExplorer;
                    g.isSelf = g.isSelf || it.isSelf;
                    g.isProtected = g.isProtected && it.isProtected;
                    if (g.isSelf) g.isProtected = true;
                    g.isCriticalWarn = g.isCriticalWarn || it.isCriticalWarn;
                    g.cpuPct = min(100.0, g.cpuPct + it.cpuPct);
                    g.memMB += it.memMB;
                    g.diskBps += it.diskBps;
                    if (good(g.netBps) && good(it.netBps)) g.netBps += it.netBps;
                    else if (good(it.netBps)) g.netBps = it.netBps;
                    if (it.gpuPct > g.gpuPct) {
                        g.gpuPct = it.gpuPct;
                        g.gpuEngine = it.gpuEngine;
                    } else if (g.gpuEngine.empty() && !it.gpuEngine.empty()) {
                        g.gpuEngine = it.gpuEngine;
                    }
                    if (good(g.vramMB) && good(it.vramMB)) g.vramMB += it.vramMB;
                    else if (good(it.vramMB)) g.vramMB = it.vramMB;
                    g.children.push_back(std::move(it));
                }
            }

            auto snap = std::make_shared<ProcSnapshot>();
            snap->atMs = GetTickCount64();
            snap->sessionGen = s.sessionGen;
            snap->totalProcesses = procCount;
            snap->etwActive = useEtw;
            snap->vramSupported = vramReady;
        snap->enginesReady = enginesReady;
            snap->totalCpuPct = min(100.0, sumCpu);
            snap->totalMemPct = totalRamMB > 0.0 ? min(100.0, sumMemMB * 100.0 / totalRamMB) : 0.0;
            snap->totalDiskBps = sumDisk;
            snap->totalNetBps = useEtw ? sumNet : NA;
            snap->totalGpuPct = min(100.0, sumGpu);
            snap->totalVramMB = vramReady ? sumVram : NA;
            snap->groups = std::move(groups);

            if (s.sessionGen != currentSessionGen.load()) return;
            {
                std::lock_guard<std::mutex> lk(snapMtx);
                latestSnap = std::move(snap);
                hasNew = true;
            }
            if (desiredActive.load() && !shuttingDown.load() && !handoffHold.load()) {
                HWND w = notifyHwnd.load();
                UINT msg = notifyMsg.load();
                if (w && msg) PostMessageW(w, msg, 0, 0);
            }
        }
    };

    std::shared_ptr<Core> core;
    std::thread coordinator;

    explicit Impl(bool verifyMode) : core(std::make_shared<Core>(verifyMode)) {
        if (core->ctrlEv.valid()) {
            coordinator = std::thread(&Core::coordLoop, core);
        }
    }

    bool waitForShutdown(ULONGLONG deadline) {
        core->requestShutdown();
        if (!coordinator.joinable())
            return core->getState()==WorkerState::Stopped && core->etw.isFullyClean();
        const auto native=reinterpret_cast<HANDLE>(coordinator.native_handle());
        return native && WaitForSingleObject(native,Core::remaining(deadline))==WAIT_OBJECT_0 &&
               core->finalClean.load() && core->getState()==WorkerState::Stopped && core->etw.isFullyClean();
    }

    ~Impl() {
        // 显式停机已使用自己的预算，析构不再追加等待。超时后线程持有 Core，
        // 继续负责 STOP、CloseTrace 和 join，UI 不碰这些资源。
        const auto deadline=GetTickCount64()+(core->shuttingDown.load()?0ull:800ull);
        const bool done=waitForShutdown(deadline);
        if (coordinator.joinable()) {
            if (done) coordinator.join();
            else coordinator.detach();
        }
    }
};

ProcessManager::ProcessManager(bool verifyMode) : p(new Impl(verifyMode)) {}
ProcessManager::~ProcessManager() = default;

bool verifyR03QueryFailureResetsBaseline() {
    ProcessManager::Impl::Core core(true);
    ProcessManager::Impl::WorkerSession sess(1);
    core.currentSessionGen.store(1);
    core.sampleOnce(sess, false);
    const bool hadBaseline = (sess.prevQpc.QuadPart != 0) && !sess.prevStats.empty();
    if (!hadBaseline) return false;
    // 模拟中途 NtQuerySystemInformation 失败：必须清空时间基准与历史差分表，绝不保留或提前推进！
    core.sampleOnce(sess, true);
    const bool cleared = (sess.prevQpc.QuadPart == 0) && sess.prevStats.empty();
    if (!cleared) return false;
    // 故障后恢复首帧：因为基准已清零，dt == 0，全部进程 CPU 率必须干净归零（绝无跨缺口尖峰），且重建有效基准
    core.sampleOnce(sess, false);
    std::shared_ptr<const ProcSnapshot> snap;
    {
        std::lock_guard<std::mutex> lk(core.snapMtx);
        snap = core.latestSnap;
    }
    if (!snap || snap->groups.empty() || sess.prevQpc.QuadPart == 0 || sess.prevStats.empty()) return false;
    return snap->totalCpuPct == 0.0;
}

void ProcessManager::setHardware(const vector<GpuInfo>& gpus, double ramTotalMB) {
    std::lock_guard<std::mutex> lk(p->core->cfgMtx);
    p->core->ramTotalMB = ramTotalMB;
    if (p->core->gpus.size() != gpus.size()) {
        p->core->gpus = gpus;
        p->core->gpusDirty = true;
    } else {
        for (size_t i = 0; i < gpus.size(); i++) {
            if (p->core->gpus[i].luid.LowPart != gpus[i].luid.LowPart ||
                p->core->gpus[i].luid.HighPart != gpus[i].luid.HighPart ||
                p->core->gpus[i].kind != gpus[i].kind) {
                p->core->gpus = gpus;
                p->core->gpusDirty = true;
                break;
            }
        }
    }
}

void ProcessManager::setActive(bool active, HWND notifyHwnd, UINT notifyMsg) {
    if (p->core->shuttingDown.load()) return;
    if (active && p->core->handoffHold.load()) return;
    p->core->notifyHwnd.store(notifyHwnd);
    p->core->notifyMsg.store(notifyMsg);
    p->core->desiredActive.store(active);
    if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
}

// H08：非永久停采并等待协调器确认停机至 Stopped 且全部 ETW 资源干净
bool ProcessManager::stopAndWaitBounded(DWORD waitMs) {
    const auto deadline=GetTickCount64()+ULONGLONG(waitMs);
    p->core->desiredActive.store(false);
    if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
    bool ok = p->core->waitUntilStoppedAndClean(deadline);
    return ok && p->core->getState() == Impl::WorkerState::Stopped &&
           !p->core->desiredActive.load() && p->core->etw.isFullyClean();
}

// P0-02/P0-B：权限交接前冻结后续激活、撤销未消费启动请求并强制确认工作线程与 ETW 全部停稳；
// 若超时或未全清，返回 false 前自身立即回滚解除 handoffHold 冻结，绝不让旧实例永久冻结！
bool ProcessManager::prepareForHandoff(DWORD waitMs) {
    const auto deadline=GetTickCount64()+ULONGLONG(waitMs);
    p->core->handoffHold.store(true);
    p->core->desiredActive.store(false);
    if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
    bool ok = p->core->waitUntilStoppedAndClean(deadline);
    bool ready = ok && p->core->getState() == Impl::WorkerState::Stopped &&
                 !p->core->desiredActive.load() && p->core->etw.isFullyClean();
    if (!ready) {
        p->core->handoffHold.store(false);
        if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
        return false;
    }
    return true;
}

void ProcessManager::cancelHandoffHold() {
    p->core->handoffHold.store(false);
    if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
}

// UI 只发停止请求并等待协调器的线程对象，所有同步 ETW 操作留在协调器。
bool ProcessManager::stopForShutdown(DWORD waitMs) {
    return p->waitForShutdown(GetTickCount64()+ULONGLONG(waitMs));
}

bool ProcessManager::isActive() const {
    return p->core->desiredActive.load() && !p->core->shuttingDown.load() && !p->core->handoffHold.load();
}
bool ProcessManager::isWorkerRunning() const { return p->core->getState() != Impl::WorkerState::Stopped; }
bool ProcessManager::isStopped() const { return p->core->getState() == Impl::WorkerState::Stopped; }
bool ProcessManager::isStopping() const { return p->core->getState() == Impl::WorkerState::Stopping; }
bool ProcessManager::isStarting() const { return p->core->getState() == Impl::WorkerState::Starting; }
bool ProcessManager::isEtwFullyClean() const { return (!p->core->shuttingDown.load() || p->core->finalClean.load()) && p->core->etw.isFullyClean(); }
bool ProcessManager::isEtwHealthy() const { return p->core->etw.isHealthy(); }
wstring ProcessManager::etwSessionName() const { return p->core->etw.sessionName(); }
uint64_t ProcessManager::etwEventsLost() const { return p->core->etw.eventsLost(); }
ULONG ProcessManager::etwLastError() const { return p->core->etw.lastError(); }
bool ProcessManager::etwSessionConfirmedGone() const { return p->core->etw.isSessionConfirmedGone(); }
uint64_t ProcessManager::etwStartTraceCallCount() const { return p->core->etw.getStartTraceCallCount(); }
uint64_t ProcessManager::etwConsumerTimeoutCount() const { return p->core->etw.getConsumerTimeoutCount(); }
uint64_t ProcessManager::etwConsumerTimeoutWaitMs() const { return p->core->etw.getConsumerTimeoutWaitMs(); }
uint64_t ProcessManager::etwConsumerWaitErrorCount() const { return p->core->etw.getConsumerWaitErrorCount(); }
uint64_t ProcessManager::etwRetainedSessionHandle() const { return p->core->etw.getRetainedSessionHandle(); }
uint64_t ProcessManager::etwLastStoppedHandle() const { return p->core->etw.getLastStoppedHandle(); }
EtwLifecycle ProcessManager::etwLifecycle() const { return p->core->etw.lifecycle(); }
uint64_t ProcessManager::workerStartCount() const { return p->core->startedWorkers.load(); }

void ProcessManager::setTestHooksForVerify(const ProcMgrTestHooks& hooks) {
    if (!p->core->isVerifyMode) return;
    {
        std::lock_guard<std::mutex> lk(p->core->hooksMtx);
        p->core->hooks = hooks;
    }
    p->core->etw.setTestFlags(hooks);
}

bool ProcessManager::pull(std::shared_ptr<const ProcSnapshot>& out) {
    std::lock_guard<std::mutex> lk(p->core->snapMtx);
    if (!p->core->hasNew || !p->core->latestSnap) return false;
    out = p->core->latestSnap;
    p->core->hasNew = false;
    return true;
}

bool ProcessManager::pull(ProcSnapshot& out) {
    std::shared_ptr<const ProcSnapshot> sp;
    if (!pull(sp) || !sp) return false;
    out = *sp;
    return true;
}

void ProcessManager::requestImmediateRefresh() {
    if (p->core->desiredActive.load() && !p->core->shuttingDown.load() && !p->core->handoffHold.load()) {
        p->core->refreshRequested.store(true);
        if (p->core->ctrlEv.valid()) SetEvent(p->core->ctrlEv.get());
    }
}

ProcessManager::ActionReport ProcessManager::terminateTargets(const vector<ProcTarget>& targets) {
    ActionReport rep{};
    DWORD curSess = 0xFFFFFFFFu;
    if (!queryCurrentSessionId(curSess)) {
        rep.skippedProtected = int(targets.size());
        return rep;
    }
    for (const auto& t : targets) {
        if (t.isProtected || t.isSelf || t.isShellExplorer || !t.pid || t.pid == 4 || t.createTime == 0) {
            rep.skippedProtected++;
            continue;
        }
        ScopedHandle h(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, t.pid));
        if (!h.valid()) {
            DWORD err = GetLastError();
            if (err == ERROR_INVALID_PARAMETER) rep.skippedMismatch++;
            else rep.failed++;
            continue;
        }
        if (!verifyProcessIdentity(h.get(), t, curSess)) {
            rep.skippedMismatch++;
            continue;
        }
        HWND liveShell = GetShellWindow();
        DWORD liveShellPid = 0;
        if (liveShell) GetWindowThreadProcessId(liveShell, &liveShellPid);
        if (liveShellPid && liveShellPid == t.pid) {
            rep.skippedProtected++;
            continue;
        }
        if (TerminateProcess(h.get(), 1)) rep.succeeded++;
        else rep.failed++;
    }
    return rep;
}

bool ProcessManager::hasPendingShellRecovery() {
    std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
    if (!gShellRecovery.active) return false;
    if (gShellRecovery.syntheticForTest) return true;
    if (isVerifiedNewShellReady(gShellRecovery.prevShellPid, gShellRecovery.sessionId,
                                gShellRecovery.expectedSidBytes, gShellRecovery.expectShellElevated)) {
        gShellRecovery.active = false;
        gShellRecovery.heldNonElevToken.reset();
        gShellRecovery.expectedSidBytes.clear();
        return false;
    }
    return true;
}

void ProcessManager::setPendingShellRecoveryForTest(bool active) {
    std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
    gShellRecovery.active = active;
    gShellRecovery.syntheticForTest = active;
    if (!active) {
        gShellRecovery.heldNonElevToken.reset();
        gShellRecovery.expectedSidBytes.clear();
    }
}

// H04-B/H05：独立于旧 Shell 行的受控恢复入口（复验新 Shell 会话/用户/权限三一致后才清除上下文）
bool ProcessManager::recoverDesktopShell(wstring* reasonOut) {
    ShellRecoveryDecision dec = ShellRecoveryDecision::AbortBeforeTerminate;
    DWORD prevPid = 0;
    DWORD expSess = 0xFFFFFFFFu;
    bool expElev = false;
    vector<BYTE> expSid;
    ScopedHandle localTok;
    {
        std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
        if (!gShellRecovery.active) {
            HWND curW = GetShellWindow();
            DWORD curPid = 0;
            if (curW) GetWindowThreadProcessId(curW, &curPid);
            if (curPid != 0) return true;
            if (reasonOut) *reasonOut = L"当前没有待恢复的桌面外壳上下文";
            return false;
        }
        if (!gShellRecovery.syntheticForTest &&
            isVerifiedNewShellReady(gShellRecovery.prevShellPid, gShellRecovery.sessionId,
                                    gShellRecovery.expectedSidBytes, gShellRecovery.expectShellElevated)) {
            gShellRecovery.active = false;
            gShellRecovery.heldNonElevToken.reset();
            gShellRecovery.expectedSidBytes.clear();
            return true;
        }
        dec = gShellRecovery.decision;
        prevPid = gShellRecovery.prevShellPid;
        expSess = gShellRecovery.sessionId;
        expElev = gShellRecovery.expectShellElevated;
        expSid = gShellRecovery.expectedSidBytes;
        if (dec == ShellRecoveryDecision::WaitAndRecoverWithHeldToken && gShellRecovery.heldNonElevToken.valid()) {
            if (!DuplicateTokenEx(gShellRecovery.heldNonElevToken.get(), MAXIMUM_ALLOWED, nullptr,
                                  SecurityImpersonation, TokenPrimary, localTok.put())) {
                if (reasonOut) *reasonOut = L"复制降权恢复令牌失败，已禁止高权限回退";
                return false;
            }
        }
    }

    auto isReady = [&]() -> bool {
        return isVerifiedNewShellReady(prevPid, expSess, expSid, expElev);
    };

    wstring lastErr;
    bool launchedAny = false;
    for (int attempt = 0; attempt < 2; attempt++) {
        wstring err;
        if (!launchExplorerWithDecision(dec, localTok.get(), &err)) {
            lastErr = err;
            if (attempt == 0) Sleep(250);
            continue;
        }
        launchedAny = true;
        for (int i = 0; i < 25; i++) {
            Sleep(100);
            if (isReady()) {
                std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
                gShellRecovery.active = false;
                gShellRecovery.syntheticForTest = false;
                gShellRecovery.heldNonElevToken.reset();
                gShellRecovery.expectedSidBytes.clear();
                return true;
            }
        }
    }
    if (reasonOut) {
        *reasonOut = launchedAny ? L"已重新拉起资源管理器但桌面外壳尚未通过身份校验就绪，可再次点击恢复"
                                 : (!lastErr.empty() ? lastErr : L"安全恢复桌面外壳失败");
    }
    return false;
}

bool ProcessManager::restartExplorer(const ProcTarget& shellTarget, wstring* reasonOut) {
    DWORD curSess = 0xFFFFFFFFu;
    if (!queryCurrentSessionId(curSess)) {
        if (reasonOut) *reasonOut = L"无法确认当前会话，已拒绝重启桌面外壳";
        return false;
    }
    if (!shellTarget.pid || !shellTarget.isExplorer || !shellTarget.isShellExplorer || shellTarget.createTime == 0) {
        if (reasonOut) *reasonOut = L"目标不是当前桌面外壳进程，已拒绝重启";
        return false;
    }

    HWND oldShell = GetShellWindow();
    DWORD oldShellPid = 0;
    if (oldShell) GetWindowThreadProcessId(oldShell, &oldShellPid);
    if (!oldShell || oldShellPid == 0 || oldShellPid != shellTarget.pid) {
        if (reasonOut) *reasonOut = L"未检测到匹配的当前桌面外壳窗口，已拒绝重启";
        return false;
    }

    ScopedHandle heldNonElevTok;
    vector<BYTE> expectedSidBytes;
    bool expectShellElev = false;
    ShellRecoveryDecision dec = prepareExplorerRecovery(
        oldShellPid, shellTarget.pid, curSess, heldNonElevTok, expectedSidBytes, expectShellElev, reasonOut);
    if (dec == ShellRecoveryDecision::AbortBeforeTerminate) return false;

    ScopedHandle h(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellTarget.pid));
    if (!h.valid()) {
        if (reasonOut) *reasonOut = L"无法打开资源管理器进程句柄";
        return false;
    }
    if (!verifyProcessIdentity(h.get(), shellTarget, curSess)) {
        if (reasonOut) *reasonOut = L"资源管理器进程身份已变更，已取消重启";
        return false;
    }

    ExplorerRestartFlowOps ops{};
    ops.terminateOld = [&]() -> bool {
        HWND oldShell2 = GetShellWindow();
        DWORD oldShellPid2 = 0;
        if (oldShell2) GetWindowThreadProcessId(oldShell2, &oldShellPid2);
        if (!oldShell2 || oldShellPid2 != shellTarget.pid) return false;
        return TerminateProcess(h.get(), 1) != FALSE;
    };
    ops.waitOldExit = [&](DWORD waitMs) -> bool {
        if (!h.valid()) return true;
        if (WaitForSingleObject(h.get(), waitMs) == WAIT_OBJECT_0) {
            h.reset();
            return true;
        }
        return false;
    };
    ops.isNewShellReady = [&]() -> bool {
        return isVerifiedNewShellReady(shellTarget.pid, curSess, expectedSidBytes, expectShellElev);
    };
    ops.launchShell = [&](wstring* errOut) -> bool {
        return launchExplorerWithDecision(dec, heldNonElevTok.get(), errOut);
    };
    ops.sleepMs = [](DWORD ms) { Sleep(ms); };

    auto flowRes = runExplorerRestartFlow(dec, ops);
    h.reset();
    if (flowRes.recovered) {
        std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
        gShellRecovery.active = false;
        gShellRecovery.syntheticForTest = false;
        gShellRecovery.heldNonElevToken.reset();
        gShellRecovery.expectedSidBytes.clear();
        return true;
    }
    // H04-B：只要旧 Shell 已被终止但尚未通过身份复验恢复，持久化保留恢复上下文供独立重试按钮复用！
    if (flowRes.terminatedOld) {
        std::lock_guard<std::mutex> lk(gShellRecovery.mtx);
        gShellRecovery.active = true;
        gShellRecovery.syntheticForTest = false;
        gShellRecovery.prevShellPid = shellTarget.pid;
        gShellRecovery.sessionId = curSess;
        gShellRecovery.expectShellElevated = expectShellElev;
        gShellRecovery.expectedSidBytes = std::move(expectedSidBytes);
        gShellRecovery.decision = dec;
        gShellRecovery.heldNonElevToken = std::move(heldNonElevTok);
    }
    if (reasonOut) *reasonOut = flowRes.reason;
    return false;
}

bool ProcessManager::openFileLocation(const wstring& path) {
    if (path.empty()) return false;
    wstring target = path;
    std::thread([target]() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        try {
            if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
                PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(target.c_str());
                if (pidl) {
                    SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                    ILFree(pidl);
                } else {
                    wstring param = L"/select,\"" + target + L"\"";
                    ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
                }
            }
        } catch (...) {
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }).detach();
    return true;
}
