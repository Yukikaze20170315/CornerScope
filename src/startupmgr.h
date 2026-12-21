#pragma once
#include "model.h"
#include <unordered_set>

enum class StartupSource : int {
    HkcuRun = 0,
    HklmRun = 1,
    HklmRun32 = 2,
    UserFolder = 3,
    CommonFolder = 4,
    UwpTask = 5
};

enum class StartupSortCol : int {
    Name = 0,
    Publisher = 1,
    Status = 2,
    Source = 3,
    Path = 4
};
constexpr int StartupColCount = 5;

struct StartupItem {
    wstring id;               // 动态全长稳定唯一标识（无 1024 截断，跨刷新维持选中状态）
    wstring name;             // 友好显示名称
    wstring publisher;        // 发布者/公司名
    wstring command;          // 完整命令行或包信息
    wstring exePath;          // 可执行文件物理路径或目录（供「打开文件所在的位置」和提图标）
    bool pathValid = false;   // 扫描线程预检验结果，UI 线程打开右键菜单 0 磁盘 I/O
    StartupSource source = StartupSource::HkcuRun;
    wstring entryName;        // 注册表值名 / 启动文件夹文件名 / UWP TaskId
    wstring uwpPackageFamily; // 仅 UwpTask 使用
    wstring uwpRelExe;        // H06：UWP 清单声明的相对 Executable，纳入身份一致性校验
    bool shortcutVerified = true; // H06：.lnk 快捷方式目标与完整参数确已无截断解析
    uint8_t approvedLeadByte = 0x02;
    bool enabled = true;
    bool policyLocked = false;// 组策略锁定、读失败、解析未确认或未知异常编码，禁止修改
    bool needsAdmin = false;
    array<uint32_t, 256> icon{};
    bool hasIcon = false;
};

struct StartupSnapshot {
    ULONGLONG atMs = 0;
    bool loading = false;
    vector<StartupItem> items;
};

struct StartupContextState {
    bool canEnable = false;
    bool canDisable = false;
    bool canOpenLocation = false;
    bool blockedByAdmin = false;
    bool blockedByPolicy = false;
    wstring openPath;
    vector<wstring> targetIds;
    vector<StartupItem> snapshotTargets;
};

struct StartupToggleItemResult {
    wstring id;
    bool ok = false;
    bool finalEnabled = false;
    bool stateVerified = false;
    bool onceVerified = false;
    enum class Err { None = 0, NeedsAdmin, PolicyLocked, IdentityMismatch, PartialFailure, Other } err = Err::None;
};

struct StartupToggleReport {
    uint64_t generation = 0;
    bool enableRequested = true;
    int succeeded = 0;
    int partialFailed = 0;
    int failedAdmin = 0;
    int skippedPolicy = 0;
    int skippedMismatch = 0;
    int failedOther = 0;
    vector<StartupToggleItemResult> results;
};

wstring makeStartupItemId(StartupSource src, const wstring& keyText);
const wchar_t* startupSourceLabel(StartupSource src);

bool parseStartupApprovedState(const BYTE* data, size_t len, bool& outEnabled, uint8_t& outLeadByte, bool& outEditable);
array<BYTE, 12> buildStartupApprovedBytes(bool enable, uint64_t fileTime100ns, uint8_t origLeadByte = 0x02);
wstring extractExeFromCommand(const wstring& cmd);

// M07：Windows 原生 XmlLite 严格区分大小写命名空间白名单 + 完整父子层次 + EOF 语法完好性校验
bool findUwpStartupTaskInManifest(
    const std::string& manifestXml,
    const wstring& taskId,
    wstring& outRelExe);

bool readUwpManifestDisplayMetadata(
    const std::string& manifestXml,
    wstring& outDisplayName,
    wstring& outPublisher);

// M08：UWP 双项写入与双项无短路回读结果的统一状态裁决（供执行与故障注入测试共用）
void evaluateUwpToggleOutcome(
    bool enableRequested,
    LSTATUS rcState,
    LSTATUS rcOnce,
    bool stateReadOk,
    DWORD readState,
    bool onceReadOk,
    DWORD readOnce,
    StartupToggleItemResult& outResult);

vector<int> sortStartupIndices(const vector<StartupItem>& items, StartupSortCol col, bool asc);

StartupContextState evaluateStartupContext(
    const vector<StartupItem>& items,
    const std::unordered_set<wstring>& selectedIds,
    bool isAdmin);

// H06：按稳定 ID 匹配并逐字段核验 source/entryName/uwpPackageFamily/uwpRelExe/command/shortcutVerified
vector<StartupItem> resolveVerifiedStartupTargets(
    const vector<StartupItem>& currentItems,
    const vector<StartupItem>& lockedTargets,
    bool forWrite = true);

// R02/H08/M09：有界扫描线程隔离 + 受控代次写入线程 + 完成消息丢失轮询兜底
class StartupManager {
    struct Impl;
    std::unique_ptr<Impl> p;
public:
    StartupManager();
    ~StartupManager();
    StartupManager(const StartupManager&) = delete;
    StartupManager& operator=(const StartupManager&) = delete;

    void scanAsync(HWND notifyHwnd, UINT notifyMsg);
    bool pull(StartupSnapshot& out);
    bool isScanning() const;
    uint64_t scanStartedCount() const;
    uint64_t scanCompletedCount() const;
    void setScanSyncHooksForTest(HANDLE onScanEnteredSignal, HANDLE onScanResumeWait,
                                 std::shared_ptr<void> lifetime = {});
    void setActionDoneEvent(HANDLE ev); // P1-06/R02：无需额外定时器的完成事件唤醒通道

    // R02：启动受控异步写入并返回单调代次号（0 表示已有写入进行中）
    uint64_t applyEnabledAsync(
        const vector<StartupItem>& verifiedTargets,
        bool enable,
        HWND notifyHwnd,
        UINT notifyMsg,
        bool suppressPostForTest = false);
    // 消费匹配代次的完成通知并安全回收托管线程
    bool completeAction(uint64_t gen, StartupToggleReport& out);
    // R02：PostMessageW 投递失败时的定时兜底回收（非阻塞检查完成标志，已结束则回收线程并复位 applying）
    bool pollCompletedAction(StartupToggleReport& out);
    bool isApplying() const;

    static StartupToggleReport applyEnabledSync(const vector<StartupItem>& targets, bool enable);
    static bool openLocation(const wstring& path);
};
