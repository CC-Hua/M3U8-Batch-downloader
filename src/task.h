#pragma once
#include "common.h"
#include "m3u8.h"

enum class TaskState : int {
    Waiting = 0,
    Parsing = 1,
    Downloading = 2,
    Merging = 3,
    Done = 4,
    Failed = 5,
    Canceled = 6,
    Paused = 7
};
enum MergeMode : int {
    MergeMP4 = 0,
    MergeFLV = 1,
    MergeTS = 2,
    MergeRAW = 3,
    MergeNone = 4
};
struct SegmentView {
    std::wstring name;
    std::wstring status;
    int progress = 0;              // 0-10000，万分之一为基准，显示为两位小数百分比
    std::wstring pct = L"0.00%";
};
struct TaskOptions {
    bool ignoreFailed = true;
    bool verifySegments = false;
    bool forceBuiltin = false;
    bool manualVariant = false;
    bool preMerge = true;
    bool keepCache = false;
    bool noValidation = false;
    bool decryptEnabled = true;
    bool decryptEcb = false;
    bool postEnabled = false;
    bool postOnlyAfterAll = false;
    bool shutdownWhenDone = false;
    bool sleepWhenDone = false;
    int mergeMode = MergeMP4;
    int concatMode = 0; // 0 auto, 1 force, 2 disable, 3 no pre-merge
    int segmentThreads = 8;
    int retries = 3;
    std::wstring proxy;
    std::wstring customKey;       // hex or base64
    std::wstring outputDir;       // empty -> exeDir\output
    std::wstring ffmpegPath;      // empty -> exeDir\ffmpeg.exe or PATH
    std::wstring postCommand;
    std::vector<std::wstring> headers;
};

class DownloadTask {
public:
    DownloadTask(int id, const std::wstring& name, const std::wstring& url, const TaskOptions& opt);
    ~DownloadTask();
    void Start();
    void Cancel();
    void Pause();
    void Resume();
    // 失败/取消的任务重新入队时调用：回收已退出的 worker，把状态重置为“等待中”，
    // 由调度器（PumpTasks/StartTask）在有空槽位时重新执行。
    void PrepareRerun();
    void JoinIfFinished();
    bool JoinFor(int ms);
    bool HasWorker() const { return worker_.Joinable(); }
    bool IsRunning() const;
    bool IsPaused() const { return paused_.load(); }
    void SetAutoStart(bool v) { autoStart_ = v; }
    bool AutoStart() const { return autoStart_; }
    void SetParentId(int id) { parentId_ = id; }
    int ParentId() const { return parentId_; }
    bool IsAudioChild() const { return parentId_ > 0; }
    // 任务线程退出后回调（由 UI 线程用于立即调度下一个任务）。
    void SetOnFinished(std::function<void()> cb) { onFinished_ = std::move(cb); }
    // 主任务解析到 #EXT-X-MEDIA 独立音轨后，由 UI 线程取走并生成 <name>_audio 子任务。
    bool TakePendingAudio(std::wstring& name, std::wstring& url);
    TaskOptions Options() const;
    int Id() const { return id_; }
    std::wstring Name() const;
    void SetName(const std::wstring& n);
    std::wstring Url() const;
    TaskState State() const { return (TaskState)state_.load(); }
    int Progress() const { return progress_.load(); }
    int Completed() const { return completed_.load(); }
    int Total() const { return total_.load(); }
    int FailedSegments() const { return failedSegments_.load(); }
    ULONGLONG DownloadedBytes() const;
    ULONGLONG NetworkBytes() const { return networkBytes_.load(); }
    std::wstring Message() const;
    std::vector<SegmentView> Segments() const;
    std::vector<std::wstring> TaskLogSnapshot() const;
    int LogVersion() const { return logVersion_.load(); }
    std::wstring FinalPath() const;
    std::wstring TempDir() const;
    std::wstring KeyId() const;
    std::wstring KeyHex() const;
    void SetOutputDir(const std::wstring& dir);
    void SetPostConfig(bool enabled, bool onlyAfterAll, const std::wstring& command);
    void SetSegmentThreads(int n);
    bool PauseForLimit();
    bool IsLimitPaused() const { return limitPaused_; }
    void MarkDone(const std::wstring& msg);
    bool IsFailed() const { return State() == TaskState::Failed; }
    bool IsDone() const { return State() == TaskState::Done; }
    bool IsActive() const;
    void SetSelectedVariant(const std::wstring& url) { selectedVariant_ = url; }
    std::wstring SelectedVariant() const { return selectedVariant_; }
    // 只读取顶层播放列表，用于“手动选择码流”在启动前列出可选码流。
    bool ProbeVariants(std::vector<M3U8Variant>& variants, std::wstring& err);
    void AppendTaskLog(const std::wstring& line);

private:
    void Run();
    void RunInternal();
    void SetState(TaskState s);
    void SetMessage(const std::wstring& s);
    void SetProgress(int p);
    void SetSegments(std::vector<SegmentView>&& segs);
    void UpdateSegment(int index, const std::wstring& status, int progress);
    void WaitWhilePaused();
    void WaitForNetwork();
    void LogLine(const std::wstring& s);
    std::wstring ResolveOutputDir() const;
    std::string FetchPlaylistText(const std::wstring& url, std::wstring& finalUrl, std::vector<std::wstring>& headers, std::wstring& err);
    bool FetchPlaylist(const std::wstring& url, M3U8Playlist& pl, std::wstring& err, int depth = 0);
    bool DownloadKey(const std::wstring& uri, std::vector<uint8_t>& key, std::wstring& err);
    bool DownloadSegment(const M3U8Segment& seg, const std::wstring& path, std::vector<uint8_t>* key, std::wstring& err, std::function<void(int)> progressCb = nullptr);
    bool MergeFiles(const std::vector<std::wstring>& files, std::wstring& outPath, std::wstring& err, bool hasInitSegment = false);
    bool RunFFmpeg(const std::wstring& args, const std::wstring& workDir, std::wstring& err);

