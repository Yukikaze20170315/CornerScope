#pragma once
#include "model.h"
#include <functional>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>

enum class ProcCategory : int { App = 0, Background = 1, Windows = 2 };

enum class ProcSortCol : int {
    Name = 0,
    Cpu = 1,
    Mem = 2,
    Disk = 3,
    Net = 4,
    Gpu = 5,
    GpuVram = 6,
    GpuEngine = 7
};
constexpr int ProcColCount = 8;

// 不可变进程身份句柄参数（杜绝 PID 复用误杀、旧下标错位与跨会话误操作）
struct ProcTarget {
    DWORD pid = 0;
    uint64_t createTime = 0; // FILETIME 100ns 创建时间，执行前用 GetProcessTimes 强制核验
    DWORD sessionId = 0;
    wstring imageLower;
    bool isExplorer = false;
    bool isShellExplorer = false; // 经 GetShellWindow() 核实为当前登录会话真正桌面外壳
    bool isProtected = false;     // IsProcessCritical / PPL / 硬保护名单 / 自身及子孙 / 跨会话 / 探测失败
    bool isCriticalWarn = false;  // 需二次确认的系统组件（如非关键 svchost/dwm）
    bool isSelf = false;
};

struct ProcItem {
    DWORD pid = 0;
    DWORD parentPid = 0;
    DWORD sessionId = 0;
    uint64_t createTime = 0;
    wstring imageName;      // 如 chrome.exe
    wstring imageLower;
    wstring displayName;    // 如 Google Chrome / Windows 资源管理器
    wstring exePath;        // 完整磁盘路径（无权限或内核虚拟进程为空）
    wstring groupKey;       // 包含 sessionId 的聚合键，避免跨会话合并
    ProcCategory category = ProcCategory::Background;
    bool isWindows = false;
    bool isProtected = false;
    bool isCriticalWarn = false;
    bool isSelf = false;
    bool isExplorer = false;
    bool isShellExplorer = false;
    bool hasVisibleWindow = false;
    double cpuPct = 0.0;        // 0..100（按 ALL_PROCESSOR_GROUPS 归一化）
    double memMB = 0.0;         // 专用工作集（MB）
    double diskBps = 0.0;       // 字节/秒（管理员下 ETW 物理盘读写，普通权限回退系统 I/O）
    double netBps = NA;         // 字节/秒（管理员下 ETW TCP/UDP 实时速率；普通权限或 ETW 异常为 NA）
    double gpuPct = 0.0;        // 0..100
    double vramMB = NA;         // 仅已确认独立显卡物理 VRAM 实际驻留量（无独显或未就绪为 NA 显示 —）
    wstring gpuEngine;          // 如 "GPU 0 - 3D" / "GPU 0 - Video Encode"
    array<uint32_t, 256> icon{}; // 16x16 BGRA 像素缓存
    bool hasIcon = false;

    ProcTarget toTarget() const {
        return {pid, createTime, sessionId, imageLower, isExplorer, isShellExplorer,
                isProtected, isCriticalWarn, isSelf};
    }
};

struct ProcGroup {
    wstring key;
    wstring name;
    wstring exePath;
    DWORD sessionId = 0;
    ProcCategory category = ProcCategory::Background;
    bool isExplorer = false;
    bool isShellExplorer = false;
    bool isProtected = false;
    bool isCriticalWarn = false;
    bool isSelf = false;
    double cpuPct = 0.0;
    double memMB = 0.0;
    double diskBps = 0.0;
    double netBps = NA;
    double gpuPct = 0.0;
    double vramMB = NA;
    wstring gpuEngine;
    array<uint32_t, 256> icon{};
    bool hasIcon = false;
    vector<ProcItem> children;
};

