#include "startupmgr.h"
#include <wrl/client.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <appmodel.h>
#include <winver.h>
#include <xmllite.h>
#include <fstream>
#include <unordered_map>
#include <condition_variable>

using Microsoft::WRL::ComPtr;

#pragma comment(lib, "version.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "xmllite.lib")

namespace {

inline wstring toLowerW(wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

inline int compareCI(const wstring& a, const wstring& b) {
    int r = _wcsicmp(a.c_str(), b.c_str());
    return r != 0 ? r : a.compare(b);
}

inline wstring expandEnv(const wstring& s) {
    if (s.find(L'%') == wstring::npos) return s;
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (!n || n > 32768) return s;
    wstring out(n, L'\0');
    DWORD w = ExpandEnvironmentStringsW(s.c_str(), out.data(), n);
    if (!w || w > n) return s;
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

bool isLocalFastPath(const wstring& path) {
    if (path.size() < 3) return false;
    if (path[0] == L'\\' && path[1] == L'\\') return false;
    if (!iswalpha(path[0]) || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) return false;
    wchar_t root[4] = {path[0], L':', L'\\', L'\0'};
    UINT dt = GetDriveTypeW(root);
    return dt == DRIVE_FIXED || dt == DRIVE_RAMDISK;
}

bool fileExists(const wstring& p) {
    if (p.empty()) return false;
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool pathExists(const wstring& p) {
    if (p.empty()) return false;
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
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

    bool any = false;
    for (int i = 0; i < 256; i++) {
        uint32_t b = onBlack[i], w = onWhite[i];
        int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
        int wr = (w >> 16) & 255, wg = (w >> 8) & 255, wb = w & 255;
        int a = std::clamp((255 - std::clamp(wr - br, 0, 255) + 255 - std::clamp(wg - bg, 0, 255) + 255 - std::clamp(wb - bb, 0, 255) + 1) / 3, 0, 255);
        if (a <= 2) out[i] = 0;
        else {
            any = true;
            int r = std::clamp((br * 255 + a / 2) / a, 0, 255);
            int g = std::clamp((bg * 255 + a / 2) / a, 0, 255);
            int bl = std::clamp((bb * 255 + a / 2) / a, 0, 255);
            out[i] = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(bl);
        }
    }
    return any;
}

void readVersionStrings(const wstring& path, wstring& outDesc, wstring& outCompany) {
    if (!isLocalFastPath(path) || !fileExists(path)) return;
    DWORD handle = 0;
    DWORD sz = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!sz || sz > 2 * 1024 * 1024) return;
    vector<BYTE> buf(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, buf.data())) return;
    struct LangCp { WORD lang, cp; };
    LangCp* trans = nullptr;
    UINT transLen = 0;
    auto query = [&](WORD lang, WORD cp, const wchar_t* field) -> wstring {
        wchar_t sub[128]{};
        _snwprintf_s(sub, _countof(sub), _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\%s", lang, cp, field);
        wchar_t* val = nullptr;
        UINT len = 0;
        if (VerQueryValueW(buf.data(), sub, reinterpret_cast<void**>(&val), &len) && val && len > 0)
            return trim(wstring(val, wcsnlen(val, len)));
        return {};
    };
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&trans), &transLen) &&
        trans && transLen >= sizeof(LangCp)) {
        size_t cnt = transLen / sizeof(LangCp);
        for (size_t pass = 0; pass < 2; pass++) {
            for (size_t i = 0; i < cnt; i++) {
                if (pass == 0 && trans[i].lang != 0x0804) continue;
                if (outDesc.empty()) {
                    outDesc = query(trans[i].lang, trans[i].cp, L"FileDescription");
                    if (outDesc.empty()) outDesc = query(trans[i].lang, trans[i].cp, L"ProductName");
                }
                if (outCompany.empty()) outCompany = query(trans[i].lang, trans[i].cp, L"CompanyName");
                if (!outDesc.empty() && !outCompany.empty()) return;
            }
        }
    }
    if (outDesc.empty()) outDesc = query(0x0409, 0x04B0, L"FileDescription");
    if (outCompany.empty()) outCompany = query(0x0409, 0x04B0, L"CompanyName");
}

void extractFileIcon16(const wstring& path, array<uint32_t, 256>& icon, bool& hasIcon) {
    if (!isLocalFastPath(path) || !pathExists(path)) return;
    HICON hIcon = nullptr;
    UINT got = PrivateExtractIconsW(path.c_str(), 0, 16, 16, &hIcon, nullptr, 1, 0);
    if (got != 0 && got != 0xFFFFFFFFu && hIcon) {
        hasIcon = rasterizeIcon16(hIcon, icon);
        DestroyIcon(hIcon);
        if (hasIcon) return;
    }
    static std::once_flag defOnce;
    static array<uint32_t, 256> defIcon{};
    static bool defOk = false;
    std::call_once(defOnce, []() {
        HICON hDef = reinterpret_cast<HICON>(LoadImageW(nullptr, IDI_APPLICATION, IMAGE_ICON, 16, 16, LR_SHARED));
        if (hDef) defOk = rasterizeIcon16(hDef, defIcon);
    });
    if (defOk) {
        icon = defIcon;
        hasIcon = true;
    }
}

void readApprovedState(
    HKEY root,
    const wchar_t* subKey,
    REGSAM wowFlag,
    const wstring& valueName,
    bool& outEnabled,
    uint8_t& outLeadByte,
    bool& outEditable) {
    outEnabled = true;
    outLeadByte = 0x02;
    outEditable = false;
    HKEY k = nullptr;
    LSTATUS openRc = RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE | wowFlag, &k);
    if (openRc == ERROR_FILE_NOT_FOUND) {
        outEditable = true;
        return;
    }
    if (openRc != ERROR_SUCCESS) {
        outEditable = false;
        return;
    }
    BYTE buf[64]{};
    DWORD type = 0, cb = sizeof(buf);
    LSTATUS rc = RegQueryValueExW(k, valueName.c_str(), nullptr, &type, buf, &cb);
    RegCloseKey(k);
    if (rc == ERROR_FILE_NOT_FOUND) {
        outEditable = true;
        return;
    }
    if (rc == ERROR_SUCCESS && type == REG_BINARY && cb > 0) {
        parseStartupApprovedState(buf, cb, outEnabled, outLeadByte, outEditable);
    } else {
        outEditable = false;
    }
}

