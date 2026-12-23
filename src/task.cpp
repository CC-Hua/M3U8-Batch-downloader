#include "task.h"
#include "http_client.h"
#include "aes.h"
#include "aria2_client.h"
#include "plugin_bridge.h"
#include <sstream>
#include <ctime>
#include <cstring>

// 不直接包含 wininet.h：工程同时使用 winhttp.h，两者的部分类型在 MinGW 下冲突。
// 这里按需从系统 wininet.dll 取 InternetGetConnectedState，失败时按“有网络”处理，避免阻塞任务。
typedef BOOL (WINAPI* InternetGetConnectedStateFn)(LPDWORD, DWORD);
static InternetGetConnectedStateFn LoadInternetGetConnectedState() {
    static InternetGetConnectedStateFn fn = []() -> InternetGetConnectedStateFn {
        HMODULE mod = LoadLibraryW(L"wininet.dll");
        if (!mod) return nullptr;
        FARPROC raw = GetProcAddress(mod, "InternetGetConnectedState");
        InternetGetConnectedStateFn loaded = nullptr;
        static_assert(sizeof(loaded) == sizeof(raw), "unexpected function pointer size");
        std::memcpy(&loaded, &raw, sizeof(loaded));
        return loaded;
    }();
    return fn;
}

static std::atomic<bool> g_networkDetectEnabled{ true };
void SetNetworkDetectEnabled(bool enabled) {
    g_networkDetectEnabled.store(enabled);
}
bool IsNetworkDetectEnabled() {
    return g_networkDetectEnabled.load();
}
bool IsNetworkOnline() {
    if (!g_networkDetectEnabled.load()) return true;
    auto fn = LoadInternetGetConnectedState();
    if (!fn) return true;
    DWORD flags = 0;
    return fn(&flags, 0) != FALSE;
}

// 下载临时目录统一放到主程序同级 Cache 下，目录名采用原版的 10 位 Unix 秒时间戳。
// 原版任务是串行执行的；这里保留多任务能力，但同一秒启动多个任务时，后启动的任务
// 等到下一秒再建目录，保证不会共用临时目录，也不在名称里追加非数字后缀。
static std::wstring CacheStampUnix() {
    return std::to_wstring(static_cast<long long>(std::time(nullptr)));
}
static std::wstring CreateCacheTaskDir(std::wstring& err) {
    static Mutex cacheMu;
    Guard lk(cacheMu);
    std::wstring root = JoinPath(GetExeDir(), L"Cache");
    if (!EnsureDir(root)) {
        err = L"无法创建 Cache 目录：" + root;
        return L"";
    }
    for (int tries = 0; tries < 120; ++tries) {
        std::wstring dir = JoinPath(root, CacheStampUnix());
        if (CreateDirectoryW(dir.c_str(), nullptr) != FALSE) return dir;
        DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS) {
            err = L"无法创建临时目录：" + dir;
            return L"";
        }
        Sleep(100);
    }
    err = L"无法分配唯一的 Cache 临时目录";
    return L"";
}

static Mutex g_speedMu;
static int64_t g_speedLimitBps = 0;
static double g_speedTokens = 0.0;
static ULONGLONG g_speedLast = 0;

void SetSpeedLimitKB(int kb) {
    Guard lk(g_speedMu);
    g_speedLimitBps = (int64_t)std::max(0, kb) * 1024;
    g_speedTokens = 0.0;
    g_speedLast = GetTickCount64();
}
int GetSpeedLimitKB() {
    Guard lk(g_speedMu);
    return (int)(g_speedLimitBps / 1024);
}
static void ThrottleBytes(int64_t bytes) {
    if (bytes <= 0) return;
    while (true) {
        int64_t waitMs = 0;
        {
            Guard lk(g_speedMu);
            if (g_speedLimitBps <= 0) return;
            ULONGLONG now = GetTickCount64();
            if (g_speedLast == 0) g_speedLast = now;
            double elapsed = (double)(now - g_speedLast) / 1000.0;
            g_speedLast = now;
            g_speedTokens += elapsed * (double)g_speedLimitBps;
            double cap = (double)g_speedLimitBps * 0.25;
            if (cap < 1.0) cap = 1.0;
            if (g_speedTokens > cap) g_speedTokens = cap;
            if (g_speedTokens >= (double)bytes) {
                g_speedTokens -= (double)bytes;
                return;
            }
            double need = ((double)bytes - g_speedTokens) / (double)g_speedLimitBps;
            waitMs = (int64_t)(need * 1000.0);
            if (waitMs < 1) waitMs = 1;
            if (waitMs > 1000) waitMs = 1000;
        }
        Sleep((DWORD)waitMs);
    }
}

static std::wstring Base64OrHexKey(const std::wstring& s, bool& ok) {
    ok = false;
    std::wstring t = TrimW(s);
    if (t.empty()) return L"";
    // hex 32 chars
    std::wstring h = t;
    if (h.size() >= 2 && h[0] == L'0' && (h[1] == L'x' || h[1] == L'X')) h = h.substr(2);
    if (h.size() == 32 && h.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos) {
        ok = true;
        return h;
    }
    // base64 raw -> hex
    std::string b = Base64Decode(WideToUtf8(t));
    if (b.size() == 16) {
        std::string hex;
        for (unsigned char c : b) { char buf[8]; sprintf_s(buf, "%02x", c); hex += buf; }
        ok = true;
        return Utf8ToWide(hex);
    }
    return L"";
}
static std::wstring UrlExtension(const std::wstring& url) {
    std::wstring p = url;
    size_t q = p.find(L'?'); if (q != std::wstring::npos) p = p.substr(0, q);
    size_t slash = p.find_last_of(L"/\\");
    std::wstring name = slash == std::wstring::npos ? p : p.substr(slash + 1);
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return L".ts";
    std::wstring ext = ToLowerW(name.substr(dot));
    if (ext == L".ts" || ext == L".m4s" || ext == L".mp4" || ext == L".aac" || ext == L".m4a" || ext == L".key") return ext;
    return L".ts";
}
static std::wstring BaseNameFromUrl(const std::wstring& url) {
    std::wstring p = url;
    size_t q = p.find(L'?'); if (q != std::wstring::npos) p = p.substr(0, q);
    size_t slash = p.find_last_of(L"/\\");
    std::wstring name = slash == std::wstring::npos ? p : p.substr(slash + 1);
    if (name.empty()) name = L"m3u8_task";
    return SanitizeFileName(name);
}
static bool FindFFmpeg(const TaskOptions& opt, std::wstring& ff) {
    if (!opt.ffmpegPath.empty() && FileExists(opt.ffmpegPath)) { ff = opt.ffmpegPath; return true; }
    std::wstring local = JoinPath(GetExeDir(), L"ffmpeg.exe");
    if (FileExists(local)) { ff = local; return true; }
    wchar_t buf[MAX_PATH * 2] = {};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, _countof(buf), buf, nullptr) > 0) { ff = buf; return true; }
    return false;
}