struct ProcFlatRow {
    enum class Kind : int { Header = 0, Group = 1, Child = 2 };
    Kind kind = Kind::Group;
    ProcCategory category = ProcCategory::App;
    int headerCount = 0;
    wstring selectKey;          // 稳定选中标识："G:<groupKey>" 或 "P:<pid>:<createTime>"
    wstring groupKey;
    wstring name;
    wstring exePath;
    DWORD pid = 0;
    uint64_t createTime = 0;
    DWORD sessionId = 0;
    int childCount = 0;
    bool expanded = false;
    bool stale = false;         // 冻结期间该行对应进程已退出时标记失效，禁参与操作
    bool isExplorer = false;
    bool isShellExplorer = false;
    bool isProtected = false;
    bool isCriticalWarn = false;
    bool isSelf = false;
    double cpuPct = 0.0;
    double memMB = 0.0;
    double diskBps = 0.0;
    double netBps = NA;
    double gpuPct = 0.0;
    double vramMB = NA;
    wstring gpuEngine;
    array<uint32_t, 256> icon{};
    bool hasIcon = false;
    vector<ProcTarget> targets;
};

struct ProcSnapshot {
    ULONGLONG atMs = 0;
    uint64_t sessionGen = 0;    // P0-B：标识本快照归属的采样代次，可严格证明新帧来自新重启线程而非旧线程尾帧
    int totalProcesses = 0;
    bool etwActive = false;     // 实时 ETW 正在健康消费
    bool enginesReady = false;  // A valid interval is required before displaying 0%.
    bool vramSupported = false; // 存在已确认的独立显卡且物理显存计数器可用
    double totalCpuPct = 0.0;
    double totalMemPct = 0.0;
    double totalDiskBps = 0.0;
    double totalNetBps = NA;
    double totalGpuPct = 0.0;
    double totalVramMB = NA;
    vector<ProcGroup> groups;
};

struct ProcContextState {
    bool canExpand = false;
    bool canCollapse = false;
    bool showCollapseLabel = false;
    bool isRestartExplorer = false; // 原始意图非批量且单选当前桌面 Shell explorer.exe 时变为「重新启动」
    bool canEndTask = false;
    bool hasCriticalWarn = false;
    bool skippedShellInBatch = false; // 批量多选包含桌面外壳时已自动排除
    bool canOpenLocation = false;
    wstring openPath;
    ProcTarget shellTarget{};
    vector<ProcTarget> targets;
    vector<wstring> toggleGroupKeys;
};

vector<ProcFlatRow> buildProcDisplayRows(
    const ProcSnapshot& snap,
    ProcSortCol sortCol,
    bool sortAsc,
    const std::unordered_set<wstring>& expandedGroups,
    const std::unordered_map<wstring, vector<ProcTarget>>* frozenGroupTargets = nullptr);

void refreshFrozenProcRows(vector<ProcFlatRow>& rows, const ProcSnapshot& snap);

// H04：独立接收 selectionWasBatch，失效行自动清理绝不会将批量意图退化为单选重启 Shell！
ProcContextState evaluateProcContext(
    const vector<ProcFlatRow>& rows,
    const std::unordered_set<wstring>& selectedKeys,
    bool selectionWasBatch = false);

ProcCategory classifyProcess(
    const wstring& imageLower,
    const wstring& pathLower,
    const wstring& winDirLower,
    bool hasVisibleWindow,
    bool isKernelVirtual,
    bool isExplorerWithFolder);

bool verifyProcessIdentity(HANDLE hProcess, const ProcTarget& target, DWORD currentSessionId);

bool evaluateProtectionLevelResult(bool querySucceeded, DWORD protectionLevel, bool& outPpl);

// M11：零提前容差，事件时间戳早于进程/线程创建时间即刻舍弃
bool isEtwEventTimestampValidForProcess(uint64_t procCreateTime100ns, uint64_t eventTime100ns);

// H04/H05：统一恢复策略与可注入测试的 Explorer 重启/恢复状态机
enum class ShellRecoveryDecision : int {
    AbortBeforeTerminate = 0,
    WaitAndRecoverWithHeldToken = 1,
    WaitAndRecoverDirect = 2
};
ShellRecoveryDecision decideExplorerRecoveryPlan(
    PrivState privState,
    bool hasValidShellPid,
    bool shellPidMatchesTarget,
    bool shellUserAndElevVerified,
    bool hasHeldLinkedToken,
    bool defaultElevMatchesShell);