void scanRegistryRun(
    HKEY root,
    const wchar_t* runSubKey,
    REGSAM runWow,
    const wchar_t* approvedSubKey,
    REGSAM approvedWow,
    StartupSource source,
    bool needsAdmin,
    vector<StartupItem>& out) {
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, runSubKey, 0, KEY_QUERY_VALUE | runWow, &k) != ERROR_SUCCESS) return;

    DWORD numValues = 0, maxNameChars = 512, maxDataBytes = 4096;
    if (RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                         &numValues, &maxNameChars, &maxDataBytes, nullptr, nullptr) != ERROR_SUCCESS) {
        maxNameChars = 1024;
        maxDataBytes = 8192;
    }
    vector<wchar_t> nameBuf(min<size_t>(max<size_t>(maxNameChars + 2, 512), 16386), L'\0');
    vector<BYTE> dataBuf(min<size_t>(max<size_t>(maxDataBytes + 16, 4096), 131072), 0);

    for (DWORD idx = 0; idx < max(numValues + 64, 4096ul); idx++) {
        LSTATUS rc = ERROR_SUCCESS;
        DWORD nameLen = 0, type = 0, dataLen = 0;
        for (int retry = 0; retry < 3; retry++) {
            nameLen = DWORD(nameBuf.size());
            dataLen = DWORD(dataBuf.size());
            rc = RegEnumValueW(k, idx, nameBuf.data(), &nameLen, nullptr, &type, dataBuf.data(), &dataLen);
            if (rc != ERROR_MORE_DATA) break;
            bool grew = false;
            if (dataLen > dataBuf.size() && dataLen <= 262144u) {
                dataBuf.resize(dataLen + 64);
                grew = true;
            }
            if (nameBuf.size() < 16386u && (nameLen + 2 >= nameBuf.size() || !grew)) {
                nameBuf.resize(min<size_t>(nameBuf.size() * 2, 16386u));
                grew = true;
            }
            if (!grew) break;
        }
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;
        if (type != REG_SZ && type != REG_EXPAND_SZ) continue;

        wstring valName(nameBuf.data(), nameLen);
        wstring cmd(reinterpret_cast<const wchar_t*>(dataBuf.data()), dataLen / sizeof(wchar_t));
        while (!cmd.empty() && cmd.back() == L'\0') cmd.pop_back();
        cmd = trim(cmd);
        if (valName.empty() && cmd.empty()) continue;

        StartupItem item{};
        item.source = source;
        item.entryName = valName;
        item.id = makeStartupItemId(source, valName);
        item.command = cmd;
        item.exePath = extractExeFromCommand(cmd);
        item.pathValid = pathExists(item.exePath);
        item.needsAdmin = needsAdmin;

        bool editable = false;
        readApprovedState(root, approvedSubKey, approvedWow, valName, item.enabled, item.approvedLeadByte, editable);
        if (!editable) item.policyLocked = true;

        wstring desc, company;
        readVersionStrings(item.exePath, desc, company);
        item.name = !desc.empty() ? desc : valName;
        item.publisher = company;
        extractFileIcon16(item.exePath, item.icon, item.hasIcon);
        out.push_back(std::move(item));
    }
    RegCloseKey(k);
}

// H06：加大缓冲并检测截断（达边界视作未完整证实），解析失败或疑似截断返回 false
bool resolveShortcutTargetStrict(const wstring& lnkPath, wstring& outTarget, wstring& outArgs) {
    outTarget.clear();
    outArgs.clear();
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    ComPtr<IPersistFile> pf;
    if (FAILED(link.As(&pf))) return false;
    if (FAILED(pf->Load(lnkPath.c_str(), STGM_READ))) return false;

    vector<wchar_t> target(4096, L'\0');
    vector<wchar_t> args(4096, L'\0');
    if (FAILED(link->GetPath(target.data(), int(target.size()), nullptr, SLGP_RAWPATH))) return false;
    size_t tLen = wcsnlen(target.data(), target.size());
    if (tLen == 0 || tLen + 1 >= target.size()) return false; // 空目标或达到上限疑截断

    if (FAILED(link->GetArguments(args.data(), int(args.size())))) return false;
    size_t aLen = wcsnlen(args.data(), args.size());
    if (aLen + 1 >= args.size()) return false; // 参数达到上限疑截断，无法证明完整身份

    outTarget = expandEnv(trim(wstring(target.data(), tLen)));
    outArgs = trim(wstring(args.data(), aLen));
    return !outTarget.empty();
}

void scanStartupFolder(
    REFKNOWNFOLDERID folderId,
    HKEY approvedRoot,
    StartupSource source,
    bool needsAdmin,
    vector<StartupItem>& out) {
    PWSTR folderPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &folderPath)) || !folderPath) return;
    wstring dir(folderPath);
    CoTaskMemFree(folderPath);
    if (dir.empty()) return;

    wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        wstring fname = fd.cFileName;
        if (_wcsicmp(fname.c_str(), L"desktop.ini") == 0) continue;
        wstring fullPath = dir + L"\\" + fname;

        StartupItem item{};
        item.source = source;
        item.entryName = fname;
        item.id = makeStartupItemId(source, fname);
        item.needsAdmin = needsAdmin;

        bool editable = false;
        readApprovedState(
            approvedRoot,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder",
            KEY_WOW64_64KEY,
            fname,
            item.enabled, item.approvedLeadByte, editable);
        if (!editable) item.policyLocked = true;

        wstring baseName = fname;
        if (baseName.size() > 4 && _wcsicmp(baseName.c_str() + baseName.size() - 4, L".lnk") == 0) {
            baseName.resize(baseName.size() - 4);
            wstring target, args;
            if (resolveShortcutTargetStrict(fullPath, target, args)) {
                item.exePath = target;
                item.command = args.empty() ? target : (L"\"" + target + L"\" " + args);
                item.shortcutVerified = true;
            } else {
                // H06：快捷方式目标/参数无法完整确认时标只读保护，不以 .lnk 路径伪装已验证目标
                item.exePath = fullPath;
                item.command = fullPath;
                item.shortcutVerified = false;
                item.policyLocked = true;
            }
        } else {
            item.exePath = fullPath;
            item.command = fullPath;
            item.shortcutVerified = true;
        }
        item.pathValid = pathExists(item.exePath);

        wstring desc, company;
        readVersionStrings(item.exePath, desc, company);
        item.name = !desc.empty() ? desc : baseName;
        item.publisher = company;
        extractFileIcon16(fileExists(item.exePath) ? item.exePath : fullPath, item.icon, item.hasIcon);
        out.push_back(std::move(item));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// M07：严格区分大小写的无命名空间前缀属性读取（符合 W3C XML 1.0，拒绝外域命名空间伪装及大小写变体）
wstring xmlReadAttrUnqualified(IXmlReader* reader, const wchar_t* targetAttr) {
    wstring result;
    if (FAILED(reader->MoveToFirstAttribute())) return result;
    do {
        const wchar_t* loc = nullptr;
        const wchar_t* ns = nullptr;
        UINT locLen = 0, nsLen = 0;
        if (SUCCEEDED(reader->GetLocalName(&loc, &locLen)) && loc &&
            SUCCEEDED(reader->GetNamespaceUri(&ns, &nsLen)) && nsLen == 0 &&
            wcscmp(loc, targetAttr) == 0) {
            const wchar_t* val = nullptr;
            UINT valLen = 0;
            if (SUCCEEDED(reader->GetValue(&val, &valLen)) && val) {
                result.assign(val, valLen);
            }
            break;
        }
    } while (reader->MoveToNextAttribute() == S_OK);
    reader->MoveToElement();
    return result;
}