DownloadTask::DownloadTask(int id, const std::wstring& name, const std::wstring& url, const TaskOptions& opt)
    : id_(id), name_(name), url_(url), opt_(opt) {
    segmentWorkers_ = std::max(1, std::min(opt.segmentThreads, 64));
    if (name_.empty()) name_ = BaseNameFromUrl(url);
    message_ = L"等待中";
}
DownloadTask::~DownloadTask() {
    cancel_ = true;
    if (worker_.Joinable()) worker_.Join();
}
void DownloadTask::Start() {
    if (worker_.Joinable()) {
        TaskState s = State();
        if (s == TaskState::Done || s == TaskState::Failed || s == TaskState::Canceled) worker_.Join();
        else return;
    }
    cancel_ = false;
    paused_ = false;
    limitPaused_ = false;
    completed_ = 0;
    progress_ = 0;
    failedSegments_ = 0;
    // 在创建线程前先切到“解析中”：调度器在 Start() 返回后就能把该任务计入并发槽位，
    // 避免同一轮里因为状态还是“等待中”而连续启动多个任务。
    SetState(TaskState::Parsing);
    if (!worker_.Start([this]() { Run(); })) {
        SetMessage(L"失败：无法创建下载线程");
        SetState(TaskState::Failed);
    }
}
void DownloadTask::Cancel() {
    cancel_ = true;
    paused_ = false;
    limitPaused_ = false;
    if (State() == TaskState::Waiting || State() == TaskState::Paused) SetState(TaskState::Canceled);
    SetMessage(L"正在取消...");
}
void DownloadTask::Pause() {
    if (cancel_ || paused_) return;
    TaskState s = State();
    if (s == TaskState::Parsing || s == TaskState::Downloading) {
        paused_ = true;
        limitPaused_ = false;
        autoStart_ = false;
        SetState(TaskState::Paused);
        SetMessage(L"暂停");
        LogLine(L"任务已暂停");
    }
}
bool DownloadTask::PauseForLimit() {
    if (cancel_ || paused_) return false;
    TaskState s = State();
    if (s != TaskState::Parsing && s != TaskState::Downloading) return false;
    paused_ = true;
    limitPaused_ = true;
    // 因任务并发限制让出槽位时回到“等待中”，但仍保留 worker 和已下载分片；
    // 后续 EnforceTaskLimit 会调用 Resume() 从原进度继续，而不是重新解析。
    SetState(TaskState::Waiting);
    SetMessage(L"等待中");
    LogLine(L"任务已暂停：同时下载任务数限制，转入等待");
    return true;
}
void DownloadTask::Resume() {
    if (!paused_ || cancel_) return;
    paused_ = false;
    limitPaused_ = false;
    autoStart_ = true;
    SetState(TaskState::Downloading);
    SetMessage(L"执行中");
    LogLine(L"任务继续");
}
void DownloadTask::PrepareRerun() {
    // 回收已结束（失败/取消）的旧 worker，避免 Start() 看到旧线程仍挂起而直接返回。
    if (worker_.Joinable()) worker_.Join();
    cancel_ = false;
    paused_ = false;
    limitPaused_ = false;
    completed_ = 0;
    total_ = 0;
    progress_ = 0;
    failedSegments_ = 0;
    autoStart_ = true;
    {
        Guard guard(mu_);
        segments_.clear();
        finalPath_.clear();
        tempDir_.clear();
    }
    SetMessage(L"等待中");
    SetState(TaskState::Waiting);
}
void DownloadTask::WaitWhilePaused() {
    while (paused_ && !cancel_) Sleep(20);
}
void DownloadTask::WaitForNetwork() {
    if (!IsNetworkDetectEnabled()) return;
    bool waiting = false;
    while (!cancel_ && !IsNetworkOnline()) {
        if (!waiting) {
            waiting = true;
            SetMessage(L"等待重连");
            LogLine(L"网络已断开,等待重连");
        }
        Sleep(500);
    }
    if (waiting && !cancel_) {
        SetMessage(paused_ ? L"已暂停" : L"执行中");
        LogLine(L"网络已恢复");
    }
}
void DownloadTask::JoinIfFinished() {
    if (!worker_.Joinable()) return;
    if (cancel_ || State() == TaskState::Done || State() == TaskState::Failed || State() == TaskState::Canceled) {
        worker_.Join();
    }
}
bool DownloadTask::JoinFor(int ms) { return worker_.JoinFor((DWORD)(ms < 0 ? 0 : ms)); }
bool DownloadTask::IsRunning() const {
    TaskState s = State();
    return s == TaskState::Parsing || s == TaskState::Downloading || s == TaskState::Paused || s == TaskState::Merging;
}
bool DownloadTask::IsActive() const { return IsRunning(); }
std::wstring DownloadTask::Name() const { Guard lk(mu_); return name_; }
void DownloadTask::SetName(const std::wstring& n) { Guard lk(mu_); name_ = n; }
TaskOptions DownloadTask::Options() const { Guard lk(mu_); return opt_; }
bool DownloadTask::TakePendingAudio(std::wstring& name, std::wstring& url) {
    Guard lk(mu_);
    if (!audioPending_ || audioUrl_.empty()) return false;
    name = audioName_.empty() ? name_ + L"_audio" : audioName_;
    url = audioUrl_;
    audioPending_ = false;
    return true;
}
std::wstring DownloadTask::Url() const { Guard lk(mu_); return url_; }
std::wstring DownloadTask::Message() const { Guard lk(mu_); return message_; }
std::vector<SegmentView> DownloadTask::Segments() const { Guard lk(mu_); return segments_; }
std::wstring DownloadTask::FinalPath() const { Guard lk(mu_); return finalPath_; }
std::wstring DownloadTask::TempDir() const { Guard lk(mu_); return tempDir_; }
std::wstring DownloadTask::KeyId() const { Guard lk(mu_); return keyId_; }
std::wstring DownloadTask::KeyHex() const { Guard lk(mu_); return keyHex_; }
void DownloadTask::SetOutputDir(const std::wstring& dir) {
    Guard lk(mu_);
    if (State() == TaskState::Waiting) opt_.outputDir = dir;
}
void DownloadTask::SetPostConfig(bool enabled, bool onlyAfterAll, const std::wstring& command) {
    Guard lk(mu_);
    if (State() != TaskState::Waiting) return;
    opt_.postEnabled = enabled;
    opt_.postOnlyAfterAll = onlyAfterAll;
    opt_.postCommand = command;
}
void DownloadTask::SetSegmentThreads(int n) {
    n = std::max(1, std::min(n, 64));
    Guard lk(mu_);
    opt_.segmentThreads = n;
    // 运行中的任务也能实时调整：worker 管理器会按该目标增删 worker。
    segmentWorkers_ = n;
}
void DownloadTask::MarkDone(const std::wstring& msg) {
    SetMessage(msg);
    SetState(TaskState::Done);
    LogLine(msg);
}
void DownloadTask::SetState(TaskState s) { state_ = (int)s; }
void DownloadTask::SetMessage(const std::wstring& s) { Guard lk(mu_); message_ = s; }
void DownloadTask::SetProgress(int p) { progress_ = p; }
void DownloadTask::SetSegments(std::vector<SegmentView>&& segs) { Guard lk(mu_); segments_ = std::move(segs); }
void DownloadTask::UpdateSegment(int index, const std::wstring& status, int progress) {
    Guard lk(mu_);
    if (index >= 0 && index < (int)segments_.size()) {
        // 原版失败分片仍显示最后下载进度（例如 75%），不要重置成 0% 或“失败”。
        if (status == L"失败" && progress <= 0) progress = segments_[index].progress;
        segments_[index].status = status;
        segments_[index].progress = progress;
        // progress 以万分之一为基准（0-10000），显示保留两位小数，例如 92.21%。
        wchar_t buf[32];
        swprintf_s(buf, L"%.2f%%", progress / 100.0);
        segments_[index].pct = buf;
    }
}
void DownloadTask::LogLine(const std::wstring& s) {
    std::wstring line = s;
    if (line.empty() || line[0] != L'[') {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t ts[16];
        swprintf_s(ts, L"[%02d:%02d]", st.wHour, st.wMinute);
        line = std::wstring(ts) + line;
    }
    Guard lk(mu_);
    taskLog_.push_back(line);
    logVersion_++;
    // Logger 自身会补 [HH:MM]，这里传原始文本，避免 log.log 出现双时间戳。
    Logger::Inst().Line(s);
}
std::vector<std::wstring> DownloadTask::TaskLogSnapshot() const {
    Guard lk(mu_);
    return taskLog_;
}
void DownloadTask::AppendTaskLog(const std::wstring& line) {
    LogLine(line);
}