struct ExplorerRestartFlowOps {
    std::function<bool()> terminateOld;
    std::function<bool(DWORD waitMs)> waitOldExit;
    std::function<bool()> isNewShellReady;
    std::function<bool(wstring* errOut)> launchShell;
    std::function<void(DWORD ms)> sleepMs;
};
struct ExplorerRestartFlowResult {
    bool terminatedOld = false;
    bool recovered = false;
    bool launchCallSucceeded = false;
    int launchAttempts = 0;
    wstring reason;
};
ExplorerRestartFlowResult runExplorerRestartFlow(
    ShellRecoveryDecision plan,
    const ExplorerRestartFlowOps& ops);

// H05：可注入令牌准备与释放生命周期（含目标用户 SID 提取与校验）的恢复前置检查
struct ExplorerRecoveryPrepOps {
    std::function<PrivState()> queryPriv;
    std::function<bool(TOKEN_ELEVATION_TYPE&)> queryElevType;
    std::function<bool(DWORD shellPid, bool expectElev)> verifySelfMatchesShell;
    std::function<bool(uintptr_t& outLinkedTok)> acquireLinkedNonElevToken;
    std::function<bool(uintptr_t linkedTok, uintptr_t& outPrimaryDup)> duplicateToPrimary;
    std::function<bool(DWORD shellPid, uintptr_t primaryTok)> verifyTokenMatchesShell;
    std::function<bool(uintptr_t refTok, vector<BYTE>& outSidBytes)> extractTargetSid;
    std::function<void(uintptr_t tok)> releaseToken;
};
ShellRecoveryDecision prepareExplorerRecoveryWithOps(
    DWORD shellPid,
    DWORD targetPid,
    const ExplorerRecoveryPrepOps& ops,
    uintptr_t& outHeldPrimaryTok,
    vector<BYTE>* outExpectedSidBytes = nullptr,
    wstring* reasonOut = nullptr);

// H05：新 Shell 身份复验核心（空 SID 或无效 SID 一律拒放，绝不跳过比对！）
bool verifyNewShellIdentityMatch(
    DWORD prevShellPid,
    DWORD newShellPid,
    DWORD expectedSessionId,
    DWORD actualSessionId,
    bool expectedElevated,
    bool actualElevated,
    const vector<BYTE>& expectedSidBytes,
    const vector<BYTE>& actualSidBytes);

struct EtwLifecycle {
    ULONG startResult=ERROR_IO_PENDING,stopResult=ERROR_IO_PENDING;
    uint64_t created=0,rollbackTarget=0,stopCalls=0,queryErrors=0;
    bool rollbackConfirmed=false,rollbackFailureInjected=false;
};

#ifdef SCOPE_VERIFY
struct MetaCacheChecks { bool loaded=false,replaced=false,missing=false,recovered=false,stopped=false,resources=false; };
MetaCacheChecks verifyProcMetaCache(const wstring& scratch);
#endif

// H08/M03/P0-01/P0-A/P0-F：仅 verifyMode 下启用的确定性并发同步点与故障注入钩子
struct ProcMgrTestHooks {
    // 复制钩子时一同保有事件，直到最后一个等待者和发信号者释放快照。
    std::shared_ptr<void> lifetime;
    HANDLE onCoordinatorClean=nullptr;
    ULONG injectPostStopQueryError=ERROR_SUCCESS;
    HANDLE onEnterStartingSignal = nullptr;
    HANDLE onEnterStartingWait = nullptr;
    HANDLE onEnterStoppingSignal = nullptr;
    HANDLE onEnterStoppingWait = nullptr;
    HANDLE onSampleBlockSignal = nullptr;
    HANDLE onSampleBlockWait = nullptr;
    HANDLE onBeforeStartTraceSignal = nullptr;
    HANDLE onBeforeStartTraceWait = nullptr;
    HANDLE onAfterFinalCancelCheckSignal = nullptr; // P0-3：最终取消许可之后、StartTraceW 之前的精确调度窗口同步点
    HANDLE onAfterFinalCancelCheckWait = nullptr;
    HANDLE onConsumerExitBlockWait = nullptr;
    HANDLE onWaitDoneSignal = nullptr;      // P1-B：任一阻塞同步点退出后置位，彻底杜绝测试提前关闭裸等待句柄
    bool injectEtwNotClean = false;
    bool injectOldSessionCleanupFail = false;
    bool injectRollbackCleanupFail = false;
    ULONG injectOldSessionQueryError = ERROR_SUCCESS; // P0-F：注入真实 QUERY 错误码走完整错误处理分支
};