// M07：严格区分大小写的精确命名空间白名单（拒绝空命名空间、大小写变体与任意子串伪造）
bool isCoreManifestNamespace(const wstring& nsUri) {
    return nsUri == L"http://schemas.microsoft.com/appx/manifest/foundation/windows10" ||
           nsUri == L"http://schemas.microsoft.com/appx/2010/manifest";
}

bool isStartupTaskExtensionNamespace(const wstring& nsUri) {
    return nsUri == L"http://schemas.microsoft.com/appx/manifest/desktop/windows10" ||
           nsUri == L"http://schemas.microsoft.com/appx/manifest/uap/windows10/5" ||
           nsUri == L"http://schemas.microsoft.com/appx/manifest/uap/windows10/10" ||
           nsUri == L"http://schemas.microsoft.com/appx/manifest/uap/windows10";
}

void readManifestDisplayMetadata(const std::string& manifestXml, wstring& outDisplayName, wstring& outPublisher) {
    readUwpManifestDisplayMetadata(manifestXml, outDisplayName, outPublisher);
}

wstring resolveMsResource(const wstring& pkgFullName, const wstring& val) {
    if (val.rfind(L"ms-resource:", 0) != 0) return val;
    wstring indirect = L"@{" + pkgFullName + L"?" + val + L"}";
    wchar_t out[512]{};
    if (SUCCEEDED(SHLoadIndirectString(indirect.c_str(), out, _countof(out), nullptr)) && out[0]) {
        return trim(out);
    }
    return {};
}