    int id_;
    std::wstring name_;
    std::wstring url_;
    TaskOptions opt_;
    std::wstring selectedVariant_;
    mutable Mutex mu_;
    std::wstring message_;
    std::vector<SegmentView> segments_;
    std::wstring finalPath_;
    std::wstring tempDir_;
    std::wstring keyId_;
    std::wstring keyHex_;
    std::wstring audioUrl_;
    std::wstring audioName_;
    bool audioPending_ = false;
    int parentId_ = 0;
    std::vector<std::wstring> taskLog_;
    std::atomic<int> logVersion_{ 0 };
    std::atomic<int> state_{ (int)TaskState::Waiting };
    std::atomic<int> progress_{ 0 };
    std::atomic<int> completed_{ 0 };
    std::atomic<int> total_{ 0 };
    std::atomic<int> failedSegments_{ 0 };
    std::atomic<ULONGLONG> networkBytes_{ 0 };
    std::atomic<bool> cancel_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<int> segmentWorkers_{ 8 };
    bool limitPaused_ = false;
    bool autoStart_ = false;
    std::function<void()> onFinished_;
    Thread worker_;
    std::map<std::wstring, std::vector<uint8_t>> keyCache_;
    Mutex keyMu_;
    int pluginIndex_ = -1;   // 接管此任务的插件序号（由“解析地址”确定）
};

bool RunProcessHidden(const std::wstring& commandLine, const std::wstring& workDir, DWORD& exitCode, std::wstring& err);
std::wstring ExpandPostCommand(const std::wstring& tmpl, const std::wstring& basePath,
    const std::wstring& outPath, const std::wstring& filePath, const std::wstring& fileName,
    const std::wstring& keyId, const std::wstring& keyHex);
void SetSpeedLimitKB(int kb);
int GetSpeedLimitKB();
// 网络状态识别开关（“高级 → 禁用网络状态识别”取反后传入）。
void SetNetworkDetectEnabled(bool enabled);
bool IsNetworkDetectEnabled();
bool IsNetworkOnline();