std::wstring DownloadTask::ResolveOutputDir() const {
    std::wstring out = opt_.outputDir;
    if (out.empty()) out = JoinPath(GetExeDir(), L"output");
    else if (out.find(L':') == std::wstring::npos && (out.find(L"\\\\") == std::wstring::npos) && out[0] != L'\\')
        out = JoinPath(GetExeDir(), out);
    EnsureDir(out);
    return out;
}

// 判断 M3U8 / KEY 读取失败是否属于网络抖动，可自动重试。
// HTTP 4xx（除 408/429）通常是地址错误或已失效，重试没有意义。
static bool IsTransientFetchError(const std::wstring& err) {
    if (err.rfind(L"HTTP 状态 ", 0) == 0) {
        int code = _wtoi(err.c_str() + 8);
        return code == 408 || code == 429 || code >= 500;
    }
    static const wchar_t* transient[] = {
        L"连接服务器失败", L"发送 HTTP 请求失败", L"接收 HTTP 响应失败",
        L"读取 HTTP 状态失败", L"读取响应失败", L"读取响应数据失败", L"初始化 WinHTTP 失败"
    };
    for (auto s : transient) if (err == s) return true;
    return false;
}

std::string DownloadTask::FetchPlaylistText(const std::wstring& url, std::wstring& finalUrl, std::vector<std::wstring>& headers, std::wstring& err) {
    finalUrl = url;
    if (FileExists(url)) {
        std::string text = ReadFileTextUtf8(url);
        if (text.empty()) { err = L"读取本地 M3U8 失败"; return ""; }
        return text;
    }
    if (url.rfind(L"http://", 0) != 0 && url.rfind(L"https://", 0) != 0) {
        err = L"文件不存在或链接无效";
        return "";
    }
    HttpResult r;
    if (!HttpGet(url, headers, r, err, 8 * 1024 * 1024)) return "";
    if (r.status != 200) {
        wchar_t b[64]; swprintf_s(b, L"HTTP 状态 %d", r.status); err = b; return "";
    }
    if (!r.finalUrl.empty()) finalUrl = r.finalUrl;
    return r.body;
}

bool DownloadTask::ProbeVariants(std::vector<M3U8Variant>& variants, std::wstring& err) {
    variants.clear();
    if (url_.rfind(L"folder:", 0) == 0) { err = L"目录任务没有码流"; return false; }
    std::wstring finalUrl;
    std::vector<std::wstring> headers;
    {
        Guard lk(mu_);
        headers = opt_.headers;
    }
    // 手动选择码流前也要先经过插件“解析地址”，否则探测到的是插件处理前的地址。
    std::wstring probeUrl = url_;
    int pi = -1;
    std::wstring via = PluginBridge::Inst().RewritePlaylist(probeUrl, headers, &pi);
    if (!via.empty()) probeUrl = via;
    std::string text = FetchPlaylistText(probeUrl, finalUrl, headers, err);
    if (text.empty()) return false;
    M3U8Playlist pl;
    if (!ParseM3U8Text(text, finalUrl, pl, err)) return false;
    if (!pl.master) return true;
    variants = pl.variants;
    return true;
}

bool DownloadTask::FetchPlaylist(const std::wstring& url, M3U8Playlist& pl, std::wstring& err, int depth) {
    if (depth > 4) { err = L"码流层级过深"; return false; }
    WaitForNetwork();
    if (cancel_) { err = L"已取消"; return false; }
    std::wstring finalUrl;
    std::vector<std::wstring> headers = opt_.headers;
    // M3U8 主列表网络抖动时自动重试（例如批量添加任务时服务器重置连接），
    // 避免任务直接进入失败队列并停在 0%。
    std::string text;
    const int maxAttempts = 3;
    for (int attempt = 1; ; ++attempt) {
        err.clear();
        text = FetchPlaylistText(url, finalUrl, headers, err);
        if (!text.empty()) break;
        if (cancel_) { err = L"已取消"; return false; }
        if (attempt >= maxAttempts || !IsTransientFetchError(err)) return false;
        LogLine(L"读取M3U8失败（" + err + L"），" + std::to_wstring(attempt) + L"/" + std::to_wstring(maxAttempts - 1) + L" 次重试等待中");
        for (int waited = 0; waited < 800 * attempt && !cancel_; waited += 100) Sleep(100);
        if (cancel_) { err = L"已取消"; return false; }
        WaitForNetwork();
    }
    if (!ParseM3U8Text(text, finalUrl, pl, err)) return false;
    if (pl.master) {
        M3U8Variant chosen;
        bool found = false;
        if (!selectedVariant_.empty()) {
            for (auto& v : pl.variants) if (v.url == selectedVariant_) { chosen = v; found = true; break; }
        }
        if (!found) {
            int best = -1;
            for (auto& v : pl.variants) if (v.bandwidth >= best) { best = v.bandwidth; chosen = v; }
        }
        if (chosen.url.empty()) { err = L"没有可用码流"; return false; }
        // 原版对 #EXT-X-MEDIA 的处理：主任务只下视频，另建 <name>_audio 子任务下载独立音轨。
        const M3U8Media* audio = SelectAudioMedia(pl, chosen);
        if (audio && parentId_ <= 0) {
            Guard lk(mu_);
            audioUrl_ = ResolveUrl(pl.baseUrl, audio->uri);
            audioName_ = name_ + L"_audio";
            audioPending_ = true;
        }
        return FetchPlaylist(chosen.url, pl, err, depth + 1);
    }
    return true;
}

static bool IsInlineKeyUri(const std::wstring& uri) {
    std::wstring s = TrimW(uri);
    if (s.empty()) return false;
    std::wstring low = ToLowerW(s);
    if (low.rfind(L"data:", 0) == 0 || low.rfind(L"base64:", 0) == 0) return true;
    // 原版支持的第二种形式：URI 直接写 BASE64(KEY)，不带 base64: 前缀。
    // 排除 URL/路径字符，避免把相对路径误判成 KEY。
    if (s.find_first_of(L"\\:?#") != std::wstring::npos || s.find(L'.') != std::wstring::npos) return false;
    if (s.size() > 128) return false;
    return Base64Decode(WideToUtf8(s)).size() == 16;
}

static bool DecodeInlineKey(const std::wstring& uri, std::vector<uint8_t>& key, std::wstring& err) {
    std::wstring s = TrimW(uri);
    std::wstring low = ToLowerW(s);
    if (low.rfind(L"base64:", 0) == 0) s = TrimW(s.substr(7));
    std::string raw = Base64Decode(WideToUtf8(s));
    if (raw.size() != 16) { err = L"KEY长度不是16字节"; return false; }
    key.assign(raw.begin(), raw.end());
    return true;
}