bool loadUwpPackageManifest(const wstring& pfn, wstring& outPkgFullName, wstring& outPkgPath, std::string& outXml) {
    outPkgFullName.clear();
    outPkgPath.clear();
    outXml.clear();
    UINT32 count = 0, bufLen = 0;
    LONG rc = GetPackagesByPackageFamily(pfn.c_str(), &count, nullptr, &bufLen, nullptr);
    if (rc != ERROR_INSUFFICIENT_BUFFER || count == 0 || bufLen == 0) return false;
    vector<PWSTR> ptrs(count);
    vector<wchar_t> strBuf(bufLen);
    if (GetPackagesByPackageFamily(pfn.c_str(), &count, ptrs.data(), &bufLen, strBuf.data()) != ERROR_SUCCESS || count == 0)
        return false;
    outPkgFullName = ptrs[0] ? wstring(ptrs[0]) : wstring();
    if (outPkgFullName.empty()) return false;

    UINT32 pathLen = 0;
    if (GetPackagePathByFullName(outPkgFullName.c_str(), &pathLen, nullptr) == ERROR_INSUFFICIENT_BUFFER && pathLen > 0) {
        outPkgPath.resize(pathLen);
        if (GetPackagePathByFullName(outPkgFullName.c_str(), &pathLen, outPkgPath.data()) == ERROR_SUCCESS) {
            while (!outPkgPath.empty() && outPkgPath.back() == L'\0') outPkgPath.pop_back();
        } else outPkgPath.clear();
    }
    if (outPkgPath.empty()) return false;

    std::ifstream mf(outPkgPath + L"\\AppxManifest.xml", std::ios::binary);
    if (!mf) return false;
    outXml.assign((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    return !outXml.empty() && outXml.size() < 2u * 1024 * 1024;
}

void scanUwpStartupTasks(vector<StartupItem>& out) {
    constexpr const wchar_t* BaseKey =
        L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData";
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, BaseKey, 0, KEY_ENUMERATE_SUB_KEYS, &root) != ERROR_SUCCESS) return;

    DWORD pkgIdx = 0;
    wchar_t pfnBuf[256]{};
    while (true) {
        DWORD pfnLen = _countof(pfnBuf);
        if (RegEnumKeyExW(root, pkgIdx++, pfnBuf, &pfnLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wstring pfn(pfnBuf, pfnLen);

        wstring pkgFullName, pkgPath;
        std::string xml;
        if (!loadUwpPackageManifest(pfn, pkgFullName, pkgPath, xml)) continue;

        wstring manifestName, manifestPub;
        readManifestDisplayMetadata(xml, manifestName, manifestPub);
        if (manifestName.rfind(L"ms-resource:", 0) == 0) manifestName = resolveMsResource(pkgFullName, manifestName);
        if (manifestPub.rfind(L"ms-resource:", 0) == 0) manifestPub = resolveMsResource(pkgFullName, manifestPub);

        HKEY pkgKey = nullptr;
        if (RegOpenKeyExW(root, pfn.c_str(), 0, KEY_ENUMERATE_SUB_KEYS, &pkgKey) != ERROR_SUCCESS) continue;
        DWORD taskIdx = 0;
        wchar_t taskBuf[256]{};
        while (true) {
            DWORD taskLen = _countof(taskBuf);
            if (RegEnumKeyExW(pkgKey, taskIdx++, taskBuf, &taskLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            wstring taskId(taskBuf, taskLen);

            wstring relExe;
            if (!findUwpStartupTaskInManifest(xml, taskId, relExe)) continue;

            HKEY tk = nullptr;
            if (RegOpenKeyExW(pkgKey, taskId.c_str(), 0, KEY_QUERY_VALUE, &tk) != ERROR_SUCCESS) continue;
            DWORD state = 0, type = 0, cb = sizeof(state);
            bool hasState = (RegQueryValueExW(tk, L"State", nullptr, &type, reinterpret_cast<LPBYTE>(&state), &cb) == ERROR_SUCCESS &&
                             type == REG_DWORD && cb == sizeof(DWORD));
            RegCloseKey(tk);
            if (!hasState) continue;

            StartupItem item{};
            item.source = StartupSource::UwpTask;
            item.uwpPackageFamily = pfn;
            item.uwpRelExe = relExe;
            item.entryName = taskId;
            item.id = makeStartupItemId(StartupSource::UwpTask, pfn + L"\\" + taskId);
            item.enabled = (state == 2 || state == 4);
            item.policyLocked = !(state == 0 || state == 1 || state == 2);
            item.needsAdmin = false;

            wstring fallbackName = pfn;
            auto und = fallbackName.find(L'_');
            if (und != wstring::npos) fallbackName.resize(und);
            item.name = !manifestName.empty() ? manifestName : fallbackName;
            item.publisher = manifestPub;

            wstring resolvedExe;
            if (!relExe.empty()) {
                wstring cand = pkgPath + L"\\" + relExe;
                if (fileExists(cand)) resolvedExe = cand;
            }
            item.exePath = !resolvedExe.empty() ? resolvedExe : pkgPath;
            item.pathValid = pathExists(item.exePath);
            item.command = pkgFullName + L" (" + taskId + L")";
            if (!resolvedExe.empty()) extractFileIcon16(resolvedExe, item.icon, item.hasIcon);
            out.push_back(std::move(item));
        }
        RegCloseKey(pkgKey);
    }
    RegCloseKey(root);
}

// H06：写入前实时重读实际启动源，完整比对 Run 命令、无截断快捷方式目标+参数、以及 UWP 包名 + relExe 声明！
bool verifyStartupSourceLive(const StartupItem& it) {
    if (it.source == StartupSource::HkcuRun ||
        it.source == StartupSource::HklmRun ||
        it.source == StartupSource::HklmRun32) {
        HKEY root = (it.source == StartupSource::HkcuRun) ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
        REGSAM wow = (it.source == StartupSource::HklmRun32) ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
        HKEY k = nullptr;
        if (RegOpenKeyExW(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE | wow, &k) != ERROR_SUCCESS)
            return false;
        DWORD type = 0, cb = 0;
        LSTATUS rc = RegQueryValueExW(k, it.entryName.c_str(), nullptr, &type, nullptr, &cb);
        if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || cb > 262144u) {
            RegCloseKey(k);
            return false;
        }
        vector<BYTE> buf(max<DWORD>(cb + 4, 4), 0);
        DWORD cb2 = DWORD(buf.size());
        rc = RegQueryValueExW(k, it.entryName.c_str(), nullptr, &type, buf.data(), &cb2);
        RegCloseKey(k);
        if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
        wstring liveCmd(reinterpret_cast<const wchar_t*>(buf.data()), cb2 / sizeof(wchar_t));
        while (!liveCmd.empty() && liveCmd.back() == L'\0') liveCmd.pop_back();
        return trim(liveCmd) == it.command;
    }

    if (it.source == StartupSource::UserFolder || it.source == StartupSource::CommonFolder) {
        if (!it.shortcutVerified) return false;
        REFKNOWNFOLDERID fid = (it.source == StartupSource::UserFolder) ? FOLDERID_Startup : FOLDERID_CommonStartup;
        PWSTR folderPath = nullptr;
        if (FAILED(SHGetKnownFolderPath(fid, 0, nullptr, &folderPath)) || !folderPath) return false;
        wstring fullPath = wstring(folderPath) + L"\\" + it.entryName;
        CoTaskMemFree(folderPath);
        if (!fileExists(fullPath)) return false;
        wstring liveCmd = fullPath;
        if (it.entryName.size() > 4 && _wcsicmp(it.entryName.c_str() + it.entryName.size() - 4, L".lnk") == 0) {
            wstring target, args;
            if (!resolveShortcutTargetStrict(fullPath, target, args)) return false;
            liveCmd = args.empty() ? target : (L"\"" + target + L"\" " + args);
        }
        return liveCmd == it.command;
    }

    if (it.source == StartupSource::UwpTask) {
        wstring pkgFullName, pkgPath;
        std::string xml;
        if (!loadUwpPackageManifest(it.uwpPackageFamily, pkgFullName, pkgPath, xml)) return false;
        wstring relExe;
        if (!findUwpStartupTaskInManifest(xml, it.entryName, relExe)) return false;
        if (relExe != it.uwpRelExe) return false; // H06：同时核验清单声明的实际目标可执行文件未变！
        wstring liveCmd = pkgFullName + L" (" + it.entryName + L")";
        return liveCmd == it.command;
    }
    return false;
}

} // namespace

wstring makeStartupItemId(StartupSource src, const wstring& keyText) {
    return L"S" + to_wstring(int(src)) + L":" + toLowerW(keyText);
}

const wchar_t* startupSourceLabel(StartupSource src) {
    switch (src) {
        case StartupSource::HkcuRun: return L"注册表 (用户)";
        case StartupSource::HklmRun: return L"注册表 (本机)";
        case StartupSource::HklmRun32: return L"注册表 (32位)";
        case StartupSource::UserFolder: return L"启动文件夹 (用户)";
        case StartupSource::CommonFolder: return L"启动文件夹 (公共)";
        case StartupSource::UwpTask: return L"商店应用";
        default: return L"其他";
    }
}

bool parseStartupApprovedState(const BYTE* data, size_t len, bool& outEnabled, uint8_t& outLeadByte, bool& outEditable) {
    if (!data || len == 0) {
        outEnabled = true;
        outLeadByte = 0x02;
        outEditable = false;
        return false;
    }
    uint8_t b0 = data[0];
    outEnabled = (b0 & 1u) == 0;
    outLeadByte = b0;
    const bool knownLead = (b0 == 0x02 || b0 == 0x03 || b0 == 0x06 || b0 == 0x07);
    outEditable = (len == 12 && knownLead);
    return true;
}

array<BYTE, 12> buildStartupApprovedBytes(bool enable, uint64_t fileTime100ns, uint8_t origLeadByte) {
    array<BYTE, 12> out{};
    uint8_t baseEven = (origLeadByte == 0x06 || origLeadByte == 0x07) ? 0x06 : 0x02;
    if (enable) {
        out[0] = baseEven;
    } else {
        out[0] = uint8_t(baseEven | 0x01);
        memcpy(out.data() + 4, &fileTime100ns, 8);
    }
    return out;
}

wstring extractExeFromCommand(const wstring& rawCmd) {
    wstring cmd = expandEnv(trim(rawCmd));
    if (cmd.empty()) return {};
    if (cmd[0] == L'"') {
        auto end = cmd.find(L'"', 1);
        if (end != wstring::npos) return trim(cmd.substr(1, end - 1));
        return trim(cmd.substr(1));
    }
    if (fileExists(cmd)) return cmd;
    size_t pos = 0;
    while (pos < cmd.size()) {
        if (cmd[pos] == L' ' || cmd[pos] == L'\t') {
            wstring prefix = trim(cmd.substr(0, pos));
            if (fileExists(prefix)) return prefix;
        }
        ++pos;
    }
    auto sp = cmd.find_first_of(L" \t");
    wstring first = sp == wstring::npos ? cmd : cmd.substr(0, sp);
    if (fileExists(first)) return first;
    DWORD need = SearchPathW(nullptr, first.c_str(), L".exe", 0, nullptr, nullptr);
    if (need > 0 && need < 32768) {
        wstring found(need, L'\0');
        DWORD wrote = SearchPathW(nullptr, first.c_str(), L".exe", need, found.data(), nullptr);
        if (wrote > 0 && wrote < need) {
            found.resize(wrote);
            return found;
        }
    }
    return first;
}

bool readUwpManifestDisplayMetadata(const std::string& manifestXml, wstring& outDisplayName, wstring& outPublisher) {
    outDisplayName.clear();
    outPublisher.clear();
    if (manifestXml.empty() || manifestXml.size() > 2u * 1024 * 1024) return false;

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(manifestXml.data()), UINT(manifestXml.size())));
    if (!stream) return false;

    ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr)) || !reader) return false;
    reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
    if (FAILED(reader->SetInput(stream.Get()))) return false;

    struct Node { wstring name; wstring ns; };
    vector<Node> stack;
    wstring tmpDisplay, tmpPublisher;
    XmlNodeType nodeType = XmlNodeType_None;
    HRESULT hr = S_OK;
    // M07：绝不提前 break，必须完整读到 EOF (S_FALSE) 确认整份 XML 无尾部语法损坏后才提交显示信息！
    while ((hr = reader->Read(&nodeType)) == S_OK) {
        if (nodeType == XmlNodeType_Element) {
            const wchar_t* loc = nullptr;
            const wchar_t* ns = nullptr;
            UINT locLen = 0, nsLen = 0;
            if (FAILED(reader->GetLocalName(&loc, &locLen)) || !loc) continue;
            reader->GetNamespaceUri(&ns, &nsLen);
            if (!reader->IsEmptyElement()) {
                stack.push_back({wstring(loc, locLen), (ns && nsLen) ? wstring(ns, nsLen) : wstring()});
            }
        } else if (nodeType == XmlNodeType_EndElement) {
            if (!stack.empty()) stack.pop_back();
        } else if (nodeType == XmlNodeType_Text || nodeType == XmlNodeType_CDATA) {
            if (stack.size() == 3 &&
                stack[0].name == L"Package" && isCoreManifestNamespace(stack[0].ns) &&
                stack[1].name == L"Properties" && isCoreManifestNamespace(stack[1].ns) &&
                isCoreManifestNamespace(stack[2].ns)) {
                const wchar_t* val = nullptr;
                UINT valLen = 0;
                if (SUCCEEDED(reader->GetValue(&val, &valLen)) && val) {
                    if (stack[2].name == L"DisplayName" && tmpDisplay.empty()) {
                        tmpDisplay = trim(wstring(val, valLen));
                    } else if (stack[2].name == L"PublisherDisplayName" && tmpPublisher.empty()) {
                        tmpPublisher = trim(wstring(val, valLen));
                    }
                }
            }
        }
    }
    if (hr != S_FALSE) return false;
    outDisplayName = std::move(tmpDisplay);
    outPublisher = std::move(tmpPublisher);
    return true;
}