// L04/M10：严格 Perflib VRAM 与 GPU 引擎块校验（要求名称 NUL、8 字节对齐且精确消费 cur == end）
bool parsePerflibVramMultiBlock(
    const BYTE* base,
    DWORD retSize,
    const std::unordered_set<uint64_t>& discreteLuids,
    std::unordered_map<DWORD, double>& outPidVramMB);

bool validatePerflibEngineMultiBlock(
    const BYTE* base,
    DWORD retSize);

// R03：故障注入验证中途查询失败时清空差分历史且不推进时间基准
bool verifyR03QueryFailureResetsBaseline();

class ProcessManager {
    struct Impl;
    std::unique_ptr<Impl> p;
    friend bool verifyR03QueryFailureResetsBaseline();
public:
    explicit ProcessManager(bool verifyMode = false);
    ~ProcessManager();
    ProcessManager(const ProcessManager&) = delete;
    ProcessManager& operator=(const ProcessManager&) = delete;

    void setHardware(const vector<GpuInfo>& gpus, double ramTotalMB);
    void setActive(bool active, HWND notifyHwnd, UINT notifyMsg);
    bool stopAndWaitBounded(DWORD waitMs = 400);  // H08：非永久停采并等待协调器确认停机至 Stopped 且资源完全清理
    bool prepareForHandoff(DWORD waitMs = 400);   // P0-02：冻结后续启动、撤销未消费请求并确认线程与 ETW 全部停稳
    void cancelHandoffHold();                     // 交接拒绝后解除冻结，允许正常重新激活
    bool stopForShutdown(DWORD waitMs = 400);     // M03：永久停机并等待协调器确认启动中止/回收与 ETW 消失
    bool isActive() const;
    bool isWorkerRunning() const;
    bool isStopped() const;                       // M03：状态机确已回到 Stopped
    bool isStopping() const;
    bool isStarting() const;
    bool isEtwFullyClean() const;                 // M02：会话消失 && 消费句柄关闭 && 消费线程退出
    bool isEtwHealthy() const;                    // P0-I：实时反映本代消费线程存活健康状态
    wstring etwSessionName() const;
    uint64_t etwEventsLost() const;
    ULONG etwLastError() const;
    bool etwSessionConfirmedGone() const;
    uint64_t etwStartTraceCallCount() const;      // P0-F：验证创建前取消确实零次调用 StartTraceW
    uint64_t etwConsumerTimeoutCount() const;     // P0-A：仅当 WaitForSingleObject 返回 WAIT_TIMEOUT 才递增
    uint64_t etwConsumerTimeoutWaitMs() const;    // P0-A：累计真实消费者等待超时毫秒数
    uint64_t etwConsumerWaitErrorCount() const;   // P0-A：独立记录非超时等待失败/无效句柄次数
    uint64_t etwRetainedSessionHandle() const;    // P0-F：验证回滚失败保留的句柄在重试清理中被准确消费清零
    EtwLifecycle etwLifecycle() const;
    uint64_t etwLastStoppedHandle() const;        // P0-F：记录最后一次实际传给 ControlTraceW(STOP) 的会话句柄值
    uint64_t workerStartCount() const;            // P0-01：验证采样超时期间绝不启动第二个采样线程
    void setTestHooksForVerify(const ProcMgrTestHooks& hooks);
    bool pull(std::shared_ptr<const ProcSnapshot>& out);
    bool pull(ProcSnapshot& out);
    void requestImmediateRefresh();

    struct ActionReport {
        int succeeded = 0;
        int skippedProtected = 0;
        int skippedMismatch = 0;
        int failed = 0;
        bool restartedExplorer = false;
    };
    static ActionReport terminateTargets(const vector<ProcTarget>& targets);
    static bool restartExplorer(const ProcTarget& shellTarget, wstring* reasonOut = nullptr);
    static bool hasPendingShellRecovery();
    static bool recoverDesktopShell(wstring* reasonOut = nullptr);
    static void setPendingShellRecoveryForTest(bool active);
    static bool openFileLocation(const wstring& path);
};