bool DownloadTask::DownloadKey(const std::wstring& uri, std::vector<uint8_t>& key, std::wstring& err) {
    if (uri.empty()) { err = L"KEY地址为空"; return false; }
    std::wstring low = ToLowerW(TrimW(uri));
    if (low.rfind(L"data:", 0) == 0) {
        size_t comma = uri.find(L',');
        if (comma == std::wstring::npos) { err = L"KEY数据格式无效"; return false; }
        std::wstring data = uri.substr(comma + 1);
        size_t b64 = data.find(L"base64,");
        if (b64 != std::wstring::npos) data = data.substr(b64 + 7);
        std::string raw = Base64Decode(WideToUtf8(data));
        if (raw.size() != 16) { err = L"KEY长度不是16字节"; return false; }
        key.assign(raw.begin(), raw.end());
        return true;
    }
    if (low.rfind(L"base64:", 0) == 0) return DecodeInlineKey(uri, key, err);
    std::wstring path = uri;
    if (FileExists(path)) {
        std::vector<uint8_t> b;
        if (!ReadFileBytes(path, b) || b.size() != 16) { err = L"读取KEY失败或长度不是16字节"; return false; }
        key = b; return true;
    }
    if (IsInlineKeyUri(uri)) return DecodeInlineKey(uri, key, err);
    WaitForNetwork();
    if (cancel_) { err = L"已取消"; return false; }
    HttpResult r;
    const int maxAttempts = 3;
    for (int attempt = 1; ; ++attempt) {
        err.clear();
        r = HttpResult{};
        if (HttpGet(uri, opt_.headers, r, err, 1024 * 1024) && r.status == 200) break;
        if (err.empty()) err = L"下载KEY失败";
        if (cancel_ || attempt >= maxAttempts || !IsTransientFetchError(err)) return false;
        for (int waited = 0; waited < 500 * attempt && !cancel_; waited += 100) Sleep(100);
        if (cancel_) { err = L"已取消"; return false; }
        WaitForNetwork();
    }
    if (r.body.size() != 16) { err = L"KEY长度不是16字节"; return false; }
    key.assign(r.body.begin(), r.body.end());
    return true;
}

bool DownloadTask::DownloadSegment(const M3U8Segment& seg, const std::wstring& path, std::vector<uint8_t>* key, std::wstring& err, std::function<void(int)> progressCb) {
    std::wstring url = seg.url;
    bool downloaded = false;
    if (!seg.localPath.empty() && (seg.localPath.rfind(L"http", 0) != 0)) {
        if (!CopyFileW(seg.localPath.c_str(), path.c_str(), FALSE)) { err = L"复制本地分片失败"; return false; }
        if (progressCb) progressCb(10000);
        downloaded = true;
    } else {
        WaitForNetwork();
        if (cancel_) { err = L"已取消"; return false; }
        std::wstring real = url;
        if (real.rfind(L"http://", 0) != 0 && real.rfind(L"https://", 0) != 0) {
            err = L"分片链接无效"; return false;
        }
        // 原版默认由同目录 aria2c.exe 下载分片；BYTERANGE/内置开关/aria2 异常时走内置 WinHTTP。
        if (!opt_.forceBuiltin && Aria2Client::Inst().Available() && seg.rangeStart < 0) {
            std::wstring ae;
            auto canceled = [this]() { return cancel_.load(); };
            auto addBytes = [this](int64_t n) {
                if (n > 0) networkBytes_.fetch_add((ULONGLONG)n);
            };
            if (Aria2Client::Inst().Download(real, path, opt_.headers, opt_.proxy, progressCb, addBytes, canceled, ae)) {
                downloaded = true;
            } else {
                // 原版执行日志不显示 aria2 回退细节。
            }
        }
        if (!downloaded) {
            int status = 0;
            ProgressFn progress;
            auto lastBytes = std::make_shared<int64_t>(0);
            progress = [this, progressCb, lastBytes](int64_t received, int64_t total) {
                int64_t delta = received - *lastBytes;
                *lastBytes = received;
                if (delta > 0) networkBytes_.fetch_add((ULONGLONG)delta);
                ThrottleBytes(delta);
                if (progressCb && total > 0) {
                    int p = (int)std::min<int64_t>(10000, received * 10000 / total);
                    progressCb(p);
                }
                return true;
            };
            if (!HttpDownload(real, path, opt_.headers, seg.rangeStart, seg.rangeEnd, progress, err, &status)) return false;
            if (progressCb) progressCb(10000);
        }
    }
    if (key && !key->empty() && opt_.decryptEnabled) {
        std::vector<uint8_t> iv = seg.key.hasIv ? seg.key.iv : IvFromSequence(seg.sequence);
        bool pluginDone = false;
        if (pluginIndex_ >= 0) {
            auto hex = [](const std::vector<uint8_t>& b) {
                std::wstring s;
                wchar_t buf[4];
                for (uint8_t c : b) { swprintf_s(buf, L"%02x", (unsigned)c); s += buf; }
                return s;
            };
            pluginDone = PluginBridge::Inst().DecryptFile(path, hex(iv), hex(*key), pluginIndex_);
            if (pluginDone) LogLine(L"插件已解密分片：" + path);
        }
        if (!pluginDone) {
            std::vector<uint8_t> enc, dec;
            if (!ReadFileBytes(path, enc)) { err = L"读取加密分片失败"; return false; }
            if (!AesDecrypt(*key, iv, opt_.decryptEcb, enc, dec)) { err = L"分片解密失败"; return false; }
            if (!WriteFileBytes(path, dec)) { err = L"写入解密分片失败"; return false; }
        }
    }
    if (!opt_.noValidation) {
        std::vector<uint8_t> b;
        if (!ReadFileBytes(path, b)) { err = L"读取分片失败"; return false; }
        std::wstring ext = UrlExtension(path);
        if (ext == L".ts") {
            bool damaged = (b.empty() || b[0] != 0x47);
            // “严格校验分片”打开时再检查 TS 的 188 字节包边界；默认只做首字节识别，
            // 避免对非标准但可播放的 TS 误判。
            if (!damaged && opt_.verifySegments && (b.size() % 188) != 0) damaged = true;
            if (damaged) {
                DeleteFileW(path.c_str());
                err = L"分片损坏";
                return false;
            }
        }
    }
    return true;
}

bool RunProcessHidden(const std::wstring& commandLine, const std::wstring& workDir, DWORD& exitCode, std::wstring& err) {
    exitCode = 1;
    std::wstring cmd = commandLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi)) {
        err = L"启动进程失败"; return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static void ReplaceAllToken(std::wstring& s, const std::wstring& token, const std::wstring& value) {
    if (token.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(token, pos)) != std::wstring::npos) {
        s.replace(pos, token.size(), value);
        pos += value.size();
    }
}

std::wstring ExpandPostCommand(const std::wstring& tmpl, const std::wstring& basePath,
    const std::wstring& outPath, const std::wstring& filePath, const std::wstring& fileName,
    const std::wstring& keyId, const std::wstring& keyHex) {
    std::wstring cmd = tmpl;
    // 原版预设按钮对应的六个占位符；{path} 兼容旧命令，视为最终文件路径。
    ReplaceAllToken(cmd, L"{basepath}", basePath);
    ReplaceAllToken(cmd, L"{outpath}", outPath);
    ReplaceAllToken(cmd, L"{filepath}", filePath);
    ReplaceAllToken(cmd, L"{filename}", fileName);
    ReplaceAllToken(cmd, L"{kid}", keyId);
    ReplaceAllToken(cmd, L"{key}", keyHex);
    ReplaceAllToken(cmd, L"{path}", filePath.empty() ? outPath : filePath);
    return cmd;
}

bool DownloadTask::RunFFmpeg(const std::wstring& args, const std::wstring& workDir, std::wstring& err) {
    std::wstring ff;
    if (!FindFFmpeg(opt_, ff)) { err = L"未找到 ffmpeg.exe"; return false; }
    std::wstring cmd = L"\"" + ff + L"\" " + args;
    DWORD code = 1;
    if (!RunProcessHidden(cmd, workDir, code, err)) return false;
    if (code != 0) {
        wchar_t b[64]; swprintf_s(b, L"FFmpeg 退出码 %lu", code); err = b; return false;
    }
    return true;
}

static std::wstring LowerFileExt(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    return ToLowerW(path.substr(dot));
}
static bool ConcatBinaryFiles(const std::vector<std::wstring>& files, const std::wstring& outPath, std::wstring& err) {
    HANDLE h = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = L"创建合并文件失败"; return false; }
    bool ok = true;
    for (auto& f : files) {
        std::vector<uint8_t> b;
        if (!ReadFileBytes(f, b)) { ok = false; break; }
        size_t done = 0;
        while (done < b.size()) {
            DWORD wr = 0;
            if (!WriteFile(h, b.data() + done, (DWORD)(b.size() - done), &wr, nullptr) || wr == 0) { ok = false; break; }
            done += wr;
        }
        if (!ok) break;
    }
    CloseHandle(h);
    if (!ok) { DeleteFileW(outPath.c_str()); err = L"合并分片失败"; return false; }
    return true;
}