// M07：严格命名空间白名单 + 严格直接父子层次 (Package/Applications/Application/Extensions/Extension/StartupTask) + 读完整个 XML 确认无语法错误！
bool findUwpStartupTaskInManifest(
    const std::string& manifestXml,
    const wstring& taskId,
    wstring& outRelExe) {
    outRelExe.clear();
    if (manifestXml.empty() || taskId.empty() || manifestXml.size() > 2u * 1024 * 1024) return false;

    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(manifestXml.data()), UINT(manifestXml.size())));
    if (!stream) return false;

    ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr)) || !reader)
        return false;
    reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
    if (FAILED(reader->SetInput(stream.Get()))) return false;

    struct Frame {
        wstring localName;
        wstring nsUri;
        bool isStartupExt = false;
        wstring appExe;
        wstring extExe;
    };
    vector<Frame> stack;
    bool matched = false;
    wstring matchedExe;

    XmlNodeType nodeType = XmlNodeType_None;
    HRESULT hr = S_OK;
    while ((hr = reader->Read(&nodeType)) == S_OK) {
        if (nodeType == XmlNodeType_Element) {
            const wchar_t* loc = nullptr;
            const wchar_t* ns = nullptr;
            UINT locLen = 0, nsLen = 0;
            if (FAILED(reader->GetLocalName(&loc, &locLen)) || !loc) return false;
            reader->GetNamespaceUri(&ns, &nsLen);
            wstring localName(loc, locLen);
            wstring nsUri = (ns && nsLen) ? wstring(ns, nsLen) : wstring();
            bool isEmpty = (reader->IsEmptyElement() != FALSE);

            Frame fr{};
            fr.localName = localName;
            fr.nsUri = nsUri;

            const size_t depth = stack.size();
            if (depth == 2 &&
                stack[0].localName == L"Package" && isCoreManifestNamespace(stack[0].nsUri) &&
                stack[1].localName == L"Applications" && isCoreManifestNamespace(stack[1].nsUri) &&
                localName == L"Application" && isCoreManifestNamespace(nsUri)) {
                fr.appExe = xmlReadAttrUnqualified(reader.Get(), L"Executable");
            } else if (depth == 4 &&
                       stack[0].localName == L"Package" && isCoreManifestNamespace(stack[0].nsUri) &&
                       stack[1].localName == L"Applications" && isCoreManifestNamespace(stack[1].nsUri) &&
                       stack[2].localName == L"Application" && isCoreManifestNamespace(stack[2].nsUri) &&
                       stack[3].localName == L"Extensions" && isCoreManifestNamespace(stack[3].nsUri) &&
                       localName == L"Extension" && isStartupTaskExtensionNamespace(nsUri)) {
                wstring cat = xmlReadAttrUnqualified(reader.Get(), L"Category");
                if (cat == L"windows.startupTask") {
                    fr.isStartupExt = true;
                    fr.extExe = xmlReadAttrUnqualified(reader.Get(), L"Executable");
                }
            } else if (!matched && depth == 5 &&
                       stack[4].isStartupExt &&
                       localName == L"StartupTask" &&
                       nsUri == stack[4].nsUri) {
                wstring tid = xmlReadAttrUnqualified(reader.Get(), L"TaskId");
                if (_wcsicmp(tid.c_str(), taskId.c_str()) == 0) {
                    matched = true;
                    matchedExe = !stack[4].extExe.empty() ? stack[4].extExe : stack[2].appExe;
                }
            }

            if (!isEmpty) stack.push_back(std::move(fr));
        } else if (nodeType == XmlNodeType_EndElement) {
            if (!stack.empty()) stack.pop_back();
        }
    }
    // M07：只有整份清单完整合法读到 EOF (S_FALSE) 才提交结果，若后续有 XML 语法损坏则整份拒绝！
    if (hr != S_FALSE || !matched) return false;
    outRelExe = std::move(matchedExe);
    return true;
}

// M08：无短路双回读后的统一结果裁决
void evaluateUwpToggleOutcome(
    bool enableRequested,
    LSTATUS rcState,
    LSTATUS rcOnce,
    bool stateReadOk,
    DWORD readState,
    bool onceReadOk,
    DWORD readOnce,
    StartupToggleItemResult& outResult) {
    const DWORD expectedState = enableRequested ? 2u : 1u;
    if (stateReadOk) {
        outResult.finalEnabled = (readState == 2u || readState == 4u);
    }
    outResult.stateVerified = (rcState == ERROR_SUCCESS && stateReadOk && readState == expectedState);
    outResult.onceVerified = !enableRequested || (rcOnce == ERROR_SUCCESS && onceReadOk && readOnce == 1u);

    if (outResult.stateVerified && outResult.onceVerified) {
        outResult.ok = true;
        outResult.err = StartupToggleItemResult::Err::None;
    } else if (outResult.stateVerified && !outResult.onceVerified) {
        outResult.ok = false;
        outResult.err = StartupToggleItemResult::Err::PartialFailure;
    } else if (rcState == ERROR_ACCESS_DENIED || rcOnce == ERROR_ACCESS_DENIED) {
        outResult.ok = false;
        outResult.err = StartupToggleItemResult::Err::NeedsAdmin;
    } else {
        outResult.ok = false;
        outResult.err = StartupToggleItemResult::Err::Other;
    }
}

vector<int> sortStartupIndices(const vector<StartupItem>& items, StartupSortCol col, bool asc) {
    vector<int> idx(items.size());
    for (size_t i = 0; i < items.size(); i++) idx[i] = int(i);
    std::stable_sort(idx.begin(), idx.end(), [&](int ia, int ib) {
        const auto& a = items[ia];
        const auto& b = items[ib];
        int cmp = 0;
        switch (col) {
            case StartupSortCol::Name:
                cmp = compareCI(a.name, b.name);
                break;
            case StartupSortCol::Publisher: {
                bool ae = a.publisher.empty(), be = b.publisher.empty();
                if (ae != be) return !ae;
                cmp = compareCI(a.publisher, b.publisher);
                break;
            }
            case StartupSortCol::Status: {
                int sa = a.enabled ? (a.policyLocked ? 3 : 2) : (a.policyLocked ? 0 : 1);
                int sb = b.enabled ? (b.policyLocked ? 3 : 2) : (b.policyLocked ? 0 : 1);
                cmp = (sa < sb) ? -1 : (sa > sb) ? 1 : 0;
                break;
            }
            case StartupSortCol::Source:
                cmp = (int(a.source) < int(b.source)) ? -1 : (int(a.source) > int(b.source)) ? 1 : 0;
                break;
            case StartupSortCol::Path:
                cmp = compareCI(a.exePath, b.exePath);
                break;
        }
        if (cmp != 0) return asc ? (cmp < 0) : (cmp > 0);
        int nd = compareCI(a.name, b.name);
        return nd != 0 ? (nd < 0) : (a.id < b.id);
    });
    return idx;
}

StartupContextState evaluateStartupContext(
    const vector<StartupItem>& items,
    const std::unordered_set<wstring>& selectedIds,
    bool isAdmin) {
    StartupContextState st{};
    if (selectedIds.empty()) return st;

    for (const auto& it : items) {
        if (!selectedIds.count(it.id)) continue;
        st.targetIds.push_back(it.id);
        st.snapshotTargets.push_back(it);
        if (it.policyLocked) {
            st.blockedByPolicy = true;
            continue;
        }
        if (it.needsAdmin && !isAdmin) {
            st.blockedByAdmin = true;
            continue;
        }
        if (it.enabled) st.canDisable = true;
        else st.canEnable = true;
    }
    if (st.snapshotTargets.size() == 1) {
        const auto& only = st.snapshotTargets[0];
        if (!only.exePath.empty() && only.pathValid) {
            st.canOpenLocation = true;
            st.openPath = only.exePath;
        }
    }
    return st;
}

vector<StartupItem> resolveVerifiedStartupTargets(
    const vector<StartupItem>& currentItems,
    const vector<StartupItem>& lockedTargets,
    bool forWrite) {
    std::unordered_map<wstring, const StartupItem*> byId;
    byId.reserve(currentItems.size());
    for (const auto& it : currentItems) byId[it.id] = &it;

    vector<StartupItem> verified;
    verified.reserve(lockedTargets.size());
    for (const auto& lt : lockedTargets) {
        auto f = byId.find(lt.id);
        if (f == byId.end()) continue;
        const auto& cur = *f->second;
        if (cur.source != lt.source ||
            cur.entryName != lt.entryName ||
            cur.uwpPackageFamily != lt.uwpPackageFamily ||
            cur.uwpRelExe != lt.uwpRelExe ||
            cur.command != lt.command ||
            cur.shortcutVerified != lt.shortcutVerified) {
            continue;
        }
        if (forWrite) {
            if (cur.policyLocked || lt.policyLocked || !cur.shortcutVerified || !lt.shortcutVerified) continue;
        } else {
            if (cur.exePath.empty() || !cur.pathValid) continue;
        }
        verified.push_back(cur);
    }
    return verified;
}

// H08/R02/M09：shared_ptr<ScanShared> 有界扫描脱离（杜绝权限交接无界等待）+ 异常安全代次写入与完成轮询兜底
struct StartupManager::Impl {
    struct ScanShared {
        std::mutex mtx;
        std::condition_variable cv;
        bool alive = true;
        bool scanning = false;
        bool rescanPending = false;
        uint64_t startedScans = 0;
        uint64_t completedScans = 0;
        StartupSnapshot latest;
        bool hasNew = false;
        HWND pendingHwnd = nullptr;
        UINT pendingMsg = 0;
        HANDLE testEnteredSignal = nullptr;
        HANDLE testResumeWait = nullptr;
        std::shared_ptr<void> testLifetime;
    };

    std::shared_ptr<ScanShared> scanSh = std::make_shared<ScanShared>();
    std::thread scanThread;

    std::mutex actMtx;
    std::atomic<bool> applying{false};
    std::atomic<HANDLE> doneEv{nullptr};
    uint64_t nextActGen = 1;
    uint64_t activeActGen = 0;
    bool actCompleted = false;
    StartupToggleReport latestReport;
    std::thread applyThread;

    ~Impl() {
        {
            std::lock_guard<std::mutex> lk(scanSh->mtx);
            scanSh->alive = false;
            scanSh->rescanPending = false;
            scanSh->pendingHwnd = nullptr;
        }
        scanSh->cv.notify_all();
        if (scanThread.joinable()) {
            // H08：正常 10ms 内自然返回；若慢速 Shell/WMI API 挂起超过 100ms，安全有界脱离，绝不阻塞权限交接！
            HANDLE nativeH = reinterpret_cast<HANDLE>(scanThread.native_handle());
            if (nativeH && WaitForSingleObject(nativeH, 100) == WAIT_OBJECT_0) {
                scanThread.join();
            } else {
                scanThread.detach();
            }
        }
        // 写入线程已被 CloseForHandoff 和 WM_CLOSE 严格等待完成后才析构，此处安全 join
        if (applyThread.joinable()) applyThread.join();
    }