static std::wstring ReplaceFileExtension(const std::wstring& path, const std::wstring& ext) {
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return path + ext;
    return path.substr(0, dot) + ext;
}

static ULONGLONG FileSizeBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
    return ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
}

static ULONGLONG TotalFileBytes(const std::vector<std::wstring>& files) {
    ULONGLONG total = 0;
    for (auto& f : files) total += FileSizeBytes(f);
    return total;
}

static bool IsMp4ContainerStart(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    unsigned char b[16]{};
    DWORD rd = 0;
    bool got = ReadFile(h, b, sizeof(b), &rd, nullptr) && rd >= 8;
    CloseHandle(h);
    if (!got) return false;
    auto has = [&](const char* tag, int at) {
        return at + 4 <= (int)rd && b[at] == (unsigned char)tag[0] && b[at + 1] == (unsigned char)tag[1]
            && b[at + 2] == (unsigned char)tag[2] && b[at + 3] == (unsigned char)tag[3];
    };
    for (int i = 0; i + 4 <= (int)rd; ++i) {
        if (has("ftyp", i) || has("styp", i) || has("moov", i) || has("moof", i) || has("mdat", i)) return true;
    }
    return false;
}

static bool IsBadMergeOutput(const std::wstring& path, const std::wstring& ext, ULONGLONG inputBytes) {
    ULONGLONG outBytes = FileSizeBytes(path);
    if (outBytes < 1024) return true;
    // 流拷贝输出通常和输入同量级；明显小于输入 10% 基本是只写了文件头。
    if (inputBytes > 4096 && outBytes < inputBytes / 10) return true;
    if (ext == L".ts") {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return true;
        unsigned char first = 0;
        DWORD rd = 0;
        bool got = ReadFile(h, &first, 1, &rd, nullptr) && rd == 1;
        CloseHandle(h);
        if (!got || first != 0x47) return true;
    }
    return false;
}