    static void runScanLoop(std::shared_ptr<ScanShared> sh) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        try {
            while (true) {
                HANDLE enteredSig = nullptr, resumeWt = nullptr;
                std::shared_ptr<void> syncLifetime;
                {
                    std::unique_lock<std::mutex> lk(sh->mtx);
                    sh->cv.wait(lk, [&]() { return !sh->alive || sh->rescanPending; });
                    if (!sh->alive) {
                        sh->scanning = false;
                        break;
                    }
                    sh->rescanPending = false;
                    sh->scanning = true;
                    ++sh->startedScans;
                    enteredSig = sh->testEnteredSignal;
                    resumeWt = sh->testResumeWait;
                    syncLifetime=std::move(sh->testLifetime);
                    sh->testEnteredSignal = nullptr;
                    sh->testResumeWait = nullptr;
                }
                if (enteredSig) SetEvent(enteredSig);
                if (resumeWt) WaitForSingleObject(resumeWt, 3000);

                StartupSnapshot snap{};
                try {
                    scanRegistryRun(
                        HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", KEY_WOW64_64KEY,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", KEY_WOW64_64KEY,
                        StartupSource::HkcuRun, false, snap.items);
                    scanRegistryRun(
                        HKEY_LOCAL_MACHINE,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", KEY_WOW64_64KEY,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", KEY_WOW64_64KEY,
                        StartupSource::HklmRun, true, snap.items);
                    scanRegistryRun(
                        HKEY_LOCAL_MACHINE,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", KEY_WOW64_32KEY,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run32", KEY_WOW64_64KEY,
                        StartupSource::HklmRun32, true, snap.items);
                    scanStartupFolder(FOLDERID_Startup, HKEY_CURRENT_USER, StartupSource::UserFolder, false, snap.items);
                    scanStartupFolder(FOLDERID_CommonStartup, HKEY_LOCAL_MACHINE, StartupSource::CommonFolder, true, snap.items);
                    scanUwpStartupTasks(snap.items);
                } catch (...) {
                }
                snap.atMs = GetTickCount64();
                snap.loading = false;

                HWND w = nullptr;
                UINT m = 0;
                {
                    std::lock_guard<std::mutex> lk(sh->mtx);
                    sh->latest = std::move(snap);
                    sh->hasNew = true;
                    ++sh->completedScans;
                    if (sh->alive) {
                        w = sh->pendingHwnd;
                        m = sh->pendingMsg;
                    }
                    if (!sh->rescanPending || !sh->alive) sh->scanning = false;
                }
                if (w && m) PostMessageW(w, m, 0, 0);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lk(sh->mtx);
            sh->scanning = false;
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

StartupManager::StartupManager() : p(new Impl) {}
StartupManager::~StartupManager() = default;

bool StartupManager::isScanning() const {
    std::lock_guard<std::mutex> lk(p->scanSh->mtx);
    return p->scanSh->scanning || p->scanSh->rescanPending;
}

uint64_t StartupManager::scanStartedCount() const {
    std::lock_guard<std::mutex> lk(p->scanSh->mtx);
    return p->scanSh->startedScans;
}

uint64_t StartupManager::scanCompletedCount() const {
    std::lock_guard<std::mutex> lk(p->scanSh->mtx);
    return p->scanSh->completedScans;
}

void StartupManager::setScanSyncHooksForTest(HANDLE onScanEnteredSignal, HANDLE onScanResumeWait,
                                             std::shared_ptr<void> lifetime) {
    std::lock_guard<std::mutex> lk(p->scanSh->mtx);
    p->scanSh->testEnteredSignal = onScanEnteredSignal;
    p->scanSh->testResumeWait = onScanResumeWait;
    p->scanSh->testLifetime=std::move(lifetime);
}

void StartupManager::setActionDoneEvent(HANDLE ev) {
    p->doneEv.store(ev);
}

bool StartupManager::isApplying() const {
    return p->applying.load();
}

void StartupManager::scanAsync(HWND notifyHwnd, UINT notifyMsg) {
    {
        std::lock_guard<std::mutex> lk(p->scanSh->mtx);
        if (!p->scanSh->alive) return;
        p->scanSh->pendingHwnd = notifyHwnd;
        p->scanSh->pendingMsg = notifyMsg;
        p->scanSh->rescanPending = true;
        p->scanSh->scanning = true;
        if (!p->scanThread.joinable()) {
            p->scanThread = std::thread(&Impl::runScanLoop, p->scanSh);
        }
    }
    p->scanSh->cv.notify_one();
}

bool StartupManager::pull(StartupSnapshot& out) {
    std::lock_guard<std::mutex> lk(p->scanSh->mtx);
    if (!p->scanSh->hasNew) return false;
    out = std::move(p->scanSh->latest);
    p->scanSh->hasNew = false;
    return true;
}

// R02：全程异常回滚保护（覆盖目标拷贝和线程启动）+ 独立于窗口消息的完成标志供轮询兜底
uint64_t StartupManager::applyEnabledAsync(
    const vector<StartupItem>& verifiedTargets,
    bool enable,
    HWND notifyHwnd,
    UINT notifyMsg,
    bool suppressPostForTest) {
    if (p->applying.exchange(true)) return 0;
    struct BusyRollback {
        Impl* impl;
        bool armed = true;
        ~BusyRollback() {
            if (armed && impl) {
                {
                    std::lock_guard<std::mutex> lk(impl->actMtx);
                    impl->activeActGen = 0;
                    impl->actCompleted = false;
                }
                impl->applying.store(false);
            }
        }
    } guard{p.get(), true};

    try {
        uint64_t gen = 0;
        {
            std::lock_guard<std::mutex> lk(p->actMtx);
            if (p->applyThread.joinable()) return 0;
            gen = p->nextActGen++;
            p->activeActGen = gen;
            p->actCompleted = false;
        }
        vector<StartupItem> copy = verifiedTargets;
        auto* impl = p.get();
        auto scanSh = p->scanSh;
        p->applyThread = std::thread([impl, scanSh, copy = std::move(copy), enable, notifyHwnd, notifyMsg, gen, suppressPostForTest]() {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            StartupToggleReport rep{};
            rep.generation = gen;
            rep.enableRequested = enable;
            try {
                rep = applyEnabledSync(copy, enable);
                rep.generation = gen;
            } catch (...) {
                rep.failedOther = int(copy.size());
            }
            if (SUCCEEDED(hr)) CoUninitialize();
            {
                std::lock_guard<std::mutex> lk(impl->actMtx);
                impl->latestReport = std::move(rep);
                impl->actCompleted = true;
            }
            if (HANDLE dev = impl->doneEv.load()) SetEvent(dev);
            bool aliveNow = false;
            {
                std::lock_guard<std::mutex> lk(scanSh->mtx);
                aliveNow = scanSh->alive;
            }
            if (!suppressPostForTest && aliveNow && notifyHwnd && notifyMsg) {
                PostMessageW(notifyHwnd, notifyMsg, WPARAM(gen), 0);
            }
        });
        guard.armed = false;
        return gen;
    } catch (...) {
        return 0;
    }
}

bool StartupManager::completeAction(uint64_t gen, StartupToggleReport& out) {
    std::thread th;
    bool matched = false;
    {
        std::lock_guard<std::mutex> lk(p->actMtx);
        if (gen == 0 || gen != p->activeActGen || !p->actCompleted) return false;
        out = std::move(p->latestReport);
        p->actCompleted = false;
        p->activeActGen = 0;
        if (p->applyThread.joinable()) th = std::move(p->applyThread);
        matched = true;
    }
    if (th.joinable()) th.join();
    if (matched) p->applying.store(false);
    return matched;
}

// R02：即使 PostMessageW 投递失败丢失，定时器轮询也能无阻塞发现完成标志并回收线程复位 applying！
bool StartupManager::pollCompletedAction(StartupToggleReport& out) {
    uint64_t readyGen = 0;
    {
        std::lock_guard<std::mutex> lk(p->actMtx);
        if (p->actCompleted && p->activeActGen != 0) readyGen = p->activeActGen;
    }
    if (!readyGen) return false;
    return completeAction(readyGen, out);
}

StartupToggleReport StartupManager::applyEnabledSync(const vector<StartupItem>& targets, bool enable) {
    StartupToggleReport rep{};
    rep.enableRequested = enable;
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    uint64_t ft64 = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;

    for (const auto& it : targets) {
        StartupToggleItemResult r{};
        r.id = it.id;
        r.finalEnabled = it.enabled;
        if (it.policyLocked || !it.shortcutVerified) {
            r.err = StartupToggleItemResult::Err::PolicyLocked;
            rep.skippedPolicy++;
            rep.results.push_back(std::move(r));
            continue;
        }
        if (!verifyStartupSourceLive(it)) {
            r.err = StartupToggleItemResult::Err::IdentityMismatch;
            rep.skippedMismatch++;
            rep.results.push_back(std::move(r));
            continue;
        }

        if (it.source == StartupSource::UwpTask) {
            wstring keyPath =
                L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData\\" +
                it.uwpPackageFamily + L"\\" + it.entryName;
            HKEY k = nullptr;
            LSTATUS rc = RegOpenKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k);
            if (rc == ERROR_ACCESS_DENIED) {
                r.err = StartupToggleItemResult::Err::NeedsAdmin;
                rep.failedAdmin++;
                rep.results.push_back(std::move(r));
                continue;
            }
            if (rc != ERROR_SUCCESS) {
                r.err = StartupToggleItemResult::Err::Other;
                rep.failedOther++;
                rep.results.push_back(std::move(r));
                continue;
            }
            DWORD cur = 0, type = 0, cb = sizeof(cur);
            rc = RegQueryValueExW(k, L"State", nullptr, &type, reinterpret_cast<LPBYTE>(&cur), &cb);
            if (rc != ERROR_SUCCESS || type != REG_DWORD || cb != sizeof(DWORD) ||
                !(cur == 0 || cur == 1 || cur == 2)) {
                RegCloseKey(k);
                r.err = StartupToggleItemResult::Err::PolicyLocked;
                rep.skippedPolicy++;
                rep.results.push_back(std::move(r));
                continue;
            }
            DWORD next = enable ? 2u : 1u;
            LSTATUS rcState = RegSetValueExW(k, L"State", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&next), sizeof(next));
            LSTATUS rcOnce = ERROR_SUCCESS;
            if (rcState == ERROR_SUCCESS && enable) {
                DWORD once = 1u;
                rcOnce = RegSetValueExW(k, L"UserEnabledStartupOnce", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&once), sizeof(once));
            }
            // M08：无条件独立执行两项 RegQueryValueExW 回读（彻底消灭短路跳过第二项回读！）
            DWORD readState = cur, stType = 0, stCb = sizeof(readState);
            bool stateReadOk = (RegQueryValueExW(k, L"State", nullptr, &stType, reinterpret_cast<LPBYTE>(&readState), &stCb) == ERROR_SUCCESS &&
                                stType == REG_DWORD && stCb == sizeof(DWORD));
            DWORD readOnce = 0, onceType = 0, onceCb = sizeof(readOnce);
            bool onceReadOk = (RegQueryValueExW(k, L"UserEnabledStartupOnce", nullptr, &onceType, reinterpret_cast<LPBYTE>(&readOnce), &onceCb) == ERROR_SUCCESS &&
                               onceType == REG_DWORD && onceCb == sizeof(DWORD));
            RegCloseKey(k);

            evaluateUwpToggleOutcome(enable, rcState, rcOnce, stateReadOk, readState, onceReadOk, readOnce, r);
            if (r.ok) rep.succeeded++;
            else if (r.err == StartupToggleItemResult::Err::PartialFailure) rep.partialFailed++;
            else if (r.err == StartupToggleItemResult::Err::NeedsAdmin) rep.failedAdmin++;
            else rep.failedOther++;
            rep.results.push_back(std::move(r));
            continue;
        }

        HKEY root = (it.source == StartupSource::HkcuRun || it.source == StartupSource::UserFolder)
                        ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
        const wchar_t* subKey =
            (it.source == StartupSource::HklmRun32)
                ? L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run32"
            : (it.source == StartupSource::UserFolder || it.source == StartupSource::CommonFolder)
                ? L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder"
                : L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

        bool curEn = it.enabled, curEdit = false;
        uint8_t curLead = it.approvedLeadByte;
        readApprovedState(root, subKey, KEY_WOW64_64KEY, it.entryName, curEn, curLead, curEdit);
        if (!curEdit) {
            r.err = StartupToggleItemResult::Err::PolicyLocked;
            rep.skippedPolicy++;
            rep.results.push_back(std::move(r));
            continue;
        }
        const auto bin = buildStartupApprovedBytes(enable, ft64, curLead);
        HKEY k = nullptr;
        LSTATUS rc = RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
        if (rc == ERROR_ACCESS_DENIED) {
            r.err = StartupToggleItemResult::Err::NeedsAdmin;
            rep.failedAdmin++;
            rep.results.push_back(std::move(r));
            continue;
        }
        if (rc != ERROR_SUCCESS) {
            r.err = StartupToggleItemResult::Err::Other;
            rep.failedOther++;
            rep.results.push_back(std::move(r));
            continue;
        }
        rc = RegSetValueExW(k, it.entryName.c_str(), 0, REG_BINARY, bin.data(), DWORD(bin.size()));
        BYTE checkBuf[16]{};
        DWORD cType = 0, cCb = sizeof(checkBuf);
        bool verified = (rc == ERROR_SUCCESS &&
                         RegQueryValueExW(k, it.entryName.c_str(), nullptr, &cType, checkBuf, &cCb) == ERROR_SUCCESS &&
                         cType == REG_BINARY && cCb == 12 && memcmp(checkBuf, bin.data(), 12) == 0);
        RegCloseKey(k);
        if (verified) {
            r.ok = true;
            r.finalEnabled = enable;
            rep.succeeded++;
        } else if (rc == ERROR_ACCESS_DENIED) {
            r.err = StartupToggleItemResult::Err::NeedsAdmin;
            rep.failedAdmin++;
        } else {
            r.err = StartupToggleItemResult::Err::Other;
            rep.failedOther++;
        }
        rep.results.push_back(std::move(r));
    }
    return rep;
}

bool StartupManager::openLocation(const wstring& path) {
    if (path.empty()) return false;
    wstring target = path;
    std::thread([target]() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        try {
            DWORD attr = GetFileAttributesW(target.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES) {
                bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (isDir) {
                    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                } else {
                    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(target.c_str());
                    if (pidl) {
                        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                        ILFree(pidl);
                    } else {
                        wstring param = L"/select,\"" + target + L"\"";
                        ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
                    }
                }
            }
        } catch (...) {
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }).detach();
    return true;
}