bool DownloadTask::MergeFiles(const std::vector<std::wstring>& files, std::wstring& outPath, std::wstring& err, bool hasInitSegment) {
    if (files.empty()) { err = L"没有可合并的分片"; return false; }
    if (opt_.mergeMode == MergeNone) return true;
    ULONGLONG inputBytes = TotalFileBytes(files);
    std::wstring ext = (opt_.mergeMode == MergeFLV) ? L".flv" : L".mp4";
    std::wstring tempOut = JoinPath(tempDir_, L"merge" + ext);
    if (opt_.mergeMode == MergeRAW || opt_.mergeMode == MergeTS) {
        if (LowerFileExt(outPath) != L".ts") outPath = UniquePath(ReplaceFileExtension(outPath, L".ts"));
        std::wstring target = JoinPath(tempDir_, L"merge.ts");
        if (!ConcatBinaryFiles(files, target, err)) return false;
        if (IsBadMergeOutput(target, L".ts", inputBytes)) { err = L"合并后的 TS 文件异常（过小或不是有效 TS）"; return false; }
        if (!MoveFileExW(target.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            if (!CopyFileW(target.c_str(), outPath.c_str(), FALSE)) { err = L"移动合并文件失败"; return false; }
        }
        return true;
    }
    // ffmpeg：优先把 TS 分片直接拼成一个文件再转封装，避免 concat 逐文件打开/探测。
    bool allTs = true;
    for (auto& f : files) {
        std::wstring e = LowerFileExt(f);
        if (e != L".ts" && e != L".m2ts") { allTs = false; break; }
    }
    // fMP4/HLS：第一个文件通常是 map/init 段，后面是 .m4s；直接 concat
    // 会把这个 init 当成一个独立媒体文件，FFmpeg 可能只写出几百字节文件头。
    // map 的扩展名可能是 .mp4，也可能是 .m4s（有些片源的 EXT-X-MAP 直接指向 .m4s）。
    bool fmp4Init = false;
    if (!allTs && files.size() >= 2) {
        std::wstring firstExt = LowerFileExt(files[0]);
        if (firstExt == L".mp4" || (hasInitSegment && firstExt == L".m4s")) {
            fmp4Init = true;
            for (size_t i = 1; i < files.size(); ++i) {
                std::wstring e = LowerFileExt(files[i]);
                if (e != L".m4s" && e != L".mp4") { fmp4Init = false; break; }
            }
        }
    }
    // 原版默认行为：启用预合并且封装 MP4 时，先把下载文件按顺序二进制拼接，
    // 不再根据 init/分片的扩展名判断 fMP4；拼接结果能解码且看起来是 MP4 容器时直接出片。
    bool rawPremerge = opt_.mergeMode == MergeMP4 && opt_.preMerge
        && opt_.concatMode != 1 && opt_.concatMode != 3;
    if (rawPremerge && files.size() >= 2) {
        std::wstring rawPath = JoinPath(tempDir_, L"premerge_raw.mp4");
        std::wstring rawErr;
        if (ConcatBinaryFiles(files, rawPath, rawErr)) {
            if (!IsBadMergeOutput(rawPath, L".mp4", inputBytes) && IsMp4ContainerStart(rawPath)) {
                bool valid = true;
                std::wstring ff;
                if (FindFFmpeg(opt_, ff)) {
                    std::wstring checkPath = JoinPath(tempDir_, L"premerge_check.mp4");
                    DeleteFileW(checkPath.c_str());
                    std::wstring args = L"-hide_banner -loglevel error -i \"" + rawPath
                        + L"\" -t 10 -c copy -y \"premerge_check.mp4\"";
                    valid = RunFFmpeg(args, tempDir_, rawErr) && FileSizeBytes(checkPath) >= 1024;
                    DeleteFileW(checkPath.c_str());
                    if (!valid) LogLine(L"预合并直出校验失败，回退 FFmpeg：" + rawErr);
                }
                if (valid) {
                    if (MoveFileExW(rawPath.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)
                        || CopyFileW(rawPath.c_str(), outPath.c_str(), FALSE)) {
                        return true;
                    }
                    err = L"移动预合并文件失败";
                }
            } else {
                // 原版执行日志不显示预合并回退细节。
            }
            DeleteFileW(rawPath.c_str());
        } else {
            LogLine(L"预合并直出失败：" + rawErr);
        }
    }
    auto runFfmpeg = [&](const std::wstring& baseArgs, bool useBsf) -> bool {
        err.clear();
        std::wstring args = baseArgs;
        if (useBsf) args += L" -bsf:a aac_adtstoasc";
        args += L" -y \"merge" + ext + L"\"";
        if (RunFFmpeg(args, tempDir_, err)) return true;
        if (useBsf) {
            LogLine(L"FFmpeg 带 AAC 位流过滤器失败，尝试兼容模式");
            err.clear();
            std::wstring args2 = baseArgs + L" -y \"merge" + ext + L"\"";
            if (RunFFmpeg(args2, tempDir_, err)) return true;
        }
        return false;
    };
    bool ffmpegOk = false;
    // fMP4 的 init.mp4 是初始化段，不能作为独立媒体参与 concat；即使关闭预合并也必须先拼接。
    bool doPreMerge = (opt_.preMerge && opt_.concatMode != 3) || fmp4Init;
    if (doPreMerge && (allTs || fmp4Init)) {
        std::wstring preExt = fmp4Init ? L".mp4" : L".ts";
        std::wstring prePath = JoinPath(tempDir_, L"premerge" + preExt);
        if (ConcatBinaryFiles(files, prePath, err)) {
            std::wstring base = L"-hide_banner -loglevel warning -probesize 50M -analyzeduration 100M -i \"premerge" + preExt + L"\" -c copy";
            if (runFfmpeg(base, true)) {
                if (IsBadMergeOutput(tempOut, ext, inputBytes)) {
                    LogLine(L"FFmpeg 输出文件异常（" + std::to_wstring(FileSizeBytes(tempOut)) + L" 字节），改用兼容合并");
                    DeleteFileW(tempOut.c_str());
                } else {
                    ffmpegOk = true;
                }
            } else {
                LogLine(L"预合并转封装失败：" + err);
            }
        } else {
            LogLine(L"预合并失败：" + err);
        }
        if (!ffmpegOk) DeleteFileW(prePath.c_str());
    }
    if (!ffmpegOk) {
        std::wstring listPath = JoinPath(tempDir_, L"concat.txt");
        std::string list;
        for (auto& f : files) {
            std::wstring p = f;
            std::replace(p.begin(), p.end(), L'\\', L'/');
            std::wstring q;
            for (wchar_t c : p) { if (c == L'\'') q += L"'\\''"; else q.push_back(c); }
            list += "file '" + WideToUtf8(q) + "'\r\n";
        }
        if (!WriteFileTextUtf8(listPath, list)) { err = L"写入 concat 列表失败"; return false; }
        std::wstring base = L"-hide_banner -loglevel warning -f concat -safe 0 -i \"concat.txt\" -c copy";
        if (runFfmpeg(base, true)) {
            if (IsBadMergeOutput(tempOut, ext, inputBytes)) {
                LogLine(L"FFmpeg 输出文件异常（" + std::to_wstring(FileSizeBytes(tempOut)) + L" 字节），回退为原始 TS 合并");
                DeleteFileW(tempOut.c_str());
            } else {
                ffmpegOk = true;
            }
        } else {
            LogLine(L"FFmpeg 合并失败：" + err + L"，回退为原始 TS 合并");
        }
    }
    if (!ffmpegOk) {
        // FFmpeg 只写出几百字节的文件头时不能当成功；TS 分片可以直接二进制拼接。
        if (!allTs) {
            err = L"FFmpeg 合并失败且输入包含非 TS 分片，无法安全回退";
            return false;
        }
        opt_.mergeMode = MergeTS;
        std::wstring tsPath = UniquePath(ReplaceFileExtension(outPath, L".ts"));
        if (!MergeFiles(files, tsPath, err)) return false;
        outPath = tsPath;
        return true;
    }
    if (!FileExists(tempOut)) { err = L"FFmpeg 未生成输出文件"; return false; }
    if (!MoveFileExW(tempOut.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        if (!CopyFileW(tempOut.c_str(), outPath.c_str(), FALSE)) { err = L"移动输出文件失败"; return false; }
    }
    return true;
}

ULONGLONG DownloadTask::DownloadedBytes() const {
    std::wstring dir;
    {
        Guard lk(mu_);
        dir = tempDir_;
    }
    if (dir.empty()) return 0;
    std::wstring pattern = dir;
    if (pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
    pattern += L'*';
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ULONGLONG total = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            total += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

void DownloadTask::Run() {
    RunInternal();
    // 退出前通知 UI：完成/失败/取消都立即触发一次调度，避免等下一个 500ms 定时器。
    if (onFinished_) onFinished_();
}

void DownloadTask::RunInternal() {
    // 启动后立刻被取消（例如清空队列）时，不再进入解析和下载流程。
    if (cancel_) {
        SetMessage(L"已取消");
        SetState(TaskState::Canceled);
        return;
    }
    // 先进入 Parsing，确保断网等待期间任务仍被视为“运行中”，
    // 不让调度器重复启动同一任务或超发并发槽位。
    SetState(TaskState::Parsing);
    SetMessage(L"执行中");
    WaitForNetwork();
    if (cancel_) {
        SetMessage(L"已取消");
        SetState(TaskState::Canceled);
        return;
    }
    std::wstring err;
    std::wstring outDir = ResolveOutputDir();
    tempDir_ = CreateCacheTaskDir(err);
    if (tempDir_.empty()) {
        SetMessage(L"失败：" + err);
        SetState(TaskState::Failed);
        return;
    }
    LogLine(L"生成临时目录:" + tempDir_ + (tempDir_.empty() || tempDir_.back() == L'\\' ? L"" : L"\\"));
    LogLine(L"读取M3U8文件");
    std::wstring fetchUrl = url_;
    {
        int pi = -1;
        std::wstring via = PluginBridge::Inst().RewritePlaylist(fetchUrl, opt_.headers, &pi);
        if (!via.empty() && via != fetchUrl) {
            LogLine(L"插件接管对象：" + fetchUrl);
            LogLine(L"插件改写为：" + via);
            pluginIndex_ = pi;
            fetchUrl = via;
        }
    }
    M3U8Playlist pl;
    if (!FetchPlaylist(fetchUrl, pl, err)) {
        SetMessage(L"失败：" + err);
        LogLine(L"失败：" + err);
        Logger::Inst().Error(err);
        SetState(TaskState::Failed);
        DeleteDirRecursive(tempDir_);
        return;
    }
    if (pl.segments.empty()) {
        SetMessage(L"失败：没有分片");
        SetState(TaskState::Failed);
        DeleteDirRecursive(tempDir_);
        return;
    }
    total_ = (int)pl.segments.size();
    LogLine(L"读取完成,共" + std::to_wstring(total_) + L"个分片");
    for (auto& s : pl.segments) {
        if (!s.key.uri.empty()) {
            Guard lk(mu_);
            keyId_ = IsInlineKeyUri(s.key.uri) ? TrimW(s.key.uri) : ResolveUrl(pl.baseUrl, s.key.uri);
            break;
        }
    }
    std::vector<SegmentView> segs;
    for (size_t i = 0; i < pl.segments.size(); ++i) {
        segs.push_back({ std::to_wstring(i + 1) + L".xyyx", L"等待", 0, L"0.00%" });
    }
    SetSegments(std::move(segs));
    LogLine(L"启动下载,可查看左侧下载状态");
    auto bytesToHex = [](const std::vector<uint8_t>& b) {
        std::wstring out;
        wchar_t buf[4];
        for (uint8_t c : b) { swprintf_s(buf, L"%02x", (unsigned)c); out += buf; }
        return out;
    };
    // custom key
    std::vector<uint8_t> customKey;
    if (!opt_.customKey.empty()) {
        bool ok = false;
        std::wstring hex = Base64OrHexKey(opt_.customKey, ok);
        if (ok && hex.size() == 32) {
            customKey.resize(16);
            for (int i = 0; i < 16; ++i) customKey[i] = (uint8_t)wcstoul(hex.substr(i * 2, 2).c_str(), nullptr, 16);
            Guard lk(mu_);
            keyHex_ = hex;
        }
    }
    // init/map
    std::wstring mapPath;
    M3U8Map firstMap;
    for (auto& s : pl.segments) if (s.map.present) { firstMap = s.map; break; }
    if (firstMap.present) {
        std::wstring mu = ResolveUrl(pl.baseUrl, firstMap.uri);
        mapPath = JoinPath(tempDir_, L"init" + UrlExtension(mu));
        std::vector<uint8_t> mapKey;
        std::wstring ke = L"";
        std::wstring mapLocal;
        if (mu.rfind(L"http://", 0) != 0 && mu.rfind(L"https://", 0) != 0) mapLocal = mu;
        if (!DownloadSegment(M3U8Segment{ mu, mapLocal, 0, 0, M3U8Key{}, M3U8Map{}, firstMap.rangeStart, firstMap.rangeEnd, false }, mapPath, nullptr, ke)) {
            LogLine(L"init 分片下载失败：" + ke);
            mapPath.clear();
        }
    }
    // 因“同时下载任务数”让出槽位（limitPaused_）时保持“等待中”，由调度器补位后恢复原进度；
    // 若在这里跟随 paused_ 落到“已暂停”，该任务就再也等不到自动补位，表现为偶发的暂停态。
    if (limitPaused_) {
        SetState(TaskState::Waiting);
        SetMessage(L"等待中");
    } else {
        SetState(paused_ ? TaskState::Paused : TaskState::Downloading);
        SetMessage(paused_ ? L"已暂停" : L"执行中");
    }
    ULONGLONG downloadStart = GetTickCount64();
    std::atomic<int> next{0};
    std::wstring pluginDomain;
    if (pluginIndex_ >= 0) {
        ParsedUrl pu;
        if (ParseUrl(pl.baseUrl, pu) && !pu.host.empty()) {
            pluginDomain = pu.host;
            if (pu.port > 0) pluginDomain += L":" + std::to_wstring(pu.port);
        }
    }
    std::atomic<int> failed{0};
    std::atomic<bool> hardFail{false};
    // 同一 KEY URI 的内容可能按分片轮换。KEY 必须按分片顺序解析，
    // 否则并行线程会以不确定顺序取 KEY，导致分片与 KEY 错配。
    // 解析与下载分离：单独的 KEY 线程按顺序预取每个分片的 KEY，下载 worker
    // 等到对应 KEY 就绪后再并行下载，既保留 KEY 轮换语义，也允许分片并发。
    bool hasAesKey = false;
    if (opt_.decryptEnabled && customKey.empty()) {
        for (const auto& s : pl.segments) {
            if (!s.key.method.empty() && ToLowerW(s.key.method).find(L"aes-128") != std::wstring::npos) {
                hasAesKey = true;
                break;
            }
        }
    }

    auto fetchSegmentKey = [&](int index) -> std::vector<uint8_t> {
        std::vector<uint8_t> key;
        const M3U8Segment& src = pl.segments[index];
        bool needKey = opt_.decryptEnabled && !src.key.method.empty() &&
            ToLowerW(src.key.method).find(L"aes-128") != std::wstring::npos;
        if (!needKey) return key;
        if (!customKey.empty()) return customKey;

        std::wstring ku = IsInlineKeyUri(src.key.uri) ? TrimW(src.key.uri) : ResolveUrl(pl.baseUrl, src.key.uri);
        if (pluginIndex_ >= 0) {
            std::wstring kn = PluginBridge::Inst().RewriteKey(ku, opt_.headers, pluginDomain, pluginIndex_);
            if (!kn.empty() && kn != ku) {
                LogLine(L"插件改写KEY：" + ku + L" -> " + kn);
                ku = kn;
            }
        }
        bool changed = false;
        {
            Guard lk(mu_);
            changed = !keyId_.empty() && keyId_ != ku;
        }
        // KEY 可能在同一 URI 下轮换，不能只按 URL 复用缓存。
        // 每个需要解密的媒体分片都重新取一次 KEY，内容相同才复用；
        // 内容变化时更新缓存并记录“KEY已被变更”。
        std::vector<uint8_t> freshKey;
        std::wstring ke;
        bool fetched = DownloadKey(ku, freshKey, ke);
        bool contentChanged = false;
        bool fetchFailed = false;
        {
            Guard lk(keyMu_);
            auto it = keyCache_.find(ku);
            if (fetched) {
                if (it != keyCache_.end() && it->second != freshKey) contentChanged = true;
                keyCache_[ku] = freshKey;
                key = freshKey;
            } else if (it != keyCache_.end()) {
                // 网络短暂失败时保留上一次可用的 KEY，避免整段失败。
                key = it->second;
                fetchFailed = true;
            } else {
                key.clear();
                fetchFailed = true;
            }
        }
        if (changed || contentChanged) LogLine(L"KEY已被变更：" + ku);
        if (fetchFailed && key.empty()) LogLine(L"KEY下载失败：" + ke);
        {
            Guard lk(mu_);
            keyId_ = ku;
        }
        if (!key.empty()) {
            Guard lk(mu_);
            keyHex_ = bytesToHex(key);
        }
        return key;
    };

    std::vector<std::vector<uint8_t>> segmentKeys;
    std::vector<HANDLE> keyEvents;
    HANDLE keyAbortEvent = nullptr;
    bool keyPrefetch = false;
    Thread keyThread;
    std::atomic<bool> downloadsDone{false};
    if (hasAesKey) {
        segmentKeys.resize(pl.segments.size());
        keyEvents.resize(pl.segments.size());
        bool eventsOk = true;
        for (auto& e : keyEvents) {
            e = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!e) { eventsOk = false; break; }
        }
        if (eventsOk) keyAbortEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (eventsOk && keyAbortEvent) {
            keyPrefetch = keyThread.Start([&]() {
                for (int i = 0; i < (int)pl.segments.size(); ++i) {
                    WaitWhilePaused();
                    if (cancel_ || hardFail || downloadsDone) break;
                    segmentKeys[i] = fetchSegmentKey(i);
                    if (keyEvents[i]) SetEvent(keyEvents[i]);
                }
                if (cancel_ || hardFail) SetEvent(keyAbortEvent);
            });
        }
        if (!keyPrefetch) {
            for (HANDLE e : keyEvents) if (e) CloseHandle(e);
            keyEvents.clear();
            segmentKeys.clear();
            if (keyAbortEvent) { CloseHandle(keyAbortEvent); keyAbortEvent = nullptr; }
        }
    }

    int workers = std::max(1, std::min(segmentWorkers_.load(), (int)pl.segments.size()));
    // KEY 线程启动失败时退回单 worker，避免多个 worker 同时解析 KEY。
    const bool keySerialFallback = hasAesKey && !keyPrefetch;
    if (keySerialFallback) workers = 1;
    segmentWorkers_ = workers;
    std::vector<std::unique_ptr<Thread>> pool(64);
    auto launchWorker = [&](int slot) {
        pool[slot].reset(new Thread());
        if (!pool[slot]->Start([&, slot]() {
            while (!cancel_ && !hardFail) {
                // 目标值可在下载过程中被“修改分片同时下载数”实时调整：
                // 调大时由管理器补线程，调小时多余 worker 完成当前分片后退出。
                if (slot >= (keySerialFallback ? 1 : segmentWorkers_.load())) break;
                WaitWhilePaused();
                if (cancel_ || hardFail) break;
                if (slot >= (keySerialFallback ? 1 : segmentWorkers_.load())) continue;
                int i = next.fetch_add(1);
                if (i >= (int)pl.segments.size()) break;
                if (cancel_) break;
                M3U8Segment seg = pl.segments[i];
                if (pluginIndex_ >= 0) {
                    std::wstring nu = PluginBridge::Inst().RewriteTs(seg.url, pluginDomain, opt_.headers, pluginIndex_);
                    if (!nu.empty() && nu != seg.url) {
                        LogLine(L"插件改写分片：" + seg.url + L" -> " + nu);
                        seg.url = nu;
                    }
                }
                std::wstring ext = UrlExtension(seg.url);
                wchar_t fn[64]; swprintf_s(fn, L"seg_%06d%s", i, ext.c_str());
                std::wstring path = JoinPath(tempDir_, fn);
                std::vector<uint8_t> key;
                bool needKey = opt_.decryptEnabled && !seg.key.method.empty() && ToLowerW(seg.key.method).find(L"aes-128") != std::wstring::npos;
                if (needKey) {
                    if (!customKey.empty()) {
                        key = customKey;
                    } else if (keyPrefetch) {
                        HANDLE waits[2] = { keyEvents[i], keyAbortEvent };
                        bool keyReady = false;
                        while (!cancel_ && !hardFail) {
                            DWORD wr = WaitForMultipleObjects(2, waits, FALSE, 200);
                            if (wr == WAIT_OBJECT_0) { keyReady = true; break; }
                            if (wr == WAIT_OBJECT_0 + 1) break;
                        }
                        if (cancel_ || hardFail) break;
                        if (!keyReady) continue;
                        key = segmentKeys[i];
                    } else {
                        // KEY 线程未启动时只有单 worker，按原逻辑顺序取 KEY。
                        key = fetchSegmentKey(i);
                    }
                }
                UpdateSegment(i, L"下载中", 0);
                std::wstring se;
                bool ok = false;
                bool lastDamaged = false;
                for (int retry = 0; retry < std::max(1, opt_.retries); ++retry) {
                    if (cancel_) break;
                    se.clear();
                    if (DownloadSegment(seg, path, needKey && !key.empty() ? &key : nullptr, se, [this, i](int p) { UpdateSegment(i, L"下载中", p); })) { ok = true; break; }
                    lastDamaged = (se == L"分片损坏");
                    if (retry + 1 < opt_.retries) Sleep(500);
                }
                if (!ok) {
                    failed++;
                    failedSegments_++;
                    UpdateSegment(i, L"失败", 0);
                    if (opt_.ignoreFailed) {
                        // 原版执行日志不逐条显示被忽略的分片失败；损坏分片单独记录。
                        if (lastDamaged) LogLine(L"损坏，已处理：" + path);
                    } else {
                        hardFail = true;
                        break;
                    }
                } else {
                    int done = ++completed_;
                    int p = total_ > 0 ? (int)(100LL * done / total_) : 0;
                    progress_ = p;
                    UpdateSegment(i, L"完成", 10000);
                }
            }
        })) {
            pool[slot].reset();
        }
    };
    for (int w = 0; w < workers; ++w) launchWorker(w);
    while (!cancel_ && !hardFail) {
        int target = std::max(1, std::min(keySerialFallback ? 1 : segmentWorkers_.load(), (int)pl.segments.size()));
        // 回收已退出的 worker，再按当前目标补齐；线程数变化不打断正在下载的分片。
        for (int s = 0; s < 64; ++s) {
            if (pool[s] && pool[s]->JoinFor(0)) pool[s].reset();
        }
        // 所有分片都已分配完时不能再补 worker。否则 worker 退出后会被反复
        // 重新拉起，任务会卡在“100% 执行中”，永远到不了合并阶段。
        if (next.load() < (int)pl.segments.size()) {
            for (int s = 0; s < target; ++s) {
                if (!pool[s]) launchWorker(s);
            }
        }
        bool alive = false;
        for (int s = 0; s < 64; ++s) {
            if (pool[s]) { alive = true; break; }
        }
        if (next.load() >= (int)pl.segments.size() && !alive) break;
        Sleep(50);
    }
    for (auto& p : pool) if (p) p->Join();
    downloadsDone = true;
    if (keyPrefetch) {
        keyThread.Join();
        for (HANDLE e : keyEvents) if (e) CloseHandle(e);
        if (keyAbortEvent) { CloseHandle(keyAbortEvent); keyAbortEvent = nullptr; }
    }
    WaitWhilePaused();
    wchar_t tbuf[80];
    swprintf_s(tbuf, L"分片下载耗时 %.1f 秒", (GetTickCount64() - downloadStart) / 1000.0);
    // 原版执行日志不显示分片耗时，计时仅用于内部诊断。
    (void)tbuf;
    if (cancel_) {
        SetState(TaskState::Canceled);
        SetMessage(L"已取消");
        return;
    }
    if (hardFail) {
        SetState(TaskState::Failed);
        SetMessage(L"失败：存在下载失败的分片");
        LogLine(L"清除临时文件");
        LogLine(L"TS下载重试次数超过限制,下载失败！");
        Logger::Inst().Error(L"存在下载失败的分片");
        DeleteDirRecursive(tempDir_);
        return;
    }
    // collect files
    std::vector<std::wstring> files;
    if (!mapPath.empty() && FileExists(mapPath)) files.push_back(mapPath);
    for (int i = 0; i < (int)pl.segments.size(); ++i) {
        std::wstring ext = UrlExtension(pl.segments[i].url);
        wchar_t fn[64]; swprintf_s(fn, L"seg_%06d%s", i, ext.c_str());
        std::wstring p = JoinPath(tempDir_, fn);
        if (FileExists(p)) files.push_back(p);
    }
    SetState(TaskState::Merging);
    SetMessage(L"执行中");
    progress_ = 99;
    LogLine(L"下载结束,开始合并");
    LogLine(L"清除临时文件");
    auto runPost = [&]() {
        if (!opt_.postEnabled || opt_.postCommand.empty() || opt_.postOnlyAfterAll) return;
        std::wstring finalFile = FinalPath();
        std::wstring fileName = finalFile;
        size_t pos = fileName.find_last_of(L"\\/");
        if (pos != std::wstring::npos) fileName = fileName.substr(pos + 1);
        std::wstring cmd = ExpandPostCommand(opt_.postCommand, GetExeDir(), outDir, finalFile, fileName, KeyId(), KeyHex());
        DWORD code = 1;
        if (RunProcessHidden(cmd, outDir, code, err)) LogLine(L"后置处理退出码 " + std::to_wstring(code));
        else LogLine(L"后置处理失败：" + err);
    };
    if (opt_.mergeMode == MergeNone) {
        finalPath_ = tempDir_;
        SetMessage(L"合并已被忽略，下载结束");
        SetState(TaskState::Done);
        runPost();
        return;
    }
    std::wstring ext = (opt_.mergeMode == MergeFLV) ? L".flv" : (opt_.mergeMode == MergeRAW || opt_.mergeMode == MergeTS ? L".ts" : L".mp4");
    if (opt_.mergeMode == MergeMP4 || opt_.mergeMode == MergeFLV) {
        std::wstring ff;
        if (!FindFFmpeg(opt_, ff)) {
            LogLine(L"未找到 ffmpeg.exe，回退为 TS 合并");
            opt_.mergeMode = MergeTS;
            ext = L".ts";
        }
    }
    // 名称可能被“重命名”修改，统一走加锁的 Name() 读取。
    std::wstring outBase = Name();
    std::wstring lowerBase = ToLowerW(outBase);
    for (const wchar_t* e : { L".mp4", L".ts", L".flv", L".mkv", L".m4a" }) {
        size_t n = wcslen(e);
        if (lowerBase.size() > n && lowerBase.rfind(e) == lowerBase.size() - n) { outBase = outBase.substr(0, outBase.size() - n); break; }
    }
    std::wstring wantedPath = JoinPath(outDir, SanitizeFileName(outBase) + ext);
    std::wstring outPath = UniquePath(wantedPath);
    LogLine(L"正在转码，请勿关闭程序");
    ULONGLONG mergeStart = GetTickCount64();
    if (_wcsicmp(outPath.c_str(), wantedPath.c_str()) != 0) {
        LogLine(L"检测到存在相同名称的文件，已自动更名");
    }
    if (!MergeFiles(files, outPath, err, !mapPath.empty() && !files.empty() && files[0] == mapPath)) {
        SetState(TaskState::Failed);
        SetMessage(L"失败：" + err);
        LogLine(L"文件解码失败，请检查key是否正确");
        Logger::Inst().Error(err);
        return;
    }
    swprintf_s(tbuf, L"合并转封装耗时 %.1f 秒", (GetTickCount64() - mergeStart) / 1000.0);
    (void)tbuf;
    finalPath_ = outPath;
    progress_ = 100;
    SetMessage(L"完成");
    LogLine(L"转码完成,执行结束");
    SetState(TaskState::Done);
    if (!opt_.keepCache) {
        DeleteDirRecursive(tempDir_);
    }
    runPost();
}
